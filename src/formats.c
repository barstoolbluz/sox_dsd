/* Implements the public API for using libSoX file formats.
 * All public functions & data are prefixed with sox_ .
 *
 * (c) 2005-8 Chris Bagwell and SoX contributors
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

/* References:
 * https://www.garykessler.net/library/file_sigs.html
 * https://en.wikipedia.org/wiki/List_of_file_signatures
 *
 * Sources of audio files in unusual formats:
 * http://www-mmsp.ece.mcgill.ca/Documents/AudioFormats
 */

#include "sox_i.h"
#include "dsd_layout_i.h"
#include "dsd_layout_query.h"
#include "dsd.h"
#include "pcm_f64_io.h"
#include "wav-size.h"
#include "cvsd.h"

#include <ctype.h>
#include <fcntl.h>
#include <time.h>
#if HAVE_SYS_SELECT_H && HAVE_FCNTL_H && HAVE_UNISTD_H && !defined(_WIN32)
#include <sys/select.h>
#include <unistd.h>
#endif

#ifdef __ANDROID__
  /* From Termux to "Get rid of references to leaked builtins"
   * https://github.com/termux/termux-packages/tree/858771625/packages/sox */
  #include <bits/struct_file.h>
#endif

#ifdef __ANDROID__
  #include <bits/struct_file.h>
#endif

#ifdef HAVE_IO_H
  #include <io.h>
#endif

#if HAVE_MAGIC
  #include <magic.h>
#endif

#ifdef HAVE_UNISTD_H
#  include <unistd.h>
#endif

#ifdef HAVE_SYS_WAIT_H
#  include <sys/wait.h>	/* for WEXITSTATUS */
#endif

#if USING_FFMPEG
#define AUTO_DETECT_SIZE 257	/* for act */
#else
#define AUTO_DETECT_SIZE 132    /* for hcom */
#endif

static char const * auto_detect_format(sox_format_t * ft, char const * ext)
{
  char data[AUTO_DETECT_SIZE];
  size_t len = lsx_readbuf_rewind(ft, data, sizeof(data));

  #define CHECK(type, p2, l2, d2, p1, l1, d1) if (len >= p1 + l1 && \
      !memcmp(data + p1, d1, (size_t)l1) && !memcmp(data + p2, d2, (size_t)l2)) return #type;

  /* If there's only one magic string, it should be the second one.
   * If there are two, the second one is the later one (for the file size check)
   */

  CHECK(voc   , 0, 0, ""     , 0, 20, "Creative Voice File\x1a")
  CHECK(smp   , 0, 0, ""     , 0, 17, "SOUND SAMPLE DATA")
  CHECK(wve   , 0, 0, ""     , 0, 15, "ALawSoundFile**")
  CHECK(gsrt  , 0, 0, ""     , 16, 9, "ring.bin")
  CHECK(amr-wb, 0, 0, ""     , 0,  9, "#!AMR-WB\n")
  CHECK(prc   , 0, 0, ""     , 0,  8, "\x37\x00\x00\x10\x6d\x00\x00\x10")
  CHECK(sph   , 0, 0, ""     , 0,  7, "NIST_1A")
  CHECK(amr-nb, 0, 0, ""     , 0,  6, "#!AMR\n")
  CHECK(txw   , 0, 0, ""     , 0,  6, "LM8953")
  CHECK(sndt  , 0, 0, ""     , 0,  6, "SOUND\x1a")
  CHECK(vorbis, 0, 4, "OggS" , 29, 6, "vorbis")
  CHECK(opus  , 0, 4, "OggS" , 28, 8, "OpusHead")
  CHECK(hcom  ,65, 4, "FSSD" , 128,4, "HCOM")
#if USING_FFMPEG
  /* Must come before wav because it looks like a PCM WAV file */
  CHECK(act   , 0, 4, "RIFF" , 256,1, "\x84")
#endif
  CHECK(wav   , 0, 4, "RIFF" , 8,  4, "WAVE")
  CHECK(wav   , 0, 4, "RIFX" , 8,  4, "WAVE")
  CHECK(wav   , 0, 4, "RF64" , 8,  4, "WAVE")
  CHECK(aiff  , 0, 4, "FORM" , 8,  4, "AIFF")
  CHECK(aifc  , 0, 4, "FORM" , 8,  4, "AIFC")
  CHECK(8svx  , 0, 4, "FORM" , 8,  4, "8SVX")
  CHECK(maud  , 0, 4, "FORM" , 8,  4, "MAUD")
  CHECK(nsp   , 0, 4, "FORM" , 4,  4, "DS16")
  CHECK(xa    , 0, 0, ""     , 0,  4, "XA\0\0")
  CHECK(xa    , 0, 0, ""     , 0,  4, "XAI\0")
  CHECK(xa    , 0, 0, ""     , 0,  4, "XAJ\0")
  CHECK(au    , 0, 0, ""     , 0,  4, ".snd")
  CHECK(au    , 0, 0, ""     , 0,  4, "dns.")
  CHECK(au    , 0, 0, ""     , 0,  4, "\0ds.")
  CHECK(au    , 0, 0, ""     , 0,  4, ".sd\0")
  CHECK(flac  , 0, 0, ""     , 0,  4, "fLaC")
  CHECK(avr   , 0, 0, ""     , 0,  4, "2BIT")
  CHECK(caf   , 0, 0, ""     , 0,  4, "caff")
  CHECK(wv    , 0, 0, ""     , 0,  4, "wvpk")
  CHECK(paf   , 0, 0, ""     , 0,  4, " paf")
  CHECK(pcm   , 0, 0, ""     , 0,  4, "MSU1")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\144\243\001\0")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\0\001\243\144")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\144\243\002\0")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\0\002\243\144")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\144\243\003\0")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\0\003\243\144")
  CHECK(sf    , 0, 0, ""     , 0,  4, "\144\243\004\0")
  CHECK(sox   , 0, 0, ""     , 0,  4, ".SoX")
  CHECK(sox   , 0, 0, ""     , 0,  4, "XoS.")
  CHECK(mp3   , 0, 0, ""     , 0,  3, "ID3")
  /* First 16 bits for MPEG 1 layer 3 */
  CHECK(mp3   , 0, 0, ""     , 0,  2, "\xFF\xFA") /* CRC protected */
  CHECK(mp3   , 0, 0, ""     , 0,  2, "\xFF\xFB") /* Not protected */
  /* First 16 bits for MPEG 1 layer 2 */
  CHECK(mp2   , 0, 0, ""     , 0,  2, "\xFF\xFC") /* CRC protected */
  CHECK(mp2   , 0, 0, ""     , 0,  2, "\xFF\xFD") /* Not protected */
  CHECK(dff   , 0, 4, "FRM8" ,12,  4, "DSD ")
  CHECK(dsf   , 0, 4, "DSD " ,28,  4, "fmt ")
  CHECK(wsd   , 0, 0, ""     , 0,  4, "1bit")

#if HAVE_SNDFILE
  CHECK(sds   , 0, 0, ""     , 0,  2, "\xF0\x7E")
# if HAVE_SF_FORMAT_MPC2K
  CHECK(mpc2k , 0, 0, ""     , 0,  2, "\x01\x04")
# endif
#endif

#if USING_FFMPEG
  CHECK(3g2   , 0, 0, ""     , 4,  8, "ftyp3g2a")
  CHECK(3g2   , 0, 0, ""     , 4,  8, "ftyp3g2b")
  CHECK(3gp   , 0, 0, ""     , 4,  8, "ftyp3gp6")
  CHECK(3gp   , 0, 0, ""     , 4,  8, "ftyp3gp4")
  CHECK(3gp   , 0, 0, ""     , 4,  6, "ftyp3g")
  /* aa: libavformat/aadec.c says #define AA_MAGIC 1469084982 at offset 4;
   * and that it's big-endian */
  CHECK(aa    , 0, 0, ""     , 4,  4, "\x57\x90\x75\x36")
  CHECK(aac   , 0, 0, ""     , 0,  2, "\xFF\xF1")
  CHECK(aac   , 0, 0, ""     , 0,  2, "\xFF\xF9")
  CHECK(ac3   , 0, 0, ""     , 0,  2, "\x0B\x77")
  /* adts: By inspection of ffmpeg output for many files with all options */
  CHECK(adts  , 0, 8, "\x49\x44\x33\x04\x00\x00\x00\x00"  /* -write_id3v2 */
                             , 14, 3, "\x00\x00\x00")
  CHECK(adts  , 0, 2, "\xFF\xF1"		/* no tag or -write_apetag */
                             ,  6,18, "\xFC\xDE\x02\x00\x4C\x61\x76\x63\x35\x39\x2E\x33\x37\x2E\x31\x30\x30\x00")
  CHECK(adts  , 0, 2, "\xFF\xF9"			  /* -write_mpeg2 */
                             ,  6,18, "\xFC\xDE\x02\x00\x4C\x61\x76\x63\x35\x39\x2E\x33\x37\x2E\x31\x30\x30\x00")
  /* adx format starts with \x80\x00 but that gives false positives too often
   * and makes "tests.sh" fail on bigendian hosts */
#if 0
  CHECK(adx   , 0, 0, ""     , 0,  2, "\x80\x00") /* libavformat/adxdec.c */
#endif
  CHECK(ape   , 0, 0, ""     , 0,  4, "MAC ")     /* libavformat/ape.c */
  CHECK(apm   , 0, 2, "\x00\x20",20, 4, "vs12" ) /* libavformat/apm.c */
  /* aptx is headerless and can only be autodetected by the filename extension */
  /* libavformat/argo_asf.[ch] */
  CHECK(argo_asf,0,0, ""     , 0,  8, "ASF\x00\x01\x00\x01\x00")
  CHECK(argo_asf,0,0, ""     , 0,  8, "ASF\x00\x01\x00\x02\x00")
  CHECK(argo_asf,0,0, ""     , 0,  8, "ASF\x00\x02\x00\x01\x00")
  CHECK(asf   , 0, 0, ""     , 0, 16, "\x30\x26\xB2\x75\x8E\x66\xCF\x11\xA6\xD9\x00\xAA\x00\x62\xCE\x6C") /* libavformat/asfdec_*.c */
  CHECK(ast   , 0, 0, ""     , 0,  4, "STRM")    /* libavformat/astdec.c */
  CHECK(avi   , 0, 4, "RIFF" , 8,  4, "AVI ")    /* libavformat/avidec.c */
  CHECK(avi   , 0, 4, "RIFF" , 8,  4, "AVIX")
  CHECK(avi   , 0, 4, "RIFF" , 8,  4, "AVI\x19")
  CHECK(avi   , 0, 4, "ON2 " , 8,  4, "ON2f")
  CHECK(avi   , 0, 4, "RIFF" , 8,  4, "AMV ")
  /* dfpwm is headerless and can only be autodetected by the filename extension */
  /* dts is autodetected by ffmpeg but not by fixed bytes at fixed offsets */

  /* Possible ea magic numbers from libavformat/electronicarts.c */
  CHECK(ea    , 0, 0, ""     , 0,  4, "ISNh")
  CHECK(ea    , 0, 0, ""     , 0,  4, "SCHl")
  CHECK(ea    , 0, 0, ""     , 0,  4, "SEAD")
  CHECK(ea    , 0, 0, ""     , 0,  4, "SHEN")
  CHECK(ea    , 0, 0, ""     , 0,  4, "kVGT")
  CHECK(ea    , 0, 0, ""     , 0,  4, "MADk")
  CHECK(ea    , 0, 0, ""     , 0,  4, "MPCh")
  CHECK(ea    , 0, 0, ""     , 0,  4, "MVhd")
  CHECK(ea    , 0, 0, ""     , 0,  4, "APV6")

  CHECK(eac3  , 0, 0, ""     , 0,  2, "\x04\x00") /* libavformat/eacdata.c */
  CHECK(eac3  , 0, 0, ""     , 0,  2, "\x04\x04")
  CHECK(eac3  , 0, 0, ""     , 0,  2, "\x04\x0C")
  CHECK(eac3  , 0, 0, ""     , 0,  2, "\x04\x14")
  CHECK(f4v   , 0, 0, ""     , 4,  8, "ftypf4v ") /* libavformat/movenc.c */
  CHECK(flv   , 0, 4, "FLV\x00", 5, 1, "\x00" )  /* libavformat/flvdec.c */
  CHECK(flv   , 0, 4, "FLV\x01", 5, 1, "\x00" )
  CHECK(flv   , 0, 4, "FLV\x02", 5, 1, "\x00" )
  CHECK(flv   , 0, 4, "FLV\x03", 5, 1, "\x00" )
  CHECK(flv   , 0, 4, "FLV\x04", 5, 1, "\x00" )
  CHECK(gxf   , 0, 6, "\x00\x00\x00\x00\x01\xBC",10, 6, "\x00\x00\x00\x00\xE1\xE2") /* libavformat/gxf.c */
  CHECK(ism   , 0, 0, ""     , 4,  8, "ftypisml")
  CHECK(kvag  , 0, 0, ""     , 0,  4, "KVAG")	 /* libavformat/kvag.c */
  CHECK(m4a   , 0, 0, ""     , 4,  8, "ftypM4A ") /* iPod format */
  CHECK(m4v   , 0, 0, ""     , 4,  8, "ftypM4V ") /* iPod format */
  CHECK(mkv   , 0, 0, ""     , 0,  4, "\x1A\x45\xDF\xA3")
  CHECK(mlp   , 0, 0, ""     , 4,  4, "\xF8\x72\x6F\xBB")
  CHECK(mov   , 0, 0, ""     , 4,  8, "ftypavif")
  CHECK(mov   , 0, 0, ""     , 4,  8, "ftypavis") /* Animated AVIF */
  CHECK(mov   , 0, 0, ""     , 4,  8, "ftypqt  ")
  CHECK(mov   , 0, 0, ""     , 4,  8, "ftypMSNV") /* PSP format */
  CHECK(mp4   , 0, 0, ""     , 4,  8, "ftypisom")
  CHECK(mp4   , 0, 0, ""     , 4,  8, "ftypiso4")
  CHECK(mp4   , 0, 0, ""     , 4,  8, "ftypiso5")
  CHECK(mp4   , 0, 0, ""     , 4,  8, "ftypiso6")
  /* mpeg by inspection of ffmpeg -f vcd/svcd/vob/dvd output */
  CHECK(mpeg  , 0, 0, ""     , 0,  4, "\x00\x00\x01\xBA")
  /* MPEG Transport Streams have a sync byte every 188 bytes */
  CHECK(mpegts, 0, 1, "\x47" ,188, 1, "\x47")
  CHECK(mxf_opatom,0,0,""    , 0,  4, "\x06\x0E\x2B\x34")
  CHECK(nut   , 0, 0, ""     , 0, 25, "nut/multimedia container\0")
  CHECK(oga   , 0, 0, ""     , 0, 14, "OggS\x00\x02\x00\x00\x00\x00\x00\x00\x00\x00")
  CHECK(ra    , 0, 0, ""     , 0,  9, "\x2E\x52\x4D\x46\x00\x00\x00\x12\x00")
  CHECK(rm    , 0, 0, ""     , 0,  6, ".RMF\0\0") /* libavformat/rmdec.c */
  CHECK(rm    , 0, 0, ""     , 0,  4, ".ra\xFD")
  /* rso can't be autodetected by ffmpeg */
  /* sbc can't be autodetected by ffmpeg */
  CHECK(smjpeg, 0, 0, ""     , 0,  8, "\x0\xaSMJPEG") /* libavformat/smjpeg.h */
  /* spdif is autodetected by ffmpeg but not by fixed bytes at fixed offsets */
  CHECK(spx   , 0, 4, "OggS" , 28, 5, "Speex")
  CHECK(tta   , 0, 4, "TTA1" , 4,  2, "\1\0" ) /* libavformat/tta.c */
  CHECK(tta   , 0, 4, "TTA1" , 4,  2, "\2\0" )
  CHECK(vag   , 0, 0, ""     , 0,  7, "VAGp\0\0\0")
  CHECK(wma   , 0, 0, ""     , 0, 16, "\x30\x26\xB2\x75\x8E\x66\xCF\x11\xA6\xD9\x00\xAA\x00\x62\xCE\x6C")
  /* wsaud has no file signature but there are header sanity checks
   * and the header signature of the first audio chunk.
   * libavformat/westwood_aud.c */
  CHECK(wsaud ,11, 1, "\1"   ,16,  4, "\xAF\xDE\x00\x00")
  CHECK(wsaud ,11, 1, "\x63" ,16,  4, "\xAF\xDE\x00\x00")
  CHECK(wtv   , 0, 0, ""     , 0, 16, "\xB7\xD8\x00\x20\x37\x49\xDA\x11\xA6\x4E\x00\x07\xE9\x5E\xAD\x8D") /* libavformat/wtv_common.c */
