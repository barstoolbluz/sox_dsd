#!/usr/bin/env python3
"""Short R15 CLI qualification; all available tiers, both PCM routes."""
import argparse, hashlib, json, os, pathlib, struct, subprocess, tempfile, wave
p=argparse.ArgumentParser();p.add_argument('--sox',required=True,type=pathlib.Path);p.add_argument('--unit',required=True,type=pathlib.Path);a=p.parse_args();sox=a.sox.resolve();unit=a.unit.resolve()
ID='encode.mastering.v3.dsd512';OLD='encode.mastering.v2.dsd512';RATE=22579200
with tempfile.TemporaryDirectory() as d:
 root=pathlib.Path(d);src=root/'source.wav';out=root/'out.dsf';rep=root/'report.json'
 # 17 samples at 44100 -> 8704 native samples, remainder 64.
 with wave.open(str(src),'wb') as f:f.setparams((2,2,44100,17,'NONE',''));f.writeframes(b''.join(struct.pack('<hh',i*257,-i*193) for i in range(17)))
 def run(*args,tier='auto',ok=True,plan=False):
  out.unlink(missing_ok=True);rep.unlink(missing_ok=True)
  cmd=[str(sox),*map(str,args),*(['--plan'] if plan else ['--report',str(rep)]),str(src),'-r','dsd512',str(out)]
  r=subprocess.run(cmd,capture_output=True,text=True,env=dict(os.environ,SOX_DSD_SDM512_BACKEND=tier));assert (r.returncode==0)==ok,(cmd,r.stderr,r.stdout)
  if not ok:assert not out.exists(),r.stderr;return r,None
  return r,json.loads(r.stdout if plan else rep.read_text())
 for prec in ((),('--precision','64')):
  for alias in ((),('--encode','default'),('--encode','mastering'),('--encode',ID)):
   _,j=run(*prec,*alias,plan=True);e=j['encoder'];assert e['id']==ID and e['qualified'] and e['warning_clip_ceiling']==.5 and e['planned_linear_gain']==1,e
  _,j=run(*prec,tier='portable');gold=out.read_bytes();assert j['status']=='complete'
  for tier in ('avx512','avx2','avx','portable'):
   probe=subprocess.run([str(unit),'--self-test'],env=dict(os.environ,SOX_DSD_SDM512_BACKEND=tier),capture_output=True,text=True)
   if probe.returncode==77:print('SKIP unsupported',tier);continue
   assert probe.returncode==0,(tier,probe.stdout,probe.stderr)
   r,j=run(*prec,tier=tier);assert out.read_bytes()==gold,(prec,tier);assert 'not yet retested' not in r.stderr
   rows=j['processing']['encoder'];assert len(rows)==2 and all(e['profile_id']==ID and e['qualified'] and e['sdm_kernel_actual']=='sdm512-r15-'+tier and e['sdm512_status']==0 for e in rows),rows
   # DSF sample count is at offset 64 in the fmt chunk.
   assert struct.unpack_from('<Q',gold,64)[0]==17*512,(len(gold),gold[:80])
   print('PASS',prec or 'default',tier,hashlib.sha256(gold).hexdigest())
 _,j=run('--encode',OLD,plan=True);e=j['encoder'];assert e['id']==OLD and not e['qualified'] and e['warning_clip_ceiling']==.45 and e['planned_linear_gain']==.9,e
 r,j=run('--encode',OLD);assert 'not yet retested' in r.stderr and all(not e['qualified'] for e in j['processing']['encoder'])
 r,_=run('--precision','64','--encode',OLD,ok=False);assert 'R15' in r.stderr,r.stderr
 run(tier='not-a-backend',ok=False)
 print('PASS selected profile policies and refusal')
 # Reconstructed overload, not merely PCM sample clipping.
 from test_loud_encode import fixture
 fixture(src, True)
 for prec in ((),('--precision','64')):
  r,_=run(*prec,'--dsd-clip','error',ok=False)
  j=json.loads(rep.read_text());assert j['status']=='failed',j
  rows=j['processing']['encoder'];assert rows[0]['channel_index']==0 and rows[0]['sdm512_status']==0 and rows[0]['failure_code']==2 and int(rows[0]['first_error_frame'])==173,rows
  assert 'interpolation overload' in r.stderr and 'channel 0' in r.stderr,r.stderr
  r,j=run(*prec,'--auto-headroom','--dsd-clip','error');assert j['status']=='complete',j
  assert all(e['sdm512_status']==0 for e in j['processing']['encoder']),j
  print('PASS strict overload cleanup and measured headroom',prec or 'default')
