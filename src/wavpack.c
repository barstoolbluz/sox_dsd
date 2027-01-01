/* libSoX file format: WavPack   (c) 2008 robs@users.sourceforge.net
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or (at
 * your option) any later version.
 *
 * This library is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this library; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#include "sox_i.h"
#include "pcm_f64_io.h"

#ifdef HAVE_WAVPACK_H
#define HAVE_WAVPACK 1
#endif

#ifdef HAVE_WAVPACK

#ifdef HAVE_WAVPACK_H
#include <wavpack.h>
#else
#include <wavpack/wavpack.h>
#endif

#if HAVE_LIBWAVPACK5
# define WavpackOpenFileInputEx WavpackOpenFileInputEx64
typedef int64_t wavpack_off_t;
typedef int64_t wavpack_reloff_t;
# else
typedef uint32_t wavpack_off_t;
typedef int32_t wavpack_reloff_t;
#endif

typedef struct {
  WavpackContext * codec;
  size_t first_block_size;
  uint32_t frames; /* read; UINT32_MAX if unknown */
  sox_bool at_end; /* read: positioned by a seek to the exact end */
} priv_t;

static int32_t ft_read_b_buf(void * ft, void * buf, int32_t len) {
  return ((sox_format_t *)ft)->sox_errno ? 0 :
    (int32_t)lsx_read_b_buf((sox_format_t *)ft, buf, (size_t)len);}
static wavpack_off_t ft_tell(void * ft) {
  return lsx_tell((sox_format_t *)ft);}
static int ft_seek_abs(void * ft, wavpack_off_t offset) {
  return ((sox_format_t *)ft)->sox_errno ? -1 :
    lsx_seeki((sox_format_t *)ft, (off_t)offset, SEEK_SET);}
static int ft_seek_rel(void * ft, wavpack_reloff_t offset, int mode) {
  return ((sox_format_t *)ft)->sox_errno ? -1 :
    lsx_seeki((sox_format_t *)ft, (off_t)offset, mode);}
static int ft_unreadb(void * ft, int b) {
  return lsx_unreadb((sox_format_t *)ft, (unsigned)b);}
static wavpack_off_t ft_filelength(void * ft) {
  return (wavpack_off_t)lsx_filelength((sox_format_t *)ft);}
static int ft_is_seekable(void *ft) {
  return ((sox_format_t *)ft)->seekable;}
static int32_t ft_write_b_buf(void * ft, void * buf, int32_t len) {
  priv_t * p = (priv_t *)((sox_format_t *)ft)->priv;
  if (!p->first_block_size)
    p->first_block_size = len;
  return (int32_t)lsx_write_b_buf((sox_format_t *)ft, buf, (size_t)len);}

#if HAVE_LIBWAVPACK5
static WavpackStreamReader64 io_fns = {
  ft_read_b_buf, ft_write_b_buf,
  ft_tell, ft_seek_abs, ft_seek_rel,
  ft_unreadb, ft_filelength, ft_is_seekable,
  NULL, /* truncate_here() */
  NULL, /* close() */
};
#else
static WavpackStreamReader io_fns = {
  ft_read_b_buf,
  ft_tell, ft_seek_abs, ft_seek_rel,
  ft_unreadb, ft_filelength, ft_is_seekable, ft_write_b_buf
};
#endif

static int start_read(sox_format_t * ft)
{
  priv_t * p = (priv_t *)ft->priv;
  char msg[80];

  p->codec = WavpackOpenFileInputEx(&io_fns, ft, NULL, msg, 
                                    OPEN_NORMALIZE | OPEN_WRAPPER, 0);
  if (!p->codec) {
    if (!ft->sox_errno)
      lsx_fail_errno(ft, SOX_EHDR, "%s", msg);
    return SOX_EOF;
  }
  ft->encoding.bits_per_sample = WavpackGetBytesPerSample(p->codec) << 3;
  ft->signal.channels   = WavpackGetNumChannels(p->codec);
  if (WavpackGetSampleRate(p->codec) && ft->signal.rate && ft->signal.rate != WavpackGetSampleRate(p->codec))
    lsx_warn("`%s': overriding sample rate", ft->filename);
  else ft->signal.rate = WavpackGetSampleRate(p->codec);

  p->frames = WavpackGetNumSamples(p->codec);
  ft->signal.length = (uint64_t)p->frames * ft->signal.channels;
  ft->encoding.encoding = (WavpackGetMode(p->codec) & MODE_FLOAT)?
    SOX_ENCODING_WAVPACKF : SOX_ENCODING_WAVPACK;

  if (ft->seekable && !ft->sox_errno) WavpackSeekTrailingWrapper(p->codec);
  if (ft->sox_errno) {
    WavpackFreeWrapper(p->codec);
    p->codec = WavpackCloseFile(p->codec);
    return SOX_EOF;
  }
  ft->data_start = WavpackGetWrapperBytes(p->codec);

  return SOX_SUCCESS;
}