#endif /* USING_FFMPEG */

  if (ext && !strcasecmp(ext, "snd"))
  CHECK(sndr  , 7, 1, ""     , 0,  2, "\0")
  #undef CHECK

#if HAVE_MAGIC
  if (sox_globals.use_magic) {
    static magic_t magic;
    char const * filetype = NULL;
    if (!magic) {
      magic = magic_open(MAGIC_MIME | MAGIC_SYMLINK);
      if (magic)
        magic_load(magic, NULL);
    }
    if (magic)
      filetype = magic_buffer(magic, data, len);
    if (filetype && strncmp(filetype, "application/octet-stream", (size_t)24) &&
          !lsx_strends(filetype, "/unknown") &&
          strncmp(filetype, "text/plain", (size_t)10) )
      return filetype;
    else if (filetype)
      lsx_debug("libmagic detected %s", filetype);
  }
#endif
  return NULL;
}

/* Must match the entries in sox_ng.h:sox_encoding_t */
static sox_encodings_info_t const s_sox_encodings_info[] = {
  {sox_encodings_none  , "n/a"          , "Unknown or not applicable"},
  {sox_encodings_none  , "Signed PCM"   , "Signed Integer PCM"},
  {sox_encodings_none  , "Unsigned PCM" , "Unsigned Integer PCM"},
  {sox_encodings_none  , "F.P. PCM"     , "Floating Point PCM"},
  {sox_encodings_none  , "F.P. PCM"     , "Floating Point (text) PCM"},
  {sox_encodings_none  , "FLAC"         , "FLAC"},
  {sox_encodings_none  , "HCOM"         , "HCOM"},
  {sox_encodings_none  , "WavPack"      , "WavPack"},
  {sox_encodings_none  , "F.P. WavPack" , "Floating Point WavPack"},
  {sox_encodings_lossy1, "u-law"        , "u-law"},
  {sox_encodings_lossy1, "A-law"        , "A-law"},
  {sox_encodings_lossy1, "G.721 ADPCM"  , "G.721 ADPCM"},
  {sox_encodings_lossy1, "G.723 ADPCM"  , "G.723 ADPCM"},
  {sox_encodings_lossy1, "CL ADPCM (8)" , "CL ADPCM (from 8-bit)"},
  {sox_encodings_lossy1, "CL ADPCM (16)", "CL ADPCM (from 16-bit)"},
  {sox_encodings_lossy1, "MS ADPCM"     , "MS ADPCM"},
  {sox_encodings_lossy1, "IMA ADPCM"    , "IMA ADPCM"},
  {sox_encodings_lossy1, "OKI ADPCM"    , "OKI ADPCM"},
  {sox_encodings_lossy1, "DPCM"         , "DPCM"},
  {sox_encodings_none  , "DWVW"         , "DWVW"},
  {sox_encodings_none  , "DWVWN"        , "DWVWN"},
  {sox_encodings_lossy2, "GSM"          , "GSM"},
  {sox_encodings_lossy2, "MP1"          , "MPEG-1 audio layer I"},
  {sox_encodings_lossy2, "MP2"          , "MPEG-1 audio layer II"},
  {sox_encodings_lossy2, "MP3"          , "MPEG-1 audio layer III"},
  {sox_encodings_lossy2, "Vorbis"       , "Vorbis"},
  {sox_encodings_lossy2, "AMR-WB"       , "AMR-WB"},
  {sox_encodings_lossy2, "AMR-NB"       , "AMR-NB"},
  {sox_encodings_lossy2, "CVSD"         , "CVSD"},
  {sox_encodings_lossy2, "LPC10"        , "LPC10"},
  {sox_encodings_lossy2, "Opus"         , "Opus"},
  {sox_encodings_none  , "DSD"          , "Direct Stream Digital"},
};

assert_static(array_length(s_sox_encodings_info) == SOX_ENCODINGS,
    SIZE_MISMATCH_BETWEEN_sox_encoding_t_AND_sox_encodings_info);

sox_encodings_info_t const *
sox_get_encodings_info(void)
{
    return s_sox_encodings_info;
}

unsigned sox_precision(sox_encoding_t encoding, unsigned bits_per_sample)
{
  switch (encoding) {
    case SOX_ENCODING_DWVW:       return bits_per_sample;
    case SOX_ENCODING_DWVWN:      return !bits_per_sample? 16: 0; /* ? */
    case SOX_ENCODING_HCOM:       return !(bits_per_sample & 7) && (bits_per_sample >> 3) - 1 < 1? bits_per_sample: 0;
    case SOX_ENCODING_WAVPACK:
    case SOX_ENCODING_FLAC:       return !(bits_per_sample & 7) && (bits_per_sample >> 3) - 1 < 4? bits_per_sample: 0;
    case SOX_ENCODING_SIGN2:      return bits_per_sample <= 32? bits_per_sample : 0;
    case SOX_ENCODING_UNSIGNED:   return !(bits_per_sample & 7) && (bits_per_sample >> 3) - 1 < 4? bits_per_sample: 0;

    case SOX_ENCODING_ALAW:       return bits_per_sample == 8? 13: 0;
    case SOX_ENCODING_ULAW:       return bits_per_sample == 8? 14: 0;
    case SOX_ENCODING_DSD:        return bits_per_sample;

    case SOX_ENCODING_CL_ADPCM:   return bits_per_sample? 8: 0;
    case SOX_ENCODING_CL_ADPCM16: return bits_per_sample == 4? 13: 0;
    case SOX_ENCODING_MS_ADPCM:   return bits_per_sample == 4? 14: 0;
    case SOX_ENCODING_IMA_ADPCM:  return bits_per_sample == 4? 13: 0;
    case SOX_ENCODING_OKI_ADPCM:  return bits_per_sample == 4? 12: 0;
    case SOX_ENCODING_G721:       return bits_per_sample == 4? 12: 0;
    case SOX_ENCODING_G723:       return bits_per_sample == 3? 8:
                                         bits_per_sample == 5? 14: 0;
    case SOX_ENCODING_CVSD:       return bits_per_sample == 1? 16: 0;
    case SOX_ENCODING_DPCM:       return bits_per_sample; /* ? */

    case SOX_ENCODING_MP1:
    case SOX_ENCODING_MP2:
    case SOX_ENCODING_MP3:        return 16;
    /* MAD returns 28 bits and Twolame and LAME take floats (24-bit mantissa
     * + sign = 25) and sox_ng.c and sndfile.c know about this.
     * However, this determines the bit width written to WAV files when
     * decoding MP3 files, which Chris decided should be 16 to match
     * user expectations.  To keep the extra precision, give -b 24.
     */

    case SOX_ENCODING_GSM:
    case SOX_ENCODING_VORBIS:
    case SOX_ENCODING_AMR_WB:
    case SOX_ENCODING_AMR_NB:
    case SOX_ENCODING_LPC10:      return !bits_per_sample? 16: 0;

    case SOX_ENCODING_OPUS:       return 16;

    case SOX_ENCODING_WAVPACKF:
    case SOX_ENCODING_FLOAT:      return bits_per_sample == 32 ? 25: bits_per_sample == 64 ? 54: 0;
    case SOX_ENCODING_FLOAT_TEXT: return !bits_per_sample? 54: 0;

    case SOX_ENCODINGS:
    case SOX_ENCODING_UNKNOWN:    break;
  }
  return 0;
}

/* Sets every field, so that a caller's uninitialized structure (an
 * automatic variable) does not pass an indeterminate opposite_endian, which
 * byte-swaps a big-endian container such as DFF. */
void sox_init_encodinginfo(sox_encodinginfo_t * e)
{
  e->encoding = SOX_ENCODING_UNKNOWN;
  e->bits_per_sample = 0;
  e->reverse_bytes = sox_option_default;
  e->reverse_nibbles = sox_option_default;
  e->reverse_bits = sox_option_default;
  e->compression = HUGE_VAL;
  e->opposite_endian = sox_false;
}

/*--------------------------------- Comments ---------------------------------*/

size_t sox_num_comments(sox_comments_t comments)
{
  size_t result = 0;
  if (!comments)
    return 0;
  while (*comments++)
    ++result;
  return result;
}

void sox_append_comment(sox_comments_t * comments, char const * comment)
{
  size_t n = sox_num_comments(*comments);
  lsx_revalloc(*comments, n + 2);
  assert(comment);
  (*comments)[n++] = lsx_strdup(comment);
  (*comments)[n] = 0;
}

void sox_append_comments(sox_comments_t * comments, char const * comment)
{
  char const * end;
  if (comment) {
    while ((end = strchr(comment, '\n'))) {
      size_t len = end - comment;
      char * c;

      lsx_valloc(c, len + 1);

      strncpy(c, comment, len);
      c[len] = '\0';
      sox_append_comment(comments, c);
      comment += len + 1;
      free(c);
    }
    if (*comment)
      sox_append_comment(comments, comment);
  }
}

sox_comments_t sox_copy_comments(sox_comments_t comments)
{
  sox_comments_t result = 0;

  if (comments) while (*comments)
    sox_append_comment(&result, *comments++);
  return result;
}

void sox_delete_comments(sox_comments_t * comments)
{
  sox_comments_t p = *comments;

  if (p) while (*p)
    free(*p++);
  free(*comments);
  *comments = 0;
}

char * lsx_cat_comments(sox_comments_t comments)
{
  sox_comments_t p = comments;
  size_t len = 0;
  char * result;

  if (p) while (*p)
    len += strlen(*p++) + 1;

  lsx_vcalloc(result, len? len : 1);

  if ((p = comments) && *p) {
    strcpy(result, *p);
    while (*++p)
      strcat(strcat(result, "\n"), *p);
  }
  return result;
}

char const * sox_find_comment(sox_comments_t comments, char const * id)
{
  size_t len = strlen(id);

  if (comments) for (;*comments; ++comments)
    if (!strncasecmp(*comments, id, len) && (*comments)[len] == '=')
      return *comments + len + 1;
  return NULL;
}

static void set_endiannesses(sox_format_t * ft)
{
  if (ft->encoding.opposite_endian)
    ft->encoding.reverse_bytes = (ft->handler.flags & SOX_FILE_ENDIAN)?
      (!(ft->handler.flags & SOX_FILE_ENDBIG)) != MACHINE_IS_BIGENDIAN :
      (sox_option_t)sox_true;
  else if (ft->encoding.reverse_bytes == sox_option_default)
    ft->encoding.reverse_bytes = (ft->handler.flags & SOX_FILE_ENDIAN)?
      (!(ft->handler.flags & SOX_FILE_ENDBIG)) == MACHINE_IS_BIGENDIAN :
      (sox_option_t)sox_false;

  /* FIXME: Change reports to suitable warnings if trying
   * to override something that can't be overridden. */

  if (ft->handler.flags & SOX_FILE_ENDIAN) {
    if (ft->encoding.reverse_bytes == (sox_option_t)
        ((!(ft->handler.flags & SOX_FILE_ENDBIG)) != MACHINE_IS_BIGENDIAN))
      lsx_report("`%s': overriding file-type byte-order", ft->filename);
  } else if (ft->encoding.reverse_bytes == sox_option_yes)
    lsx_report("`%s': overriding machine byte-order", ft->filename);

  if (ft->encoding.reverse_bits == sox_option_default)
    ft->encoding.reverse_bits = !!(ft->handler.flags & SOX_FILE_BIT_REV);
  else if (ft->encoding.reverse_bits == !(ft->handler.flags & SOX_FILE_BIT_REV))
      lsx_report("`%s': overriding file-type bit-order", ft->filename);

  if (ft->encoding.reverse_nibbles == sox_option_default)
    ft->encoding.reverse_nibbles = !!(ft->handler.flags & SOX_FILE_NIB_REV);
  else
    if (ft->encoding.reverse_nibbles == !(ft->handler.flags & SOX_FILE_NIB_REV))
      lsx_report("`%s': overriding file-type nibble-order", ft->filename);
}

static sox_bool is_seekable(sox_format_t const * ft)
{
  int seekable;
  FILE *fp;

  assert(ft);
  if (!ft->fp)
    return sox_false;
  fp = (FILE*)ft->fp;
  seekable = !fseek(fp, 0, SEEK_CUR);

#if defined HAVE_POSIX_FADVISE && defined POSIX_FADV_SEQUENTIAL
  if (seekable) {
    struct stat st;
    int fd = fileno(fp);

    /* open_memstream()ed and fopenmem()ed files are seekable
     * but don't have a file descriptor */
    if (fd >= 0 && !fstat(fd, &st)) {
      /*
       * POSIX_FADV_NOREUSE can potentially be beneficial, too,
       * but is a no-op as of Linux 4.2.  Not sure about other kernels.
       */
      (void)posix_fadvise(fd, (off_t)0, st.st_size, POSIX_FADV_SEQUENTIAL);
    }
  }
#endif
  errno = 0; /* Clear expected failures */
  return seekable;
}

/* check that all settings have been given */
static int sox_checkformat(sox_format_t * ft)
{
  ft->sox_errno = SOX_SUCCESS;

  if (ft->signal.rate <= 0) {
    lsx_fail_errno(ft, SOX_EFMT, "sample rate is zero or negative");
    return SOX_EOF;
  }
  if (!ft->signal.precision) {
    lsx_fail_errno(ft,SOX_EFMT,"data encoding or sample size was not specified");
    return SOX_EOF;
  }
  return SOX_SUCCESS;
}

static sox_bool is_url(char const * text)
{
  return !(
      strncasecmp(text, "http:" , (size_t)5) &&
      strncasecmp(text, "https:", (size_t)6) &&
      strncasecmp(text, "ftp:"  , (size_t)4));
}

static int xfclose(FILE * file, lsx_io_type io_type)
{
  return lsx_close_pipe_or_file(file, io_type == lsx_io_pipe);
}

/* A decoder can stop at the end of its audio payload while the transport
 * still contains perfectly valid container metadata. Never close our end of
 * a downloader pipe early and then construe the SIGPIPE we caused as an HTTP
 * failure. The downloader's success is established only at true pipe EOF.
 *
 * On POSIX use nonblocking stdio reads and a select-based deadline. Besides
 * bounding idle servers, the overall deadline prevents infinite/live streams
 * from holding final output publication forever after finite audio ends.
 * In unsupported CRT pipe configurations, EOF is still mandatory but a
 * platform-provided read may block; this requires host-specific qualification.
 */
static int drain_child_reader(sox_format_t *ft)
{
  FILE *stream = (FILE *)ft->fp;
  char discard[32768];
  time_t started = time(NULL), progressed = started;
#if HAVE_SYS_SELECT_H && HAVE_FCNTL_H && HAVE_UNISTD_H && !defined(_WIN32)
  int fd = fileno(stream);
  int original_flags = fd >= 0 ? fcntl(fd, F_GETFL) : -1;
  if (fd < 0 || fd >= FD_SETSIZE || original_flags < 0 ||
      fcntl(fd, F_SETFL, original_flags | O_NONBLOCK) < 0) {
    lsx_fail("cannot safely drain URL transport `%s': %s",
             ft->filename, strerror(errno));
    return SOX_EOF;
  }
#endif
  for (;;) {
    size_t n;
    int read_errno;
    time_t now = time(NULL);
    /* Check on every iteration, including a busy producer that never stalls. */
    if (now != (time_t)-1 && started != (time_t)-1 &&
        difftime(now, started) >= 120.) {
      lsx_fail("URL transport did not reach EOF within 120 seconds: `%s'", ft->filename);
      break;
    }
    errno = 0;
    n = fread(discard, 1, sizeof(discard), stream);
    read_errno = errno;
    if (n) progressed = now;
    if (feof(stream)) {
#if HAVE_SYS_SELECT_H && HAVE_FCNTL_H && HAVE_UNISTD_H && !defined(_WIN32)
      (void)fcntl(fd, F_SETFL, original_flags);
#endif
      return SOX_SUCCESS;
    }
    if (ferror(stream)) {
#if HAVE_SYS_SELECT_H && HAVE_FCNTL_H && HAVE_UNISTD_H && !defined(_WIN32)
      if (read_errno == EINTR || read_errno == EAGAIN ||
          read_errno == EWOULDBLOCK) {
        fd_set readfds;
        struct timeval wait_time;
        int ready;
        clearerr(stream);
        now = time(NULL);
        if (now != (time_t)-1 && progressed != (time_t)-1 &&
            difftime(now, progressed) >= 30.) {
          lsx_fail("URL transport stalled before EOF: `%s'", ft->filename);
          break;
        }
        FD_ZERO(&readfds);
        FD_SET(fd, &readfds);
        wait_time.tv_sec = 1;
        wait_time.tv_usec = 0;
        ready = select(fd + 1, &readfds, NULL, NULL, &wait_time);
        if (ready < 0 && errno != EINTR) {
          lsx_fail("URL transport wait failed: `%s': %s", ft->filename, strerror(errno));
          break;
        }
        continue;
      }
#endif
      lsx_fail("URL transport read failed before EOF: `%s': %s",
               ft->filename, strerror(read_errno ? read_errno : EIO));
      break;
    }
    if (!n) {
      lsx_fail("URL transport yielded neither data nor EOF: `%s'", ft->filename);
      break;
    }
  }
#if HAVE_SYS_SELECT_H && HAVE_FCNTL_H && HAVE_UNISTD_H && !defined(_WIN32)
  (void)fcntl(fd, F_SETFL, original_flags);
#endif
  return SOX_EOF;
}

