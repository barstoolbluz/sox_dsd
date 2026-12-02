#ifndef SDM10_RESEARCH_H
#define SDM10_RESEARCH_H
#include <stddef.h>
#include <stdint.h>
#define SDM10_SNAPSHOT_BYTES 148u
#define SDM10_RHO (0.5+0x1p-28)
/* Research-only core. Structure is exposed for allocation, not mutation. */
typedef struct {
    double s[10];
    uint64_t samples,interventions,magic;
    uint32_t table_index;
} sdm10_state;
enum {SDM10_OK=0,SDM10_ARGUMENT=1,SDM10_ENV=2,SDM10_STATE=3,SDM10_INPUT=4,SDM10_OVERFLOW=5,SDM10_SNAPSHOT=6};
const char *sdm10_id(unsigned index);
int sdm10_init(sdm10_state *s,unsigned index);
int sdm10_process(sdm10_state *s,const double *in,int8_t *out,size_t n);
int sdm10_export(const sdm10_state *s,uint8_t out[SDM10_SNAPSHOT_BYTES]);
int sdm10_import(sdm10_state *s,const uint8_t in[SDM10_SNAPSHOT_BYTES]);
#endif