static size_t read_samples(sox_format_t * ft, sox_sample_t * buf, size_t len)
{
  priv_t * p = (priv_t *)ft->priv;
  size_t i, actual;
  if (ft->sox_errno || p->at_end)
    return 0;
  actual = WavpackUnpackSamples(p->codec, buf, (uint32_t) len / ft->signal.channels) * ft->signal.channels;
  for (i = 0; i < actual; ++i) switch (ft->encoding.bits_per_sample) {
    SOX_SAMPLE_LOCALS;
    case  8: buf[i] = SOX_SIGNED_8BIT_TO_SAMPLE(buf[i],); break;
    case 16: buf[i] = SOX_SIGNED_16BIT_TO_SAMPLE(buf[i],); break;
    case 24: buf[i] = SOX_SIGNED_24BIT_TO_SAMPLE(buf[i],); break;
    case 32: buf[i] = ft->encoding.encoding == SOX_ENCODING_WAVPACKF?
      SOX_FLOAT_32BIT_TO_SAMPLE(*(float *)&buf[i], ft->clips) :
      SOX_SIGNED_32BIT_TO_SAMPLE(buf[i],);
      break;
  }
  return actual;
}

static int stop_read(sox_format_t * ft)
{
  priv_t * p = (priv_t *)ft->priv;
  WavpackFreeWrapper(p->codec);
  p->codec = WavpackCloseFile(p->codec);
  return ft->sox_errno ? SOX_EOF : SOX_SUCCESS;
}

static int start_write(sox_format_t * ft)
{
  priv_t * p = (priv_t *)ft->priv;
  WavpackConfig config;
  uint64_t size64;

  p->codec = WavpackOpenFileOutput(ft_write_b_buf, ft, NULL);
  if (!p->codec) {
    lsx_fail_errno(ft, SOX_ENOMEM, "error creating output instance");
    return SOX_EOF;
  }
  memset(&config, 0, sizeof(config));
  config.bytes_per_sample  = ft->encoding.bits_per_sample >> 3;
  config.bits_per_sample   = ft->encoding.bits_per_sample;
  config.channel_mask      = ft->signal.channels == 1? 4 :
      ft->signal.channels == 2? 3 : (1 << ft->signal.channels) - 1;
  config.num_channels      = ft->signal.channels;
  config.sample_rate       = (int32_t)(ft->signal.rate + .5);
  config.flags = CONFIG_VERY_HIGH_FLAG;
  if (ft->encoding.encoding == SOX_ENCODING_WAVPACKF)
    config.float_norm_exp = 127; /* binary32 samples, full scale 1.0 */
  size64 = ft->signal.length / ft->signal.channels;
  if (!WavpackSetConfiguration(p->codec, &config, size64 && size64 <= UINT_MAX ? (uint32_t)size64 : (uint32_t)-1)) {
    lsx_fail_errno(ft, SOX_EHDR, "%s", WavpackGetErrorMessage(p->codec));
    p->codec = WavpackCloseFile(p->codec);
    return SOX_EOF;
  }
  WavpackPackInit(p->codec);
  return SOX_SUCCESS;
}

static size_t pack_samples(sox_format_t * ft, int32_t * obuf, size_t len)
{
  priv_t * p = (priv_t *)ft->priv;
  int result = WavpackPackSamples(p->codec, obuf, (uint32_t) len / ft->signal.channels);
  if (!result && !ft->sox_errno)
    lsx_fail_errno(ft, SOX_EINVAL, "%s", WavpackGetErrorMessage(p->codec));
  return result && !ft->sox_errno ? len : 0;
}

/* libwavpack takes binary32 samples in the same int32_t buffer. */
static int32_t float_word(float x)
{
  int32_t word;
  memcpy(&word, &x, sizeof(word));
  return word;
}

/* Binary64 samples to a float file (pcm_f64_io.c): the nearest binary32
 * words. The caller checks that they are finite and representable. */
size_t lsx_wavpack_write_f64(sox_format_t * ft, const double * buf, size_t len)
{
  int32_t words[4096];
  size_t done = 0;
  if (ft->encoding.encoding != SOX_ENCODING_WAVPACKF) return 0;
  while (done < len && !ft->sox_errno) {
    /* whole frames only */
    size_t i, n = min(len - done, array_length(words) / ft->signal.channels * ft->signal.channels);
    if (!n) break;
    for (i = 0; i < n; ++i) words[i] = float_word((float)buf[done + i]);
    if (!pack_samples(ft, words, n)) break;
    done += n;
  }
  return done;
}

