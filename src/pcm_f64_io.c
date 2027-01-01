/* Private dispatch: accept the actual compiled WAV handler only. */
#include "sox_i.h"
#include "pcm_f64_io.h"
#include "wav-size.h"
#include <math.h>
#include <string.h>

sox_format_handler_t const *lsx_wav_format_fn(void);

static bool is_wav(const sox_format_t *ft)
{
  const sox_format_handler_t *wav = lsx_wav_format_fn();
  return ft && ft->handler.startread == wav->startread &&
      ft->handler.startwrite == wav->startwrite &&
      ft->handler.priv_size == wav->priv_size;
}

bool lsx_pcm_f64_wav_static_write_capable(const sox_format_handler_t *handler,
    uint32_t rate, unsigned channels, sox_encoding_t encoding, unsigned bits)
{
  const sox_format_handler_t *wav=lsx_wav_format_fn();
  lsx_wav_native_sizes_t sizes;
  unsigned block_align;
  bool extensible, fact;
  if (!handler || !wav || handler->startwrite!=wav->startwrite ||
      handler->priv_size!=wav->priv_size ||
      !rate || !channels || channels>64 ||
      pcm_f64_check_ieee_storage()!=PCM_F64_OK ||
      (encoding==SOX_ENCODING_FLOAT ? (bits!=32 && bits!=64) :
       encoding==SOX_ENCODING_UNSIGNED ? bits!=8 :
       encoding==SOX_ENCODING_SIGN2 ? (bits!=16 && bits!=24 && bits!=32) : true))
    return false;
  block_align=channels*(bits/8);
  extensible=((encoding==SOX_ENCODING_SIGN2 ||
      encoding==SOX_ENCODING_UNSIGNED) && (bits>16 || channels>2));
  fact=extensible || encoding==SOX_ENCODING_FLOAT;
  return block_align<=UINT16_MAX && (uint64_t)rate*block_align<=UINT32_MAX &&
      lsx_wav_native_sizes(0,block_align,
          extensible?40:encoding==SOX_ENCODING_FLOAT?18:16,
          fact,false,&sizes);
}

pcm_f64_status lsx_pcm_f64_wav_query(const sox_format_t *ft,
    lsx_pcm_f64_wav_facts *facts)
{
  if (!ft || !facts) return PCM_F64_ARGUMENT;
  return is_wav(ft) ? lsx_wav_native_facts(ft, facts) : PCM_F64_UNSUPPORTED;
}

pcm_f64_progress lsx_pcm_f64_wav_read(sox_format_t *ft, pcm_f64_output out)
{
  pcm_f64_progress p = {0, 0, PCM_F64_UNSUPPORTED};
  if (!ft || ft->mode != 'r') p.status = PCM_F64_ARGUMENT;
  else if (is_wav(ft)) return lsx_wav_native_read(ft, out);
  return p;
}

pcm_f64_progress lsx_pcm_f64_wav_write(sox_format_t *ft, pcm_f64_input in)
{
  pcm_f64_progress p = {0, 0, PCM_F64_UNSUPPORTED};
  if (!ft || ft->mode != 'w') p.status = PCM_F64_ARGUMENT;
  else if (is_wav(ft)) return lsx_wav_native_write(ft, in);
  return p;
}

unsigned lsx_pcm_writer_bits(sox_encoding_t encoding, unsigned bits)
{
  switch (encoding) {
  case SOX_ENCODING_SIGN2: case SOX_ENCODING_UNSIGNED:
  case SOX_ENCODING_FLAC: case SOX_ENCODING_WAVPACK:
    return bits && bits < 32 ? bits : 32;
  case SOX_ENCODING_ULAW: return 14;
  case SOX_ENCODING_ALAW: return 13;
  case SOX_ENCODING_FLOAT: case SOX_ENCODING_WAVPACKF: return 0;
  default: return 16; /* the ADPCM encoders take 16-bit samples */
  }
}

/* Only a compiled-in libsndfile handler has a provable identity (as FLAC). */
#if defined(HAVE_SNDFILE) && (defined(STATIC_SNDFILE) || !defined(HAVE_LIBLTDL))
sox_format_handler_t const *lsx_sndfile_format_fn(void);
static bool is_sndfile(const sox_format_handler_t *h)
{
  const sox_format_handler_t *sndfile = lsx_sndfile_format_fn();
  return h->write == sndfile->write && h->startwrite == sndfile->startwrite;
}
#else
static bool is_sndfile(const sox_format_handler_t *h) { (void)h; return false; }
#define lsx_sndfile_write_f64(ft, buf, n) ((size_t)0)
#endif

/* As for libsndfile: only a compiled-in WavPack handler. */
#if defined(HAVE_WAVPACK) && (defined(STATIC_WAVPACK) || !defined(HAVE_LIBLTDL))
sox_format_handler_t const *lsx_wavpack_format_fn(void);
static bool is_wavpack(const sox_format_handler_t *h)
{
  return h->write == lsx_wavpack_format_fn()->write;
}
#else
static bool is_wavpack(const sox_format_handler_t *h) { (void)h; return false; }
#define lsx_wavpack_write_f64(ft, buf, n) ((size_t)0)
#endif

