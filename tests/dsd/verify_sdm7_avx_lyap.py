#!/usr/bin/env python3
"""Exact-rational certificate for the AVX/AVX2 combined cumulative-score screen.
Derived from frozen R6 tools/verify_lyap.py; AVX uses separate mul/add,
AVX2 explicit FMA only in approximate rank arithmetic.
Includes cumulative cost rounding and exact-rank reset error.
All binary64 constants are lifted as exact dyadics. This verifies the
actual stored coefficient table, not a numerical Lyapunov solver result.
No sampled stability or floating-point experiment is used in the proof.
"""
from fractions import Fraction as Q
from pathlib import Path
import argparse, hashlib, json, re
CID='dfb69521a1daeef3cb05c99c8816b8ed7b2a113679be8cf1c3a5c763069fb09e'
U=Q(1,2**53)
# Conservative additive term for subnormal/underflow rounding; much larger
# than half of the least positive subnormal. All calculations below are finite.
TINY=Q(1,2**1074)

def need(v,msg):
    if not v: raise RuntimeError(msg)

def dot(a,b): return sum((x*y for x,y in zip(a,b)),Q(0))
def tr(a): return list(map(list,zip(*a)))
def mm(a,b): return [[dot(x,y) for y in tr(b)] for x in a]
def mv(a,b): return [dot(x,b) for x in a]
def absvec(a): return [abs(x) for x in a]
def absmat(a): return [absvec(x) for x in a]

def linear_step(c,s,e):
    u=e;v=u+s[0];t=[c[0][0]*u-c[0][2]*v];u=v
    for i in range(1,4):
        j=2*i-1;v=u+s[j];t.extend([c[i][0]*u-c[i][2]*v+s[j+1],c[i][1]*u-c[i][3]*v]);u=v
    return t

class Bound:
    # mag: magnitude of the corresponding exact-real expression; err:
    # absolute deviation of the evaluated expression from that expression.
    def __init__(self,mag,err=0):self.mag=Q(mag);self.err=Q(err)
    @staticmethod
    def rounded(mag,err):
        need(mag+err < 2**1023,'finite intermediate proof failed')
        return Bound(mag,err+U*(mag+err)+TINY)
    def __add__(self,b):
        return Bound.rounded(self.mag+b.mag,self.err+b.err)
    __sub__=__add__
    def __mul__(self,b):
        m=self.mag*b.mag;e=self.mag*b.err+b.mag*self.err+self.err*b.err
        return Bound.rounded(m,e)
    def fma(self,b,c):
        m=self.mag*b.mag+c.mag;e=self.mag*b.err+b.mag*self.err+self.err*b.err+c.err
        return Bound.rounded(m,e)
    def __rmul__(self,c): return Bound(abs(c))*self
    def __radd__(self,c):return Bound(abs(c))+self
    def __rsub__(self,c):return Bound(abs(c))-self

def potential_bound(L,M):
    s=[Bound(m) for m in M];energy=Bound(0)
    for j in range(7):
        z=Bound(0)
        for k in range(j,7):z=z+Bound(abs(L[j][k]))*s[k]
        energy=energy+z*z
    return energy

