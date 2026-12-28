#!/usr/bin/env python3
"""The NEON product-error operation is the sole explicit fused operation."""
import pathlib,re
root=pathlib.Path(__file__).resolve().parents[2]
text=(root/'src/dsd_edge_neon.c').read_text()
assert len(re.findall(r'\bvfmaq_f64\s*\(',text))==1
assert 'fp contract(off)' in text and 'fp-contract=off' in text
assert re.search(r'libsox_ng_la-dsd_edge_neon\.lo: override CFLAGS \+= \$\(PCM_F64_STRICT_CFLAGS\)',(root/'src/Makefile.am').read_text())