/* Complete externally launched input streams before the CLI can announce a
 * successful output or publish a completed DSD receipt. Keep format metadata
 * alive for reporting; the ordinary sox_close() will release it afterwards.
 * stopread must run exactly once, and before the underlying stream closes. */
int lsx_finalize_child_read(sox_format_t *ft)
{
  int result = SOX_SUCCESS;
  if (!ft || ft->mode != 'r' || !lsx_is_child_pipe((FILE *)ft->fp))
    return SOX_SUCCESS;
  if (ft->handler.stopread) {
    result = (*ft->handler.stopread)(ft);
    ft->handler.stopread = NULL;
  }
  /* A successful finite audio decode does not imply the download is at EOF.
   * stopread can finalize a decoder but does not consume later RIFF chunks.
   * If draining fails, terminate the owned child before the blocking reap. */
  if (result == SOX_SUCCESS && drain_child_reader(ft) != SOX_SUCCESS)
    result = SOX_EOF;
  if (result != SOX_SUCCESS)
    lsx_abort_child_pipe((FILE *)ft->fp);
  if (ft->fp && xfclose((FILE *)ft->fp, ft->io_type) != 0) {
    lsx_fail("input downloader or decoder did not complete successfully: `%s'", ft->filename);
    result = SOX_EOF;
  }
  ft->fp = NULL;
  return result;
}

#if HAVE_POPEN
static void incr_pipe_size(FILE *f)
{
/*
 * Linux 2.6.35 and later has the ability to expand the pipe buffer
 * Try to get it as big as possible to avoid stalls when SoX itself
 * is using big buffers
 */
#ifdef F_SETPIPE_SZ
  static long max_pipe_size;

  /* read the maximum size of the pipe the first time this is called */
  if (max_pipe_size == 0) {
    const char path[] = "/proc/sys/fs/pipe-max-size";
    int fd = open(path, O_RDONLY);

    max_pipe_size = -1;
    if (fd >= 0) {
      char buf[80];
      ssize_t r = read(fd, buf, sizeof(buf));

      if (r > 0) {
        buf[r] = 0;
        max_pipe_size = strtol(buf, NULL, 10);

        /* guard against obviously wrong values on messed up systems */
        if (max_pipe_size <= PIPE_BUF || max_pipe_size > INT_MAX)
          max_pipe_size = -1;
      }
      close(fd);
    }
  }

  if (max_pipe_size > PIPE_BUF) {
    int fd = fileno(f);

    if (fcntl(fd, F_SETPIPE_SZ, max_pipe_size) >= 0)
      lsx_debug("got pipe %ld bytes\n", max_pipe_size);
    else
      lsx_warn("couldn't set pipe size to %ld bytes: %s\n",
               max_pipe_size, strerror(errno));
  }
#else
  /* do nothing for platforms without F_SETPIPE_SZ */
  (void) f;
#endif
}
#endif /* HAVE_POPEN */

#ifndef POPEN_MODE
# ifdef _WIN32
#  define POPEN_MODE "rb"
# else
#  define POPEN_MODE "r"
# endif
#endif

static FILE * open_url(char const * identifier)
{
#if !HAVE_POPEN
    lsx_fail("this build of SoX cannot open URLs");
    (void) identifier;
    return NULL;
#else
    FILE *f;	/* The file descriptor to read from the pipe */
    static const char * const command_args[][7] = {
    /* Try wget before wget2 as it's more likely to be installed
     * unless configured --with-curl
     */
# if USING_CURL
        { "curl",  "-f", "--no-cert-status", "-s", "-o", "-", NULL },
        { "wget",  "--no-check-certificate", "-q", "-O", "-", NULL },
        { "wget2", "--no-check-certificate", "-q", "-O", "-", NULL },
# else
        { "wget",  "--no-check-certificate", "-q", "-O", "-", NULL },
        { "wget2", "--no-check-certificate", "-q", "-O", "-", NULL },
        { "curl",  "-f", "--no-cert-status", "-s", "-o", "-", NULL },
# endif
    };
    static const char shutup[] =
# ifdef _WIN32
        "> NUL";
# else
        "> /dev/null 2>&1"; /* 2>&1 prevents "sh:  1: wget: not found." */
# endif
    char * command_argv[8];
    unsigned i, j;

    /* See which of wget, wget2 and curl are installed
     *
     * You must send, at least, wget's output into the null device
     * because its --version text is >1024 bytes and the pipe breaks
     * making it look like wget is not installed.
     */
    for (i = 0; i < sizeof(command_args) / sizeof(*command_args); i++) {
        char tryit[36]; /* >= 5 + 1 + 9 + 1 + 16 + 1 == 33 */
        sprintf(tryit, "%s --version %s", command_args[i][0], shutup);
        f = popen(tryit, POPEN_MODE);
        if (f && pclose(f) == 0)
	   break;
    }
    if (i == sizeof(command_args) / sizeof(*command_args)) {
        lsx_fail("to read URLs, please install wget, wget2 or curl");
	return NULL;
    }

    for (j = 0; command_args[i][j]; ++j)
      command_argv[j] = (char *)command_args[i][j];
    command_argv[j++] = (char *)identifier;
    command_argv[j] = NULL;
    f = lsx_popen(command_argv, 'r', (int)(j - 1));
    if (f == NULL) {
        lsx_fail("cannot execute URL downloader `%s'", command_args[i][0]);
        return f;
    }

    incr_pipe_size(f);

    /* To detect failure and report why, instead of saying
     * sox_ng FAIL formats: can't determine type of file URL `http://bla',
     * try to read one byte.
     */
    {
        int c;

        if ((c = getc(f)) != EOF) {
            (void) ungetc(c, f);
            return f;
        }
    }

    /* We got EOF immediately so either it's a zero-length file
     * or something went wrong. */
    {
        int status = lsx_close_pipe_or_file(f, 0);
        char const *s;

#ifdef WIFEXITED
        if (status != -1 && WIFEXITED(status))
          status = WEXITSTATUS(status);
        else if (status != -1)
          status = 128; /* signalled or otherwise unsuccessful */
#endif
	if (status == 0) {
	    /* Nothing went wrong. It's a zero-length file. */
	    s = "Zero length file";
        } else if (status == -1) {
	    /* Something went very wrong */
	    s = strerror(errno);
	} else if (strncmp(command_args[i][0], "wget", 4) == 0) switch (status) {
	/* Decode the exit status into a meaning */
	case 1: s = "Generic error code"; break;
	case 2: s = "Parse error of command line/.wgetrc/.netrc"; break;
	case 3: s = "File I/O error"; break;
	case 4: s = "Network failure"; break;
	case 5: s = "SSL verification failure"; break;
	case 6: s = "Username/password authentication failure"; break;
	case 7: s = "Protocol errors"; break;
	case 8: s = "Server issued an error response"; break;
	default: s = "Unrecognized exit code from wget"; break;
	} else if (strncmp(command_args[i][0], "curl", 4) == 0) switch (status) {
	case 1: s = "Unsupported protocol"; break;
	case 2: s = "Failed to initialize."; break;
	case 3: s = "URL malformed"; break;
	case 4: s = "Feature was not enabled at build-time"; break;
	case 5: s = "Could not resolve proxy"; break;
	case 6: s = "Could not resolve host"; break;
	case 7: s = "Failed to connect to host"; break;
	case 8: s = "Weird server reply"; break;
	case 9: s = "FTP access denied"; break;
	case 10: s = "FTP accept failed"; break;
	case 11: s = "FTP weird PASS reply"; break;
	case 12: s = "FTP timeout"; break;
	case 13: s = "FTP weird PASV reply"; break;
	case 14: s = "FTP weird 227 format"; break;
	case 15: s = "FTP cannot use host"; break;
	case 16: s = "HTTP/2 error"; break;
	case 17: s = "FTP could not set binary"; break;
	case 18: s = "Partial file"; break;
	case 19: s = "FTP RETR failed."; break;
	case 21: s = "FTP quote error"; break;
	case 22: s = "HTTP page not retrieved"; break;
	case 23: s = "Write error"; break;
	case 25: s = "FTP could not STOR file"; break;
	case 26: s = "Read error"; break;
	case 27: s = "Out of memory"; break;
	case 28: s = "Operation timeout"; break;
	case 30: s = "FTP PORT failed"; break;
	case 31: s = "FTP could not use REST"; break;
	case 33: s = "HTTP range error"; break;
	case 34: s = "HTTP post error"; break;
	case 35: s = "SSL connect error"; break;
	case 36: s = "Bad download resume"; break;
	case 37: s = "FILE could not read file"; break;
	case 38: s = "LDAP cannot bind"; break;
	case 39: s = "LDAP search failed"; break;
	case 41: s = "Function not found"; break;
	case 42: s = "Aborted by callback"; break;
	case 43: s = "Internal error"; break;
	case 45: s = "Interface error"; break;
	case 47: s = "Too many redirects"; break;
	case 48: s = "Unknown libcurl option"; break;
	case 49: s = "Malformed telnet option"; break;
	case 52: s = "Server did not reply"; break;
	case 53: s = "SSL crypto engine not found"; break;
	case 54: s = "Cannot set SSL crypto engine as default"; break;
	case 55: s = "Failed sending network data"; break;
	case 56: s = "Failure receiving network data"; break;
	case 58: s = "Problem with local certificate"; break;
	case 59: s = "Could not use specified SSL cipher"; break;
	case 60: s = "Peer certificate cannot be authenticated"; break;
	case 61: s = "Unrecognized transfer encoding"; break;
	case 63: s = "Maximum file size exceeded"; break;
	case 64: s = "FTP SSL level failed"; break;
	case 65: s = "Rewind failed"; break;
	case 66: s = "Failed to initialize SSL Engine"; break;
	case 67: s = "Failed to log in"; break;
	case 68: s = "File not found on TFTP server"; break;
	case 69: s = "Permission problem on TFTP server"; break;
	case 70: s = "Out of disk space on TFTP server"; break;
	case 71: s = "Illegal TFTP operation"; break;
	case 72: s = "Unknown TFTP transfer ID"; break;
	case 73: s = "File already exists"; break;
	case 74: s = "No such user"; break;
	case 77: s = "Problem reading the SSL CA cert"; break;
	case 78: s = "The resource referenced in the URL does not exist."; break;
	case 79: s = "Unspecified error in SSH session"; break;
	case 80: s = "Failed to shut down the SSL connection"; break;
	case 82: s = "Could not load CRL file"; break;
	case 83: s = "Issuer check failed"; break;
	case 84: s = "The FTP PRET command failed"; break;
	case 85: s = "RTSP CSeq numbers mismatch"; break;
	case 86: s = "RTSP Session Identifiers mismatch"; break;
	case 87: s = "Unable to parse FTP file list"; break;
	case 88: s = "FTP chunk callback reported error"; break;
	case 89: s = "No connection available"; break;
	case 90: s = "SSL public key does not matched pinned public key"; break;
	case 91: s = "Invalid SSL certificate status"; break;
	case 92: s = "Stream error in HTTP/2 framing layer"; break;
	case 93: s = "API function called from inside a callback"; break;
	case 94: s = "Authentication function returned an error"; break;
	case 95: s = "Problem in HTTP/3 layer"; break;
	case 96: s = "QUIC connection error"; break;
	default: s = "Unrecognized exit code from curl"; break;
	} else s = "URL fetch failed";

	/* And report the failure*/
	lsx_fail("%s", s);
	return NULL;
    }
#endif
}

static FILE * xfopen(char const * identifier, char const * mode, lsx_io_type * io_type)
{
  FILE * f = NULL;

  if (*identifier == '|') {
    *io_type = lsx_io_pipe;
#if HAVE_POPEN
    f = popen(identifier + 1, POPEN_MODE);
    if (f) {
      incr_pipe_size(f);
    }
#else
    lsx_fail("this build of SoX cannot open pipes");
#endif
  } else if (is_url(identifier)) {
      *io_type = lsx_io_url;
      f = open_url(identifier);
  } else {
      *io_type = lsx_io_file;
      f = lsx_fopen(identifier, mode);
  }
  return f;
}

/* The public format handle has ordinary malloc ownership (including third
 * party format handlers). Charge the requested handle, metadata and stdio
 * buffer before acquisition, conservatively retaining these charges until
 * CLI exit. Do not change library ownership or the ordinary PCM path. */
static int format_claim(uint64_t bytes)
{
  return !lsx_dsd_memory_active() || lsx_dsd_memory_claim(bytes);
}
static int format_claim_metadata(const char *path,const char *type,size_t priv)
{
  return format_claim(strlen(path)+UINT64_C(1)) &&
      format_claim(strlen(type)+UINT64_C(1)) && format_claim(priv);
}
static int format_claim_stream(size_t bytes)
{
  return format_claim(bytes>BUFSIZ?bytes:BUFSIZ);
}

