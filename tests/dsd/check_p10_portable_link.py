#!/usr/bin/env python3
"""The test-only P10 CLI must not require GNU ld --wrap."""
import pathlib,re,sys
text=(pathlib.Path(__file__).resolve().parents[2]/'test/Makefile.am').read_text()
match=re.search(r'^sox_p10_candidate_LDFLAGS\s*=([^\n]*)',text,re.M)
assert match and '--wrap' not in match[1], 'P10 qualification CLI requires GNU --wrap'
assert '-static' in match[1].split(), 'prefer static libsox for the candidate'
