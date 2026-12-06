#!/usr/bin/env python3
"""Focused regression tests for SDM7-INT-AUD-01 (no research archive needed)."""
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import subprocess
import signal
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent))

import test_sdm7_reference as ref


class Receipts(unittest.TestCase):
    def setUp(self):
        self.stimulus = dict(samples=8192, input_sha256='1'*64,
                             expected_sha256='2'*64, expected_bytes=8328)
        self.full = dict(case='zero', tier='avx512', workers=3, irregular=False,
                         **self.stimulus, returncode=0,
                         stderr='sdm7-avx512 workers=3 actual=3..3 calls=1 samples=8192',
                         sha256='2'*64, actual_bytes=8328, match=True, status='passed')
        self.short = dict(self.full, stderr=self.full['stderr'].replace('3..3', '0..0'),
                          status='shortfall')
        self.failure = dict(self.full, sha256='3'*64, match=False, status='failed')
        self.interrupted = dict(self.full, returncode=None, stderr='TimeoutExpired',
                                sha256=None, actual_bytes=None, match=False, status='interrupted')
        self.identity = dict(schema_version=ref.SCHEMA_VERSION, checker_sha256='4'*64,
                             oracle_sha256='5'*64, controller='6'*64, unit_sha256='7'*64)
        self.selected = {ref.key(self.full)}

    def test_shortfall_does_not_cover_requested_workers(self):
        ref.validate_receipt(self.short)
        self.assertEqual(ref.eligible([self.short], self.stimulus), ('unexecuted', None))
        self.assertEqual(ref.eligible([self.short, self.full], self.stimulus), ('passed', self.full))
        avx2_forbidden=dict(self.full,tier='avx2',status='failed',stderr=self.full['stderr'].replace('avx512','avx2'))
        ref.validate_receipt(avx2_forbidden)
        self.assertEqual(ref.eligible([avx2_forbidden],self.stimulus),('failed',None))
        for tier in ('portable', 'avx', 'avx2'):
            serial = dict(self.short, tier=tier, status='passed',
                          stderr=self.short['stderr'].replace('avx512', tier))
            ref.validate_receipt(serial)
            self.assertEqual(ref.eligible([serial], self.stimulus), ('passed', serial))

    def test_failures_win_in_both_orders(self):
        for rows in ([self.full, self.failure], [self.failure, self.full]):
            for rec in rows:
                ref.validate_receipt(rec)
            self.assertEqual(ref.eligible(rows, self.stimulus), ('failed', None))

    def test_malformed_records_never_qualify(self):
        for changes in (dict(workers=True), dict(irregular=0), dict(returncode=False),
                        dict(returncode=1), dict(match=False), dict(sha256='broken'),
                        dict(actual_bytes=8192), dict(expected_bytes=8192),
                        dict(input_sha256=None), dict(samples=0), dict(tier='bogus'),
                        dict(stderr=self.full['stderr'].replace('avx512', 'avx2')),
                        dict(stderr=self.full['stderr'].replace('3..3', '3..2')),
                        dict(stderr=self.full['stderr'].replace('3..3', '0..0')),
                        dict(stderr=self.full['stderr'].replace('calls=1', 'calls=0')),
                        dict(stderr=self.full['stderr'].replace('calls=1', 'calls=2')),
                        dict(stderr=self.full['stderr'].replace('samples=8192', 'samples=8191')),
                        dict(stderr=self.full['stderr'].replace('workers=3', 'workers=2'))):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                ref.validate_receipt(dict(self.full, **changes))
        for field in ref.FIELDS:
            broken = dict(self.full)
            del broken[field]
            with self.subTest(field=field), self.assertRaises(ValueError):
                ref.validate_receipt(broken)

    def test_expected_stimulus_is_recomputed(self):
        for field, value in (('input_sha256', '0'*64), ('expected_sha256', '0'*64),
                             ('samples', 8191), ('expected_bytes', 9000)):
            with self.subTest(field=field), self.assertRaises(ValueError):
                ref.eligible([dict(self.full, **{field: value})], self.stimulus)

    def test_interruption_and_duplicate_merge(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b = Path(tmp)/'a.json', Path(tmp)/'b.json'
            other = dict(self.full, irregular=True)
            ref.atomic_json(a, dict(self.identity, status='running', rows=[self.full, self.full, other]))
            ref.atomic_json(b, dict(self.identity, status='interrupted', rows=[self.interrupted, self.failure]))
            for paths in ([a, b], [b, a]):
                history = {}
                ref.load_prior(paths, self.identity, self.selected, history)
                records = history[ref.key(self.full)]
                self.assertEqual(len(records), 3)
                self.assertEqual(ref.eligible(records, self.stimulus), ('failed', None))
                self.assertNotIn(ref.key(other), history)
            ref.validate_receipt(self.interrupted)
            self.assertEqual(ref.eligible([self.interrupted], self.stimulus), ('unexecuted', None))
            self.assertEqual(ref.eligible([self.interrupted, self.full], self.stimulus), ('passed', self.full))
            self.assertEqual(ref.eligible([], self.stimulus), ('unexecuted', None))

    def test_incompatible_manifests_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            a = Path(tmp)/'receipt.json'
            for changed in self.identity:
                old = dict(self.identity, status='passed', rows=[self.full])
                del old[changed]
                a.write_text(json.dumps(old))
                with self.subTest(changed=changed), self.assertRaises(ValueError):
                    ref.load_prior([a], self.identity, self.selected, {})
            a.write_text(json.dumps(dict(self.identity, status='rejected', rows=[self.full])))
            with self.assertRaises(ValueError):
                ref.load_prior([a], self.identity, self.selected, {})

    def test_native_output_and_metadata_checked_on_fresh_attempt(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            dst = d/'output.bin'
            dst.write_bytes(b'old output must never be reused')
            expected = b'x'*8328
            stimulus = dict(self.stimulus, expected_sha256=ref.digest(expected))
            def fake_run(*args, **kwargs):
                self.assertFalse(dst.exists())
                dst.write_bytes(expected)
                return subprocess.CompletedProcess([], 0, '', self.full['stderr'])
            with patch.object(ref.subprocess, 'run', side_effect=fake_run):
                self.assertEqual(ref.run_case(d/'unit', d/'input', dst, ref.key(self.full), stimulus, expected)['status'], 'passed')
            with patch.object(ref.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, '', self.full['stderr'])):
                self.assertEqual(ref.run_case(d/'unit', d/'input', dst, ref.key(self.full), stimulus, expected)['status'], 'failed')
            with patch.object(ref.subprocess, 'run', side_effect=subprocess.TimeoutExpired([], 1)):
                self.assertEqual(ref.run_case(d/'unit', d/'input', dst, ref.key(self.full), stimulus, expected)['status'], 'interrupted')
            with patch.object(ref.subprocess, 'run', side_effect=fake_run), patch.object(Path, 'read_bytes', side_effect=KeyboardInterrupt):
                rec = ref.run_case(d/'unit', d/'input', dst, ref.key(self.full), stimulus, expected)
                self.assertEqual(rec['status'], 'interrupted')
                self.assertIsNone(rec['returncode'])
            for sig, status in ((signal.SIGTERM, 'interrupted'), (signal.SIGSEGV, 'failed')):
                with patch.object(ref.subprocess, 'run', return_value=subprocess.CompletedProcess([], -int(sig), '', '')):
                    rec = ref.run_case(d/'unit', d/'input', dst, ref.key(self.full), stimulus, expected)
                    self.assertEqual(rec['status'], status)
                    self.assertEqual(rec['returncode'], -sig)
            def wrong_backend(*args, **kwargs):
                dst.write_bytes(expected)
                return subprocess.CompletedProcess([], 0, '', self.full['stderr'].replace('avx512', 'avx2'))
            with patch.object(ref.subprocess, 'run', side_effect=wrong_backend):
                rec = ref.run_case(d/'unit', d/'input', dst, ref.key(self.full), stimulus, expected)
                self.assertTrue(rec['match'])
                self.assertEqual(rec['status'], 'failed')


if __name__ == '__main__':
    unittest.main(verbosity=2)