static sox_format_t * open_read(
    char               const * path,
    void                     * buffer UNUSED,
    size_t                     buffer_size UNUSED,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype,
    bool native_wav_rf64_table)
{
  sox_format_t * ft;
  sox_format_handler_t const * handler;
  /* Decode lsx_io_type values to strings for error reporting */
  char const * const io_types[] = {"file", "pipe", "URL"};
  char const * type = "";
  size_t   input_bufsiz = sox_globals.input_bufsiz?
      sox_globals.input_bufsiz : sox_globals.bufsiz;
  if (!format_claim(sizeof(*ft))) return NULL;
  ft=lsx_calloc(1,sizeof(*ft));
  ft->pending_count = 0;

  if (filetype) {
    if (!(handler = sox_find_format(filetype, sox_false))) {
      lsx_fail("no handler for given file type `%s'", filetype);
      goto error;
    }
    ft->handler = *handler;
  }

  if (!(ft->handler.flags & SOX_FILE_NOSTDIO)) {
    if (!format_claim_stream(input_bufsiz)) goto error;
    if (!strcmp(path, "-")) { /* Use stdin if the filename is "-" */
      if (sox_globals.stdin_in_use_by) {
        lsx_fail("`-' (stdin) already in use by `%s'", sox_globals.stdin_in_use_by);
        goto error;
      }
      sox_globals.stdin_in_use_by = "audio input";
      SET_BINARY_MODE(stdin);
      ft->fp = stdin;
    }
    else {
      ft->fp =
#ifdef HAVE_FMEMOPEN
        buffer? fmemopen(buffer, buffer_size, "rb") :
#endif
        xfopen(path, "rb", &ft->io_type);
      type = io_types[ft->io_type];
      if (ft->fp == NULL) {
        /* Pipe and URL openers will already have emitted an error message */
        if (ft->io_type == lsx_io_file)
          lsx_fail("can't open input file `%s': %s", path, strerror(errno));
        goto error;
      }
    }
    if (setvbuf (ft->fp, NULL, _IOFBF, sizeof(char) * input_bufsiz)) {
      lsx_fail("can't set read buffer");
      goto error;
    }
    ft->seekable = is_seekable(ft);
  }

  if (!filetype) {
    /* The stack probe is bounded; a nonseekable stream additionally keeps
     * at most this many bytes to replay the header to the chosen handler. */
    if (!ft->seekable && !format_claim(AUTO_DETECT_SIZE)) goto error;
    filetype = auto_detect_format(ft, lsx_find_file_extension(path));

    if (filetype) {
      lsx_report("detected file format type `%s'", filetype);
      if (!(handler = sox_find_format(filetype, sox_false))) {
        lsx_fail("no handler for detected file type `%s'", filetype);
        goto error;
      }
    }
    else {
      if (ft->io_type == lsx_io_pipe) {
        filetype = "sox"; /* With successful pipe rewind, this isn't useful */
        lsx_report("assuming input pipe `%s' has file-type `sox'", path);
      }
      else if (!(filetype = lsx_find_file_extension(path))) {
        lsx_fail("can't determine type of %s `%s'", type, path);
        goto error;
      }
      if (!(handler = sox_find_format(filetype, sox_true))) {
        lsx_fail("no handler for file extension `%s'", filetype);
        goto error;
      }
    }
    ft->handler = *handler;
    if (ft->handler.flags & SOX_FILE_NOSTDIO) {
      xfclose(ft->fp, ft->io_type);
      ft->fp = NULL;
    }
  }
  if (!ft->handler.startread && !ft->handler.read) {
    lsx_fail("file type `%s' isn't readable", filetype);
    goto error;
  }

  /* Mark this single opened handler, never the global registry or ordinary
   * reader. The WAV parser uses the flag only for native ds64 table sizes. */
  if (native_wav_rf64_table) {
    const sox_format_handler_t *wav = lsx_wav_format_fn();
    if (ft->handler.startread != wav->startread ||
        ft->handler.priv_size != wav->priv_size) {
      lsx_fail("native RF64 table mode requires the WAV handler");
      goto error;
    }
    ft->handler.flags |= LSX_WAV_NATIVE_RF64_TABLE;
  }
  if (!format_claim_metadata(path,filetype,ft->handler.priv_size) ||
      !lsx_dsd_codec_admit(&ft->handler,NULL,1)) goto error;
  ft->mode = 'r';
  ft->filetype = lsx_strdup(filetype);
  ft->filename = lsx_strdup(path);
  if (signal)
    ft->signal = *signal;

  if (encoding)
    ft->encoding = *encoding;
  else sox_init_encodinginfo(&ft->encoding);
  set_endiannesses(ft);

  if ((ft->handler.flags & SOX_FILE_DEVICE) && !(ft->handler.flags & SOX_FILE_PHONY))
    lsx_set_signal_defaults(ft);

  ft->priv = lsx_calloc(1, ft->handler.priv_size);
  /* Read and write starters can change their formats. */
  if (ft->handler.startread && (*ft->handler.startread)(ft) != SOX_SUCCESS) {
    lsx_fail("can't open input %s `%s': %s", type, ft->filename, ft->sox_errstr);
    goto error;
  }

  /* Fill in some defaults: */
  if (sox_precision(ft->encoding.encoding, ft->encoding.bits_per_sample))
    ft->signal.precision = sox_precision(ft->encoding.encoding, ft->encoding.bits_per_sample);
  if (!(ft->handler.flags & SOX_FILE_PHONY) && !ft->signal.channels)
    ft->signal.channels = 1;

  if (sox_checkformat(ft) != SOX_SUCCESS) {
    lsx_fail("bad input format for %s `%s': %s", type, ft->filename, ft->sox_errstr);
    goto error;
  }

  if (signal) {
    if (signal->rate && signal->rate != ft->signal.rate)
      lsx_warn("can't set sample rate %g; using %g", signal->rate, ft->signal.rate);
    if (signal->channels && signal->channels != ft->signal.channels)
      lsx_warn("can't set %u channels; using %u", signal->channels, ft->signal.channels);
  }
  return ft;

error:
  if (ft->fp && ft->fp != stdin)
    xfclose(ft->fp, ft->io_type);
  {
    lsx_dsd_layout_state_t *state = lsx_dsd_layout_state(ft);
    if (state) sox_dsd_layout_free(state->layout);
  }
  free(ft->priv);
  free(ft->filename);
  free(ft->filetype);
  sox_delete_comments(&ft->oob.comments);
  free(ft);
  return NULL;
}

sox_format_t * sox_open_read(
    char               const * path,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype)
{
  return open_read(path, NULL, (size_t)0, signal, encoding, filetype, false);
}

sox_format_t *lsx_pcm_f64_wav_open_read(const char *path,
    const sox_signalinfo_t *signal)
{
  return open_read(path, NULL, (size_t)0, signal, NULL, "wav", true);
}

sox_format_t * sox_open_mem_read(
    void                     * buffer,
    size_t                     buffer_size,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype)
{
  if (!buffer || !buffer_size) return NULL;
  return open_read("", buffer, buffer_size, signal,encoding,filetype, false);
}

sox_bool sox_format_supports_encoding(
    char               const * path,
    char               const * filetype,
    sox_encodinginfo_t const * encoding)
{
  #define enc_arg(T) (T)handler->write_formats[i++]
  sox_bool is_file_extension = filetype == NULL;
  sox_format_handler_t const * handler;
  unsigned i = 0, s;
  sox_encoding_t e;

  assert(path || filetype);
  assert(encoding);
  if (!filetype)
    filetype = lsx_find_file_extension(path);

  if (!filetype || !(handler = sox_find_format(filetype, is_file_extension)) ||
      !handler->write_formats)
    return sox_false;
  while ((e = enc_arg(sox_encoding_t))) {
    if (e == encoding->encoding) {
      sox_bool has_bits;
      for (has_bits = sox_false; (s = enc_arg(unsigned)); has_bits = sox_true)
        if (s == encoding->bits_per_sample)
          return sox_true;
      if (!has_bits && !encoding->bits_per_sample)
        return sox_true;
      break;
    }
    while (enc_arg(unsigned));
  }
  return sox_false;
  #undef enc_arg
}

static sox_bool handler_lists(const sox_format_handler_t * handler,
    sox_encoding_t encoding, unsigned bits)
{
  unsigned const * e = handler->write_formats;
  if (!e) return sox_false;
  while (*e) {
    sox_bool same = *e++ == (unsigned)encoding;
    if (same && !bits) return sox_true;
    while (*e) if (*e++ == bits && same) return sox_true;
    ++e;
  }
  return sox_false;
}

void lsx_encoding_map_float(const sox_format_handler_t * handler,
    sox_encodinginfo_t * encoding)
{
  if (encoding->encoding == SOX_ENCODING_FLOAT &&
      (!encoding->bits_per_sample || encoding->bits_per_sample == 32) &&
      !handler_lists(handler, SOX_ENCODING_FLOAT, 0) &&
      handler_lists(handler, SOX_ENCODING_WAVPACKF, 32)) {
    encoding->encoding = SOX_ENCODING_WAVPACKF;
    encoding->bits_per_sample = 32;
  }
}

const char * lsx_encoding_issue(const sox_format_handler_t * handler,
    const sox_encodinginfo_t * encoding)
{
  if (encoding && encoding->bits_per_sample == 32 &&
      handler_lists(handler, SOX_ENCODING_FLAC, 24) &&
      !handler_lists(handler, SOX_ENCODING_FLAC, 32))
    return "32-bit FLAC needs libFLAC 1.4.0 or later; this build's libFLAC "
        "encodes at most 24 bits";
  return NULL;
}

static void set_output_format(sox_format_t * ft)
{
  sox_encoding_t e = SOX_ENCODING_UNKNOWN;
  unsigned i, s;
  unsigned const * encodings = ft->handler.write_formats;
#define enc_arg(T) (T)encodings[i++]
/* 32-bit FLAC is written only on request: many players do not read it. */
#define on_request(e, s) ((e) == SOX_ENCODING_FLAC && (s) == 32)

  lsx_encoding_map_float(&ft->handler, &ft->encoding);
  if (ft->handler.write_rates){
    if (!ft->signal.rate)
      ft->signal.rate = ft->handler.write_rates[0];
    else {
      sox_rate_t r;
      i = 0;
      while ((r = ft->handler.write_rates[i++])) {
        if (r == ft->signal.rate)
          break;
      }
      if (r != ft->signal.rate) {
        sox_rate_t given = ft->signal.rate, max = 0;
        ft->signal.rate = HUGE_VAL;
        i = 0;
        while ((r = ft->handler.write_rates[i++])) {
          if (r > given && r < ft->signal.rate)
            ft->signal.rate = r;
          else max = max(r, max);
        }
        if (ft->signal.rate == HUGE_VAL)
          ft->signal.rate = max;
        lsx_warn("%s can't encode at %gHz; using %gHz", ft->handler.names[0], given, ft->signal.rate);
      }
    }
  }
  else if (!ft->signal.rate)
    ft->signal.rate = SOX_DEFAULT_RATE;

  if (ft->handler.flags & SOX_FILE_CHANS) {
    unsigned wanted = ft->signal.channels; /* to see if we changed it */

    switch (ft->signal.channels) {
    case 1:
      if (!(ft->handler.flags & SOX_FILE_MONO))
        ft->signal.channels = (ft->handler.flags & SOX_FILE_STEREO)? 2 : 4;
      break;
    case 2:
      if (!(ft->handler.flags & SOX_FILE_STEREO))
        ft->signal.channels = (ft->handler.flags & SOX_FILE_QUAD)? 4 : 1;
      break;
    case 4:
      if (!(ft->handler.flags & SOX_FILE_QUAD))
        ft->signal.channels = (ft->handler.flags & SOX_FILE_STEREO)? 2 : 1;
      break;
    default:
      /* For 3-channel and >4-channel, convert to the best supported one */
      if (ft->handler.flags & SOX_FILE_QUAD)
        ft->signal.channels = 4;
      else if (ft->handler.flags & SOX_FILE_STEREO)
        ft->signal.channels = 2;
      else if (ft->handler.flags & SOX_FILE_MONO)
        ft->signal.channels = 1;
    }
    if (ft->signal.channels != wanted)
      lsx_warn("%s can't encode %u channel%s; setting to %u",
                ft->handler.names[0], wanted, wanted > 1 ? "s" : "",
                ft->signal.channels);
  } else {
    ft->signal.channels = max(ft->signal.channels, 1);
  }

  if (!encodings)
    return;
  /* If an encoding has been given, check if it supported by this handler */
  if (ft->encoding.encoding) {
    i = 0;
    while ((e = enc_arg(sox_encoding_t))) {
      if (e == ft->encoding.encoding)
        break;
      while (enc_arg(unsigned));
    }
    if (e != ft->encoding.encoding) {
      lsx_warn("%s can't encode %s", ft->handler.names[0], sox_encodings_info[ft->encoding.encoding].desc);
      ft->encoding.encoding = 0;
    }
    else {
      unsigned max_p = 0;
      unsigned max_p_s = 0;
      unsigned given_size = 0;
      sox_bool found = sox_false;
      if (ft->encoding.bits_per_sample)
        given_size = ft->encoding.bits_per_sample;
      ft->encoding.bits_per_sample = 65;
      while ((s = enc_arg(unsigned))) {
        if (s == given_size)
          found = sox_true;
        if (on_request(e, s)) continue;
        if (sox_precision(e, s) >= ft->signal.precision) {
          if (s < ft->encoding.bits_per_sample)
            ft->encoding.bits_per_sample = s;
        }
        else if (sox_precision(e, s) > max_p) {
          max_p = sox_precision(e, s);
          max_p_s = s;
        }
      }
      if (ft->encoding.bits_per_sample == 65)
        ft->encoding.bits_per_sample = max_p_s;
      if (given_size) {
        if (found)
          ft->encoding.bits_per_sample = given_size;
        else lsx_warn("%s can't encode %s to %u-bit", ft->handler.names[0], sox_encodings_info[ft->encoding.encoding].desc, given_size);
      }
    }
  }

  /* If a size has been given, check if it supported by this handler */
  if (!ft->encoding.encoding && ft->encoding.bits_per_sample) {
    i = 0;
    s= 0;
    while (s != ft->encoding.bits_per_sample && (e = enc_arg(sox_encoding_t)))
      while ((s = enc_arg(unsigned)) && s != ft->encoding.bits_per_sample);
    if (s != ft->encoding.bits_per_sample) {
      lsx_warn("%s can't encode to %u-bit", ft->handler.names[0], ft->encoding.bits_per_sample);
      ft->encoding.bits_per_sample = 0;
    }
    else ft->encoding.encoding = e;
  }

  /* Find the smallest lossless encoding with precision >= signal.precision */
  if (!ft->encoding.encoding) {
    ft->encoding.bits_per_sample = 65;
    i = 0;
    while ((e = enc_arg(sox_encoding_t)))
      while ((s = enc_arg(unsigned)))
        if (!on_request(e, s) && !(sox_encodings_info[e].flags & (sox_encodings_lossy1 | sox_encodings_lossy2)) &&
            sox_precision(e, s) >= ft->signal.precision && s < ft->encoding.bits_per_sample) {
          ft->encoding.encoding = e;
          ft->encoding.bits_per_sample = s;
        }
  }

  /* Find the smallest lossy encoding with precision >= signal precision,
   * or, if none such, the highest precision encoding */
  if (!ft->encoding.encoding) {
    unsigned max_p = 0;
    sox_encoding_t max_p_e = 0;
    unsigned max_p_s = 0;
    i = 0;
    while ((e = enc_arg(sox_encoding_t)))
      do {
        s = enc_arg(unsigned);
        if (on_request(e, s)) continue;
        if (sox_precision(e, s) >= ft->signal.precision) {
          if (s < ft->encoding.bits_per_sample) {
            ft->encoding.encoding = e;
            ft->encoding.bits_per_sample = s;
          }
        }
        else if (sox_precision(e, s) > max_p) {
          max_p = sox_precision(e, s);
          max_p_e = e;
          max_p_s = s;
        }
      } while (s);
    if (!ft->encoding.encoding) {
      ft->encoding.encoding = max_p_e;
      ft->encoding.bits_per_sample = max_p_s;
    }
  }
  ft->signal.precision = sox_precision(ft->encoding.encoding, ft->encoding.bits_per_sample);
  #undef enc_arg
  #undef on_request
}

/* Share the one real output negotiator with Phase 05A preflight.  It uses
 * the selected handler's advertised formats/fallback rules on stack-only
 * metadata, without opening, creating or truncating a pathname. */
bool lsx_pcm_f64_resolve_output(const sox_format_handler_t *handler,
    const char *filename, sox_signalinfo_t *signal,
    sox_encodinginfo_t *encoding)
{
  sox_format_t ft = {0};
  if (!handler || !signal || !encoding) return false;
  ft.handler = *handler;
  ft.filename = (char *)filename;
  ft.signal = *signal;
  ft.encoding = *encoding;
  set_endiannesses(&ft);
  set_output_format(&ft);
  /* CVSD/DVMS startwrite selects its 16/32 kbit/s stream rate from the
   * incoming rate, then changes the PCM endpoint to 8 kHz.  Model only
   * that final endpoint here, on the local metadata copy.  The live writer
   * must continue receiving its negotiated incoming rate for bitstream
   * compatibility.  This is not the similarly named CVU writer. */
  if (ft.handler.startwrite == lsx_cvsdstartwrite ||
      ft.handler.startwrite == lsx_dvmsstartwrite)
    ft.signal.rate = 8000;
  *signal = ft.signal;
  *encoding = ft.encoding;
  return true;
}

sox_format_handler_t const * sox_write_handler(
    char               const * path,
    char               const * filetype,
    char               const * * filetype1)
{
  sox_format_handler_t const * handler;
  if (filetype) {
    if (!(handler = sox_find_format(filetype, sox_false))) {
      if (filetype1)
        lsx_fail("no handler for given file type `%s'", filetype);
      return NULL;
    }
  }
  else if (path) {
    if (!(filetype = lsx_find_file_extension(path))) {
      if (filetype1)
        lsx_fail("can't determine type of `%s'", path);
      return NULL;
    }
    if (!(handler = sox_find_format(filetype, sox_true))) {
      if (filetype1)
        lsx_fail("no handler for file extension `%s'", filetype);
      return NULL;
    }
  }
  else return NULL;
  if (!handler->startwrite && !handler->write) {
    if (filetype1)
      lsx_fail("file type `%s' isn't writable", filetype);
    return NULL;
  }
  if (filetype1)
    *filetype1 = filetype;
  return handler;
}

