"""Validate the exact rhpcm.py comparative grid, not a numerical ceiling."""
import argparse,math,re,pathlib
PAT=re.compile(r'(sine|tones|pink|white|sine\+n)\s+cut\s+(11025|2048) -> (48000|96000)\s*(-v)?\s*:\s+(\S+): first\s+(-?\d+\.\d+)/\s*(-?\d+\.\d+) last\s+(-?\d+\.\d+)/\s*(-?\d+\.\d+)\s+(\S+): first\s+(-?\d+\.\d+)/\s*(-?\d+\.\d+) last\s+(-?\d+\.\d+)/\s*(-?\d+\.\d+)')
def check(lines,old='old',new='new'):
    wanted={(sig,str(n),str(hz),q) for sig in ('sine','tones','pink','white','sine+n') for n in (11025,2048) for hz,q in ((48000,None),(48000,'-v'),(96000,None))}
    seen=set()
    for line in lines:
        if not line.strip():continue
        # Owner original filtered warnings before producing stored table.
        # For live logs keep warnings separately, never skip arbitrary rows.
        m=PAT.fullmatch(line)
        if not m:raise ValueError('unrecognized PCM comparative row: '+line)
        g=m.groups();key=g[:4]
        if key not in wanted or key in seen or (g[4],g[9])!=(old,new):raise ValueError('wrong or repeated PCM case')
        for med,worst in [(g[5],g[6]),(g[7],g[8]),(g[10],g[11]),(g[12],g[13])]:
            if not all(math.isfinite(float(x)) for x in (med,worst)) or float(med)>float(worst):raise ValueError('invalid PCM summary')
        seen.add(key)
    if seen!=wanted:raise ValueError('incomplete PCM comparative grid')
    return len(seen)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('log',type=pathlib.Path);p.add_argument('--old',default='old');p.add_argument('--new',default='new');a=p.parse_args()
    print('PASS PCM comparative rows',check(a.log.read_text().splitlines(),a.old,a.new))
