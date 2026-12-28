# Private nonlinear-phase math candidate

CORE-MATH mirror commit `5dd63f1ba80eb17488e0e43558269a4c61d1aca9`.
Upstream Git blobs: exp/exp.c `df53c286d82927daf646ada832cb615083a264b8`,
log/log.c `4300783f1661a44c054d445d4c66209abc013b23`, log/dint.h
`93dd0a52d44658c1254bbd776c86b0bd60b57b46`. Original notices retained.
Local corrections use width-independent masks, unsigned bit shifts, 64-bit
CLZ, endian-aware integer layout and fixed-width printf formats. Raw pinned
bytes and reproducible local diff are retained in the engineering checkpoint.
Only the nonlinear phase helper uses these private functions, in native-enabled
builds. This is a candidate, not an accepted numerical policy. No MPFR runtime
requirement; explicit correctly rounded fma and roundeven calls remain libm
operations. Full compiler/platform and compatibility qualification is pending.

P70 ports the exact owner-supplied atan2/atan2.c (Git blob
`f65c55edc79ffd730f4001bd168041fe32802557`) and atan2/tint.h
(`60d07af46c466c2de3e5c098124fa52995965c2a`). P58 REPORT records their
phase-local reaching checks. The same gate and strict flags apply; the
original source bytes and notices are unchanged.
