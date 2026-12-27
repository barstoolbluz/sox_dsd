"""Untimed, generated PCM and explicit nonlinear phase effects only.
One actual current host-math control and two isolated math variants."""
import hashlib,os,pathlib,struct,subprocess,sys,wave
dest=pathlib.Path(sys.argv[1]);dest.mkdir()
exes=list(map(pathlib.Path,sys.argv[2:]))
src=dest/"pcm.wav"
with wave.open(str(src),"wb") as f:
    f.setnchannels(1); f.setsampwidth(4);f.setframerate(44100)
    x=7; data=bytearray()
    for _ in range(4096):
        x=(1664525*x+1013904223)&0xffffffff
        data+=struct.pack("<i",(x>>3)-(1<<28))
    f.writeframes(data)
cases=[
 ("sinc0",["sinc","-b","24","-n","63","-p","0","-2756.25"]),
 ("sinc25",["sinc","-b","24","-n","63","-p","25","-2756.25"]),
 ("sinc85",["sinc","-b","12","-n","255","-p","85","-10000"]),
 ("rate25",["rate","-v","-p","25","48000"]),
 ("rate85",["rate","-v","-p","85","88200"]),
 ]
for name,effect in cases:
    records=[]
    for kind,exe in zip(("host","exp-log","full"),exes):
        out=dest/(name+"-"+kind+".raw")
        env=dict(os.environ,P58_BRANCH_TRACE=str(dest/(name+"-"+kind+".wraps")))
        r=subprocess.run([str(exe),"--single-threaded","--no-dither",str(src),
                          "-t","raw","-e","signed-integer","-b","32",str(out),*effect],
                         env=env,capture_output=True)
        assert r.returncode==0,(kind,name,r.stderr.decode(errors="replace"))
        data=out.read_bytes()
        records.append(data)
        print(name,kind,len(data),hashlib.sha256(data).hexdigest(),
              r.stderr.decode(errors="replace").strip(),flush=True)
    assert records[1]==records[2],name
    print(name,"host/full identical",records[0]==records[2],flush=True)