def main():
    ap=argparse.ArgumentParser();ap.add_argument('--out',type=Path,required=True);ap.add_argument('--source',type=Path,required=True);ap.add_argument('--r13',type=Path,required=True);ap.add_argument('--tier',choices=('avx','avx2'),default='avx');args=ap.parse_args();fused=args.tier=='avx2';ROOT=args.r13; native=args.source/'src/sdm7'
    path=ROOT/'candidates'/f'{CID}.json';data=path.read_bytes();row=json.loads(data);p=row['viability'];c=[[Q(v) for v in l] for l in row['sections']];L=[[Q(v) for v in l] for l in p['L']]
    source=(native/'avx/overlap_simd.inc').read_text()
    wrapper=(native/'avx2_fast/overlap_simd.inc').read_text()
    if fused:
        need('#define SDM7_AVX2_PLANNER 1\n#define plan_avx plan_fast\n#include "../avx/overlap_simd.inc"' in wrapper,'AVX2 instantiation differs')
        need('#ifdef SDM7_AVX2_PLANNER\n#define HFMA(a,b,c) _mm256_fmadd_pd((a),(b),(c))\n#else' in source,'fused recurrence mismatch')
        need('H common=HADD(HADD(HLD(score+j),rank_constant),HFMA(q,h,HMUL(dc_scaled,center_dc)));' in source and
             'H slope=HADD(HSUB(_mm256_fnmadd_pd(HB(score_alpha+p->terminal),q,slope_input),h),HADD(dc_scaled,dc_scaled));' in source,'fused sibling expression differs')
        need('if((_mm_getcsr() & 0x1f80u)!=0x1f80u)' in source,'worker trap-mask gate missing')
    need('#define HFMA(a,b,c) HADD(HMUL((a),(b)),(c))' in source,'non-fused recurrence mismatch')
    for expr in ('H base=HSUB(HLD(score+j),HMUL(HB(p->terminal),HMUL(cs,cs)));',
                 'H rv=HADD(HADD(base,HMUL(e,HFMA(HB(score_alpha),e,cross))),HMUL(HMUL(HB(p->dcpen),dv),dv));',
                 'score[0]=p->terminal*score[0];'):
        need(expr in source,'combined-score operation sequence differs from proof')
    domain=Q(float.fromhex(re.search(r"#define R5_DOMAIN (0x[0-9a-f.]+p[-+]?[0-9]+)",source).group(1)))
    need(domain==4,'domain gate differs from proof')
    pinned=(native/'common/pinned.inc').read_text()
    table=[Q(float.fromhex(v)) for v in re.findall(r'[-+]?0x[0-9a-f.]+p[-+]?[0-9]+',pinned)]
    expected=[v for l in c for v in l]+[Q(p[k]) for k in ('terminal','dcpen','dc_cap','q_cap','energy_cap')]+[v for l in L for v in l]+[Q(v) for v in p['dc']]
    need(table==expected,'native pinned table does not match candidate')
    need(p['horizon']==128 and p['width']==24 and p['q_cap']==6 and p['dc_cap']==4 and p['energy_cap']==0 and p['terminal']==.75 and p['dcpen']==.01,'unexpected controller')
    # Redundant-population and one-sided-DC admission proof. The native
    # caller admits finite |input|<=.5 and every live non-root parent has
    # rounded |DC|<=4. Each step has two separate binary64 operations:
    # fl(DC + fl(y-input)). Bound the error relative to exact DC+y-input.
    dc_step=Bound(4)+(Bound(1)-Bound(Q(1,2)))
    dc_round=Q(1,2**49)
    need(dc_step.err<dc_round,'DC update rounding allowance insufficient')
    gate=Q(float.fromhex(re.search(r'#define INTERNAL_POP_INPUT_MAX (0x[0-9a-f.]+p[-+]?\d+)',source).group(1)))
    first=int(re.search(r'#define INTERNAL_POP_FIRST_LAYER (\d+)',source).group(1))
    need(first==28 and gate==Q(1,2)-Q(1,2**20),'internal population proof domain changed')
    need('internal_population && k>=INTERNAL_POP_FIRST_LAYER' in source and
         'fabs(x[k])<=INTERNAL_POP_INPUT_MAX' in source and
         'fabs(dc)<=INTERNAL_POP_INPUT_MAX' in source,'population proof gate mismatch')
    window_bound=8+28*gate+28*dc_round
    need(window_bound<22,'population implication fails')
    need(all((4<=n<=24) for n in range(29) if abs(2*n-28)<=window_bound),'population implication inconsistent')
    # For an early prefix n=1..28, let old be the count of the
    # retained 28-n root bits and c the number of new positive bits.
    # Exact child DC = root_DC - sum(input) - n + 2*c. The gate
    # evaluates the DC of the nearest forbidden count on either side.
    # Every further forbidden count is at least as far outside the cap.
    # The rounded prefix center and threshold are independent of the
    # bit order; the reference child DC incurs at most n*dc_round error.
    center=Bound(4);early_threshold_error=Q(0)
    for n in range(1,29):
        center=center-Bound(Q(1,2))-Bound(1)
        threshold=center+Bound(50) # |2*(lo-1)|, |2*(hi+1)| <= 50
        early_threshold_error=max(early_threshold_error,threshold.err+n*dc_round)
        for old in range(29-n):
            lo,hi=4-old,24-old
            for count in range(n+1):
                need((old+count<4)==(count<=lo-1),'early low population identity')
                need((old+count>24)==(count>=hi+1),'early high population identity')
                if old+count<4: need(lo>0,'missing low gate')
                if old+count>24: need(hi<n,'missing high gate')
    early_margin=Q(1,2**30)
    need(early_threshold_error<early_margin,'early threshold allowance insufficient')
    for expr in (
        'if(!(fabs(d0)<=4.))return 0;',
        'uint32_t h=(uint32_t)r->history&UINT32_C(0x7ffffff);',
        'int old=__builtin_popcount(h);h<<=5;double center=d0;',
        'int n=horizon<28?horizon:28;',
        'center=center-(x?x[k]:input)-1.;',
        'if(r->samples+(uint64_t)k>=27){',
        'int lo=4-old,hi=24-old;',
        'int badlo=lo>0 && !(center+2.*(lo-1)<-4.-0x1p-30);',
        'int badhi=hi<k+1 && !(center+2.*(hi+1)>4.+0x1p-30);',
        'if(badlo||badhi)return 0;',
        'old-=(int)(h>>31);h<<=1;',
        'if(internal_population && early_population_implied(horizon,x,dc,d,r))',
        'return plan_no_population(horizon,s,x,dc,r,result,d SPEC_ARGS);',
        'return plan_with_population(horizon,s,x,dc,r,result,d,internal_population SPEC_ARGS);',
        'return plan_avx_core(horizon,s,x,dc,r,result,d,1,1 SPEC_ARGS);',
        'return plan_avx_core(horizon,s,x,dc,r,result,d,internal_population,0 SPEC_ARGS);',
        'const int population_required=!(all_population_free || (internal_population && k>=INTERNAL_POP_FIRST_LAYER));'):
        need(expr in source,'early population implementation differs: '+expr)
    # Opposite-side cap cannot be reached: |increment|>=.5 and rounding
    # error < 2^-49. The root uses the original two-sided test.
    need(Q(1,2)>dc_round,'one-sided DC proof fails')
    need('dc0=HADD(dc0,HSUB(y,prev));HST(ds+j,dc0);' in source and
         'H dv=HADD(dc0,HSUB(HB(y),xi));' in source and
         'score[to]=rank[i];ds[to]=ds[from];' in source and
         'prev=HB(k?(x?x[k-1]:dc):0.)' in source,'deferred DC operation order mismatch')
    need('if(full||k){\n                    if(bit)mask&=HCMP(dv,HB(p->dc_cap),_CMP_LE_OQ);' in source and
         'else mask&=HCMP(dv,HB(-p->dc_cap),_CMP_GE_OQ);' in source and
         '}else mask&=HCMP(HABS(dv),HB(p->dc_cap),_CMP_LE_OQ);' in source,'one-sided admission mismatch')
    # Construct the exact linear map of the original unrounded recurrence,
    # treating its already rounded e as an input. Reference operations are
    # tracked separately below (no assumptions about exact cancellation).
    A=tr([linear_step(c,[Q(i==j) for i in range(7)],Q(0)) for j in range(7)])
    B=linear_step(c,[Q(0)]*7,Q(1));C=[Q(v) for v in (1,1,0,1,0,1,0)]
    P=mm(tr(L),L);PA=mm(P,A);D=mm(tr(A),PA)
    D=[[D[i][j]-P[i][j]+C[i]*C[j] for j in range(7)] for i in range(7)]
    cross=[2*dot(B,col) for col in tr(PA)];norm=dot(B,mv(P,B))
    # Read the actual frozen source constants rather than silently regenerating them.
    text=(native/'common/rank_lyap.inc').read_text();v=[Q(float.fromhex(a)) for a in re.findall(r'[-+]?0x[0-9a-f.]+p[-+]?[0-9]+',text)]
    need(len(v)==8 and v[:7]==[Q(float(x)) for x in cross] and v[7]==Q(float(norm)),'stored coefficient mismatch')
    # Use conservative per-component bounds for all 128 layers, then prove
    # them inductively via exact powers of A and a bounded disturbance.
    M=[Q(x) for x in (8,64,64,128,128,128,128)]
    # Initial state gate in native code is <=4. e is finite and <=7 since
    # reference q is checked <=6 and y is exactly +/-1.
    err=[x.err for x in linear_step(c,[Bound(m) for m in M],Bound(7))]
    # Bound all rounded-state deviations by coarser dyadic values. Keeps
    # exact power computation compact and makes the proof easy to audit.
    delta=[Q(1,2**n) for n in (47,43,44,41,43,40,42)]
    need(all(a<=b for a,b in zip(err,delta)),'state rounding error bound failed')
    power=[[Q(i==j) for j in range(7)] for i in range(7)];dist=[Q(0)]*7;mx=[domain]*7
    for k in range(1,129):
        impulse=absvec(mv(power,B));noise=mv(absmat(power),delta)
        dist=[a+7*b+d for a,b,d in zip(dist,impulse,noise)]
        power=mm(A,power)
        bound=[a+b for a,b in zip(mv(absmat(power),[domain]*7),dist)]
        mx=[max(a,b) for a,b in zip(mx,bound)]
        need(all(a<=b for a,b in zip(bound,M)),f'state domain not invariant over finite horizon at {k}: {list(map(float,bound))}')
    # Model E(s) exactly as s^T P s. Its stored/reference evaluation error
    # is bounded with the original dot/square/add order, no FMA.
    energy=potential_bound(L,M);initial=potential_bound(L,[domain]*7)
    # Bound the Lyapunov residual and the energy shift from rounded states.
    residual=dot(M,mv(absmat(D),M))
    next_mag=[a+b for a,b in zip(M,delta)]
    state_err=2*dot(delta,mv(absmat(P),next_mag))+dot(delta,mv(absmat(P),delta))
    # The stored score approximates S_k = C_k + terminal*E(s_k), where
    # C_k is the *rounded* reference cumulative cost and E is the exact
    # quadratic potential. A replay in the uncertainty band replaces the
    # score with the reference rank (a bounded-error reset).
    terminal=Bound(Q(p['terminal']));cost=Bound(8192)
    exact_rank=cost+terminal*energy
    initial_rank=terminal*initial
    t=Q(p['terminal'])
    stored_cross=[Q(float.fromhex(h)) for h in re.search(r'static const double score_cross\[7\]=\{([^}]+)\}',source).group(1).split(',')]
    stored_alpha=Q(float.fromhex(re.search(r'static const double score_alpha=(0x[0-9a-f.]+p[-+]?[0-9]+);',source).group(1)))
    need(stored_cross==[Q(float(t*x)) for x in v[:7]] and stored_alpha==Q(float(1+t*v[7])),'scaled coefficients differ')
    s=[Bound(m) for m in M];cs=((s[0]+s[1])+s[3])+s[5]
    cross_eval=Bound(abs(t*cross[0]),abs(stored_cross[0]-t*cross[0]))*s[0]
    for j in range(1,7):
        coeff=Bound(abs(t*cross[j]),abs(stored_cross[j]-t*cross[j]))
        cross_eval=coeff.fma(s[j],cross_eval) if fused else coeff*s[j]+cross_eval
    # Each legal child has |e|<=7, |dv|<=4. The reference accumulates
    # rounded increments of magnitude <50, with |C| <8192.
    e=Bound(7);dv=Bound(4);dc_term=(Bound(Q(p['dcpen']))*dv)*dv
    incr=e*e+dc_term
    cost_round=incr.err+U*8192+TINY
    need(incr.mag+cost_round<50 and 128*50+1<8192,'cost accumulation bound')
    # Treat the already rounded stored score as an exact operand in the
    # local error calculation. Propagate its prior error separately.
    # The stored score is bounded by the ideal magnitude plus one.
    score_mag=cost.mag+t*energy.mag
    base=Bound(score_mag+1)-terminal*(cs*cs)
    alpha=Bound(1+t*norm,abs(stored_alpha-(1+t*norm)))
    evaluated=(base+e*(alpha.fma(e,cross_eval) if fused else alpha*e+cross_eval))+dc_term
    # Factored sibling rank: put a=1+t*B^T P B, X=t*cross^T s,
    # q=C*s+x, D=parent_DC-x, and h=(a-t)*C*s-X+(a+t)*x.
    # For y=+/-1,
    # S-t*(C*s)^2+a*(y-q)^2+X*(y-q)+lambda*(D+y)^2
    # = S+a+lambda-t*x*x+q*h+lambda*D*D
    #   +y*(2*t*x-(a+t)*q-h+2*lambda*D).
    # Verify coefficients via exact polynomial arithmetic, y^2=1.
    def add(a,b):
        r=a.copy()
        for k,v in b.items():r[k]=r.get(k,Q(0))+v
        return {k:v for k,v in r.items() if v}
    def scale(a,v):return {k:z*v for k,z in a.items() if z*v}
    def mul(a,b):
        r={}
        for i,u in a.items():
            for j,vv in b.items():
                k=tuple(x+y for x,y in zip(i,j));k=(*k[:-1],k[-1]%2)
                r[k]=r.get(k,Q(0))+u*vv
        return {k:v for k,v in r.items() if v}
    one={(0,0,0,0,0):Q(1)}
    cs_p,x_p,cross_p,d_p,y_p=[{tuple(int(i==j) for i in range(5)):Q(1)} for j in range(5)]
    q_p=add(cs_p,x_p);a_ideal=1+t*norm;lam=Q(p['dcpen'])
    h_p=add(add(scale(cs_p,a_ideal-t),scale(cross_p,-1)),scale(x_p,a_ideal+t))
    e_p=add(y_p,scale(q_p,-1));dv_p=add(d_p,y_p)
    lhs=add(add(scale(mul(cs_p,cs_p),-t),scale(mul(e_p,e_p),a_ideal)),add(mul(cross_p,e_p),scale(mul(dv_p,dv_p),lam)))
    rhs=add(add(scale(one,a_ideal+lam),scale(mul(x_p,x_p),-t)),add(mul(q_p,h_p),scale(mul(d_p,d_p),lam)))
    rhs=add(rhs,mul(y_p,add(add(scale(x_p,2*t),scale(q_p,-(a_ideal+t))),add(scale(h_p,-1),scale(d_p,2*lam)))))
    need(lhs==rhs,'factored rank polynomial identity')
    stored_center=[Q(float.fromhex(h)) for h in re.search(r'static const double score_center\[7\]=\{([^}]+)\}',source).group(1).split(',')]
    need(len(stored_center)==7,'center coefficients count')
    ideal_center=[(a_ideal-t)*C[i]-t*cross[i] for i in range(7)]
    hc=[Bound(abs(v),abs(w-v)) for v,w in zip(ideal_center,stored_center)]
    z=[v*s[i] for i,v in enumerate(hc)]
    a_plus_t=Bound(a_ideal+t,abs(Q(float(stored_alpha+t))-(a_ideal+t)))
    a_plus_dc=Bound(a_ideal+lam,abs(Q(float(stored_alpha+lam))-(a_ideal+lam)))
    x=Bound(Q(1,2));center_input=a_plus_t*x
    h=((z[0]+z[1])+(z[2]+z[3]))+((z[4]+z[5])+(hc[6].fma(s[6],center_input) if fused else z[6]+center_input))
    q_unrestricted=x+cs
    # Only admitted ranks are carried: rounded q<=6 and child DC<=4.
    q_eval=Bound(6+q_unrestricted.err,q_unrestricted.err)
    center_dc=Bound(4)-x;dc_scaled=Bound(lam)*center_dc
    rank_constant=a_plus_dc-terminal*(x*x)
    center_term=q_eval.fma(h,dc_scaled*center_dc) if fused else q_eval*h+dc_scaled*center_dc
    common=(Bound(score_mag+1)+rank_constant)+center_term
    # Magnitude/error bounds use absolute values; fnmadd has the same
    # conservative bound as fma for c-a*b.
    slope_head=a_plus_t.fma(q_eval,Bound(2*t)*x) if fused else Bound(2*t)*x-a_plus_t*q_eval
    slope=(slope_head-h)+(dc_scaled+dc_scaled)
    factored_eval=common+slope
    # The identity uses exact-real e and DC rather than the separately
    # rounded reference inputs used in the Lyapunov derivation above.
    # Charge their deviations explicitly for every legal child.
    e_error=q_unrestricted.err+U*7+TINY
    d_error=dc_step.err
    ref_input_error=(2*a_ideal*7+a_ideal*e_error+dot(absvec([t*z for z in cross]),M))*e_error+lam*(8+d_error)*d_error
    local=max(evaluated.err,factored_eval.err+ref_input_error)+cost_round+t*(residual+state_err)
    reset=max(initial_rank.err,exact_rank.err)
    score_err=reset+128*local
    need(score_err<1,'score induction error >=1')
    rank_err=score_err+exact_rank.err
    # Threshold rounding: pivot is a stored approximate rank or a rounded
    # guess+0.75. It is bounded by the largest finite rank plus 1. Guard
    # with a margin > 2*rank_err plus threshold subtraction rounding.
    bound=exact_rank.mag+1+rank_err
    eps=Q(float.fromhex(re.search(r"#define R5_EPS (0x[0-9a-f.]+p[-+]?[0-9]+)",source).group(1)))
    debug_limit=Q(float.fromhex(re.search(r'fabs\(rr\[i\]-rank\[i\]\)<=(0x[0-9a-f.]+p[-+]?[0-9]+)',source).group(1)))
    need(rank_err<debug_limit,'rank bound exceeds debug assertion')
    need(2*rank_err+U*(bound+eps)+TINY<eps,'rank separation margin insufficient')
    gap_round=U*2*bound+TINY
    need(2*rank_err+gap_round<eps,'sibling gap separation margin insufficient')
    # Both signs retain exact reference DC admission and state advancement.
    # Only the approximate rank arithmetic is factored. The root and
    # population-required path retain the original child loop.
    for expr in (
        'if(full && !enforce_pop){',
        'H dn=HADD(dc0,HSUB(HB(-1.),xi)),dp=HADD(dc0,HSUB(HB(1.),xi));',
        'H nm=_mm256_cmp_pd(dn,HB(-p->dc_cap),_CMP_GE_OQ),pm=_mm256_cmp_pd(dp,HB(p->dc_cap),_CMP_LE_OQ);',
        'const H center_input=HMUL(HB(score_alpha+p->terminal),xi);',
        'const H rank_constant=HSUB(HB(score_alpha+p->dcpen),HMUL(HB(p->terminal),HMUL(xi,xi)));',
        'const H slope_input=HMUL(HB(2.*p->terminal),xi);',
        'H h=HADD(HADD(HADD(HMUL(HB(score_center[0]),a),HMUL(HB(score_center[1]),b)),HADD(HMUL(HB(score_center[2]),cc),HMUL(HB(score_center[3]),dd))),HADD(HADD(HMUL(HB(score_center[4]),ee),HMUL(HB(score_center[5]),f)),HFMA(HB(score_center[6]),gg,center_input)));',
        'H center_dc=HSUB(dc0,xi),dc_scaled=HMUL(HB(p->dcpen),center_dc);',
        'H common=HADD(HADD(HLD(score+j),rank_constant),HADD(HMUL(q,h),HMUL(dc_scaled,center_dc)));',
        'H slope=HADD(HSUB(HSUB(slope_input,HMUL(HB(score_alpha+p->terminal),q)),h),HADD(dc_scaled,dc_scaled));',
        'H rn=HSUB(common,slope),rp=HADD(common,slope);',
        'unsigned n=parent&(unsigned)_mm256_movemask_pd(nm),m=parent&(unsigned)_mm256_movemask_pd(pm);',
        'vn|=n<<j;vp|=m<<j;',
        'if(bit)vp|=mask<<j;else vn|=mask<<j;',
        'return (layer_masks){((uint64_t)vp<<24)|vn,maxmin,minmax};',
        'if(bracket && k && !population_required)',
        'bracket=isfinite(hi)&&(((uint32_t)valid|(uint32_t)(valid>>24))&0xffffffu)==0xffffffu;',
        'pos=p&(pos|~n);return ((uint64_t)pos<<24)|(n&~pos);',
        'return preferred_pairs(valid,rank);'):
        need(expr in source,'AVX sibling fast path differs from certificate: '+expr)
    # If every parent has a legal child, there are 24 minima. A separated
    # gap > eps proves that every minimum is ahead of every nonminimum in
    # the exact total order (gap_round accounts for subtraction rounding).
    # For each parent, enumerate legal-sign and comparison combinations;
    # the lazy mask must choose exactly its lower-ranked legal child.
    for neg in (0,1):
        for pos in (0,1):
            if not (neg or pos): continue
            for pos_less in (0,1):
                pbit=pos & (pos_less | (1-neg)); nbit=neg & (1-pbit)
                need(nbit+pbit==1 and nbit<=neg and pbit<=pos,
                     'preferred mask legality failure')
                need(pbit==int(pos and (not neg or pos_less)),
                     'preferred mask ordering failure')

    # Binary32 is only a monotone partition key, never a carried score.
    # For a finite binary32 pivot P, any rank rounding to P differs by at
    # most |P|*2^-24 + 2^-150 (at zero/subnormal and exponent boundaries).
    # The pivot search brackets the requested count in key space:
    # count(key < P) <= w <= count(key <= P). Thus every sure rank below
    # P-pad is strictly better than any key >= P, and every rank outside
    # maybe (above P+pad) is strictly worse than every key <= P, after
    # including two independent binary64 rank errors. Strict lower and
    # inclusive upper float comparisons are conservative by monotonicity.
    need(bound<2**24-2,'float pivot magnitude not certified')
    need('double pad=R5_EPS+(fabs(dp)+1.)*0x1p-24;' in source and
         'float_range(f,(float)(dp-pad),(float)(dp+pad),sure,maybe);' in source and
         '_mm256_cmp_ps(v,lo,_CMP_LT_OQ)' in source and
         '_mm256_cmp_ps(v,hi,_CMP_LE_OQ)' in source and
         '_mm_store_ps(rankf+i,_mm256_cvtpd_ps(rv));' in source and
         'PC(*sure)>w||PC(*maybe)<w' in source and
         '(_mm_getcsr() & 0x1f80u)==0x1f80u' in source,
         'binary32 interval implementation differs from certificate')
    # Conservative binary64 rounding for |P|+1, the power-of-two scale,
    # adding eps, and P +/- pad. Multiplication by 2^-24 is exact in this
    # domain. The bound also covers both signs of P and P=+/-0.
    pivot_mag=Q(2**24)
    pad_round=U*(pivot_mag+1)*Q(1,2**24)+TINY
    pad_round+=U*(eps+(pivot_mag+1)*Q(1,2**24)+pad_round)+TINY
    threshold_round=pad_round+U*(pivot_mag+eps+(pivot_mag+1)*Q(1,2**24)+pad_round)+TINY
    float_gap=eps+Q(1,2**24)-Q(1,2**150)-threshold_round
    need(float_gap>2*rank_err,'binary32 bucket separation margin insufficient')
    result={'candidate':CID,'candidate_sha256':hashlib.sha256(data).hexdigest(),'native_source_sha256':hashlib.sha256(source.encode()).hexdigest(),'lyapunov_constants_sha256':hashlib.sha256(text.encode()).hexdigest(),'tier':args.tier,'avx2_wrapper_sha256':hashlib.sha256(wrapper.encode()).hexdigest() if fused else None,'method':'exact rational state powers; combined score, cumulative cost rounding, and exact replay reset; '+('explicit approximate-rank FMA' if fused else 'non-fused binary64 operations'),'domain':list(map(float,M)),'maximum_state_bound':list(map(float,mx)),'state_delta_bound':list(map(float,delta)),'state_rounding_error':list(map(float,err)),'lyapunov_residual_bound':float(residual),'state_rounding_energy_bound':float(state_err),'local_score_error_bound':float(local),'initial_or_reset_error_bound':float(reset),'score_error_after_128':float(score_err),'reference_cost_rounding_bound':float(cost_round),'reference_energy_error_bound':float(energy.err),'absolute_rank_error_bound':float(rank_err),'maximum_rank_bound':float(bound),'selection_margin':float(eps),'sibling_gap_rounding_bound':float(gap_round),'lazy_preferred_mask':'PASS','factored_sibling_identity':'PASS','factored_evaluation_rounding_bound':float(factored_eval.err),'factored_reference_input_error_bound':float(ref_input_error),'early_population_threshold_rounding_bound':float(early_threshold_error),'early_population_margin':float(early_margin),'early_population_proof':'PASS','population_input_max':float(gate),'population_first_layer':first,'dc_step_rounding_bound':float(dc_round),'population_window_abs_sum_bound':float(window_bound),'population_margin_to_22':float(22-window_bound),'float_pivot_magnitude_bound':float(pivot_mag),'float_threshold_rounding_bound':float(threshold_round),'float_bucket_separation_lower_bound':float(float_gap),'status':'PASS'}
    # Store upper bounds as rounded-up decimal diagnostics. The comparisons
    # above are exact rational operations and constitute the certificate.
    args.out.write_text(json.dumps(result,indent=2)+'\n');print(json.dumps(result,indent=2))
if __name__=='__main__':main()
