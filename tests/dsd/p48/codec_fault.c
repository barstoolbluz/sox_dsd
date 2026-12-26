/* Owner-only isolated configured static link probe. Faults are scoped to the
 * selected operation, after successful open/admission. No clock readings. */
#include "sox_i.h"
#if defined(P48_VORBIS)
#define OV_EXCLUDE_STATIC_CALLBACKS 1
#include <vorbis/vorbisfile.h>
#define CODEC "vorbis"
#elif defined(P48_WAVPACK)
#ifdef HAVE_WAVPACK_H
#include <wavpack.h>
#else
#include <wavpack/wavpack.h>
#endif
#define CODEC "wavpack"
#else
#error select one isolated codec
#endif

static const char *scenario;
static sox_format_t *target;
static FILE *stream;
static unsigned active, write_hits, codec_flush_calls, codec_flush_hits;
static unsigned stream_flush_calls, stream_flush_hits, read_hits, seek_hits, codec_close_calls;
static int is(const char *s) { return !strcmp(scenario,s); }

int __real_fflush(FILE *);
int __wrap_fflush(FILE *f)
{
  if (active && f == stream) {
    ++stream_flush_calls;
    if (!stream_flush_hits && (is("stream-flush") || is("write-and-flush") || is("first-and-stream"))) {
      ++stream_flush_hits;
      errno = EIO;
      return EOF;
    }
  }
  return __real_fflush(f);
}

#if defined(P48_VORBIS)
size_t __real_lsx_writebuf(sox_format_t *, const void *, size_t);
size_t __wrap_lsx_writebuf(sox_format_t *f, const void *p, size_t n)
{
  if (active && f == target && n && !write_hits && (is("write-refuse") || is("write-and-flush"))) {
    ++write_hits;
    errno = ENOSPC;
    lsx_fail_errno(f, ENOSPC, "injected codec page write refusal");
    return 0;
  }
  return __real_lsx_writebuf(f,p,n);
}
long __real_ov_read(OggVorbis_File *, char *, int, int, int, int, int *);
long __wrap_ov_read(OggVorbis_File *f, char *p, int n, int be, int word, int sign, int *section)
{
  if (active && is("read-refuse") && !read_hits) {
    ++read_hits;
    return OV_EBADLINK; /* Codec-level failure, not injected EOF. */
  }
  return __real_ov_read(f,p,n,be,word,sign,section);
}
int __real_ov_pcm_seek(OggVorbis_File *, ogg_int64_t);
int __wrap_ov_pcm_seek(OggVorbis_File *f, ogg_int64_t n)
{
  if (active && is("seek-refuse") && !seek_hits) {
    ++seek_hits;
    return OV_EREAD;
  }
  return __real_ov_pcm_seek(f,n);
}
#else
int __real_WavpackFlushSamples(WavpackContext *);
int __wrap_WavpackFlushSamples(WavpackContext *c)
{
  if (active) {
    ++codec_flush_calls;
    if (!codec_flush_hits && (is("first-flush") || is("first-and-stream"))) {
      ++codec_flush_hits;
      return 0; /* First call only: a later successful call cannot erase it. */
    }
  }
  return __real_WavpackFlushSamples(c);
}
WavpackContext *__real_WavpackCloseFile(WavpackContext *);
WavpackContext *__wrap_WavpackCloseFile(WavpackContext *c)
{
  if (active) ++codec_close_calls;
  return __real_WavpackCloseFile(c);
}
int __real_WavpackSeekSample(WavpackContext *, uint32_t);
int __wrap_WavpackSeekSample(WavpackContext *c, uint32_t n)
{
  if (active && is("seek-refuse") && !seek_hits) {
    ++seek_hits;
    return 0;
  }
  return __real_WavpackSeekSample(c,n);
}
#endif

int main(int argc, char **argv)
{
  sox_signalinfo_t sig = {44100,2,16,256,NULL};
  sox_sample_t samples[256];
  size_t accepted;
  sox_uint64_t before = 0, after = 0;
  int operation = 0, error = 0, close_status;
  uint32_t x = 123456789;
  if (argc != 3 || sox_init() != SOX_SUCCESS) return 2;
  scenario = argv[1];
  for (unsigned i=0; i<256; ++i) {
    x ^= x<<13; x ^= x>>17; x ^= x<<5;
    samples[i] = ((int32_t)(x & 8191) - 4096) * 65536;
  }
  if (!strncmp(scenario,"read-",5) || !strncmp(scenario,"seek-",5)) {
    target = sox_open_read(argv[2],NULL,NULL,CODEC);
    if (!target) return 3;
    stream = target->fp;
    if (!strncmp(scenario,"seek-",5)) {
      accepted = sox_read(target,samples,16);
      before = target->olength;
      active = 1;
      operation = sox_seek(target,64,SOX_SEEK_SET);
      after = target->olength;
    } else {
      active = 1;
      accepted = sox_read(target,samples,16);
      after = target->olength;
      operation = target->sox_errno ? SOX_EOF : SOX_SUCCESS;
    }
    error = target->sox_errno;
  } else {
    target = sox_open_write(argv[2],&sig,NULL,CODEC,NULL,NULL);
    if (!target) return 4;
    stream = target->fp;
    accepted = sox_write(target,samples,256);
    if (accepted != 256 || target->sox_errno) return 5;
    active = 1;
  }
  close_status = sox_close(target);
  active = 0;
  if (sox_quit() != SOX_SUCCESS) return 6;
  printf("%s\t%zu\t%d\t%d\t%llu\t%llu\t%d\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\n",
      scenario,accepted,operation,error,(unsigned long long)before,(unsigned long long)after,
      close_status,write_hits,codec_flush_calls,codec_flush_hits,stream_flush_calls,stream_flush_hits,
      read_hits,seek_hits,codec_close_calls);
  return 0; /* All case outcomes, including failures, adjudicated separately. */
}
