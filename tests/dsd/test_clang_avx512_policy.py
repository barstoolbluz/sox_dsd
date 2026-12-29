#!/usr/bin/env python3
"""OI-ISA-01: require the optional AVX-512 kernel in a Clang x86 build."""
import argparse
import pathlib
import re
import shlex
import subprocess

p=argparse.ArgumentParser()
p.add_argument('--build-root',type=pathlib.Path,required=True)
p.add_argument('--cc',default='clang')
a=p.parse_args()
make=(a.build_root/'src/Makefile').read_text()
config=(a.build_root/'src/soxconfig.h').read_text()
assert re.search(r'^#define HAVE_DSD_AVX512 1$',config,re.M), (
    'configured Clang omitted the optional AVX-512 DSD kernel')
flags=shlex.split(re.search(r'^DSD_AVX512_CFLAGS\s*=\s*(.*)$',make,re.M)[1])
macros=subprocess.check_output([a.cc,*flags,'-dM','-E','-x','c','-'],input=b'').decode()
for macro in ('__clang__','__AVX512F__','__AVX2__'):
    assert f'#define {macro} ' in macros,macro
for macro in ('__FMA__','__AVX512DQ__','__AVX512BW__','__AVX512VL__'):
    assert f'#define {macro} ' not in macros,macro
assert '-ffp-contract=off' in flags and '-fno-lto' in flags
print('PASS Clang configured AVX-512 DSD kernel without FMA-dependent source path')