/* The legacy writer must acquire these same accounted object, path/type,
 * handler and stdio charges before touching the stream. Layout validation
 * and DSF/DFF starter storage are also checked allocations. Retain their
 * combined requested bytes during graph construction. The CLI releases the
 * temporary hold immediately before passing the same metadata to open_write.
 * File extents are accounted separately by the disk/memory-file ledger. */
int lsx_dsd_writer_start_hold(const sox_format_t *ft,
    const sox_dsd_layout_t *layout,uint64_t *held)
{
  uint64_t before=lsx_dsd_memory_used();
  size_t n;
  int ok=0;
  *held=0;
  if (!format_claim(sizeof(*ft)) ||
      !format_claim_metadata(ft->filename,ft->filetype,ft->handler.priv_size) ||
      !lsx_dsd_codec_admit(&ft->handler,&ft->signal,0) ||
      (!(ft->handler.flags&SOX_FILE_NOSTDIO) &&
       !format_claim_stream(sox_globals.bufsiz))) goto done;
  if (layout) {
    n=lsx_dsd_alloc_charge(sizeof(*layout)+(size_t)layout->channels*sizeof(layout->channel[0]));
    if (!n || !format_claim(n)) goto done;
    if ((!strcmp(ft->handler.names[0],"wav") || !strcmp(ft->handler.names[0],"w64"))) {
      n=lsx_dsd_alloc_charge((size_t)layout->channels*sizeof(unsigned));
      if (!n || !format_claim(n)) goto done;
    }
  }
  if (!strcmp(ft->handler.names[0],"dsf")) {
    if (ft->signal.channels>SIZE_MAX/LSX_DSD_DSF_BLOCK_BYTES) goto done;
    n=lsx_dsd_alloc_charge((size_t)ft->signal.channels*LSX_DSD_DSF_BLOCK_BYTES);
    if (!n || !format_claim(n)) goto done;
  } else if (!strcmp(ft->handler.names[0],"dff")) {
    n=lsx_dsd_alloc_charge(ft->signal.channels);
    if (!n || !format_claim(n)) goto done;
  }
  ok=1;
done:
  *held=lsx_dsd_memory_used()-before;
  if (!ok) {lsx_dsd_memory_release(*held);*held=0;}
  return ok;
}

static sox_format_t * open_write(
    char               const * path,
    void                     * buffer UNUSED,
    size_t                     buffer_size UNUSED,
    char                     * * buffer_ptr UNUSED,
    size_t                   * buffer_size_ptr UNUSED,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype,
    sox_oob_t          const * oob,
    sox_bool           (*overwrite_permitted)(const char *filename),
    sox_dsd_layout_t const * layout)
{
  sox_format_t * ft;
  sox_format_handler_t const * handler;
  lsx_dsd_output_target target={0};
  sox_dsd_layout_t *own_layout=NULL;
#if defined(HAVE_UNISTD_H) && defined(HAVE_FCNTL_H) && !defined(_WIN32)
  struct stat created_identity;
  sox_bool created_empty_candidate=sox_false;
  int staged;
#endif

  if (!format_claim(sizeof(*ft))) return NULL;
  ft=lsx_calloc(sizeof(*ft),1);
  if (!path || !signal) {
    lsx_fail("to write files, specify the file name and signal parameters");
    goto error;
  }

  if (!(handler = sox_write_handler(path, filetype, &filetype)))
    goto error;

  ft->handler = *handler;
  {
    const char *issue = lsx_encoding_issue(handler, encoding);
    if (issue) {
      lsx_fail("%s", issue);
      goto error;
    }
  }
  /* Once DSD512/1024 are open, the generic negotiator would otherwise
   * silently round a noncanonical HIGH native rate up to another qualified
   * clock. Validate the original request before opening/truncating the file;
   * retain the inherited low-rate negotiation policy unchanged. Also reject
   * impossible channel counts before invoking either container's writer. */
  if (!strcmp(handler->names[0], "dsf") || !strcmp(handler->names[0], "dff")) {
    int dsf_writer=!strcmp(handler->names[0],"dsf");
    lsx_dsd_endpoint endpoint=dsf_writer?
        LSX_DSD_ENDPOINT_DSF:LSX_DSD_ENDPOINT_DFF;
    uint32_t hz;
    if ((dsf_writer && signal->channels>LSX_DSD_DSF_MAX_CHANNELS) ||
        (!dsf_writer && signal->channels>LSX_DSD_DFF_MAX_CHANNELS)) {
      lsx_fail("%s cannot write %u channels",lsx_dsd_endpoint_name(endpoint),
          signal->channels);
      goto error;
    }
    if (!isfinite(signal->rate) || signal->rate>11289600.) {
      if (!lsx_dsd_integer_rate(signal->rate,&hz) ||
          lsx_dsd_capability_check(hz,endpoint,LSX_DSD_OPERATION_WRITE)!=
              LSX_DSD_CAP_OK) {
        lsx_fail("%s write at %.9g Hz unavailable: high native rate must be explicitly authorized",
            lsx_dsd_endpoint_name(endpoint),signal->rate);
        goto error;
      }
    }
  }
  /* Reject incompatible metadata before truncating a destination file. */
  if (layout) {
    unsigned i, type;
    uint32_t mask;
    unsigned *order = NULL;
    const char *kind = ft->handler.names[0];
    if (!signal || signal->channels != layout->channels ||
        (strcmp(kind,"dsf") && strcmp(kind,"dff") && strcmp(kind,"wav") && strcmp(kind,"w64")) ||
        ((!strcmp(kind,"wav") || !strcmp(kind,"w64")) &&
         ((!strcmp(filetype,"wavpcm")) ||
          (encoding && encoding->encoding &&
           encoding->encoding!=SOX_ENCODING_SIGN2 &&
           encoding->encoding!=SOX_ENCODING_UNSIGNED &&
           encoding->encoding!=SOX_ENCODING_FLOAT)))) {
      lsx_fail("unsupported destination for DSD layout metadata");
      goto error;
    }
    if (!strcmp(kind,"dsf")) {
      type = lsx_dsd_layout_resolve_dsf(layout);
      if (!type) { lsx_fail("DSF cannot encode this channel identity"); goto error; }
    } else if ((!strcmp(kind,"wav") || !strcmp(kind,"w64")) &&
               sox_dsd_layout_wav_mask(layout,&mask,NULL,0)==SOX_DSD_OK) {
      order = lsx_dsd_malloc(layout->channels * sizeof(*order));
      if (!order) goto error;
      if (sox_dsd_layout_wav_mask(layout,&mask,order,layout->channels)!=SOX_DSD_OK) {
        lsx_dsd_free(order); goto error;
      }
      for (i=0;i<layout->channels;i++) if (order[i]!=i) break;
      lsx_dsd_free(order);
      if (i!=layout->channels) {
        lsx_fail("WAV requires actual audio channels in ascending speaker-mask order");
        goto error;
      }
    }
  }

  if (!format_claim_metadata(path,filetype,ft->handler.priv_size) ||
      !lsx_dsd_codec_admit(&ft->handler,signal,0)) goto error;
  /* Copied before the open: a refusal must not leave a new, empty file. */
  if (layout && !(own_layout=sox_dsd_layout_copy(layout))) goto error;
  if (!(ft->handler.flags & SOX_FILE_NOSTDIO)) {
    if (!format_claim_stream(sox_globals.bufsiz)) goto error;
    if (!strcmp(path, "-")) { /* Use stdout if the filename is "-" */
      if (sox_globals.stdout_in_use_by) {
        lsx_fail("`-' (stdout) already in use by `%s'", sox_globals.stdout_in_use_by);
        goto error;
      }
      sox_globals.stdout_in_use_by = "audio output";
      SET_BINARY_MODE(stdout);
      ft->fp = stdout;
    }
    else {
      struct stat st;
      if (!lsx_stat(path, &st) && (st.st_mode & S_IFMT) == S_IFREG &&
          (overwrite_permitted && !overwrite_permitted(path))) {
        lsx_fail("cannot overwrite `%s'", path);
        goto error;
      }
#if defined(HAVE_UNISTD_H) && defined(HAVE_FCNTL_H) && !defined(_WIN32)
      /* For a legacy DSD conversion to a non-managed destination, record
       * ownership at the actual exclusive open, not from a pathname probe
       * alone. Existing native/WAV target cleanup retains its own contract. */
      if (!buffer && !buffer_ptr && lsx_dsd_memory_active() &&
          strcmp(handler->names[0],"dsf") && strcmp(handler->names[0],"dff") &&
          strcmp(handler->names[0],"wav") && lstat(path,&st) && errno==ENOENT) {
        int fd=open(path,O_RDWR|O_CREAT|O_EXCL,0666);
        if (fd>=0) {
          created_empty_candidate=!fstat(fd,&created_identity) &&
              S_ISREG(created_identity.st_mode);
          ft->fp=fdopen(fd,"w+b");
          if (!ft->fp) close(fd);
        }
      } else if (!buffer && !buffer_ptr && lsx_dsd_memory_active() &&
          !stat(path,&st) && S_ISREG(st.st_mode) &&
          (staged=lsx_dsd_stage_output(path))>=0) {
        ft->fp=fdopen(staged,"w+b");
        if (!ft->fp) {
          /* Nothing was written: give up the stage and keep the old file. */
          const int e=errno;
          close(staged);
          lsx_dsd_stage_refused();
          lsx_dsd_stage_finish(0);
          errno=e;
        }
      } else
#endif
      ft->fp =
#ifdef HAVE_FMEMOPEN
        buffer? fmemopen(buffer, buffer_size, "w+b") :
        buffer_ptr? open_memstream(buffer_ptr, buffer_size_ptr) :
#endif
        lsx_fopen(path, "w+b");
      if (ft->fp == NULL) {
        lsx_fail("can't open output file `%s': %s", path, strerror(errno));
        goto error;
      }
    }

    /* stdout tends to be line-buffered.  Override this */
    /* to be Full Buffering. */
    if (setvbuf (ft->fp, NULL, _IOFBF, sizeof(char) * sox_globals.bufsiz)) {
      lsx_fail("can't set write buffer");
      goto error;
    }
    if (buffer || buffer_ptr) {
      /* Memory buffers are always seekable */
      ft->seekable = sox_true;
    } else
      ft->seekable = is_seekable(ft);
  }

  ft->filetype = lsx_strdup(filetype);
  ft->filename = lsx_strdup(path);
  ft->mode = 'w';
  ft->signal = *signal;

  if (encoding)
    ft->encoding = *encoding;
  else sox_init_encodinginfo(&ft->encoding);
  set_endiannesses(ft);

  if (oob) {
    ft->oob = *oob;
    /* deep copy: */
    ft->oob.comments = sox_copy_comments(oob->comments);
  }

  set_output_format(ft);

  /* WAVE_FORMAT_EXTENSIBLE encodes role assignments only for uncompressed
   * PCM or IEEE float.  wavpcm expressly disables that container extension.
   * Reject before the first header byte, not after the writer has run. */
  if (layout && (!strcmp(ft->handler.names[0], "wav") ||
                 !strcmp(ft->handler.names[0], "w64")) &&
      (!strcmp(ft->filetype, "wavpcm") ||
       (ft->encoding.encoding != SOX_ENCODING_SIGN2 &&
        ft->encoding.encoding != SOX_ENCODING_UNSIGNED &&
        ft->encoding.encoding != SOX_ENCODING_FLOAT))) {
    lsx_fail("this WAV encoding cannot carry DSD speaker metadata");
    goto error;
  }

  /* FIXME: doesn't cover the situation where
   * codec changes audio length due to block alignment (e.g. 8svx, gsm): */
  if (signal->rate && signal->channels)
    ft->signal.length = ft->signal.length * ft->signal.rate / signal->rate *
      ft->signal.channels / signal->channels + .5;

  if ((ft->handler.flags & SOX_FILE_REWIND) && strcmp(ft->filetype, "sox") && !ft->signal.length && !ft->seekable)
    lsx_warn("can't seek in output file `%s'; length in file header will be unspecified", ft->filename);

  ft->priv = lsx_calloc(1, ft->handler.priv_size);
  if (layout) {
    lsx_dsd_layout_state_t *state = lsx_dsd_layout_state(ft);
    if (!state) goto error;
    state->layout=own_layout;own_layout=NULL;
  }
  /* Read and write starters can change their formats. Codec startup
   * cleanup owns only a path actually created exclusively by this call.
   * Existing paths (including link targets) must not be removed. */
  if (!lsx_dsd_codec_handler(&ft->handler)
#if defined(HAVE_UNISTD_H) && defined(HAVE_FCNTL_H) && !defined(_WIN32)
      || created_empty_candidate
#endif
      )
    lsx_dsd_output_target_capture(&target,ft);
  if (ft->handler.startwrite && (ft->handler.startwrite)(ft) != SOX_SUCCESS){
    lsx_fail("can't open output file `%s': %s", ft->filename, ft->sox_errstr);
    if (lsx_dsd_codec_handler(&ft->handler)) lsx_dsd_stage_refused();
    lsx_dsd_output_target_release(&target,1);
    goto error;
  }
  lsx_dsd_output_target_release(&target,0);

  if (sox_checkformat(ft) != SOX_SUCCESS) {
    lsx_fail("bad format for output file `%s': %s", ft->filename, ft->sox_errstr);
    goto error;
  }

  if ((ft->handler.flags & SOX_FILE_DEVICE) && signal) {
    if (signal->rate && signal->rate != ft->signal.rate)
      lsx_report("can't set sample rate %g; using %g", signal->rate, ft->signal.rate);
    if (signal->channels && signal->channels != ft->signal.channels)
      lsx_report("can't set %u channels; using %u", signal->channels, ft->signal.channels);
  }
  return ft;

error:
  if (ft->fp && ft->fp != stdout)
    xfclose(ft->fp, ft->io_type);
#if defined(HAVE_UNISTD_H) && defined(HAVE_FCNTL_H) && !defined(_WIN32)
  if (created_empty_candidate) {
    struct stat entry;
    if (!lstat(path,&entry) && S_ISREG(entry.st_mode) && entry.st_size==0 &&
        entry.st_dev==created_identity.st_dev && entry.st_ino==created_identity.st_ino)
      lsx_unlink(path);
  }
#endif
  {
    lsx_dsd_layout_state_t *state = lsx_dsd_layout_state(ft);
    if (state) sox_dsd_layout_free(state->layout);
  }
  sox_dsd_layout_free(own_layout);
  free(ft->priv);
  free(ft->filename);
  free(ft->filetype);
  sox_delete_comments(&ft->oob.comments);
  free(ft);
  return NULL;
}

/* The strict native WAV path is distinct from legacy open_write(): the
 * selected WAV handler receives the exact same FILE* whose descriptor was
 * validated, and an existing regular destination is staged or truncated
 * only at the explicit, post-validation commit point. POSIX-only on purpose. */
#if defined(HAVE_UNISTD_H) && defined(HAVE_FCNTL_H) && !defined(_WIN32)
static sox_bool same_object(const struct stat *a, const struct stat *b)
{
  return a->st_dev == b->st_dev && a->st_ino == b->st_ino &&
      (a->st_mode & S_IFMT) == (b->st_mode & S_IFMT);
}

static sox_bool aliases_descriptor(const struct stat *output,
    const sox_format_t *source)
{
  struct stat in;
  return source && source->fp && fileno((FILE*)source->fp) >= 0 &&
      !fstat(fileno((FILE*)source->fp),&in) && same_object(output,&in);
}

/* generate passes a raw FILE*, not a WAV handler.  Its pathname preflight
 * cannot protect against a retarget between that check and the writer's
 * acquisition.  Compare the actual retained descriptors before commit.
 * Failure to inspect an explicitly supplied input is a refusal, not evidence
 * that two files are distinct. */
static sox_bool aliases_raw_descriptor(const struct stat *output, FILE *raw)
{
  struct stat in;
  if (!raw) return sox_false;
  return fileno(raw) < 0 || fstat(fileno(raw),&in) || same_object(output,&in);
}

