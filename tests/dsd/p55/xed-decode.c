/* Decode every byte supplied on stdin (one executable section).
 * XED reports actual ISA sets and alternative CPUID groups. No execution. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <xed/xed-interface.h>
int main(void)
{
  xed_state_t mode;
  unsigned char b[15];
  size_t have=0;
  uint64_t offset=0;
  xed_tables_init();
  xed_state_init2(&mode,XED_MACHINE_MODE_LONG_64,XED_ADDRESS_WIDTH_64b);
  for(;;){
    size_t n=fread(b+have,1,sizeof(b)-have,stdin);
    have+=n;
    if(ferror(stdin))return 2;
    if(!have)break;
    xed_decoded_inst_t d;
    xed_decoded_inst_zero_set_mode(&d,&mode);
    xed_error_enum_t e=xed_decode(&d,b,(unsigned)have);
    if(e!=XED_ERROR_NONE){
      fprintf(stderr,"decode error at %"PRIu64": %s\n",offset,xed_error_enum_t2str(e));
      return 2;
    }
    unsigned len=xed_decoded_inst_get_length(&d);
    if(!len || len>have)return 2;
    xed_isa_set_enum_t isa=xed_decoded_inst_get_isa_set(&d);
    printf("%"PRIu64"\t%u\t%s\t%s\t%s\t%u\t",offset,len,
      xed_iclass_enum_t2str(xed_decoded_inst_get_iclass(&d)),
      xed_isa_set_enum_t2str(isa),
      xed_category_enum_t2str(xed_decoded_inst_get_category(&d)),
      xed_decoded_inst_vector_length_bits(&d));
    for(unsigned i=0;i<XED_MAX_CPUID_GROUPS_PER_ISA_SET;i++){
      xed_cpuid_group_enum_t group=xed_get_cpuid_group_enum_for_isa_set(isa,i);
      if(group==XED_CPUID_GROUP_INVALID)break;
      if(i)putchar('|');
      for(unsigned j=0;j<XED_MAX_CPUID_RECS_PER_GROUP;j++){
        xed_cpuid_rec_enum_t rec=xed_get_cpuid_rec_enum_for_group(group,j);
        if(rec==XED_CPUID_REC_INVALID)break;
        if(j)putchar(',');
        fputs(xed_cpuid_rec_enum_t2str(rec),stdout);
      }
    }
    putchar('\n');
    offset+=len;have-=len;
    memmove(b,b+len,have);
  }
  return ferror(stdout)?2:0;
}
