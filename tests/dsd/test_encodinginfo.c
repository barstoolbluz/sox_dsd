/* Check the public initializer on a caller-owned, nonzero automatic object. */
#include "sox_ng.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
  sox_encodinginfo_t e;
  memset(&e, 0xa5, sizeof(e));
  sox_init_encodinginfo(&e);
  if (e.encoding != SOX_ENCODING_UNKNOWN || e.bits_per_sample != 0 ||
      e.reverse_bytes != sox_option_default || e.reverse_nibbles != sox_option_default ||
      e.reverse_bits != sox_option_default || !isinf(e.compression) ||
      e.compression < 0 || e.opposite_endian != sox_false) {
    fputs("encoding initializer left an invalid field\n", stderr);
    return 1;
  }
  return 0;
}