/* Phase 02A native copies require a size-verifiable, regular WAV input.
 * The WAV handler already parsed and validated its declared data extent;
 * check that the actual descriptor contains every declared payload byte
 * before the output can cross its destructive commit boundary.  Do not
 * consume source samples or use the pathname to perform this check. */
static sox_bool native_source_extent_complete(const sox_format_t *source,
    const lsx_pcm_f64_wav_facts *facts)
{
  struct stat st;
  uint64_t start;
  int fd;
  if (!source || !source->fp || !source->seekable ||
      (fd=fileno((FILE *)source->fp))<0 || fstat(fd,&st) ||
      !S_ISREG(st.st_mode) || st.st_size<0)
    return sox_false;
  start=(uint64_t)source->data_start;
  return start <= (uint64_t)st.st_size &&
      facts->data_bytes <= (uint64_t)st.st_size-start;
}

const char *lsx_pcm_f64_source_precommit_issue(const sox_format_t *source)
{
  lsx_pcm_f64_wav_facts wav;
  lsx_pcm_f64_flac_facts flac;
  struct stat st;
  if (source && source->signal.channels>64)
    return "native binary64 PCM reader supports at most 64 channels";
  if (lsx_pcm_f64_wav_query(source,&wav)==PCM_F64_OK)
    return native_source_extent_complete(source,&wav)?NULL:
        "WAV source needs a complete, regular input descriptor";
  if (lsx_pcm_f64_flac_query(source,&flac)==PCM_F64_OK) {
    if (!source->fp || fileno((FILE *)source->fp)<0 ||
        fstat(fileno((FILE *)source->fp),&st) || !S_ISREG(st.st_mode))
      return "FLAC source needs a regular input descriptor";
    return NULL;
  }
  return "actual input handler/header has no native binary64 PCM capability";
}

static sox_bool aliases_report(const struct stat *output,
    const char *report_path)
{
  struct stat report;
  if (!report_path) return sox_false;
  if (!strcmp(report_path,"-"))
    return fileno(stdout) >= 0 && !fstat(fileno(stdout),&report) &&
        same_object(output,&report);
  return !stat(report_path,&report) && same_object(output,&report);
}

/* The commit of a validated, still unwritten stream on an existing file:
 * give the stream the staged replacement instead of truncating the file. */
static int native_stage(const char *path,FILE *stream)
{
#if defined(__linux__)
  int fd=lsx_dsd_stage_output(path),ok;
  if (fd<0) return 0;
  ok=dup3(fd,fileno(stream),O_CLOEXEC)>=0;
  close(fd);
  if (!ok) {lsx_dsd_stage_refused();lsx_dsd_stage_finish(0);}
  return ok;
#else
  (void)path;(void)stream;
  return 0;
#endif
}

sox_format_t *lsx_pcm_f64_wav_open_write(const char *path,
    const pcm_f64_format *format, sox_encoding_t encoding, unsigned bits,
    bool big_endian, const char *filetype, const sox_dsd_layout_t *layout,
    const sox_format_t *source, FILE *raw_source, const char *report_path,
    sox_bool (*overwrite_permitted)(const char *filename))
{
  sox_format_t *ft = NULL;
  struct stat before_link = {0}, before = {0}, after = {0},
      current_link = {0}, current = {0};
  sox_bool existed = sox_false, created = sox_false, committed = sox_false;
  sox_bool stdout_path;
  sox_bool extensible, fact;
  lsx_wav_native_sizes_t planned;
  uint64_t samples;
  bool stdout_pipe = false;
  lsx_dsd_output_target target={0};
  int account=lsx_dsd_memory_active();
  bool prefer_layout_mask = false;
  lsx_pcm_f64_wav_facts source_facts;
  lsx_pcm_f64_flac_facts flac_facts;
  bool have_source_facts=false, have_flac_facts=false;
  bool classic=filetype && !strcmp(filetype,"wavpcm");
  unsigned align;
  int fd = -1;
  FILE *stream = NULL;
  int flags;
  sox_format_handler_t const *handler;

  /* STATIC gate.  No path interaction, callback or open before this. */
  if (!path || !*path || !format ||
      !format->rate_hz || !format->channels || format->channels > 64 ||
      (!format->length_known && format->total_frames != 0) ||
      pcm_f64_check_ieee_storage() != PCM_F64_OK ||
      (encoding == SOX_ENCODING_FLOAT ? (bits!=32 && bits!=64) :
       encoding == SOX_ENCODING_UNSIGNED ? bits!=8 :
       encoding == SOX_ENCODING_SIGN2 ? (bits!=16 && bits!=24 && bits!=32) : 1) ||
      (layout && layout->channels != format->channels) ||
      format->total_frames > UINT64_MAX / format->channels) {
    lsx_fail("native WAV: unsupported format or unknown length");
    return NULL;
  }
  /* Arithmetic eligibility is a pre-open property, not a first-write check.
   * In particular, DAZ/FTZ or non-nearest rounding must not leave a header
   * in a newly created file or truncate an approved existing destination.
   * FLOAT64 identity uses only raw-word copies and needs no DSP arithmetic. */
  if ((encoding != SOX_ENCODING_FLOAT || bits == 32) &&
      pcm_f64_check_dsp_env() != PCM_F64_OK) {
    lsx_fail("native WAV arithmetic environment unsupported");
    return NULL;
  }
  samples = format->total_frames * format->channels;
  align = format->channels * (bits/8);
  extensible = !classic && (((encoding == SOX_ENCODING_SIGN2 ||
      encoding == SOX_ENCODING_UNSIGNED) && (bits > 16 || format->channels > 2)) ||
      layout != NULL);
  fact = extensible || encoding == SOX_ENCODING_FLOAT;
  /* The real output still uses the existing WAV fmt/fact serializer. This
   * planner only checks exact header/data/file extents before any open. */
  if (align > UINT16_MAX || (uint64_t)format->rate_hz*align > UINT32_MAX ||
      !lsx_wav_native_sizes(format->total_frames,align,
        extensible ? 40 : encoding == SOX_ENCODING_FLOAT ? 18 : 16,
        fact,big_endian,&planned) ||
      planned.file_bytes >
        (sizeof(off_t)>=8 ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX)) {
    lsx_fail("native WAV: rate, block alignment or file extent cannot be represented");
    return NULL;
  }
  have_source_facts = source &&
      lsx_pcm_f64_wav_query(source,&source_facts)==PCM_F64_OK;
  have_flac_facts = source && !have_source_facts &&
      lsx_pcm_f64_flac_query(source,&flac_facts)==PCM_F64_OK;
  if (source && !have_source_facts && !have_flac_facts) {
    lsx_fail("native WAV: source handler/header is ineligible for native access");
    return NULL;
  }
  /* The FLAC adapter exposes the actual opened decoder, not the filename.
   * Its source descriptor must also be inspectable before a destination is
   * destructively committed; payload decode failures remain runtime errors. */
  if (have_flac_facts) {
    struct stat input_st;
    if (!source->fp || fileno((FILE *)source->fp)<0 ||
        fstat(fileno((FILE *)source->fp),&input_st) ||
        !S_ISREG(input_st.st_mode)) {
      lsx_fail("native WAV: FLAC input descriptor is not a regular file");
      return NULL;
    }
  }
  if (have_source_facts && !native_source_extent_complete(source,&source_facts)) {
    lsx_fail("native WAV: source data extent exceeds the available regular input");
    return NULL;
  }
  /* A native FLOAT32 source widens samples with DSP arithmetic. Its read
   * guard would otherwise fire only after this writer has committed a header.
   * Apply the same guard before touching the destination. Binary64 sources
   * remain bitwise copies and do not require a DSP arithmetic environment. */
  if (have_source_facts && source_facts.encoding == SOX_ENCODING_FLOAT &&
      source_facts.container_bits == 32 &&
      pcm_f64_check_dsp_env() != PCM_F64_OK) {
    lsx_fail("native WAV: source arithmetic environment unsupported");
    return NULL;
  }
  /* Classic wavpcm deliberately discards source speaker metadata, exactly
   * as its ordinary writer does. It must not require a retained layout. */
  if (!classic && have_source_facts && source_facts.has_speaker_mask && !layout) {
    lsx_fail("native WAV: explicit source channel mask requires a retained layout");
    return NULL;
  }
  if (layout && have_source_facts &&
      source_facts.stream.channels != format->channels) {
    lsx_fail("native WAV: source layout channel mismatch"); return NULL;
  }
  /* A representable assigned output layout takes precedence over the
   * source's advisory mask. An unknown role layout retains the original
   * raw-mask preservation behavior, including atypical source masks. */
  if (layout && !lsx_dsd_layout_wav_without_assignment(layout)) {
    uint32_t assigned_mask;
    prefer_layout_mask=sox_dsd_layout_wav_mask(layout,&assigned_mask,
        NULL,0)==SOX_DSD_OK;
  }
  if (classic && layout && !lsx_dsd_layout_wav_without_assignment(layout)) {
    lsx_fail("native WAV: wavpcm cannot carry an explicitly assigned speaker layout");
    return NULL;
  }
  if (report_path && (!strcmp(path,report_path) ||
      (!strcmp(path,"-") && !strcmp(report_path,"-")))) {
    lsx_fail("native WAV: report path aliases output");
    return NULL;
  }
  stdout_path = !strcmp(path,"-");
  handler = lsx_wav_format_fn();
  if (!format_claim(sizeof(*ft)) ||
      !format_claim_metadata(path,filetype?filetype:"wav",handler->priv_size) ||
      !format_claim_stream(sox_globals.bufsiz)) return NULL;
  ft = lsx_calloc(1,sizeof(*ft));
  ft->handler = *handler;
  ft->mode = 'w';
  ft->filetype = lsx_strdup(filetype ? filetype : "wav");
  ft->filename = lsx_strdup(path);
  ft->signal.rate = format->rate_hz;
  ft->signal.channels = format->channels;
  ft->signal.length = format->length_known ? samples : 0;
  ft->signal.precision = sox_precision(encoding,bits);
  sox_init_encodinginfo(&ft->encoding);
  ft->encoding.encoding = encoding;
  ft->encoding.bits_per_sample = bits;
  ft->encoding.reverse_bytes = big_endian ? MACHINE_IS_LITTLEENDIAN : MACHINE_IS_BIGENDIAN;
  set_endiannesses(ft);
  set_output_format(ft);
  if (ft->signal.rate != format->rate_hz ||
      ft->signal.channels != format->channels ||
      ft->encoding.encoding != encoding || ft->encoding.bits_per_sample != bits ||
      ft->signal.length != (format->length_known ? samples : 0)) {
    lsx_fail("native WAV: the handler changed the requested format");
    goto failure;
  }
  ft->priv = lsx_calloc(1, ft->handler.priv_size);
  if (layout) {
    lsx_dsd_layout_state_t *st = lsx_dsd_layout_state(ft);
    unsigned *order = NULL, i;
    uint32_t mask;
    if (!st) { lsx_fail("native WAV: layout state unavailable"); goto failure; }
    if (sox_dsd_layout_wav_mask(layout,&mask,NULL,0)==SOX_DSD_OK) {
      order=lsx_dsd_malloc(layout->channels*sizeof(*order));
      if (!order) goto failure;
      if (sox_dsd_layout_wav_mask(layout,&mask,order,layout->channels)!=SOX_DSD_OK) {
        lsx_dsd_free(order); goto failure;
      }
      for (i=0;i<layout->channels && order[i]==i;++i) {}
      lsx_dsd_free(order);
      if (i!=layout->channels) {
        lsx_fail("native WAV: channel order differs from channel mask"); goto failure;
      }
    } else if (!lsx_dsd_layout_wav_without_assignment(layout) &&
               !(have_source_facts && source_facts.has_speaker_mask)) {
      lsx_fail("native WAV: layout cannot be represented faithfully"); goto failure;
    }
    st->layout=sox_dsd_layout_copy(layout);
    if (!st->layout) goto failure;
  }

  /* PATH classification. A symlink to a stable regular file is allowed.
   * Dangling symlinks, directories, devices and FIFOs are never opened. */
  if (stdout_path) {
    if (sox_globals.stdout_in_use_by) {
      lsx_fail("native WAV: stdout already claimed"); goto failure;
    }
    fd = fileno(stdout);
    if (fd < 0 || fstat(fd,&after)) {
      lsx_fail("native WAV: stdout has no inspectable descriptor"); goto failure;
    }
    /* stdout remains borrowed. Distinguish its actual descriptor: a
     * redirected regular file must be empty and non-appending; an actual
     * stdout pipe or character device is eligible only for a known length.
     * A named FIFO path is never accepted by this special case. */
    flags=fcntl(fd,F_GETFL);
    stdout_pipe=S_ISFIFO(after.st_mode) || S_ISCHR(after.st_mode);
    if (flags<0 || (flags & O_APPEND) ||
        (flags & O_ACCMODE)==O_RDONLY ||
        (!S_ISREG(after.st_mode) && !stdout_pipe) ||
        (S_ISREG(after.st_mode) && after.st_size!=0) ||
        (stdout_pipe && !format->length_known)) {
      lsx_fail("native WAV: stdout requires an empty regular file or a known-length pipe");
      goto failure;
    }
    stream=stdout;
    ft->fp=stream;
  } else {
    if (!lstat(path,&before_link)) {
      existed=sox_true;
      if (stat(path,&before) || !S_ISREG(before.st_mode)) {
        lsx_fail("native WAV: destination is not an existing regular file");
        goto failure;
      }
      if (overwrite_permitted && !overwrite_permitted(path)) {
        lsx_fail("native WAV: overwrite rejected for `%s'",path); goto failure;
      }
    } else if (errno != ENOENT) {
      lsx_fail("native WAV: cannot inspect destination `%s': %s",path,strerror(errno));
      goto failure;
    }
    flags = O_RDWR | O_NONBLOCK;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    if (!existed) flags |= O_CREAT | O_EXCL;
    fd = open(path,flags,0666);
    if (fd < 0) {
      lsx_fail("native WAV: nontruncating open failed: %s",strerror(errno));
      goto failure;
    }
    created = !existed;
    if (fstat(fd,&after) || !S_ISREG(after.st_mode) ||
        (existed && !same_object(&before,&after))) {
      lsx_fail("native WAV: acquired descriptor differs from approved regular file");
      goto failure;
    }
    if (aliases_descriptor(&after,source) ||
        aliases_raw_descriptor(&after,raw_source) ||
        aliases_report(&after,report_path)) {
      lsx_fail("native WAV: output aliases input or report descriptor");
      goto failure;
    }
    stream = fdopen(fd,"r+b"); /* never w+b; retains the inspected fd */
    if (!stream) {
      lsx_fail("native WAV: fdopen failed: %s",strerror(errno));
      goto failure;
    }
    fd = -1; /* stream owns the validated descriptor */
    ft->fp=stream;
  }
  if ((!S_ISREG(after.st_mode) && !stdout_pipe) ||
      aliases_descriptor(&after,source) ||
      aliases_raw_descriptor(&after,raw_source) ||
      aliases_report(&after,report_path) ||
      (!stdout_pipe && (!is_seekable(ft) || fseeko(stream,0,SEEK_SET)))) {
    lsx_fail("native WAV: actual output descriptor is ineligible or aliased");
    goto failure;
  }
  if (setvbuf(stream,NULL,_IOFBF,sox_globals.bufsiz)) {
    lsx_fail("native WAV: unable to configure stream buffer"); goto failure;
  }
  ft->seekable=stdout_pipe ? sox_false : sox_true;
  if (!stdout_path) {
    if (lstat(path,&current_link) || stat(path,&current) ||
        !same_object(&current,&after) ||
        (existed && !same_object(&current_link,&before_link)) ||
        (!existed && (!S_ISREG(current_link.st_mode) ||
                       !same_object(&current_link,&after)))) {
      lsx_fail("native WAV: pathname changed during nontruncating acquisition");
      goto failure;
    }
  }
  if (lsx_wav_native_prepare_write(ft,format->total_frames,format->length_known,
         !classic && !prefer_layout_mask && have_source_facts && source_facts.has_speaker_mask,
         !classic && have_source_facts ? source_facts.speaker_mask : 0)!=PCM_F64_OK ||
      sox_checkformat(ft)!=SOX_SUCCESS) {
    lsx_fail("native WAV: handler preparation failed before commit");
    goto failure;
  }

  if (account) {
    if (!stdout_pipe && lsx_dsd_output_check_extent(stream,planned.file_bytes)) {
      lsx_fail("native WAV: disk or memory admission on acquired descriptor: %s",strerror(errno));
      goto failure;
    }
    if (lsx_wav_native_admit_scratch(ft,align)!=PCM_F64_OK) goto failure;
  }

  /* COMMIT boundary: no pre-commit failure above can destroy existing bytes.
   * Shell > redirection may already have truncated stdout's target. */
  if (!stdout_path && existed) {
    if (!native_stage(path,stream) && ftruncate(fileno(stream),0)) {
      lsx_fail("native WAV: checked truncate failed: %s",strerror(errno));
      goto failure;
    }
  }
  committed=sox_true;
  if (account) {
    lsx_dsd_output_target_capture(&target,ft);
    if (!stdout_pipe && lsx_wav_native_reserve_header(ft,planned.header_bytes)) goto failure;
  }
  if (ft->handler.startwrite && ft->handler.startwrite(ft)!=SOX_SUCCESS) {
    lsx_fail("native WAV: header write failed after commit: %s",ft->sox_errstr);
    goto failure;
  }
  lsx_dsd_output_target_release(&target,0);
  return ft;

failure:
  if (stream && stream!=stdout) { fclose(stream); stream=NULL; ft->fp=NULL; }
  else if (fd>=0 && !stdout_path) close(fd);
  lsx_dsd_output_target_release(&target,committed);
  if (created && !committed && !lstat(path,&current_link) &&
      S_ISREG(current_link.st_mode) && same_object(&current_link,&after))
    unlink(path); /* only an empty exclusive-creation path still owned by us */
  if (ft) {
    lsx_dsd_layout_state_t *st=lsx_dsd_layout_state(ft);
    if (st) sox_dsd_layout_free(st->layout);
    if (account && ft->priv) lsx_wav_native_discard_scratch(ft);
    free(ft->priv);
    free(ft->filetype);
    free(ft->filename);
    free(ft);
  }
  return NULL;
}
sox_format_handler_t const *lsx_dsf_format_fn(void);
sox_format_handler_t const *lsx_dsdiff_format_fn(void);

