/* libSoX ffmpeg file formats
 *
 * Copyright (c) 2024 Martin Guy <sox_ng@fastmail.com>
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

#if USING_FFMPEG
/* "configure" checks that we HAVE_POPEN */

#include <ctype.h>
#include <unistd.h>
#if HAVE_PIPE && HAVE_FORK
#include <signal.h>
#if HAVE___FREADAHEAD
#include <stdio_ext.h>
#endif
#endif

extern sox_format_handler_t const * lsx_au_format_fn(void);

#if HAVE_PIPE && HAVE_FORK
static void feed_write(int fd, char const * p, size_t n)
{
  while (n) {
    ssize_t written = write(fd, p, n);
    if (written < 0) {
      if (errno == EINTR)
        continue;
      _exit(errno == EPIPE ? LSX_FEED_UNWANTED : LSX_FEED_FAILED);
    }
    p += written;
    n -= (size_t)written;
  }
}

/* The number of bytes that stdio has read from fp's descriptor and not
 * yet returned, or -1 if this C library does not tell. */
static long stdio_read_ahead(FILE * fp)
{
#if defined __GLIBC__
#ifndef _IO_IN_BACKUP
#define _IO_IN_BACKUP 0x100   /* as in glibc's libio.h */
#endif
  if (fp->_flags & _IO_IN_BACKUP)   /* bytes given back with ungetc() */
    return -1;
  return (long)(fp->_IO_read_end - fp->_IO_read_ptr);
#elif defined __APPLE__
  if (fp->_ub._base)                /* bytes given back with ungetc() */
    return -1;
  return fp->_r > 0 ? (long)fp->_r : 0;
#elif HAVE___FREADAHEAD
  return (long)__freadahead(fp);
#else
  (void)fp;
  return -1;
#endif
}

/* In a child process: write to out the bytes of the input that
 * autodetection has already read and kept, then the rest of the input.
 * Leave only with _exit(): the stdio buffers are copies of the parent's
 * and must not be flushed a second time. */
static void feed_decoder(sox_format_t * ft, int out)
{
  FILE * in = (FILE *)ft->fp;
  long ahead = stdio_read_ahead(in);
  char buf[8192];
  int fd;

  /* A decoder that stops reading is not a failure of this process. */
  signal(SIGPIPE, SIG_IGN);
  /* Hold no other descriptor open, in particular stdout's. */
  for (fd = 1; fd < 1024; ++fd)
    if (fd != out && fd != 2 && fd != fileno(in))
      close(fd);
  if (ft->pending_count)
    feed_write(out, (char const *)ft->pending_bytes, ft->pending_count);
  if (ahead < 0) {
    /* Unknown: read through stdio. fread() waits for a full buffer, so
     * the decoder can get the input later than it is written. */
    for (;;) {
      size_t n = fread(buf, (size_t)1, sizeof(buf), in);
      feed_write(out, buf, n);
      if (n < sizeof(buf)) {
        if (feof(in))
          _exit(LSX_FEED_DONE);
        if (ferror(in)) {
          if (errno != EINTR)
            _exit(LSX_FEED_FAILED);
          clearerr(in);
        }
      }
    }
  }
  /* What stdio holds comes first; fread() returns it without reading the
   * descriptor. Then read the descriptor, and pass on each part as soon as
   * it arrives. */
  while (ahead > 0) {
    size_t n = fread(buf, (size_t)1,
        (size_t)ahead < sizeof(buf) ? (size_t)ahead : sizeof(buf), in);
    if (n == 0)
      _exit(LSX_FEED_FAILED);
    feed_write(out, buf, n);
    ahead -= (long)n;
  }
  for (;;) {
    ssize_t n = read(fileno(in), buf, sizeof(buf));
    if (n > 0)
      feed_write(out, buf, (size_t)n);
    else if (n == 0)
      _exit(LSX_FEED_DONE);
    else if (errno != EINTR)
      _exit(LSX_FEED_FAILED);
  }
}

/* If stdin is a file, give FFmpeg its descriptor at stdio's logical
 * position. Autodetection read ahead and rewound, and stdio may have only
 * moved within its buffer, leaving the descriptor further on. FFmpeg then
 * reads stdin itself and can seek in it, as some formats need (MP4 with its
 * index at the end, for example). */