static size_t write_samples(sox_format_t * ft, const sox_sample_t * buf, size_t len)
{
  size_t i;
  int32_t * obuf;

  if (ft->sox_errno)
    return 0;
  lsx_valloc(obuf, len);
  for (i = 0; i < len; ++i) switch (ft->encoding.bits_per_sample) {
    SOX_SAMPLE_LOCALS;
    case  8: obuf[i] = SOX_SAMPLE_TO_SIGNED_8BIT(buf[i], ft->clips); break;
    case 16: obuf[i] = SOX_SAMPLE_TO_SIGNED_16BIT(buf[i], ft->clips); break;
    case 24: obuf[i] = SOX_SAMPLE_TO_SIGNED_24BIT(buf[i], ft->clips) << 8;
             obuf[i] >>= 8; break;
    case 32: obuf[i] = ft->encoding.encoding == SOX_ENCODING_WAVPACKF?
      float_word((float)SOX_SAMPLE_TO_FLOAT_32BIT(buf[i], ft->clips)) :
      SOX_SAMPLE_TO_SIGNED_32BIT(buf[i], ft->clips);
      break;
  }
  len = pack_samples(ft, obuf, len);
  free(obuf);
  return len;
}

static int stop_write(sox_format_t * ft)
{
  priv_t * p = (priv_t *)ft->priv;
  if (ft->sox_errno || !WavpackFlushSamples(p->codec) || ft->sox_errno) {
    if (!ft->sox_errno)
      lsx_fail_errno(ft, SOX_EINVAL, "%s", WavpackGetErrorMessage(p->codec));
    goto fail;
  }
  if (ft->seekable && WavpackGetNumSamples(p->codec) != WavpackGetSampleIndex(p->codec) && p->first_block_size >= 4) {
    char * buf = lsx_malloc(p->first_block_size);
    /* If you fseek() in a mamopened stream then fclose() it, the length
     * is reported as the seek offset and fseek(SEEK_END) doesn't work so
     * remember the current offset and seek back to it.
     */
    off_t o = ftell(ft->fp);

    lsx_rewind(ft);
    if (lsx_readchars(ft, buf, p->first_block_size)) {
      if (!ft->sox_errno)
        lsx_fail_errno(ft, SOX_EOF, "cannot reread header");
      free(buf);
      goto fail;
    }
    if (!memcmp(buf, "wvpk", (size_t)4)) {
      WavpackUpdateNumSamples(p->codec, buf);
      lsx_rewind(ft);
      if (lsx_writebuf(ft, buf, p->first_block_size) != p->first_block_size) {
        if (!ft->sox_errno)
          lsx_fail_errno(ft, SOX_EOF, "cannot rewrite header");
        free(buf);
        goto fail;
      }
    }
    if (fseek(ft->fp, o, SEEK_SET) != 0) {
      lsx_fail_errno(ft, errno, "cannot restore output position");
      free(buf);
      goto fail;
    }
    free(buf);
  }
  p->codec = WavpackCloseFile(p->codec);
  return SOX_SUCCESS;

fail:
  p->codec = WavpackCloseFile(p->codec);
  return SOX_EOF;
}

static int seek(sox_format_t * ft, sox_uint64_t offset)
{
  priv_t * p = (priv_t *)ft->priv;

  sox_uint64_t frame = offset / ft->signal.channels;
  if (ft->sox_errno || frame > UINT32_MAX)
    return SOX_EOF;
  /* The end of the stream is a legal position, but libwavpack rejects every
   * target that is not a sample. */
  if (frame == p->frames && frame != UINT32_MAX) {
    if (!ft->seekable) return SOX_EOF;
    p->at_end = sox_true;
    return SOX_SUCCESS;
  }
  if (!WavpackSeekSample(p->codec, (uint32_t)frame))
    return SOX_EOF;
  p->at_end = sox_false;
  return SOX_SUCCESS;
}

LSX_FORMAT_HANDLER(wavpack)
{
  static char const * const names[] = {"wv", NULL};
  static unsigned const write_encodings[] = {
    SOX_ENCODING_WAVPACK, 8, 16, 24, 32, 0,
    SOX_ENCODING_WAVPACKF, 32, 0,
    0};
  static sox_format_handler_t handler = {SOX_LIB_VERSION_CODE,
    "Lossless, lossy, and hybrid audio compression",
    names, 0,
    start_read, read_samples, stop_read,
    start_write, write_samples, stop_write,
    seek, write_encodings, NULL, sizeof(priv_t)
  };
  return &handler;
}

#endif /* HAVE_WAVPACK */