/* Phase 06A: the existing DSF/DFF writer gets a same-descriptor, validated
 * regular-file stream or seekable character-device stdout. The legacy
 * open_write() path is intentionally intact. No pathname is reopened
 * between admission and the first header byte. */
sox_format_t *lsx_pcm_f64_dsd_open_write(const char *path,
    const sox_signalinfo_t *signal, const sox_encodinginfo_t *encoding,
    const char *filetype, const sox_dsd_layout_t *layout,
    const sox_format_t *source, const char *report_path,
    sox_bool (*overwrite_permitted)(const char *filename),
    sox_bool (*cancel_requested)(void))
{
  const sox_format_handler_t *handler;
  sox_format_t *ft=NULL;
  struct stat before_link={0},before={0},after={0},current_link={0},current={0};
  const char *resolved_type=NULL;
  sox_bool stdout_path,existed=sox_false,created=sox_false,committed=sox_false;
  int fd=-1,flags;
  FILE *stream=NULL;
  lsx_dsd_output_target target={0};
  uint32_t native_hz;
  if (!path || !signal || !encoding || !source ||
      !lsx_dsd_integer_rate(signal->rate,&native_hz) ||
      !signal->channels ||
      encoding->encoding!=SOX_ENCODING_DSD ||
      encoding->bits_per_sample!=1) {
    /* A known exactly empty source is valid; the writer will finalize a
     * zero-bit header. An unknown input length is also valid via EOF. */
    lsx_fail("native DSD: malformed endpoint or encoding");
    return NULL;
  }
  handler=sox_write_handler(path,filetype,&resolved_type);
  if (!handler || (strcmp(handler->names[0],"dsf") &&
                   strcmp(handler->names[0],"dff")) ||
      (!strcmp(handler->names[0],"dsf") &&
       signal->channels>LSX_DSD_DSF_MAX_CHANNELS) ||
      (!strcmp(handler->names[0],"dff") &&
       signal->channels>LSX_DSD_DFF_MAX_CHANNELS)) {
    lsx_fail("native DSD: only eligible DSF/DFF writers are supported");return NULL;
  }
  {
    const sox_format_handler_t *builtin=!strcmp(handler->names[0],"dsf")?
        lsx_dsf_format_fn():lsx_dsdiff_format_fn();
    if (!builtin || handler->startwrite!=builtin->startwrite ||
        handler->write!=builtin->write ||
        handler->stopwrite!=builtin->stopwrite ||
        handler->priv_size!=builtin->priv_size) {
      lsx_fail("native DSD: selected handler is not the built-in writer");
      return NULL;
    }
  }
  {
    lsx_dsd_endpoint endpoint=!strcmp(handler->names[0],"dsf")?
        LSX_DSD_ENDPOINT_DSF:LSX_DSD_ENDPOINT_DFF;
    if (lsx_dsd_capability_check(native_hz,endpoint,
          LSX_DSD_OPERATION_WRITE)!=LSX_DSD_CAP_OK) {
      lsx_fail("native DSD: output rate/profile is not authorized");return NULL;
    }
  }
  if (layout && (layout->channels!=signal->channels ||
      (!strcmp(handler->names[0],"dsf") &&
       !lsx_dsd_layout_resolve_dsf(layout)))) {
    lsx_fail(!strcmp(handler->names[0],"dsf")?
        "DSF cannot encode this channel identity":
        "native DSD: output channel roles are unrepresentable");return NULL;
  }
  /* DFF stores whole bytes per channel. Its reader exposes the padded
   * interleaved bit count as uint64_t, so a representable valid-frame
   * count alone is insufficient. Check known extents before acquiring or
   * truncating the destination; preserve the existing length sentinels. */
  if (!strcmp(handler->names[0],"dff") && signal->length != SOX_UNSPEC &&
      signal->length != SOX_UNKNOWN_LEN && signal->length != SOX_IGNORE_LENGTH) {
    uint64_t payload_bytes, chunk_span;
    if (signal->length % signal->channels ||
        !lsx_dsd_dff_extent(signal->length / signal->channels,
            signal->channels, &payload_bytes, &chunk_span) ||
        payload_bytes > UINT64_MAX / 8u) {
      lsx_fail("native DSD: declared DFF extent is unrepresentable");
      return NULL;
    }
  }
  if (cancel_requested && cancel_requested()) {
    lsx_fail("native DSD: cancelled before output commit");return NULL;
  }
  stdout_path=!strcmp(path,"-");
  if (!format_claim(sizeof(*ft)) ||
      !format_claim_metadata(path,resolved_type,handler->priv_size) ||
      !format_claim_stream(sox_globals.bufsiz)) return NULL;
  ft=lsx_calloc(1,sizeof(*ft));
  ft->handler=*handler;
  ft->mode='w';
  ft->filename=lsx_strdup(path);
  ft->filetype=lsx_strdup(resolved_type);
  ft->signal=*signal;
  ft->encoding=*encoding;
  set_endiannesses(ft);
  set_output_format(ft);
  if (ft->signal.rate!=signal->rate ||
      ft->signal.channels!=signal->channels ||
      ft->signal.length!=signal->length ||
      ft->encoding.encoding!=SOX_ENCODING_DSD ||
      ft->encoding.bits_per_sample!=1 ||
      sox_checkformat(ft)!=SOX_SUCCESS) {
    lsx_fail("native DSD: selected writer changed the admitted format");
    goto fail;
  }
  ft->priv=lsx_calloc(1,ft->handler.priv_size);
  if (layout) {
    lsx_dsd_layout_state_t *state=lsx_dsd_layout_state(ft);
    if (!state || !(state->layout=sox_dsd_layout_copy(layout))) goto fail;
  }
  /* PATH admission: reject unusable entries before any potentially blocking
   * I/O. The opened O_NONBLOCK descriptor is then the only I/O authority. */
  if (stdout_path) {
    if (sox_globals.stdout_in_use_by) {
      lsx_fail("native DSD: stdout already in use");goto fail;
    }
    fd=fileno(stdout);
    flags=fd>=0?fcntl(fd,F_GETFL):-1;
    if (fd<0 || fstat(fd,&after) || flags<0 ||
        (!S_ISREG(after.st_mode) && !S_ISCHR(after.st_mode)) ||
        (flags&O_APPEND) || (flags&O_ACCMODE)==O_RDONLY ||
        (S_ISREG(after.st_mode) && after.st_size!=0)) {
      lsx_fail("native DSD: stdout must be an empty, seekable regular file");
      goto fail;
    }
    stream=stdout;
    ft->fp=stream;
  } else {
    if (!lstat(path,&before_link)) {
      existed=sox_true;
      if (stat(path,&before) || !S_ISREG(before.st_mode)) {
        lsx_fail("native DSD: destination is not an existing regular file");
        goto fail;
      }
      if (overwrite_permitted && !overwrite_permitted(path)) {
        lsx_fail("native DSD: overwrite refused");goto fail;
      }
    } else if (errno!=ENOENT) {
      lsx_fail("native DSD: cannot inspect output path: %s",strerror(errno));
      goto fail;
    }
    flags=O_RDWR|O_NONBLOCK;
#ifdef O_CLOEXEC
    flags|=O_CLOEXEC;
#endif
    if (!existed) flags|=O_CREAT|O_EXCL;
    if (cancel_requested && cancel_requested()) {
      lsx_fail("native DSD: cancelled before output commit");goto fail;
    }
    fd=open(path,flags,0666);
    if (fd<0) {lsx_fail("native DSD: nontruncating open: %s",strerror(errno));goto fail;}
    created=!existed;
    if (fstat(fd,&after) || !S_ISREG(after.st_mode) ||
        (existed && !same_object(&before,&after))) {
      lsx_fail("native DSD: acquired descriptor differs from inspected target");
      goto fail;
    }
    stream=fdopen(fd,"r+b");
    if (!stream) {lsx_fail("native DSD: fdopen: %s",strerror(errno));goto fail;}
    fd=-1; /* FILE owns this exact inspected descriptor. */
    ft->fp=stream;
  }
  if ((!S_ISREG(after.st_mode) &&
       !(stdout_path && S_ISCHR(after.st_mode))) ||
      aliases_descriptor(&after,source) ||
      aliases_report(&after,report_path) ||
      !is_seekable(ft) || fseeko(stream,0,SEEK_SET)) {
    lsx_fail("native DSD: output descriptor aliases an input/report or cannot seek");
    goto fail;
  }
  if (setvbuf(stream,NULL,_IOFBF,sox_globals.bufsiz)) {
    lsx_fail("native DSD: unable to configure output buffer");goto fail;
  }
  ft->seekable=sox_true;
  if (!stdout_path &&
      (lstat(path,&current_link) || stat(path,&current) ||
       !same_object(&current,&after) ||
       (existed && !same_object(&current_link,&before_link)) ||
       (!existed && (!S_ISREG(current_link.st_mode) ||
                     !same_object(&current_link,&after))))) {
    lsx_fail("native DSD: pathname changed during output acquisition");
    goto fail;
  }
  /* The scan/replay boundary may be interrupted during descriptor checks.
   * A cancellation here must not truncate an existing destination. */
  if (cancel_requested && cancel_requested()) {
    lsx_fail("native DSD: cancelled before output commit");goto fail;
  }
  /* Space may have changed during the AUTO scan or pathname acquisition.
   * Recheck the actual retained descriptor before the destructive commit.
   * Unknown/empty length still needs the complete header. Check
   * representability for every output, but only regular files have a
   * reservable disk extent. No reservation is made on an existing target
   * before commit. */
  {
    uint64_t frames=0,extent;
    if (signal->length!=SOX_UNSPEC && signal->length!=SOX_UNKNOWN_LEN &&
        signal->length!=SOX_IGNORE_LENGTH) {
      if (signal->length%signal->channels) {
        lsx_fail("native DSD: disk admission: invalid interleaved extent");
        goto fail;
      }
      frames=signal->length/signal->channels;
    }
    if (!lsx_dsd_output_file_extent(handler->names[0],frames,signal->channels,
        sox_dsd_layout_dff_lsco(layout,NULL),&extent)) {
      lsx_fail("native DSD: disk admission: output extent is unrepresentable");
      goto fail;
    }
    if (S_ISREG(after.st_mode) && lsx_dsd_output_check_extent(stream,extent)) {
      lsx_fail("native DSD: disk admission on acquired output descriptor: %s",strerror(errno));
      goto fail;
    }
  }
  /* DESTRUCTIVE COMMIT: all metadata, alias, descriptor and seek checks
   * above have succeeded. Existing regular files are staged, or truncated
   * via exactly the descriptor that the DSF/DFF writer will use. */
  if (!stdout_path && existed && !native_stage(path,stream) &&
      ftruncate(fileno(stream),0)) {
    lsx_fail("native DSD: checked truncate failed: %s",strerror(errno));
    goto fail;
  }
  committed=sox_true;
  lsx_dsd_output_target_capture(&target,ft);
  if (ft->handler.startwrite && ft->handler.startwrite(ft)!=SOX_SUCCESS) {
    lsx_fail("native DSD: cannot write header: %s",ft->sox_errstr);
    goto fail;
  }
  if (stdout_path) sox_globals.stdout_in_use_by="native DSD output";
  lsx_dsd_output_target_release(&target,0);
  return ft;
fail:
  lsx_dsd_output_target_release(&target,committed);
  if (stream && stream!=stdout) {fclose(stream);stream=NULL;ft->fp=NULL;}
  else if (fd>=0 && !stdout_path) close(fd);
  /* Linux committed output uses the captured target. A newly created
   * entry can also be removed before commit. Other platforms retain
   * the earlier direct-entry cleanup. */
  if (!stdout_path &&
#if defined(__linux__)
      created && !committed &&
#else
      (created || committed) &&
#endif
      !lstat(path,&current_link) &&
      S_ISREG(current_link.st_mode) && same_object(&current_link,&after))
    unlink(path);
  if (ft) {
    lsx_dsd_layout_state_t *state=lsx_dsd_layout_state(ft);
    if (state) sox_dsd_layout_free(state->layout);
    free(ft->priv);free(ft->filename);free(ft->filetype);free(ft);
  }
  return NULL;
}

#else
sox_format_t *lsx_pcm_f64_wav_open_write(const char *path UNUSED,
    const pcm_f64_format *format UNUSED, sox_encoding_t encoding UNUSED,
    unsigned bits UNUSED, bool big_endian UNUSED,
    const char *filetype UNUSED,
    const sox_dsd_layout_t *layout UNUSED, const sox_format_t *source UNUSED,
    FILE *raw_source UNUSED, const char *report_path UNUSED,
    sox_bool (*overwrite_permitted)(const char *filename) UNUSED)
{
  lsx_fail("native WAV safe descriptor acquisition is unavailable on this platform");
  return NULL;
}
sox_format_t *lsx_pcm_f64_dsd_open_write(const char *path UNUSED,
    const sox_signalinfo_t *signal UNUSED,
    const sox_encodinginfo_t *encoding UNUSED,
    const char *filetype UNUSED, const sox_dsd_layout_t *layout UNUSED,
    const sox_format_t *source UNUSED, const char *report_path UNUSED,
    sox_bool (*overwrite_permitted)(const char *filename) UNUSED,
    sox_bool (*cancel_requested)(void) UNUSED)
{
  lsx_fail("native DSD same-descriptor output unavailable on this platform");
  return NULL;
}
#endif

sox_format_t * sox_open_write(
    char               const * path,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype,
    sox_oob_t          const * oob,
    sox_bool           (*overwrite_permitted)(const char *filename))
{
  return open_write(path, NULL, (size_t)0, NULL, NULL, signal, encoding, filetype, oob, overwrite_permitted, NULL);
}

sox_format_t * sox_open_write_dsd(
    const char *path, const sox_signalinfo_t *signal,
    const sox_encodinginfo_t *encoding, const char *filetype,
    const sox_oob_t *oob, sox_bool (*overwrite_permitted)(const char *),
    const sox_dsd_layout_t *layout)
{
  return open_write(path, NULL, (size_t)0, NULL, NULL, signal, encoding,
                    filetype, oob, overwrite_permitted, layout);
}

sox_format_t * sox_open_mem_write(
    void                     * buffer,
    size_t                     buffer_size,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype,
    sox_oob_t          const * oob)
{
  return open_write("", buffer, buffer_size, NULL, NULL, signal, encoding, filetype, oob, NULL, NULL);
}

