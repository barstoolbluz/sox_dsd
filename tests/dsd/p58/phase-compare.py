"""Compare actual serialized coefficient arrays by configuration."""
import pathlib,struct,sys
def records(p):
    f=pathlib.Path(p).open("rb")
    out=[]
    while hdr:=f.read(48):
        magic,n,fc,beta,phase,unused=struct.unpack("<6Q",hdr)
        assert magic==0x5732475249443031
        original=f.read(n*8)
        length,post=struct.unpack("<2Q",f.read(16))
        coeff=f.read(length*8)
        assert len(coeff)==length*8 and post<length
        out.append((hdr,original,length,post,coeff))
    return out
a,b,c=map(records,sys.argv[1:4])
assert len(a)==len(b)==len(c)==1080
assert b==c
changed=lengths=words=0
for x,y in zip(a,c):
    assert x[:2]==y[:2]
    if x[2:]!=y[2:]:changed+=1
    if x[2:4]!=y[2:4]:lengths+=1
    else:words+=sum(x[4][i:i+8]!=y[4][i:i+8] for i in range(0,len(x[4]),8))
print("configurations",len(a),"host-to-full changed",changed,"length/post changes",lengths,
      "coefficient word changes (same extent)",words,"exp-log-to-full changes",sum(x!=y for x,y in zip(b,c)))
