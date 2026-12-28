#!/usr/bin/env python3
"""Recreate the legacy trig table; no build-time or runtime download.
Requires mpmath only for the optional offline regeneration/check.
Two-precision agreement is a consistency check, not a formal rounding proof.
18 historical low parts are intentionally preserved (glibc 2.41).
"""
import argparse, hashlib, pathlib, struct
import mpmath as mp

LEGACY_SHA256 = "17173ddfc81eee03cdfacdeaceeab32521591d9df73099f2fe5adfcf669f9c79"
CORRECTIONS = {
    9: ('-0x1.2ab639a9f0776p-63', '-0x1.2ab639a9f0777p-63'),
    41: ('-0x1.921915299468bp-58', '-0x1.921915299468cp-58'),
    93: ('-0x1.32c5c8b81c919p-66', '-0x1.32c5c8b81c940p-66'),
    107: ('0x1.e3a0d3e03b1d4p-57', '0x1.e3a0d3e03b1d5p-57'),
    109: ('-0x1.9883b57d6cdeap-58', '-0x1.9883b57d6cdebp-58'),
    133: ('-0x1.9b8c29dfd8ec7p-56', '-0x1.9b8c29dfd8ec8p-56'),
    137: ('-0x1.9fb0a0c93e2b4p-56', '-0x1.9fb0a0c93e2b5p-56'),
    145: ('0x1.46076fe0dcff4p-56', '0x1.46076fe0dcff5p-56'),
    161: ('0x1.03d550487839ap-63', '0x1.03d5504878398p-63'),
    179: ('-0x1.660aec7ef636bp-58', '-0x1.660aec7ef636cp-58'),
    283: ('0x1.8ff7947027a15p-58', '0x1.8ff7947027a16p-58'),
    301: ('-0x1.f190c70cbb5fep-58', '-0x1.f190c70cbb5ffp-58'),
    303: ('-0x1.b83d607cd5072p-63', '-0x1.b83d607cd5070p-63'),
    319: ('0x1.95e25736c0357p-60', '0x1.95e25736c0358p-60'),
    341: ('-0x1.97653a7d2f07ap-56', '-0x1.97653a7d2f07bp-56'),
    361: ('0x1.0da05738cc59cp-61', '0x1.0da05738cc59ap-61'),
    377: ('0x1.c843b4d0fb197p-58', '0x1.c843b4d0fb198p-58'),
    429: ('0x1.ad1197ccd0392p-59', '0x1.ad1197ccd0393p-59'),
}

def generate(prec):
    with mp.workprec(prec):
        vals = []
        for i in range(110):
            x = mp.mpf(i) / 128
            for f in (mp.sin, mp.cos):
                v = f(x)
                hi = float(v)
                vals.extend((hi, float(v - mp.mpf(hi))))
        return vals

def packed(vals):
    return struct.pack('<440d', *vals)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    vals = generate(256)
    if packed(vals) != packed(generate(512)):
        raise SystemExit('inconsistent generated table at 256 and 512 bits')
    for index, (original, legacy) in CORRECTIONS.items():
        if vals[index].hex() != original:
            raise SystemExit(f'Unexpected original residual at {index}')
        vals[index] = float.fromhex(legacy)
    if hashlib.sha256(packed(vals)).hexdigest() != LEGACY_SHA256:
        raise SystemExit('legacy table identity mismatch')
    output = ('/* Generated offline by gen-table.py. LGPL-2.1-or-later; see README.md. */\n'
              'static const double legacy_table[110][4]={\n' +
              ''.join('  {' + ', '.join(x.hex() for x in vals[i:i+4]) + '},\n'
                      for i in range(0, 440, 4)) + '};\n')
    path = pathlib.Path(__file__).resolve().with_name('legacy-table.h')
    if args.check:
        if path.read_text() != output:
            raise SystemExit('table header mismatch')
    else:
        path.write_text(output)
    print('legacy table SHA-256:', LEGACY_SHA256)

if __name__ == '__main__':
    main()
