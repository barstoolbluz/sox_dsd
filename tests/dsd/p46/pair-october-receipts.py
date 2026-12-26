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
    if not __debug__:
        raise RuntimeError('receipt checks require assertions enabled')
    p = argparse.ArgumentParser(description=__doc__)
    for key in ('p15', 'p16', 'p15-delta', 'p16-delta'):
        p.add_argument('--'+key, required=True, type=Path)
    p.add_argument('--p15-patch04', type=Path)
    p.add_argument('--p16-patch04', type=Path)
    a = p.parse_args()
    if bool(a.p15_patch04) != bool(a.p16_patch04):
        p.error('supply both patch04 tables or neither')
    p15 = exact(a.p15, P15_SHA)
    p16 = exact(a.p16, P16_SHA)
    assert p15['schema'] == 'P15/cli-qualification/1'
    assert p16['schema'] == 'P16/packed-cli/1'
    assert len(p15['cases']) == 134 and len(p16['cases']) == 219
    output = ['case\toutput_extent\thistorical_matches_local_P40G\thistorical_matches_local_current\tdisposition']
    seen = set()
    def emit(name, old, new):
        if name in seen:
            raise ValueError('duplicate scoped case: '+name)
        seen.add(name)
        # A historical match to P40G establishes the old-byte anchor only;
        # the P45 patch-isolation tables establish the local edge causality.
        # DSD256 mastering changed FIR families before the owner edge work.
        # Neither a known migration nor an anchored edge delta is a new pin.
        status = ('EDGE_CAUSALITY_SCOPED; NOT_REBASED' if old else
                  'PRE_EDGE_PROFILE_MIGRATION; NOT_REBASED')
        if not old and not ('256_mastering' in name or
                            name.startswith('11289600-') and '-conservative-' in name):
            raise ValueError('unexplained historical/P40G discrepancy: '+name)
        if new:
            raise ValueError('unexpected equality to current output: '+name)
        output.append('\t'.join(map(str, (name, 'SAME_COUNT', old, new, status))))
    patch15 = {}
    patch16 = {}
    if a.p15_patch04:
        for row in read_tsv(a.p15_patch04, 6):
            key = row['fixture'], row['profile']
            if key in patch15:
                raise ValueError('duplicate patch04 P15 row')
            patch15[key] = row
        rows = list(csv.DictReader(a.p16_patch04.read_text().splitlines(), delimiter='\t'))
        if len(rows) != 6:
            raise ValueError('wrong patch04 P16 row count')
        for row in rows:
            key = row['fixture'], row['profile']
            if key in patch16:
                raise ValueError('duplicate patch04 P16 row')
            patch16[key] = row
    for r in read_tsv(a.p15_delta, 6):
        dsd = Path(r['fixture']).stem.removeprefix('dsd')
        name = f"versioned_decode_audio_{dsd}_{r['profile']}_44100"
        d = only(p15['cases'], name)['detail']
        assert d['rate_hz'] == 44100
        assert d['decode_profile'] == f"decode.{r['profile']}.v1.dsd{dsd}"
        assert int(r['frames']) == d['frames_per_channel']
        old = d['pcm_sha256'] == r['old_wav_sha256']
        new = d['pcm_sha256'] == r['new_wav_sha256']
        if patch15:
            b = patch15[(r['fixture'],r['profile'])]
            assert b['fixture_sha256'] == r['fixture_sha256']
            assert b['frames'] == r['frames'] and b['changed_frames'] == '0'
            assert b['old_wav_sha256'] == b['new_wav_sha256'] == r['new_wav_sha256']
        emit(name, old, new)
    for r in read_tsv(a.p16_delta, 12):
        ext = Path(r['fixture']).suffix.removeprefix('.')
        # October's conservative selector is retired; this comparison is
        # between named historical/current routes, not an alias assertion.
        historical_profile = {'mastering':'conservative','wideband':'wideband'}[r['profile']]
        name = f"{r['rate']}-{ext}-2ch-{historical_profile}-44100-scalar" 
        d = only(p16['cases'], name)
        # Require the precise old case command and explicitly paired modes:
        # don't use original binary names/paths as identities or disclose them.
        cmd = d['command']
        assert Path(cmd[cmd.index('-D')+1]).name == r['fixture']
        assert cmd[cmd.index('--dsd-decode')+1] == historical_profile
        assert cmd[cmd.index('-r')+1] == '44100'
        assert d['environment']['SOX_DSD_KERNEL_FIR'] == 'scalar'
        x, y = d['expanded'], d['packed']
        assert x['exit'] == y['exit'] == 0 and x['sha256'] == y['sha256']
        assert x['env_packed'] is False and y['env_packed'] is True
        assert x['packed_debug_marker'] is False and y['packed_debug_marker'] is True
        assert x['output_bytes'] == y['output_bytes'] == int(r['frames'])*8
        old = x['sha256'] == r['old_sha256']
        new = x['sha256'] == r['new_sha256']
        if patch16:
            # P45 established DSF/DFF and packed/expanded equality; require
            # the DSF patch04 observation to match both current containers.
            b = patch16[(str(Path(r['fixture']).with_suffix('.dsf')),r['profile'])]
            assert b['frames'] == r['frames'] and b['changed_frames'] == '0'
            assert b['patch04_sha256'] == b['p44_sha256'] == r['new_sha256']
            assert r['old_packed_equal'] == r['new_packed_equal'] == 'YES'
        emit(name, old, new)
    assert len(seen) == 18
    print('\n'.join(output))


if __name__ == '__main__':
    main()
