#!/usr/bin/env python3
"""Fail-closed x86-64 executable-section audit using Intel XED.

The explicit tier policy is for ordinary non-FMA DSD kernels, not every object
in SoX. AVX512VL is authorized by owner patch 09's runtime gate. A separate
F-only profile is retained as a negative control. This is not an OS-state,
call-graph, compiler-flag or physical-host proof.
"""
import argparse
import collections
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess

BASE={"FPU","CMOV","MMX","SSE","SSE2"}
# XED has no CPUID records for several baseline architectural sets. No unknown
# set with missing metadata is accepted, and no implicit newer feature is added.
BASE_NO_GROUP={"I86","I186","I286REAL","I286PROTECTED","I386","I486",
               "I486REAL","PENTIUMREAL","LONGMODE","FAT_NOP","NOP"}
FEATURES={"baseline":BASE,"dispatcher":BASE,"sse2":BASE,
          "avx1":BASE|{"AVX"},"avx2":BASE|{"AVX","AVX2"},
          "avx512f":BASE|{"AVX","AVX2","AVX512F"},
          "avx512vl":BASE|{"AVX","AVX2","AVX512F","AVX512VL"}}

def require(ok,msg):
    if not ok:raise ValueError(msg)

def sections(data):
    require(len(data)>=64 and data[:7]==b"\x7fELF\x02\x01\x01","ELF64 LE required")
    eh=struct.unpack_from("<16sHHIQQQIHHHHHH",data)
    require(eh[2]==62 and eh[3]==1,"x86-64 ELF version required")
    off,ents,num,st=eh[6],eh[11],eh[12],eh[13]
    require(ents==64 and 0<num and 0<st<num and off+ents*num<=len(data),"section table")
    hs=[struct.unpack_from("<IIQQQQIIQQ",data,off+i*ents) for i in range(num)]
    sh=hs[st]
    require(sh[1]==3 and sh[4]+sh[5]<=len(data),"string table")
    strings=data[sh[4]:sh[4]+sh[5]]
    found=False
    for idx,h in enumerate(hs):
        name,typ,flags,addr,start,size,*_=h
        if not(flags&4) or not size:continue
        require(typ==1 and start+size<=len(data),"executable section bounds or type")
        end=strings.find(b"\0",name)
        require(end>=name,"section name")
        found=True
        yield idx,strings[name:end].decode(),data[start:start+size]
    require(found,"no executable bytes")

def dispatcher_scope(data):
    """Locate the one local callback in a relocatable x86-64 object.

    This identifies the instruction site, not the CPUID control-flow guard.
    The guard remains an independent execution/source-review requirement.
    Never allow XSAVE/OSXSAVE across the whole baseline object.
    """
    eh=struct.unpack_from("<16sHHIQQQIHHHHHH",data)
    if eh[1]!=1: return []
    off,ents,num=eh[6],eh[11],eh[12]
    hs=[struct.unpack_from("<IIQQQQIIQQ",data,off+i*ents) for i in range(num)]
    found=[]
    for h in hs:
        if h[1]!=2: continue # SHT_SYMTAB, not dynamic symbols
        require(h[9]==24 and h[5]%24==0 and h[4]+h[5]<=len(data),
                "symbol table bounds")
        require(h[6]<num,"symbol string table index")
        st=hs[h[6]]
        require(st[1]==3 and st[4]+st[5]<=len(data),"symbol string table bounds")
        strings=data[st[4]:st[4]+st[5]]
        for pos in range(h[4],h[4]+h[5],24):
            name,info,other,idx,value,size=struct.unpack_from("<IBBHQQ",data,pos)
            end=strings.find(b"\0",name)
            require(end>=name,"symbol name bounds")
            if strings[name:end]!=b"host_xgetbv": continue
            if not (info==2 and 0<idx<num and size>0): continue
            sec=hs[idx]
            require(sec[1]==1 and sec[2]&4 and value+size<=sec[5],
                    "host_xgetbv executable bounds")
            found.append((idx,value,size))
    return found

def audit(path):
    decoder=Path(os.environ["SOX_XED_DECODER"]).resolve(strict=True)
    data=Path(path).read_bytes()
    rows=[];covered=0
    for index,name,raw in sections(data):
        proc=subprocess.run([str(decoder)],input=raw,capture_output=True)
        require(proc.returncode==0,f"{name}: {proc.stderr.decode(errors='replace')}")
        pos=0
        for line in proc.stdout.decode().splitlines():
            off,length,iclass,isa,category,width,groups=line.split("\t")
            off,length,width=int(off),int(length),int(width)
            require(off==pos and 0<length<=15 and pos+length<=len(raw),"decoder coverage")
            rows.append(dict(section=name,index=index,offset=pos,bytes=raw[pos:pos+length].hex(),
                             iclass=iclass,isa=isa,category=category,width=width,
                             groups=[g.split(",") for g in groups.split("|")] if groups else []))
            pos+=length
        require(pos==len(raw),f"incomplete byte coverage in {name}")
        covered+=pos
    return dict(sha256=hashlib.sha256(data).hexdigest(),
                decoder_sha256=hashlib.sha256(decoder.read_bytes()).hexdigest(),
                dispatcher_scope=dispatcher_scope(data),
                covered_bytes=covered,isa_sets=dict(collections.Counter(r["isa"] for r in rows)),
                rows=rows)

def violations(report,tier):
    allowed=FEATURES[tier];bad=[]
    scope=None
    if tier=="dispatcher":
        require(len(report["dispatcher_scope"])==1,
                "dispatcher requires one local host_xgetbv callback")
        scope=report["dispatcher_scope"][0]
        sites=[r for r in report["rows"] if r["iclass"]=="XGETBV"]
        require(len(sites)==1,"dispatcher requires exactly one XGETBV")
    for row in report["rows"]:
        if scope and row["iclass"]=="XGETBV":
            idx,start,size=scope
            if (row["index"]==idx and start<=row["offset"] and
                row["offset"]+len(bytes.fromhex(row["bytes"]))<=start+size and
                row["bytes"]=="0f01d0"):
                continue
        # EVEX FMA instructions may have AVX512F rather than FMA CPUID records.
        fma=row["category"] in {"VFMA","FMA4","AVX512_4FMAPS"}
        groups=row["groups"]
        ok=any(set(g)<=allowed for g in groups) if groups else row["isa"] in BASE_NO_GROUP
        if not ok or fma:
            bad.append(row)
    return bad

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("object",type=Path)
    p.add_argument("--tier",choices=FEATURES,required=True)
    args=p.parse_args()
    r=audit(args.object);bad=violations(r,args.tier)
    r["violations"]=bad;r["tier"]=args.tier;r["status"]="FAIL" if bad else "PASS"
    del r["rows"]
    print(json.dumps(r,indent=2))
    return int(bool(bad))
if __name__=="__main__":raise SystemExit(main())
