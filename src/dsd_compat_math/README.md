# Legacy-compatible binary64 trigonometry (corrective prototype)

Derived from the IBM Accurate Mathematical Library in GNU libc 2.41 (LGPL 2.1 or later). Upstream notices and arithmetic order are retained. This is a private compatibility implementation, not a claim of correctly rounded trigonometry. The paired and separate paths intentionally retain their different legacy roundings. Source: https://github.com/bminor/glibc/tree/glibc-2.41/sysdeps/ieee754/dbl-64 . Examined upstream blobs:

| file | git blob |
|---|---|
| s_sin.c | 89d4da745d52066690e0423ed7689cb3a4534058 |
| s_sincos.c | aa76ea1085e7037661047800b587b5dbdbfddd51 |
| usncs.h | dcc1cf4cd285ccbab21ae1747afb0b41426d3066 |
| sincostab.c | 2a2fb226c468829e7cfd25000b3721d1681354f1 |
| branred.c | bb2f258a8b8cbc95fcbbc7053333d677ea95ff64 |
| branred.h | c064f1e0f18dba28c9c4f963eeb2352821213dfd |

Adaptations: private symbols, explicit uint64_t word extraction, fixed hexadecimal table, full range reduction without glibc internal headers or CPU dispatch, and rounding-mode wrapper. Strict binary64, gradual underflow, no FMA contraction, no unsafe reassociation. The native admission contract enforces the arithmetic environment. Compile only in native-enabled builds; disabled-native and unused float FFT routes retain their prior behavior. This is intentionally incomplete T2 work: remaining output-reaching transcendental calls require deterministic replacements and qualification. The diagnostic MPFR probe is not a production dependency.

`python3 gen-table.py --check` reproduces the committed table from 110 rational arguments, using mpmath at 256 and 512 bits and 18 explicitly pinned historical residuals. This is a consistency check, not a proof of mathematical correct rounding. The canonical 440 little-endian binary64 words have SHA-256 `17173ddfc81eee03cdfacdeaceeab32521591d9df73099f2fe5adfcf669f9c79`, verified against the local 2.41 table object during development. No table generation, source download or glibc private symbol is needed at runtime.
