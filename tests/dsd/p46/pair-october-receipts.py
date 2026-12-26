#!/usr/bin/env python3
"""Pair only the two public October CLI receipt members with P45 observations.

Never read R7 December P16 owner return, infer owner hashes, or create new pins.
Print status of exact selected case pairing; do not emit historical paths,
commands, hostnames, output digests or unrelated receipt fields.
"""
import argparse
import csv
import hashlib
import json
from pathlib import Path

P15_SHA = '1912b28af4f3cb1aa2207cdac1d09cd99afd73bdb3f59e29017a7fb5c8f74f20'
P16_SHA = 'e9733de45e1e81e09a5ebc2c553a90cbf3214b53b2b0f43ec371fb5e4fb23471'


def exact(path, digest):
    b = path.read_bytes()
    if hashlib.sha256(b).hexdigest() != digest:
        raise ValueError('historical receipt digest mismatch; no pairing')
    return json.loads(b)


def read_tsv(path, count):
    lines = path.read_text().splitlines()
    rows = list(csv.DictReader(lines[2 if count == 6 else 3:-1], delimiter='\t'))
    assert len(rows) == count
    return rows


def only(cases, key):
    matches = [r for r in cases if r.get('name') == key]
    if len(matches) != 1 or matches[0].get('status') != 'PASS':
        raise ValueError('missing, duplicated or non-PASS historical case: '+key)
    return matches[0]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for key in ('p15', 'p16', 'p15-delta', 'p16-delta'):
        p.add_argument('--'+key, required=True, type=Path)
    a = p.parse_args()
    p15 = exact(a.p15, P15_SHA)
    p16 = exact(a.p16, P16_SHA)
    assert p15['schema'] == 'P15/cli-qualification/1'
    assert p16['schema'] == 'P16/packed-cli/1'
    print('case\toutput_extent\thistorical_matches_local_P40G\thistorical_matches_local_current\tdisposition')
    for r in read_tsv(a.p15_delta, 6):
        dsd = Path(r['fixture']).stem.removeprefix('dsd')
        name = f"versioned_decode_audio_{dsd}_{r['profile']}_44100"
        d = only(p15['cases'], name)['detail']
        assert d['rate_hz'] == 44100
        assert d['decode_profile'] == f"decode.{r['profile']}.v1.dsd{dsd}"
        assert int(r['frames']) == d['frames_per_channel']
        old = d['pcm_sha256'] == r['old_wav_sha256']
        new = d['pcm_sha256'] == r['new_wav_sha256']
        print(name, 'SAME_COUNT', old, new, 'CURRENT_SELECTOR_DIFFERS; NOT_REBASED', sep='\t')
    for r in read_tsv(a.p16_delta, 12):
        ext = Path(r['fixture']).suffix.removeprefix('.')
        name = f"{r['rate']}-{ext}-2ch-{r['profile']}-44100-scalar"
        d = only(p16['cases'], name)
        # Require the precise old case command and explicitly paired modes:
        # don't use original binary names/paths as identities or disclose them.
        cmd = d['command']
        assert Path(cmd[cmd.index('-D')+1]).name == r['fixture']
        assert cmd[cmd.index('--decode')+1] == r['profile']
        assert cmd[cmd.index('-r')+1] == '44100'
        assert d['environment']['SOX_DSD_KERNEL_FIR'] == 'scalar'
        x, y = d['expanded'], d['packed']
        assert x['exit'] == y['exit'] == 0 and x['sha256'] == y['sha256']
        assert x['env_packed'] is False and y['env_packed'] is True
        assert x['packed_debug_marker'] is False and y['packed_debug_marker'] is True
        assert x['output_bytes'] == y['output_bytes'] == int(r['frames'])*8
        old = x['sha256'] == r['old_sha256']
        new = x['sha256'] == r['new_sha256']
        print(name, 'SAME_COUNT', old, new, 'HISTORICAL_RECEIPT_UNCHANGED', sep='\t')


if __name__ == '__main__':
    main()