static sox_bool stdin_at_logical_position(sox_format_t * ft)
{
  FILE * fp = (FILE *)ft->fp;
  off_t position;

  if (!ft->seekable || ft->pending_count)
    return sox_false;
  position = ftello(fp);
  return position >= 0 && lseek(fileno(fp), position, SEEK_SET) == position;
}
#endif

/*
 * Open file with ffmpeg
 */
static int startread_ffmpeg(sox_format_t * ft, sox_bool info_only)
{
  FILE *source = ft->fp, *decoder;
  char *command_argv[] = {
    "ffmpeg",
    "-loglevel", "quiet",
    "-nostdin",
    "-strict", "-2",
    "-i", NULL,
    "-f", "au",
    NULL, NULL, NULL, NULL
  };
#define filename_index 7   /* the NULL after "-i" */
  unsigned output_index = 10;

  command_argv[filename_index] = ft->filename;
  /* Information queries need the AU header, not the complete decode.
   * Let FFmpeg finish normally after one audio frame, so we can check
   * its real exit status without inducing a broken output pipe. */
  if (info_only) {
    command_argv[output_index++] = "-frames:a";
    command_argv[output_index++] = "1";
  }
  command_argv[output_index] = "-";

  /* Which process reads the input:
   * - A file or URL by name: FFmpeg opens it itself.
   * - stdin that is a file: FFmpeg reads the descriptor itself (see
   *   stdin_at_logical_position()).
   * - Any other stdin, or an input by name that cannot seek, such as a
   *   FIFO: FFmpeg could not get back the bytes that autodetection has read
   *   from it, and kept in the replay buffer and in stdio's. FFmpeg reads
   *   "-" from a pipe instead, fed by a child process with those bytes and
   *   then the rest. The feeder is collected with FFmpeg when the input
   *   closes, and the caller's stdin descriptor is left as it is.
   */
#if HAVE_PIPE && HAVE_FORK
  if (strcmp(ft->filename, "-") == 0 ? !stdin_at_logical_position(ft) :
      ft->io_type == lsx_io_file && !ft->seekable && source) {
    int feed[2]; /* [0] is the read end, [1] the write end */
    pid_t feeder;

    if (pipe(feed) != 0) {
      lsx_fail_errno(ft, errno, "cannot make a pipe to feed ffmpeg");
      return SOX_EOF;
    }
    feeder = fork();
    if (feeder < 0) {
      int fork_errno = errno;
      close(feed[0]);
      close(feed[1]);
      lsx_fail_errno(ft, fork_errno, "cannot fork to feed ffmpeg");
      return SOX_EOF;
    }
    if (feeder == 0) {
      close(feed[0]);
      feed_decoder(ft, feed[1]);
    }
    close(feed[1]);
    command_argv[filename_index] = "-";
    decoder = lsx_popen_input(command_argv, feed[0], feeder);
    close(feed[0]);
  }
  else
    decoder = lsx_popen(command_argv, 'r', filename_index);
#else
  if (strcmp(ft->filename, "-") == 0 && !ft->seekable)
    lsx_warn("when stdin is a pipe, bypass filetype autodetection using -t ffmpeg -");
  decoder = lsx_popen(command_argv, 'r', filename_index);
#endif
  if (!decoder) {
    lsx_fail_errno(ft, errno, "could not create a pipe for ffmpeg");
    return SOX_EOF;
  }

  /* FFmpeg has its own input and produces a new, nonseekable AU stream.
   * The probing stream and any replayed probe bytes belong to the old
   * input, not to the decoder's output. Keep stdin owned by the caller. */
  ft->fp = decoder;
  ft->seekable = sox_false;
  ft->tell_off = 0;
  ft->data_start = 0;
  lsx_discard_pending(ft);
  if (source && source != stdin) {
    int status;
    /* A URL was opened only to probe its format; FFmpeg opens it again.
     * Abandon the redundant downloader, rather than wait for all its data. */
    if (ft->io_type == lsx_io_url) lsx_abort_child_pipe(source);
    status = lsx_close_pipe_or_file(source, ft->io_type == lsx_io_pipe);
    if (status == -1) {
      lsx_fail_errno(ft, errno, "could not close ffmpeg probing stream");
      return SOX_EOF;
    }
  }
  ft->io_type = lsx_io_pipe;
  return lsx_au_format_fn()->startread(ft);
}

int lsx_ffmpeg_startread(sox_format_t *ft)
{
  return startread_ffmpeg(ft, sox_false);
}