const char *lsx_pcm_f64_writer_issue(const sox_format_handler_t *h,
    sox_encoding_t encoding, unsigned bits)
{
  const sox_format_handler_t *wav = lsx_wav_format_fn();
  if (!h || !h->write) return "binary64 output needs a PCM file writer";
  if (h->flags & (SOX_FILE_DEVICE | SOX_FILE_PHONY))
    return "binary64 output needs a file format, not a device";
  if (pcm_f64_check_ieee_storage() != PCM_F64_OK)
    return "binary64 output needs IEEE binary64 storage";
  switch (encoding) {
  case SOX_ENCODING_SIGN2: case SOX_ENCODING_UNSIGNED:
  case SOX_ENCODING_FLAC: case SOX_ENCODING_WAVPACK:
    return NULL;
  case SOX_ENCODING_ULAW: case SOX_ENCODING_ALAW:
    /* WAV only through its binary64 writer: that one has no RIFF size limit. */
    if (h->write == wav->write) break;
    return NULL;
  case SOX_ENCODING_FLOAT:
    if (bits != 32 && bits != 64) break;
    if (h->write == wav->write || h->write == lsx_rawwrite || is_sndfile(h))
      return NULL;
    return "this format's floating-point writer does not take binary64 samples";
  case SOX_ENCODING_WAVPACKF:
    if (bits == 32 && is_wavpack(h)) return NULL;
    return "this WavPack writer does not take binary64 samples";
  case SOX_ENCODING_IMA_ADPCM: case SOX_ENCODING_MS_ADPCM:
    /* Sony Wave64 takes what it takes at standard precision. */
    if (!strcmp(h->names[0], "w64")) return NULL;
    break;
  default: break;
  }
  return "the output encoding does not take binary64 PCM samples";
}

/* x * 2^(bits-1), rounded once, as a left-aligned 32-bit word. */
static sox_sample_t f64_code(double x, unsigned bits, uint64_t *clips)
{
  const double full = (double)(UINT64_C(1) << (bits - 1));
  double code = round(x * full); /* exact product; ties away from zero */
  if (code > full - 1) code = full - 1, ++*clips;
  else if (code < -full) code = -full, ++*clips;
  return (sox_sample_t)(code * (double)(UINT64_C(1) << (32 - bits)));
}

pcm_f64_progress lsx_pcm_f64_write(sox_format_t *ft, pcm_f64_input in)
{
  pcm_f64_progress p = {0, 0, PCM_F64_ARGUMENT};
  unsigned bits;
  size_t total, done = 0, channels;
  if (!ft || ft->mode != 'w' || !ft->signal.channels || (in.frames && !in.data) ||
      in.frames > SIZE_MAX / sizeof(double) / ft->signal.channels) return p;
  if (is_wav(ft) && lsx_wav_native_is_writer(ft)) return lsx_wav_native_write(ft, in);
  p.status = PCM_F64_UNSUPPORTED;
  if (lsx_pcm_f64_writer_issue(&ft->handler, ft->encoding.encoding,
        ft->encoding.bits_per_sample)) return p;
  channels = ft->signal.channels;
  bits = lsx_pcm_writer_bits(ft->encoding.encoding, ft->encoding.bits_per_sample);
  total = in.frames * channels;
  if ((bits || ft->encoding.bits_per_sample == 32) &&
      pcm_f64_check_dsp_env() != PCM_F64_OK) return p;
  if (!pcm_f64_all_finite(in.data, total)) {
    lsx_fail_errno(ft, SOX_EOF, "nonfinite binary64 output sample");
    p.status = PCM_F64_NUMERIC;
    return p;
  }
  if (!bits) {
    if (ft->encoding.bits_per_sample == 32) {
      const double limit = 0x1.ffffffp127; /* the least that rounds to inf */
      size_t i;
      for (i = 0; i < total; ++i) if (fabs(in.data[i]) >= limit) {
        lsx_fail_errno(ft, SOX_EOF, "output sample is outside the binary32 range");
        p.status = PCM_F64_NUMERIC;
        return p;
      }
    }
    done = ft->handler.write == lsx_rawwrite ? lsx_rawwrite_f64(ft, in.data, total) :
        is_wavpack(&ft->handler) ? lsx_wavpack_write_f64(ft, in.data, total) :
        lsx_sndfile_write_f64(ft, in.data, total);
    if (done <= total) ft->olength += done;
    else done = 0;
  } else while (done < total) {
    sox_sample_t words[4096];
    size_t i, got, n = min(total - done, array_length(words) / channels * channels);
    for (i = 0; i < n; ++i) words[i] = f64_code(in.data[done + i], bits, &ft->clips);
    got = sox_write(ft, words, n);
    done += min(got, n);
    if (got != n) break;
  }
  p.consumed_frames = done / channels;
  p.status = done == total && !ft->sox_errno ? PCM_F64_OK : PCM_F64_IO;
  return p;
}

