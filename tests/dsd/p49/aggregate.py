"""Compose two *conditionally bounded* paced SRC roles, no native claims.

P40E's exact-plan recurrence is a prerequisite, not established by this
composer. Both roles exist concurrently in pcmdsd.c. Coefficients are shared
only by pristine paced siblings of the same role. Public decode uses other
(unpaced, independent) contexts; do not apply these bounds there.
"""
import argparse, json
from pathlib import Path

LIMIT = 32 * 1024**3
# Exact source/working/native pairs of selectable f64 profiles, grouped by
# identical rate shape (not a profile qualification or controller identity).
ROLES = ((88200,2822400),(176400,5644800),(352800,11289600),
         (352800,22579200),(705600,45158400))

def record(row, fixed):
    key = row["input"],row["output"]
    meta, poly, dft = fixed
    caps = row["caps"]
    if not caps or any(type(x) is not int or x < 16384 or x & (x-1) for x in caps):
        raise ValueError("invalid ordinary caps")
    if any(type(x) is not int or x < 0 for x in fixed):
        raise ValueError("fixed bound")
    if row["fixed"] != sum(fixed) or row["context_upper"] != sum(caps)+sum(fixed):
        raise ValueError("inconsistent prior bound")
    if row["shared_64_context_upper"] != 64*(sum(caps)+meta)+poly+dft:
        raise ValueError("inconsistent prior sibling bound")
    return key, (sum(caps)+meta,poly+dft,max(caps))

def load(root):
    fixed={}
    for line in (root/"plan-boundaries.stderr").read_text().splitlines():
        tag,a,b,*v=line.split("\t"); key=int(a),int(b)
        if tag!="fixed" or key in fixed or len(v)!=3:
            raise ValueError("fixed record")
        fixed[key]=tuple(map(int,v))
    rows={}
    for row in json.loads((root/"bounds.json").read_text())["rows"]:
        key=(row["input"],row["output"])
        if key not in fixed or key in rows:
            raise ValueError("bound key")
        _, rows[key]=record(row,fixed[key])
    if set(rows)!=set(fixed):
        raise ValueError("incomplete fixed/plan pairing")
    return rows

def combine(rows, source, working, native, channels):
    if not 1<=channels<=64 or (working,native) not in ROLES:
        raise ValueError("scope")
    try:
        a,b=rows[source,working],rows[working,native]
    except KeyError as e:
        raise ValueError("missing role; no extrapolation") from e
    # Both immutable coefficient groups coexist. Each lane owns both FIFO
    # sets and role metadata. A serial allocator can overlap one old/new
    # allocation at a time; conservative addition is the biggest cap of
    # either role. No checkpoint exchange or setup scratch in this bound.
    steady=channels*(a[0]+b[0])+a[1]+b[1]
    transient=steady+max(a[2],b[2])
    return steady,transient

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("root",type=Path)
    argv=ap.parse_args()
    rows=load(argv.root)
    print("source\tworking\tnative\tchannels\tsteady\tserial_realloc_upper\tremaining_32GiB")
    for working,native in ROLES:
        for source in sorted(a for a,b in rows if b==working):
            for c in range(1,65):
                s,t=combine(rows,source,working,native,c)
                print(source,working,native,c,s,t,LIMIT-t,sep="\t")
if __name__=="__main__":
    main()
