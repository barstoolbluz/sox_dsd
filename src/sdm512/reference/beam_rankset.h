#ifndef SDM_BEAM_RANKSET_H
#define SDM_BEAM_RANKSET_H
#include <stdint.h>
#include <math.h>
#include <immintrin.h>
typedef struct {double rank;uint64_t bits[2];uint32_t hist;unsigned src;} soa_key;
static inline int soa_before(const soa_key *a,const soa_key *b){return a->rank<b->rank||(a->rank==b->rank&&(a->bits[1]<b->bits[1]||(a->bits[1]==b->bits[1]&&a->bits[0]<b->bits[0])));}
static inline void soa_insert(soa_key *keys,unsigned *n,unsigned width,soa_key v){unsigned j=*n;if(j==width){if(!soa_before(&v,keys+j-1))return;j--;}else (*n)++;while(j&&soa_before(&v,keys+j-1)){keys[j]=keys[j-1];j--;}keys[j]=v;}
#ifdef SOA_MASK_INSERT
#if SOA_LANES != 8
#error masked insertion requires eight lanes
#endif
/* Exact top-W insertion. Compare all selected ranks at once, resolve equal
 * binary64 ranks by the original bit key, and shift byte-packed pool indices.
 * Inactive rank slots are +infinity; all admitted ranks are finite. The pool
 * contains at most 2*(SOA_LANES+1) admitted children per planning depth. */
typedef struct {__m512d ranks; uint64_t order; unsigned used, n; soa_key pool[2*(SOA_LANES+1)];} soa_rankset;
static inline void soa_rankset_init(soa_rankset *r){r->ranks=_mm512_set1_pd(INFINITY);r->order=0;r->used=0;r->n=0;}
static inline void soa_rankset_insert(soa_rankset *r,unsigned width,soa_key k){
 const __m512d v=_mm512_set1_pd(k.rank);
 unsigned ahead=(unsigned)_mm512_cmp_pd_mask(r->ranks,v,_CMP_GT_OQ);
 unsigned equal=(unsigned)_mm512_cmp_pd_mask(r->ranks,v,_CMP_EQ_OQ)&((1u<<r->n)-1);
 while(equal){const unsigned j=(unsigned)__builtin_ctz(equal);equal&=equal-1;const unsigned ix=(unsigned)((r->order>>(8*j))&255u);if(soa_before(&k,r->pool+ix))ahead|=1u<<j;}
 if(!ahead)return;
 const unsigned j=(unsigned)__builtin_ctz(ahead);if(j>=width)return;
 const unsigned shift=8*j, ix=r->used++;const uint64_t low=(UINT64_C(1)<<shift)-1;
 r->pool[ix]=k;r->order=(r->order&low)|((r->order&~low)<<8)|((uint64_t)ix<<shift);
 const __m512i prev=_mm512_setr_epi64(0,0,1,2,3,4,5,6);
 r->ranks=_mm512_mask_permutexvar_pd(r->ranks,(__mmask8)(0xffu<<(j+1)),prev,r->ranks);
 r->ranks=_mm512_mask_mov_pd(r->ranks,(__mmask8)(1u<<j),v);
 if(r->n<width)r->n++;
}
static inline unsigned soa_rankset_finish(const soa_rankset *r,soa_key *keys){for(unsigned j=0;j<r->n;j++)keys[j]=r->pool[(r->order>>(8*j))&255u];return r->n;}
#endif
#endif