/* Only compiled-in FLAC has a provable handler and decoder identity.  Keep
 * this guard exactly aligned with the static registry in formats.h.  A plugin
 * is still usable through the ordinary libSoX read path, not this adapter. */
#if defined(HAVE_FLAC) && (defined(STATIC_FLAC) || !defined(HAVE_LIBLTDL))
#define PCM_F64_BUILTIN_FLAC 1
sox_format_handler_t const *lsx_flac_format_fn(void);
static bool is_builtin_flac(const sox_format_t *ft)
{
  const sox_format_handler_t *flac = lsx_flac_format_fn();
  return ft && ft->mode == 'r' && flac &&
      ft->handler.startread == flac->startread &&
      ft->handler.read == flac->read &&
      ft->handler.stopread == flac->stopread &&
      ft->handler.priv_size == flac->priv_size;
}
#else
#define PCM_F64_BUILTIN_FLAC 0
#endif

pcm_f64_status lsx_pcm_f64_flac_query(const sox_format_t *ft,
    lsx_pcm_f64_flac_facts *facts)
{
  if (!ft || !facts) return PCM_F64_ARGUMENT;
#if PCM_F64_BUILTIN_FLAC
  if (is_builtin_flac(ft)) {
    pcm_f64_status status = pcm_f64_check_dsp_env();
    if (status != PCM_F64_OK) return status;
    return lsx_flac_native_facts(ft, facts);
  }
#endif
  return PCM_F64_UNSUPPORTED;
}

pcm_f64_progress lsx_pcm_f64_flac_read(sox_format_t *ft, pcm_f64_output out)
{
  pcm_f64_progress result = {0, 0, PCM_F64_UNSUPPORTED};
#if PCM_F64_BUILTIN_FLAC
  lsx_pcm_f64_flac_facts facts;
  uint64_t already, remaining;
  bool eof = false;
  /* Borrow up to 4096 frames of codec integer words, retained by the FLAC
   * reader across calls. Bounded by libFLAC's eight-channel maximum; avoids
   * repeated decoder leftover allocations without a large stack frame. */
  if (!ft || ft->mode != 'r') {
    result.status = PCM_F64_ARGUMENT;
    return result;
  }
  result.status = lsx_pcm_f64_flac_query(ft, &facts);
  if (result.status != PCM_F64_OK) return result;
  result.status = pcm_f64_validate_output(&facts.stream, out);
  if (result.status != PCM_F64_OK) return result;
  if (ft->olength % facts.stream.channels) {
    result.status = PCM_F64_STATE;
    return result;
  }
  already = ft->olength / facts.stream.channels;
  result.status = lsx_flac_native_decoder_state(ft, &eof);
  if (result.status != PCM_F64_OK) return result;
  if (facts.stream.length_known && already > facts.stream.total_frames) {
    result.status = PCM_F64_STATE;
    return result;
  }
  if (eof || (facts.stream.length_known && already == facts.stream.total_frames)) {
    result.status = lsx_flac_native_finish(ft);
    return result;
  }
  if (!out.capacity_frames) {
    result.status = PCM_F64_NEED_OUTPUT;
    return result;
  }
  remaining = out.capacity_frames;
  if (facts.stream.length_known &&
      remaining > facts.stream.total_frames - already)
    remaining = facts.stream.total_frames - already;
  while (remaining) {
    size_t frames = (size_t)min(remaining, UINT64_C(4096));
    size_t requested = frames * facts.stream.channels;
    size_t got, i;
    sox_sample_t *words;
    /* sox_read is the existing built-in FLAC decoder and transports exact
     * left-aligned signed integer PCM, not float-quantized audio.  Each
     * codec code is mapped to its 32-bit SoX carrier without rounding. */
    if (pcm_f64_check_dsp_env() != PCM_F64_OK) {
      result.status = PCM_F64_UNSUPPORTED;
      return result;
    }
    words = lsx_flac_native_scratch(ft, requested);
    if (!words) {
      result.status = PCM_F64_IO;
      return result;
    }
    got = sox_read(ft, words, requested);
    result.status = lsx_flac_native_decoder_state(ft, &eof);
    if (result.status != PCM_F64_OK || got % facts.stream.channels) {
      result.status = PCM_F64_IO;
      return result;
    }
    /* The dyadic factor is exactly representable.  All 32-bit signed
     * values convert to double exactly (53 mantissa bits), including
     * INT32_MIN, INT32_MAX and a single low-order bit.  Unlike division by
     * INT32_MAX there is no asymmetric endpoint or rounding error. */
    for (i = 0; i < got; ++i)
      out.data[result.produced_frames * facts.stream.channels + i] =
          (double)words[i] * 0x1p-31;
    result.produced_frames += got / facts.stream.channels;
    already += got / facts.stream.channels;
    remaining -= got / facts.stream.channels;
    if (got < requested) {
      result.status = eof ? lsx_flac_native_finish(ft) : PCM_F64_IO;
      return result;
    }
  }
  result.status = eof || (facts.stream.length_known &&
      already == facts.stream.total_frames) ? lsx_flac_native_finish(ft) : PCM_F64_OK;
#else
  (void)ft;
  (void)out;
#endif
  return result;
}
