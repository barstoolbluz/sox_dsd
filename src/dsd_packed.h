/* P16 private native-reader dispatch and checked packed addressing. */
#ifndef LSX_DSD_PACKED_H
#define LSX_DSD_PACKED_H
#include "sox_dsd.h"

/* Internal reader entry points. The handlers own buffers and access mode. */
sox_dsd_status_t lsx_dsf_read_packed(sox_format_t *, size_t,
    sox_dsd_packed_block_t *);
int lsx_dff_dst_failed(const sox_format_t *);
sox_dsd_status_t lsx_dff_read_packed(sox_format_t *, size_t,
    sox_dsd_packed_block_t *);

/* Private synchronous output, never a public format-handler extension.
 * Returns the handler-acknowledged scalar count, updating olength exactly
 * as sox_write does. Unsupported/invalid descriptors accept no samples. */
int lsx_dsd_packed_write_supported(const sox_format_t *);
size_t lsx_dsd_write_packed(sox_format_t *, const sox_dsd_packed_block_t *);
size_t lsx_dsf_write_packed(sox_format_t *, const sox_dsd_packed_block_t *);
size_t lsx_dff_write_packed(sox_format_t *, const sox_dsd_packed_block_t *);

/* True if every descriptor address is within [data, data + bytes).
 * Includes all channels, first/last bit and arithmetic overflow checks. */
int lsx_dsd_packed_validate(const sox_dsd_packed_block_t *);

/* Caller must validate descriptor and range before using this helper. */
static inline unsigned lsx_dsd_packed_bit(const sox_dsd_packed_block_t *b,
    size_t frame, unsigned channel)
{
  size_t bit = (size_t)b->bit_offset + frame;
  uint8_t byte = b->data[channel * b->channel_stride +
      (bit / 8) * b->byte_stride];
  return (byte >> (b->bit_order == SOX_DSD_PACKED_MSB ?
      7 - (bit & 7) : (bit & 7))) & 1u;
}

static inline uint8_t lsx_dsd_reverse_byte(uint8_t x)
{
  x = (uint8_t)((x >> 4) | (x << 4));
  x = (uint8_t)(((x & 0xccu) >> 2) | ((x & 0x33u) << 2));
  return (uint8_t)(((x & 0xaau) >> 1) | ((x & 0x55u) << 1));
}

/* Reverse the bits within each of eight bytes. */
static inline uint64_t lsx_dsd_reverse_bytes(uint64_t x)
{
  x = ((x >> 4) & UINT64_C(0x0f0f0f0f0f0f0f0f)) | ((x & UINT64_C(0x0f0f0f0f0f0f0f0f)) << 4);
  x = ((x >> 2) & UINT64_C(0x3333333333333333)) | ((x & UINT64_C(0x3333333333333333)) << 2);
  return ((x >> 1) & UINT64_C(0x5555555555555555)) | ((x & UINT64_C(0x5555555555555555)) << 1);
}

/* Extract 1..8 valid decisions into the high bits, in chronological order.
 * Caller validated descriptor and requested span. Read a second byte only
 * if the requested valid span crosses the first byte boundary. */
static inline uint8_t lsx_dsd_packed_slice(const sox_dsd_packed_block_t *b,
    size_t frame, unsigned channel, unsigned n)
{
  size_t bit = b->bit_offset + frame;
  const uint8_t *p = b->data + channel * b->channel_stride +
      (bit / 8) * b->byte_stride;
  unsigned shift = (unsigned)(bit & 7u);
  unsigned a = b->bit_order == SOX_DSD_PACKED_MSB ? *p :
      lsx_dsd_reverse_byte(*p);
  unsigned v = a << shift;
  if (shift + n > 8) {
    unsigned next = p[b->byte_stride];
    if (b->bit_order == SOX_DSD_PACKED_LSB)
      next = lsx_dsd_reverse_byte((uint8_t)next);
    v |= next >> (8 - shift);
  }
  return (uint8_t)(v & (0xffu << (8 - n)));
}
#endif