/* True if ft reads stdin through FFmpeg. Its stream is then FFmpeg's
 * output, but stdin stays reserved for it until it is closed. */
sox_bool lsx_ffmpeg_reads_stdin(sox_format_t const *ft)
{
  return (ft->handler.startread == lsx_ffmpeg_startread ||
          ft->handler.startread == lsx_ffmpeg_startread_info) &&
         ft->filename && !strcmp(ft->filename, "-");
}

int lsx_ffmpeg_startread_info(sox_format_t *ft)
{
  if (startread_ffmpeg(ft, sox_true) != SOX_SUCCESS)
    return SOX_EOF;
  /* The bounded output must reach EOF, and the child must exit successfully.
   * Do this before returning any metadata to the information command. */
  if (lsx_finalize_child_read(ft) != SOX_SUCCESS) {
    lsx_fail_errno(ft, SOX_EOF, "ffmpeg information query failed");
    return SOX_EOF;
  }
  return SOX_SUCCESS;
}

LSX_FORMAT_HANDLER(ffmpeg)
{
  static char const * const names[] = {
    "ffmpeg", /* Special type to force use of ffmpeg */
    /* Names of the format-specific handlers below */
    "3gp", "3g2",
    "aa", "aac", "ac3", "act", "adts", "adx", "ape", "apm", "aptx", "argo_asf",
    "asf", "ast", "avi", "dfpwm", "dts",
    "ea", "eac3", "f4v", "flv", "gxf", "ism", "kvag",
    "m4a", "m4v", "mkv", "mlp", "mov", "mp4", "mpeg", "mpegts", "mxf_opatom",
    "nut", "oga", "ra", "rm", "rso",
    "sbc", "smjpeg", "spdif", "spx", "tta", "vag", "wma", "wsaud", "wtv",
    /* Other audio filename extensions that ffmpeg can decode */
    /* Ripped out because when they are dynamic modules, static ffmpeg
     * usurps them and renders them read-only
     "caf", "flac", "ircam", "mp2", "mp3", "ogg", "sox", "voc", "w64", "wv",
     */
    NULL
  };
  static sox_format_handler_t handler;

  handler = *lsx_au_format_fn();
  handler.description = "Pseudo format to use ffmpeg";
  handler.names = names;
  handler.startread = lsx_ffmpeg_startread;
  handler.write_formats = NULL;
  handler.startwrite = NULL;
  handler.write = NULL;
  handler.stopwrite = NULL;
  handler.seek = NULL;

  return &handler;
}

/* All the formats that ffmpeg handles that sox doesn't otherwise,
 * created with yet more macros because there are too many!
 * This lets us add a description for --help-format and
 * lets us autodetect them from their header contents in formats.c
 *
 * For example, the "3gp" macro expands to:
LSX_FORMAT_HANDLER(3gp)
{
  static char const * const names[] = { "3gp", "3gpp", NULL };
  static sox_format_handler_t handler;

  handler = *lsx_ffmpeg_format_fn();
  handler.description = "Third Generation Partnership Project"
  handler.names = names;
  return &handler;
}
 */