sox_format_t * sox_open_memstream_write(
    char                     * * buffer_ptr,
    size_t                   * buffer_size_ptr,
    sox_signalinfo_t   const * signal,
    sox_encodinginfo_t const * encoding,
    char               const * filetype,
    sox_oob_t          const * oob)
{
  return open_write("", NULL, (size_t)0, buffer_ptr, buffer_size_ptr, signal, encoding, filetype, oob, NULL, NULL);
}

size_t sox_read(sox_format_t * ft, sox_sample_t * buf, size_t len)
{
  size_t actual;
  if (ft->mode != 'r') {
    lsx_warn("attempt to read from output file `%s'", ft->filename);
    return 0;
  }
  /* Length is an interleaved sample count; 0 and -1 mean unknown.
   * A position at/past a known end has no remaining samples. */
  if (ft->signal.length != SOX_UNSPEC &&
      ft->signal.length != SOX_UNKNOWN_LEN)
    len = ft->olength >= ft->signal.length ? 0 :
      min(len, ft->signal.length - ft->olength);
  if (!len)
    return 0;
  actual = ft->handler.read? (*ft->handler.read)(ft, buf, len) : 0;
  actual = actual > len? 0 : actual;
  ft->olength += actual;
  return actual;
}

size_t sox_write(sox_format_t * ft, const sox_sample_t *buf, size_t len)
{
  size_t actual;

  if (ft->mode != 'w') {
    lsx_warn("attempt to write to input file `%s'", ft->filename);
    return 0;
  }
  actual = ft->handler.write? (*ft->handler.write)(ft, buf, len) : 0;
  ft->olength += actual;
  return actual;
}

int sox_close(sox_format_t * ft)
{
  int result = SOX_SUCCESS;

  if (ft->mode == 'r') {
    result = ft->handler.stopread? (*ft->handler.stopread)(ft) : SOX_SUCCESS;
    if (ft->fp == stdin)
      sox_globals.stdin_in_use_by = NULL;
  }
  else {
    if (ft->handler.flags & SOX_FILE_REWIND) {
      /* Really write out a final zero byte if we're writing a sparse file.
       * See lsx_writebuf() */
      if (ft->last_byte_was_zero) {
        if (lsx_seeki(ft, (off_t)-1, SEEK_CUR) != SOX_SUCCESS ||
            putc('\0', (FILE *)ft->fp) == EOF) {
          lsx_fail("writing final sparse byte failed");
          result = SOX_EOF;
        }
        ft->last_byte_was_zero = sox_false;
      }
      /* If the handler wrote a header before calling the rawwrite functions,
       * seek back to 0 and call startwrite() again to update the header.
       *
       * For memopen()ed files, we need to preserve the current offset
       * otherwise it gets truncated to the new length,
       */

      if (ft->olength != ft->signal.length && ft->seekable) {
        off_t o = ftell(ft->fp);
        int header_result = o < 0 ? SOX_EOF : lsx_seeki(ft, (off_t)0, 0);
        if (header_result == SOX_SUCCESS) {
          if (ft->handler.stopwrite)
            header_result = (*ft->handler.stopwrite)(ft);
          else if (ft->handler.startwrite)
            header_result = (*ft->handler.startwrite)(ft);
        }
        if (header_result != SOX_SUCCESS) result = SOX_EOF;
        if (o < 0 || fseek(ft->fp, o, SEEK_SET) != 0) {
          lsx_fail("restoring output position failed: %s", strerror(errno));
          result = SOX_EOF;
        }
      }
    } else {
      result = ft->handler.stopwrite? (*ft->handler.stopwrite)(ft) : SOX_SUCCESS;

      if (ft->fp == stdout)
        sox_globals.stdout_in_use_by = NULL;

      /* Really write out a final zero byte if we're writing a sparse file.
       * See lsx_writebuf() */
      if (ft->last_byte_was_zero) {
        if (lsx_seeki(ft, (off_t)-1, SEEK_CUR) != SOX_SUCCESS ||
            putc('\0', (FILE *)ft->fp) == EOF) {
          lsx_fail("writing final sparse byte failed");
          result = SOX_EOF;
        }
        ft->last_byte_was_zero = sox_false;
      }
    }
    /* Do not rely on fclose alone: a late buffered-write failure must stay
     * latched even if a subsequent seek or close succeeds.  Once per close,
     * never in the decoding or per-sample writer path. */
    if (ft->fp && fflush(ft->fp) == EOF) {
      lsx_fail("output stream finalization failed: %s", strerror(errno));
      result = SOX_EOF;
    }
  }

  if (ft->fp && ft->fp != stdin && ft->fp != stdout &&
      xfclose(ft->fp, ft->io_type) != 0 && result == SOX_SUCCESS) {
    lsx_fail("closing output or input stream failed: %s", strerror(errno));
    result = SOX_EOF;
  }
  {
    lsx_dsd_layout_state_t *state = lsx_dsd_layout_state(ft);
    if (state) sox_dsd_layout_free(state->layout);
  }
  free(ft->priv);
  free(ft->filename);
  free(ft->filetype);
  sox_delete_comments(&ft->oob.comments);

  free(ft);
  return result;
}

int sox_seek(sox_format_t * ft, sox_uint64_t offset, int whence)
{
  sox_uint64_t target;
  int rc;

  /* SEEK_CUR/END are intentionally unsupported. Public offsets count
   * interleaved samples; round to the preceding complete channel frame. */
  if (whence != SOX_SEEK_SET || !ft->signal.channels ||
      !ft->seekable || !ft->handler.seek)
    return SOX_EOF;
  target = offset - offset % ft->signal.channels;
  if (ft->signal.length != SOX_UNSPEC &&
      ft->signal.length != SOX_UNKNOWN_LEN &&
      target > ft->signal.length)
    return SOX_EOF;

  rc = (*ft->handler.seek)(ft, target);
  if (rc == SOX_SUCCESS)
    ft->olength = target;
  return rc;
}

static int strcaseends(char const * str, char const * end)
{
  size_t str_len = strlen(str), end_len = strlen(end);
  return str_len >= end_len && !strcasecmp(str + str_len - end_len, end);
}

typedef enum {None, M3u, Pls} playlist_t;

static playlist_t playlist_type(char const * filename)
{
  char * x, * p;
  playlist_t result = None;

  if (*filename == '|')
    return result;
  if (strcaseends(filename, ".m3u"))
    return M3u;
  if (strcaseends(filename, ".pls"))
    return Pls;
  x = lsx_strdup(filename);
  p = strrchr(x, '?');
  if (p) {
    *p = '\0';
    result = playlist_type(x);
  }
  free(x);
  return result;
}

sox_bool sox_is_playlist(char const * filename)
{
  return playlist_type(filename) != None;
}

int sox_parse_playlist(sox_playlist_callback_t callback, void * p, char const * const listname)
{
  sox_bool const is_pls = playlist_type(listname) == Pls;
  int const comment_char = "#;"[is_pls];
  size_t text_length = 100;
  char * text = lsx_malloc(text_length + 1);
  char * dirname = lsx_strdup(listname);
  char * slash_pos = LAST_SLASH(dirname);
  lsx_io_type io_type;
  FILE * file = xfopen(listname, "r", &io_type);
  char * filename;
  int c, result = SOX_SUCCESS;

  if (!slash_pos)
    *dirname = '\0';
  else
    *slash_pos = '\0';

  if (file == NULL) {
    lsx_fail("can't open playlist file `%s': %s", listname, strerror(errno));
    result = SOX_EOF;
  }
  else {
    do {
      size_t i = 0;
      size_t begin = 0, end = 0;

      while (isspace(c = getc(file)));
      if (c == EOF)
        break;
      while (c != EOF && !strchr("\r\n", c) && c != comment_char) {
        if (i == text_length)
          text = lsx_realloc(text, (text_length <<= 1) + 1);
        text[i++] = c;
        if (!strchr(" \t\f", c))
          end = i;
        c = getc(file);
      }
      if (ferror(file))
        break;
      if (c == comment_char) {
        do c = getc(file);
        while (c != EOF && !strchr("\r\n", c));
        if (ferror(file))
          break;
      }
      text[end] = '\0';
      if (is_pls) {
        char dummy;
        if (!strncasecmp(text, "file", (size_t) 4) && sscanf(text + 4, "%*u=%c", &dummy) == 1)
          begin = strchr(text + 5, '=') - text + 1;
        else end = 0;
      }
      if (begin != end) {
        char const * id = text + begin;

        if (*id == '|') {
          lsx_fail("piped commands are not permitted in playlist entries");
          result = SOX_EOF;
          c = EOF;
          continue;
        }

        if (!dirname[0] || is_url(id) || IS_ABSOLUTE(id))
          filename = lsx_strdup(id);
        else {
          filename = lsx_malloc(strlen(dirname) + strlen(id) + 2);
          sprintf(filename, "%s/%s", dirname, id);
        }
        if (sox_is_playlist(filename))
          sox_parse_playlist(callback, p, filename);
        else if (callback(p, filename))
          c = EOF;
        free(filename);
      }
    } while (c != EOF);

    if (ferror(file)) {
      lsx_fail("error reading playlist file `%s': %s", listname, strerror(errno));
      result = SOX_EOF;
    }
    if (xfclose(file, io_type) && io_type == lsx_io_url) {
      lsx_fail("error reading playlist file URL `%s'", listname);
      result = SOX_EOF;
    }
  }
  free(text);
  free(dirname);
  return result;
}

/*----------------------------- Formats library ------------------------------*/

enum {
  #define FORMAT(f) fmt_ ## f,
  #include "formats.h"
  #undef FORMAT
  NSTATIC_FORMATS
};

static sox_bool plugins_initted = sox_false;

#ifdef HAVE_LIBLTDL /* Plugin format handlers */
  #define MAX_DYNAMIC_FORMATS 42
  #define MAX_FORMATS (NSTATIC_FORMATS + MAX_DYNAMIC_FORMATS)
  #define MAX_FORMATS_1 (MAX_FORMATS + 1)
  #define MAX_NAME_LEN (size_t)32 /* To contain "lsx_%s_format_fn" */
                                  /* FIXME: Use vasprintf */
#else
  #define MAX_FORMATS_1
#endif

#define FORMAT(f) extern sox_format_handler_t const * lsx_##f##_format_fn(void);
#include "formats.h"
#undef FORMAT

static sox_format_tab_t s_sox_format_fns[MAX_FORMATS_1] = {
  #define FORMAT(f) {NULL, lsx_##f##_format_fn},
  #include "formats.h"
  #undef FORMAT
  {NULL, NULL}
};

const sox_format_tab_t *
sox_get_format_fns(void)
{
    return s_sox_format_fns;
}

#ifdef HAVE_LIBLTDL /* Plugin format handlers */
  static unsigned nformats = NSTATIC_FORMATS;

  static int init_format(const char *file, lt_ptr data)
  {
    lt_dlhandle lth = lt_dlopenext(file);
    const char *end = file + strlen(file);
    const char prefix[] = "sox_ng_fmt_";
    char fnname[MAX_NAME_LEN];
    const char *start = strstr(file, prefix);

    (void)data;
    if (start && (start += sizeof(prefix) - 1) < end) {
      int ret = snprintf(fnname, MAX_NAME_LEN,
          "lsx_%.*s_format_fn", (int)(end - start), start);
      if (ret > 0 && ret < (int)MAX_NAME_LEN) {
        union {sox_format_fn_t fn; lt_ptr ptr;} ltptr;
        ltptr.ptr = lt_dlsym(lth, fnname);
        lsx_debug("opening format plugin `%s': library %p, entry point %p\n",
            fnname, (void *)lth, ltptr.ptr);
        if (ltptr.fn && (ltptr.fn()->sox_lib_version_code & ~255) ==
            (SOX_LIB_VERSION_CODE & ~255)) { /* compatible version check */
          {
            sox_format_handler_t const * handler = ltptr.fn();
            char const *const *namep;

            /* For formats like sndfile and ffmpeg that have many
             * format handlers, register the format-specific ones
             * before the generic one so that, when sox_find_format() seeks
             * a handler for a filename extension, it finds the specific
             * one before the generic one.
             */
            for (namep = handler->names + 1; *namep; namep++) {
              /* Local version so as not to overwrite the one above */
              union {sox_format_fn_t fn; lt_ptr ptr;} ltptr;
              char name[MAX_NAME_LEN];

              sprintf(name, "lsx_%s_format_fn", *namep);
              ltptr.ptr = lt_dlsym(lth, name);
              if (ltptr.fn) {
                if (nformats == MAX_FORMATS) {
                  lsx_warn("too many plugin formats");
                  return -1;
                }
                s_sox_format_fns[nformats].name = *namep;
                s_sox_format_fns[nformats].fn = ltptr.fn;
                nformats++;
              }
            }
            /* Register the generic format handler last so that the
             * format-specific ones take precedence over it */
            if (nformats == MAX_FORMATS) {
              lsx_warn("too many plugin formats");
              return -1;
            }
            s_sox_format_fns[nformats].name = handler->names[0];
            s_sox_format_fns[nformats].fn = ltptr.fn;
            nformats++;
          }
        }
      }
    }
    return 0;
  }
#endif

int sox_format_init(void) /* Find & load format handlers.  */
{
  if (plugins_initted)
    return SOX_EOF;

  plugins_initted = sox_true;
#ifdef HAVE_LIBLTDL
  {
    char *pkglibdir = PKGLIBDIR;
    char *copy = NULL;
    int error = lt_dlinit();
    if (error) {
      lsx_fail("lt_dlinit failed with %d error(s): %s", error, lt_dlerror());
      return SOX_EOF;
    }

    /* A special case for when sox is run in the source directory without
     * being installed, from the wrapper generated by libtool.
     * The most obvious clue is that it prefixes LD_LIBRARY_PATH with
     * /home/martin/sox_ng/src/.libs
     */
    {
      char *ld_library_path = getenv("LD_LIBRARY_PATH");
      if (ld_library_path) {
        char *end;

        /* Libtool prefixes the uninstalled library directory whether or
         * not LD_LIBRARY_PATH was originally set. With an empty inherited
         * value it strips the trailing colon, leaving exactly /.../.libs.
         * Accept both forms without changing installed-plugin discovery. */
        copy = lsx_strdup(ld_library_path);
        end = strchr(copy, ':');
        if (!end) end = copy + strlen(copy);
        if (end - copy >= 6 && !memcmp(end - 6, "/.libs", 6)) {
          *end = '\0';
          pkglibdir = copy;
        }
      }
    }

    lt_dlforeachfile(pkglibdir, init_format, NULL);
    free(copy);
  }
#endif
  return SOX_SUCCESS;
}

void sox_format_quit(void) /* Cleanup things.  */
{
#ifdef HAVE_LIBLTDL
  int ret;
  if (plugins_initted && (ret = lt_dlexit()) != 0)
    lsx_fail("lt_dlexit failed with %d error(s): %s", ret, lt_dlerror());
  plugins_initted = sox_false;
  nformats = NSTATIC_FORMATS;
#endif
}

/* Find a named format in the formats library.
 *
 * (c) 2005-9 Chris Bagwell and SoX contributors.
 * Copyright 1991 Lance Norskog And Sundry Contributors.
 *
 * This source code is freely redistributable and may be used for any
 * purpose.  This copyright notice must be maintained.
 *
 * Lance Norskog, Sundry Contributors, Chris Bagwell and SoX contributors
 * are not responsible for the consequences of using this software.
 */
sox_format_handler_t const * sox_find_format(char const * name0, sox_bool no_dev)
{
  size_t f, n;

  if (name0) {
    char * name = lsx_strdup(name0);
    char * pos = strchr(name, ';');
    if (pos) /* Use only the 1st clause of a mime string */
      *pos = '\0';
    for (f = 0; s_sox_format_fns[f].fn; ++f) {
      sox_format_handler_t const * handler = s_sox_format_fns[f].fn();

      if (!(no_dev && (handler->flags & SOX_FILE_DEVICE)))
        for (n = 0; handler->names[n]; ++n)
          if (!strcasecmp(handler->names[n], name)) {
            free(name);
            return handler;                 /* Found it. */
          }
    }
    free(name);
  }
  if (sox_format_init() == SOX_SUCCESS)   /* Try again with plugins */
    return sox_find_format(name0, no_dev);
  return NULL;
}
