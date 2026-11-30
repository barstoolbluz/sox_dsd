#ifndef BEAM12_PACKED_POPULATION_H
#define BEAM12_PACKED_POPULATION_H
/* H = rolling >> 1, count = popcount(H). The sign of the most recent
 * sample is carried by bit 5 of the path ID. A root uses that same bit
 * to represent its existing newest sample. Every child advances by
 * H' = ((H << 1) | sign) & (2^27-1), C' = C - (H >> 26) + sign.
 * Both fields fit exactly; no new ISA or floating-point operations. */
static inline uint32_t pack_root_population(uint32_t rolling,uint32_t pop){
 return ((pop-(rolling&1u))<<27)|(rolling>>1);
}
static inline __m256i gather_population(const uint32_t *a,__m512i idx){
 __m512i lo=_mm512_permutex2var_epi32(_mm512_loadu_si512(a),_mm512_zextsi256_si512(_mm512_cvtepi64_epi32(idx)),_mm512_loadu_si512(a+16));
 return _mm512_castsi512_si256(lo);
}
static inline __m256i advance_population(__m256i packed,unsigned sign){
 __m256i one=_mm256_set1_epi32(1);
 __m256i oldest=_mm256_and_si256(_mm256_srli_epi32(packed,26),one);
 __m256i count=_mm256_sub_epi32(_mm256_srli_epi32(packed,27),oldest);
 __m256i history=_mm256_and_si256(_mm256_slli_epi32(packed,1),_mm256_set1_epi32(0x7ffffff));
 __m256i next=_mm256_or_si256(_mm256_slli_epi32(count,27),history);
 return _mm256_mask_add_epi32(next,sign,next,_mm256_set1_epi32(0x8000001));
}
static inline unsigned population_interval(__m256i count,unsigned lo){
 return _mm256_cmp_epu32_mask(_mm256_sub_epi32(count,_mm256_set1_epi32((int)lo)),_mm256_set1_epi32(20),_MM_CMPINT_LE);
}
#endif