#define FFMPEG_FORMAT(name) \
LSX_FORMAT_HANDLER(name) \
{ static char const * const names[] = {

#define FFMPEG_DESCRIPTION , NULL}; \
  static sox_format_handler_t handler; \
  handler = *lsx_ffmpeg_format_fn(); \
  handler.description =

#define FFMPEG_ENDFORMAT ; \
  handler.names = names; \
  return &handler; \
}

FFMPEG_FORMAT(3gp) "3gp", "3gpp"
FFMPEG_DESCRIPTION "Third Generation Partnership Project"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(3g2) "3g2", "3gp2", "3gpp2"
FFMPEG_DESCRIPTION "Third Generation Partnership Project 2"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(aa) "aa", "aax"
FFMPEG_DESCRIPTION "Audible Audiobook"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(aac) "aac"
FFMPEG_DESCRIPTION "Advanced Audio Coding"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(ac3) "ac3"
FFMPEG_DESCRIPTION "Audio Codec 3 (Dolby Digital)"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(act) "act"
FFMPEG_DESCRIPTION "G729A speech compression"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(adts) "adts"
FFMPEG_DESCRIPTION "Audio Data Transport Stream"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(adx) "adx"
FFMPEG_DESCRIPTION "CRI ADX"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(ape) "ape"
FFMPEG_DESCRIPTION "Monkey's Audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(apm) "apm"
FFMPEG_DESCRIPTION "Ubisoft Rayman 2 APM"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(aptx) "aptx", "aptxhd"
FFMPEG_DESCRIPTION "Audio Processing Technology for Bluetooth"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(argo_asf) "argo_asf"
FFMPEG_DESCRIPTION "Argonaut Games ASF"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(asf) "asf"
FFMPEG_DESCRIPTION "Advanced Systems Format"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(ast) "ast"
FFMPEG_DESCRIPTION "AST (Audio Stream)"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(avi) "avi"
FFMPEG_DESCRIPTION "Audio Video Interleaved"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(dfpwm) "dfpwm"
FFMPEG_DESCRIPTION "Dynamic Filter Pulse Width Modulation"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(dts) "dts"
FFMPEG_DESCRIPTION "Digital Theatre Systems"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(ea) "ea"
FFMPEG_DESCRIPTION "Electronic Arts Multimedia"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(eac3) "eac3"
FFMPEG_DESCRIPTION "Enhanced AC-3 Audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(f4v) "f4v"
FFMPEG_DESCRIPTION "F4V MOV file"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(flv) "flv", "kux"
FFMPEG_DESCRIPTION "Macromedia Flash Video"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(gxf) "gxf"
FFMPEG_DESCRIPTION "General eXchange Format"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(ism) "ism"
FFMPEG_DESCRIPTION "ISM streaming video"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(kvag) "kvag"
FFMPEG_DESCRIPTION "Simon & Schuster Interactive VAG"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(m4a) "m4a"
FFMPEG_DESCRIPTION "MPEG-4 Audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(m4v) "m4v"
FFMPEG_DESCRIPTION "MPEG-4 Video"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(mkv) "mkv", "webm"
FFMPEG_DESCRIPTION "Matroska / WebM"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(mlp) "mlp"
FFMPEG_DESCRIPTION "Meridian Lossless Packing"
FFMPEG_ENDFORMAT

/* "Registered extensions" according to ffmpeg-formats(1) are these plus
 *  mp4, m4a, 3gp, 3g2, f4v which we handle separately to give them names */
FFMPEG_FORMAT(mov) "mov", "mj2", "m4b", "ism", "isma", "ismv", "psp"
FFMPEG_DESCRIPTION "Quicktime / ISO/IEC Base Media File"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(mp4) "mp4"
FFMPEG_DESCRIPTION "MPEG-4 video"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(mpeg) "mpg", "mpeg", "vcd", "svcd", "vob", "dvd"
FFMPEG_DESCRIPTION "MPEG program stream"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(mpegts) "mpegts"
FFMPEG_DESCRIPTION "MPEG Transport Stream"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(mxf_opatom) "mxf", "mxf_opatom"
FFMPEG_DESCRIPTION "Material eXchange Format Operational Pattern OP1A \"OP-Atom\" format (SMPTE 390M)"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(nut) "nut"
FFMPEG_DESCRIPTION "NUT Container Format"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(oga) "oga"
FFMPEG_DESCRIPTION "Ogg Audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(ra)  "ra"
FFMPEG_DESCRIPTION "RealAudio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(rm)  "rm"
FFMPEG_DESCRIPTION "RealMedia"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(rso) "rso"
FFMPEG_DESCRIPTION "Lego Mindstorms RSO"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(sbc) "sbc"
FFMPEG_DESCRIPTION "Bluetooth SIG low-complexity subband codec audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(smjpeg) "smjpeg"
FFMPEG_DESCRIPTION "Loki SDL MJPEG"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(spdif) "spdif"
FFMPEG_DESCRIPTION "IEC 61937 S/PDIF"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(spx) "spx", "speex"
FFMPEG_DESCRIPTION "Ogg Speex"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(tta) "tta"
FFMPEG_DESCRIPTION "True Audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(vag) "vag"
FFMPEG_DESCRIPTION "Sony PS2 VAG"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(wma) "wma"
FFMPEG_DESCRIPTION "Windows Media Audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(wsaud) "wsaud"
FFMPEG_DESCRIPTION "Westwood Studios audio"
FFMPEG_ENDFORMAT

FFMPEG_FORMAT(wtv) "wtv"
FFMPEG_DESCRIPTION "Windows Television"
FFMPEG_ENDFORMAT

#endif
