/* SoX - The Swiss Army Knife of Audio Manipulation.
 *
 * This is the main function for the SoX command line programs:
 *   sox, play, rec, soxi (also legacy _ng aliases).
 *
 * Copyright 1998-2009 Chris Bagwell and SoX contributors
 * Copyright 1991 Lance Norskog And Sundry Contributors
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General
 * Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "soxconfig.h"
#include "sox_ng.h"
#include "sox_dsd.h"
#include "dsd.h"
#include "dsd_decode.h"
#include "dsd_coremath_gain.h"
#include "dsd_f64_decode.h"
#include "dsd_team.h"
#include "dsd_packed.h"
#include "dsd_fir_batch.h"
#include "pcmdsd.h"
#include "dsd_sdm7.h"
#include "sdm.h"
#include "dsd_stats.h"
#include "pcm_f64_io.h"
#include "effects_f64.h"
#include "wav-size.h"
#include "dsd_layout_query.h"
#include "util.h"
#include "softvol.h"
#include "win32-unicode.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>

#ifdef HAVE_FCNTL_H
#include <fcntl.h>
#endif

#ifdef HAVE_SYS_STAT_H
#include <sys/stat.h>
#endif

#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
#include <dirent.h>
#endif

/* The Linux FD_ISSET() manual says that newer POSIX systems need sys/select.h
 * but older systems did not. */
#ifdef HAVE_SYS_SELECT_H
#include <sys/select.h>
#endif

#if defined(HAVE_WIN32_GLOB_H)
  #include "win32-glob.h"
  #define HAVE_GLOB_H 1
#elif defined(HAVE_GLOB_H)
  #include <glob.h>
#endif

#ifdef HAVE_STROPTS_H
#  include <stropts.h>
#endif

#ifdef HAVE_IO_H
  #include <io.h>
#endif

#if HAVE_SUN_AUDIO
#ifdef HAVE_SUN_AUDIOIO_H
  #include <sun/audioio.h>
  #define HAVE_AUDIOIO_H 1
#else
#ifdef HAVE_SYS_AUDIOIO_H
  typedef unsigned int u_int;
  typedef unsigned char u_char;
  #include <sys/audioio.h>
  #define HAVE_AUDIOIO_H 1
#endif
#endif
#endif

#ifdef HAVE_SYS_SOUNDCARD_H
  #include <sys/soundcard.h>
  #define HAVE_SOUNDCARD_H 1
#else
#ifdef HAVE_MACHINE_SOUNDCARD_H
  #include <machine/soundcard.h>
  #define HAVE_SOUNDCARD_H 1
#endif
#endif

#ifdef HAVE_SYS_TIME_H
  #include <sys/time.h>
#endif

#ifdef HAVE_SYS_UTSNAME_H
  #include <sys/utsname.h>
#endif

#ifdef HAVE_UNISTD_H
  #include <unistd.h>
#endif

#ifdef HAVE_SYS_IOCTL_H
  #include <sys/ioctl.h>
#endif

#ifdef HAVE_GETTIMEOFDAY
  #define TIME_FRAC 1e6
#else
  #ifdef HAVE_SYS_TIMEB_H
    #include <sys/timeb.h>
  #endif
  #define timeval timeb
  #define gettimeofday(a,b) ftime(a)
  #define tv_sec time
  #define tv_usec millitm
  #define TIME_FRAC 1e3
#endif

#if !defined(HAVE_CONIO_H) && !defined(HAVE_TERMIOS_H) && (defined(_MSC_VER) || defined(__MINGW32__))
#define HAVE_CONIO_H 1
#endif

#ifdef HAVE_CONIO_H
/* _kbhit and _getch */
#include <conio.h>
#undef HAVE_TERMIOS_H
#endif

#ifdef _MSC_VER
#define IS_REGULAR_FILE(f)   ((f.st_mode & S_IFMT) == S_IFREG)
#else
#define IS_REGULAR_FILE(f)   (S_ISREG(f.st_mode))
#endif

#define SOX_OPTS "SOX_OPTS"
static lsx_getopt_t optstate;

/* argv[0] options */
static enum {sox_sox, sox_play, sox_rec, sox_soxi} sox_mode;


/* gopts */

static enum {
  sox_sequence, sox_concatenate, sox_mix, sox_mix_power,
  sox_merge, sox_multiply, sox_default
} combine_method = sox_default;
static enum { sox_single, sox_multiple } output_method = sox_single;
#define is_serial(m) ((m) <= sox_concatenate)
#define is_parallel(m) (!is_serial(m))
static sox_bool no_clobber = sox_false, interactive = sox_false;
static sox_bool uservolume = sox_false;
typedef enum {RG_off, RG_track, RG_album, RG_default} rg_mode;
static lsx_enum_item const rg_modes[] = {
  LSX_ENUM_ITEM(RG_,off)
  LSX_ENUM_ITEM(RG_,track)
  LSX_ENUM_ITEM(RG_,album)
  {0, 0}};
static rg_mode replay_gain_mode = RG_default;
static sox_option_t show_progress = sox_option_default;

/* Input & output files */

/* Zero-spill reference lane with per-input decoders (dsd_lane.c): the
 * input combiner is the lane source and emits continued and reference
 * words. Set before the combiner starts its inputs. */
static sox_bool dsd_input_lane = sox_false;

/* P08: a decoder is owned by one physical input, not by the combiner or
 * a graph effect.  Reader metadata remains native throughout its lifetime. */
typedef struct {
  lsx_dsd_f64_decode decoder;
  sox_sample_t *native;
  sox_dsd_packed_block_t packed;
  sox_bool use_packed;
  double *pcm;
  double *pcm_ref; /* zero-spill lane: the paired decoder's reference words */
  size_t pending, cursor;
  unsigned channels;
  uint64_t native_seen, native_expected;
  sox_bool native_length_known;
  uint64_t clips;
  double peak;
  sox_bool eof, done, failed, threads_asked;
  char broken[256];  /* the source failed: this after the PCM of what came */
} dsd_input_adapter_t;

typedef struct {
  char * filename;

  /* fopts */
  char const * filetype;
  sox_signalinfo_t signal;
  sox_encodinginfo_t encoding;
  double volume;
  double replay_gain;
  sox_oob_t oob;
  sox_bool no_glob;
  sox_bool named_dsd_rate; /* -r dsdNNN was supplied for this file. */

  sox_format_t * ft;  /* libSoX file descriptor */
  uint64_t volume_clips;
  rg_mode replay_gain_mode;
  dsd_input_adapter_t *dsd_adapter;
  lsx_dsd_stats *dsd_source_stats;
  uint32_t dsd_target_hz;
  lsx_dsd_decode dsd_profile;
  lsx_dsd_level dsd_level;
  lsx_dsd_bandwidth dsd_bandwidth;
  lsx_dsd_clip dsd_clip;
} file_t;

static file_t * * files = NULL; /* Array tracking input and output files */
#define ofile files[file_count - 1]
static size_t file_count = 0;
static size_t input_count = 0;
static size_t output_count = 0;

/* Effects */

/* We parse effects into a temporary effects table and then place into
 * the real effects chain.  This allows scanning all effects to give
 * hints to what input effect options should be as well as determining
 * when mixer or resample effects need to be auto-inserted as well.
 */
static sox_effect_t **user_efftab = NULL;
static size_t user_efftab_size = 0;
/* Only still-owned, untransferred effect objects remain non-NULL. */
static size_t user_effects_created = 0;
static sox_effects_chain_t *effects_chain = NULL;
static sox_effect_t *save_output_eff = NULL;

static struct { char *name; int argc; char **argv; size_t argv_size; } **user_effargs = NULL;
static size_t *user_effargs_size = NULL;  /* array: size of user_effargs for each chain */
/* Size of memory structures related to effects arguments (user_effargs[i],
 * user_effargs[i][j].argv) to be extended in steps of EFFARGS_STEP */
#define EFFARGS_STEP 8
static size_t *nuser_effects = NULL;  /* array: number of effects in each chain */
static size_t current_eff_chain = 0;
static size_t eff_chain_count = 0;
static sox_bool very_first_effchain = sox_true;
  /* Indicates that not only the first effects chain is in effect (hrm), but
     also that it has never been restarted. Only then we may use the
     optimize_trim() hack. */
static char *effects_filename = NULL;
static char * play_rate_arg = NULL;
static char *norm_level = NULL;
static char *dsd_layout_assignment = NULL;
static sox_bool dsd_layout_loss_warn = sox_false;
static lsx_dsd_policy dsd_policy = {
  .mode=LSX_DSD_MODE_AUTO,
  /* D7/AM1: DSD64/128 retain v1 FIRs; DSD256+ use 1.1.2 mastering. */
  .decode=LSX_DSD_PROFILE_MASTERING,
  .encode=LSX_DSD_ENCODE_MASTERING,
  .sdm12_workers=LSX_SDM12_DEFAULT_WORKERS,
  .sdm7_workers=LSX_SDM7_DEFAULT_WORKERS,
  .level=LSX_DSD_LEVEL_PRESERVE,
  .clip=LSX_DSD_CLIP_WARN,
  .headroom=LSX_DSD_HEADROOM_NONE,
  .bandwidth=LSX_DSD_BANDWIDTH_ADAPT
};
static sox_bool dsd_mode_explicit = sox_false, dsd_plan_only = sox_false;
static lsx_precision_policy precision_requested = LSX_PRECISION_AUTO;
static sox_bool precision_explicit = sox_false;
static sox_bool dsd_dop_requested = sox_false;
static sox_bool dsd_new_policy_explicit = sox_false;
static char *dsd_report_path = NULL;
/* A FIFO's reader would see EOF if we closed its only writer after probing
 * it. Retain nonregular report streams until the report is published. */
static FILE *dsd_report_retained_stream = NULL;
/* CLI-owned, opt-in evidence collection. A report is never an audio sink. */
static lsx_dsd_report_context *dsd_report_ctx;
static lsx_dsd_plan dsd_report_plan; /* NATIVE-mode plan, not active routing. */
static sox_bool dsd_report_active, dsd_report_published;
static sox_bool dsd_report_destination_checked;
/* Read-only CLI scan, computed before file-option parsing can exit. */
static sox_bool dsd_report_stdout_cli_conflict;
static sox_bool dsd_report_cli_carrier_conflict;
/* A one-shot effects stream must be checked by its real reader, not previewed. */
static sox_bool dsd_report_effects_unverified;
/* A certified refusal is distinct from an I/O or DSP failure after commit. */
static sox_bool dsd_report_refused;
static uint64_t dsd_adapter_clips_total, dsd_output_clip_total;
static sox_output_message_handler_t dsd_report_previous_message_handler;
static char dsd_report_actual_descriptor[160];
static void dsd_report_message(unsigned level,const char *file,
    const char *fmt,va_list args)
{
  va_list copy;
  /* Terminal verbosity does not gate the error cause in a requested report. */
  if (level==1 || level<=sox_get_globals()->verbosity) {
    va_copy(copy,args);
    lsx_dsd_report_note_message(level,fmt,copy);
    va_end(copy);
  }
  if (dsd_report_previous_message_handler)
    dsd_report_previous_message_handler(level,file,fmt,args);
}

static int dsd_report_publish(char const *status);
static void dsd_report_early_success_exit(void);
static void dsd_report_validate_destination(void);
static void dsd_report_preflight_destination(void);
static int dsd_report_preflight_writable(void);
static void dsd_report_check_open_output_alias(void);
static sox_bool dsd_report_cli_audio_on_stdout(int, char **, const char *,
    const char *);
static void dsd_report_discover_options(int, char **, sox_bool *, char **,
    sox_bool *, char **);
static sox_bool dsd_report_cli_path_conflict(int, char **, const char *,
    const char *);
static sox_bool dsd_report_effects_file_conflict(const char *, const char *);
static sox_bool dsd_report_stdin_shares_stdout(void);
static sox_bool dsd_report_stdin_alias(const char *);
static sox_bool dsd_report_effect_args_conflict(int, char **, int, const char *);
static sox_bool dsd_report_file_path_alias(const char *, const char *);
static sox_bool dsd_report_multiple_output_alias(const char *, const char *);
static int dsd_observe_input(file_t *f,const sox_sample_t *samples,size_t n);
static void dsd_decode_failed_at(file_t *f,lsx_dsd_f64_decode *d,uint64_t pcm);

/* Automatic planning is limited to DSD endpoints and DSD controls;
 * PCM-only SoX processing keeps its original execution path. */
static sox_bool dsd_preflight_enabled(void)
{
  return dsd_plan_only || dsd_mode_explicit || dsd_new_policy_explicit ||
      precision_explicit ||
      dsd_report_path != NULL;
}

/* The only inserted routing is an explicitly planned mask-order permutation;
 * the matching layout is installed before the writer serializes its header. */
static unsigned *dsd_output_permutation = NULL;
static unsigned dsd_output_permutation_count = 0;
/* One authoritative resolved plan lives until the next effects-chain build.
 * The planner owns no effect instances and its names are static handlers. */
static lsx_dsd_plan dsd_runtime_plan;
static sox_bool dsd_runtime_active = sox_false;
static sox_bool dsd_native_pcm_active = sox_false; /* 05A PCM-only strict64 */
static size_t *dsd_decode_before;
static size_t *dsd_encode_before; /* planned step index + 1, not a guessed encoder */
static sox_bool dsd_consume_leading;
static lsx_dsd_output_target dsd_cleanup_target;
static void dsd_report_observe_output(const sox_format_t *ft)
{
  struct stat st;
  const char *kind="uninspectable", *seek="unknown seekability";
  int fd;
  lsx_dsd_output_target_capture(&dsd_cleanup_target,ft);
  if (!dsd_report_active || !ft) return;
  if (ft->io_type!=lsx_io_file || !ft->fp) {
    snprintf(dsd_report_actual_descriptor,sizeof(dsd_report_actual_descriptor),
        "actual handler-managed output descriptor");
    dsd_report_plan.precision_descriptor_status=dsd_report_actual_descriptor;
    dsd_runtime_plan.precision_descriptor_status=dsd_report_actual_descriptor;
    return;
  }
  fd=fileno((FILE *)ft->fp);
  if (fd>=0 && !fstat(fd,&st)) {
    kind=S_ISREG(st.st_mode)?"regular-file":
        S_ISFIFO(st.st_mode)?"pipe":"other";
    seek=ft->seekable?"seekable":"nonseekable";
  }
  snprintf(dsd_report_actual_descriptor,sizeof(dsd_report_actual_descriptor),
      "actual retained %s descriptor, %s",kind,seek);
  dsd_report_plan.precision_descriptor_status=dsd_report_actual_descriptor;
  dsd_runtime_plan.precision_descriptor_status=dsd_report_actual_descriptor;
}


/* Flowing */

static sox_signalinfo_t combiner_signal, ofile_signal_options;
static sox_encodinginfo_t combiner_encoding, ofile_encoding_options;
static uint64_t mixing_clips = 0;
static size_t current_input = 0;
static uint64_t input_wide_samples = 0;
static uint64_t read_wide_samples = 0;
static uint64_t output_samples = 0;
static sox_bool input_eof = sox_false;
static sox_bool output_eof = sox_false;
static sox_bool user_abort = sox_false;
static sox_bool user_skip = sox_false;
static sox_bool user_restart_eff = sox_false;
static int success = 0;
static int cleanup_called = 0;
static sox_sample_t omax[2], omin[2];

/* A planned graph uses negotiated output metadata before the destination
 * exists. The writer and graph own separate checked claims; the preview
 * never owns a descriptor and cleanup must never pass it to sox_close. */
static struct {
  char *path;
  sox_oob_t oob;
  sox_dsd_layout_t *layout;
  sox_format_t preview;
  uint64_t writer_hold;
  sox_int32_t rng_at_open;
  int graph_started;
} pending_output;
static sox_format_t *graph_output(void)
{
  return pending_output.path ? &pending_output.preview : ofile->ft;
}
static int commit_output_file(void);
static void discard_pending_output(void);

/* A failed finalization can no longer inspect ft after sox_close frees it.
 * Use the same regular-file-only policy as cleanup(), before closing. */
static void dsd_adapter_destroy(file_t *f);
static int close_output_checked(void)
{
  sox_format_t *ft = ofile->ft;
  struct stat st;
  char *regular_path = !dsd_cleanup_target.active && !lsx_dsd_stage_active() &&
      ft->io_type == lsx_io_file &&
      !lsx_stat(ft->filename, &st) && IS_REGULAR_FILE(st) ?
      lsx_strdup(ft->filename) : NULL;
  dsd_output_clip_total=ft->clips;
  int result = sox_close(ft);
  ofile->ft = NULL; /* sox_close frees the handle, even on failure. */
  if (result != SOX_SUCCESS) {
    lsx_fail("P07: output finalization failed");
    if (regular_path) lsx_unlink(regular_path);
  }
  free(regular_path);
  if (lsx_dsd_stage_finish(result==SOX_SUCCESS)) result=SOX_EOF;
  lsx_dsd_output_target_release(&dsd_cleanup_target,result!=SOX_SUCCESS);
  lsx_dsd_job_memory_end();
  return result;
}

#ifdef HAVE_TERMIOS_H
#include <termios.h>
static struct termios original_termios;
static sox_bool original_termios_saved = sox_false;
#endif

static sox_bool stdin_is_a_tty, is_player, is_guarded, do_guarded_norm, no_dither, reported_sox_opts;

struct timeval load_timeofday;

/* User-effect shells have not transferred ownership to the effects chain.
 * getopts may have run, and a start callback may even have entered before
 * exiting on an allocation error, but the shell is never a flows[] array.
 * Releasing it as one would an initialized chain causes stop callbacks to
 * access uninitialized state and can index past the single shell object. */
static void discard_user_effect(sox_effect_t *effect)
{
  if (!effect) return;
  effect->flows=0;
  sox_delete_effect(effect);
}

static void cleanup(void)
{
  size_t i;

  if (!success && !reported_sox_opts) {
    char const * env_opts = getenv(SOX_OPTS);
    if (env_opts && *env_opts)
      lsx_report("used "SOX_OPTS"=%s", env_opts);
  }
  {
    uint64_t grown,kept;
    lsx_dsd_memory_growth(&grown,&kept);
    if (grown) lsx_debug("memory after the optional claims: %" PRIu64 " of %" PRIu64 " bytes kept for it",
        grown,kept);
  }
  /* A job that fails before its output is opened leaves the path alone. */
  if (pending_output.path) discard_pending_output();
  /* Effect stop has already captured graph conversion identities. Input
   * adapters are retired first, while native stream metadata is still live. */
  for (i=0;i<input_count;i++) dsd_adapter_destroy(files[i]);
  /* Not on an exit in the middle of the graph's work. */
  if (!effects_chain) lsx_dsd_graph_team_end();
  if (dsd_report_publish(user_abort?"cancelled":success?"complete":
      dsd_report_refused?"refused":"failed")!=SOX_SUCCESS)
    lsx_fail("--report publication failed");
  if (dsd_report_retained_stream) {
    fclose(dsd_report_retained_stream);
    dsd_report_retained_stream=NULL;
  }
  lsx_dsd_report_disable();
  if (dsd_report_previous_message_handler) {
    sox_get_globals()->output_message_handler=dsd_report_previous_message_handler;
    dsd_report_previous_message_handler=NULL;
  }
  lsx_dsd_report_destroy(dsd_report_ctx);dsd_report_ctx=NULL;
  lsx_dsd_plan_free(&dsd_runtime_plan);
  lsx_dsd_plan_free(&dsd_report_plan);
  free(dsd_decode_before);
  dsd_decode_before=NULL;
  free(dsd_encode_before);
  dsd_encode_before=NULL;
  /* Close the input and output files before exiting. */
  for (i = 0; i < input_count; i++) {
    lsx_dsd_stats_destroy(files[i]->dsd_source_stats);
    files[i]->dsd_source_stats=NULL;
    if (files[i]->ft) {
      sox_close(files[i]->ft);
    }
    free(files[i]->filename);
    free(files[i]);
  }

  if (file_count) {
    if (ofile->ft) {
      if (!success && !dsd_cleanup_target.active && !lsx_dsd_stage_active() &&
          ofile->ft->io_type == lsx_io_file) {   /* If we failed part way through */
        struct stat st;                  /* writing a normal file, remove it. */
        if (!lsx_stat(ofile->ft->filename, &st) && IS_REGULAR_FILE(st)) {
          /* Don't assume we can unlink a file before closing it
           * 'cos that's not true on Windows. */
          /* sox_close frees the filename and ft, so take a copy */
          char *filename = lsx_strdup(ofile->ft->filename);
          sox_close(ofile->ft);
          lsx_unlink(filename);
          free(filename);
          goto already_closed;
        }
      }
      sox_close(ofile->ft);
    }
already_closed:
    lsx_dsd_output_target_release(&dsd_cleanup_target,!success);
    lsx_dsd_stage_finish(success);
    free(ofile->filename);
    free(ofile);
  }

  free(files);
  lsx_dsd_job_memory_end();

#ifdef HAVE_TERMIOS_H
  if (original_termios_saved)
    tcsetattr(fileno(stdin), TCSANOW, &original_termios);
#endif

  /* Preflight may exit before add_effects() or the native PCM64 runner.
   * Both successful paths null entries as ownership transfers or ends. */
  for (i = 0; i < user_effects_created; ++i)
    if (user_efftab[i])
      discard_user_effect(user_efftab[i]);
  free(user_efftab);

  free(sox_globals.tmp_path);
  sox_globals.tmp_path = NULL;

  free(play_rate_arg);
  free(effects_filename);
  free(norm_level);

  sox_quit();

  cleanup_called = 1;
}

/* Cleanup atexit() function, hence always called. */
static void atexit_cleanup(void)
{
  /* Do not call cleanup using atexit() if possible.  pthread's can
   * act unpredictable if called outside of main().
   */
  if (!cleanup_called)
    cleanup();
}

static char const * str_time(double seconds)
{
  static char string[16][50];
  static int i;
  int hours, mins = seconds / 60;
  seconds -= mins * 60;
  hours = mins / 60;
  mins -= hours * 60;
  i = (i+1) & 15;
  sprintf(string[i], "%02i:%02i:%05.2f", hours, mins, seconds);
  return string[i];
}

static char const * size_and_bitrate(sox_format_t * ft, char const * * text)
{
  off_t size = lsx_filelength(ft);
  if (ft->signal.length && ft->signal.channels && ft->signal.rate && text) {
    double secs = ft->signal.length / ft->signal.channels / ft->signal.rate;
    *text = lsx_sigfigs3(8. * (size - ft->data_start) / secs);
  }
  return lsx_sigfigs3((double)size);
}

static void play_file_info(sox_format_t * ft, file_t * f, sox_bool full)
{
  FILE * const output = sox_mode == sox_soxi? stdout : stderr;
  char const * text, * text2 = NULL;
  char buffer[30];
  uint64_t ws = ft->signal.length / ft->signal.channels;
  (void)full;

  fprintf(output, "\n");
  if (ft->filename[0]) {
    fprintf(output, "%s:", ft->filename);
    if (strcmp(ft->filename, "-") == 0 || (ft->handler.flags & SOX_FILE_DEVICE))
      fprintf(output, " (%s)", ft->handler.names[0]);
    fprintf(output, "\n\n");
  }

  if ((text = size_and_bitrate(ft, &text2))) {
    fprintf(output, " File Size: %-10s", text);
    if (text2)
      fprintf(output, "Bit Rate: %s", text2);
    fprintf(output, "\n");
  }

  fprintf(output, "  Encoding: %-14s", sox_encodings_info[ft->encoding.encoding].name);
  text = sox_find_comment(f->ft->oob.comments, "Comment");
  if (!text)
    text = sox_find_comment(f->ft->oob.comments, "Description");
  if (!text)
    text = sox_find_comment(f->ft->oob.comments, "Year");
  if (text)
    fprintf(output, "Info: %s", text);
  fprintf(output, "\n");

  sprintf(buffer, "  Channels: %u @ %u-bit", ft->signal.channels, ft->signal.precision);
  fprintf(output, "%-25s", buffer);
  text = sox_find_comment(f->ft->oob.comments, "Tracknumber");
  if (text) {
    fprintf(output, "Track: %s", text);
    text = sox_find_comment(f->ft->oob.comments, "Tracktotal");
    if (text)
      fprintf(output, " of %s", text);
  }
  fprintf(output, "\n");

  sprintf(buffer, "Samplerate: %gHz", ft->signal.rate);
  fprintf(output, "%-25s", buffer);
  text = sox_find_comment(f->ft->oob.comments, "Album");
  if (text)
    fprintf(output, "Album: %s", text);
  fprintf(output, "\n");

  if (f && f->replay_gain != HUGE_VAL){
    sprintf(buffer, "%s gain: %+.1fdB", lsx_find_enum_value(f->replay_gain_mode, rg_modes)->text, f->replay_gain);
    buffer[0] += 'A' - 'a';
    fprintf(output, "%-24s", buffer);
  } else
    fprintf(output, "%-24s", "Replaygain: off");
  text = sox_find_comment(f->ft->oob.comments, "Artist");
  if (text)
    fprintf(output, "Artist: %s", text);
  fprintf(output, "\n");

  fprintf(output, "  Duration: %-13s", ft->signal.length? str_time((double)ws / ft->signal.rate) : "unknown");
  text = sox_find_comment(f->ft->oob.comments, "Title");
  if (text)
    fprintf(output, "Title: %s", text);
  fprintf(output, "\n\n");
}

static void display_file_info(sox_format_t * ft, file_t * f, sox_bool full)
{
  static char const * const no_yes[] = {"no", "yes"};
  FILE * const output = sox_mode == sox_soxi? stdout : stderr;
  char const * filetype = lsx_find_file_extension(ft->filename);
  sox_bool show_type = sox_true;
  size_t i;

  if (is_player && sox_globals.verbosity < 3) {
    play_file_info(ft, f, full);
    return;
  }

  fprintf(output, "\n%s: '%s'",
    ft->mode == 'r'? "Input File     " : "Output File    ", ft->filename);
  if (filetype) for (i = 0; ft->handler.names[i] && show_type; ++i)
    if (!strcasecmp(filetype, ft->handler.names[i]))
      show_type = sox_false;
  if (show_type)
    fprintf(output, " (%s)", ft->handler.names[0]);
  fprintf(output, "\n");

  fprintf(output,
    "Channels       : %u\n"
    "Sample Rate    : %g\n"
    "Precision      : %u-bit\n",
    ft->signal.channels,
    ft->signal.rate,
    ft->signal.precision);

  if (ft->signal.length && ft->signal.channels && ft->signal.rate) {
    uint64_t ws = ft->signal.length / ft->signal.channels;
    char const * text, * text2 = NULL;
    fprintf(output,
        "Duration       : %s = %" PRIu64 " samples %c %g CDDA sectors\n",
        str_time((double)ws / ft->signal.rate),
        ws, "~="[ft->signal.rate == 44100],
        (double)ws / ft->signal.rate * 44100 / 588);
    if (ft->mode == 'r' && (text = size_and_bitrate(ft, &text2))) {
      fprintf(output, "File Size      : %s\n", text);
      if (text2)
        fprintf(output, "Bit Rate       : %s\n", text2);
    }
  }

  if (ft->encoding.encoding) {
    char buffer[20] = {'\0'};
    if (ft->encoding.bits_per_sample)
      sprintf(buffer, "%u-bit ", ft->encoding.bits_per_sample);

    fprintf(output, "Sample Encoding: %s%s\n", buffer,
        sox_encodings_info[ft->encoding.encoding].desc);
  }

  if (full) {
    if (ft->encoding.bits_per_sample > 8 || (ft->handler.flags & SOX_FILE_ENDIAN))
      fprintf(output, "Endian Type    : %s\n",
          ft->encoding.reverse_bytes != MACHINE_IS_BIGENDIAN ? "big" : "little");
    if (ft->encoding.bits_per_sample)
      fprintf(output,
        "Reverse Nibbles: %s\n"
        "Reverse Bits   : %s\n",
        no_yes[ft->encoding.reverse_nibbles],
        no_yes[ft->encoding.reverse_bits]);
  }

  if (f && f->replay_gain != HUGE_VAL)
    fprintf(output, "Replay gain    : %+g dB (%s)\n" , f->replay_gain,
        lsx_find_enum_value(f->replay_gain_mode, rg_modes)->text);
  if (f && f->volume != HUGE_VAL)
    fprintf(output, "Level adjust   : %g (linear gain)\n" , f->volume);

  if (!(ft->handler.flags & SOX_FILE_DEVICE) && ft->oob.comments) {
    if (sox_num_comments(ft->oob.comments) > 1) {
      sox_comments_t p = ft->oob.comments;
      fprintf(output, "Comments       : \n");
      do fprintf(output, "%s\n", *p);
      while (*++p);
    }
    else fprintf(output, "Comment        : '%s'\n", ft->oob.comments[0]);
  }
  fprintf(output, "\n");
}

static void report_file_info(file_t * f)
{
  if (sox_globals.verbosity > 2)
    display_file_info(f->ft, f, sox_true);
}

/* A bounded native-frame queue prevents read-ahead from changing the finite
 * decoder's EOF contract.  One interleaved double-to-int32 quantization is
 * performed after the file-specific gain, never on native pulse values. */
#define DSD_ADAPTER_NATIVE_FRAMES 512
#define DSD_ADAPTER_PCM_FRAMES 256

static void dsd_adapter_destroy(file_t *f)
{
  dsd_input_adapter_t *a=f->dsd_adapter;
  if (!a) return;
  if (a->decoder.api) {
    const int whole=a->decoder.finished;
    lsx_dsd_f64_decode_quiesce(&a->decoder);
    /* A stream that stopped early: the PCM that the graph took, or all
     * that came of a source that failed. */
    if (a->broken[0]) lsx_dsd_decoder_report_at(a->decoder.api,a->native_seen,a->decoder.pcm_seen);
    else if (!whole) dsd_decode_failed_at(f,&a->decoder,a->decoder.pcm_seen);
    lsx_dsd_report_note_decode(a->decoder.api,f->dsd_profile,f->dsd_level,
        a->clips,a->peak);
  }
  if (UINT64_MAX-dsd_adapter_clips_total>=a->clips)
    dsd_adapter_clips_total+=a->clips;
  if (a->clips)
    lsx_warn("P08: '%s' adapter clipped %" PRIu64
        " graph samples (max magnitude %.9g)",f->filename,a->clips,a->peak);
  lsx_dsd_f64_decode_destroy(&a->decoder);
  lsx_dsd_free(a->native);
  lsx_dsd_free(a->pcm);
  lsx_dsd_free(a->pcm_ref);
  lsx_dsd_free(a);
  f->dsd_adapter=NULL;
}

static int dsd_adapter_start(file_t *f)
{
  dsd_input_adapter_t *a;
  sox_dsd_decode_options_t opt;
  sox_dsd_status_t rc;
  uint32_t native_hz;
  if (!f->dsd_target_hz) return SOX_SUCCESS;
  dsd_adapter_destroy(f);
  if (!lsx_dsd_integer_rate(f->ft->signal.rate,&native_hz)) {
    lsx_fail("P08: noninteger native rate in input adapter");return SOX_EOF;
  }
  if (!f->ft->signal.channels ||
      f->ft->signal.channels>LSX_DSD_RECONSTRUCTION_MAX_CHANNELS) {
    lsx_fail("P08: invalid input adapter channel count");return SOX_EOF;
  }
  a=lsx_dsd_calloc(1,sizeof(*a));
  if (!a) return SOX_EOF;
  a->channels=f->ft->signal.channels;
  /* Format readers use zero for an unknown length.  Only a declared,
   * positive native length can diagnose an unexpected physical EOF. */
  a->native_length_known=f->ft->signal.length!=SOX_UNSPEC &&
      f->ft->signal.length!=SOX_UNKNOWN_LEN;
  if (a->native_length_known) {
    a->native_expected=f->ft->signal.length/a->channels;
    if (a->native_expected*a->channels!=f->ft->signal.length) {
      lsx_fail("P08: incomplete channel frame count in '%s'",f->filename);
      lsx_dsd_free(a);return SOX_EOF;
    }
  }
  /* Explicitly opt-in. Keep the P14 native observation/report path on its
   * original expanded representation until its own packed oracle is added. */
  a->use_packed = getenv("SOX_DSD_PACKED_INPUT") &&
      !strcmp(getenv("SOX_DSD_PACKED_INPUT"),"1") &&
      sox_dsd_packed_supported(f->ft) && !dsd_report_active;
  sox_dsd_packed_block_init(&a->packed);
  if (a->use_packed)
    lsx_debug("P16: native packed input enabled for '%s'",f->filename);
  else
    a->native=lsx_dsd_malloc(DSD_ADAPTER_NATIVE_FRAMES*a->channels*sizeof(*a->native));
  a->pcm=lsx_dsd_malloc(DSD_ADAPTER_PCM_FRAMES*a->channels*sizeof(*a->pcm));
  if (dsd_input_lane) {
    a->pcm_ref=lsx_dsd_malloc(DSD_ADAPTER_PCM_FRAMES*a->channels*sizeof(*a->pcm_ref));
    if (!a->pcm_ref) {
      lsx_dsd_free(a->native);lsx_dsd_free(a->pcm);lsx_dsd_free(a);
      return SOX_EOF;
    }
  }
  if ((!a->use_packed && !a->native) || !a->pcm) {
    lsx_dsd_free(a->native);lsx_dsd_free(a->pcm);lsx_dsd_free(a->pcm_ref);lsx_dsd_free(a);
    return SOX_EOF;
  }
  sox_dsd_decode_options_init(&opt);
  opt.native_hz=native_hz;
  opt.output_hz=f->dsd_target_hz;
  opt.channels=a->channels;
  opt.profile=(sox_dsd_decode_profile_t)f->dsd_profile;
  opt.level=(sox_dsd_decode_level_t)f->dsd_level;
  opt.bandwidth=(sox_dsd_decode_bandwidth_t)f->dsd_bandwidth;
  rc=(a->pcm_ref?lsx_dsd_f64_decode_init_paired:lsx_dsd_f64_decode_init)(&a->decoder,&opt,0,0);
  if (rc!=SOX_DSD_OK) {
    lsx_fail("P08: unable to create input decoder for '%s' (%d)",f->filename,(int)rc);
    lsx_dsd_free(a->native);lsx_dsd_free(a->pcm);lsx_dsd_free(a->pcm_ref);lsx_dsd_free(a);
    return SOX_EOF;
  }
  f->dsd_adapter=a;
  return SOX_SUCCESS;
}

static size_t dsd_adapter_read(file_t *f,sox_sample_t *out,sox_sample_t *out_ref,size_t frames)
{
  dsd_input_adapter_t *a=f->dsd_adapter;
  size_t total=0;
  SOX_SAMPLE_LOCALS;
  if (!a->threads_asked) {
    /* Only now: the whole graph and the output have their memory. */
    a->threads_asked=sox_true;
    lsx_dsd_f64_decode_threads(&a->decoder,lsx_dsd_graph_team());
    lsx_dsd_memory_mark();
  }
  while (total<frames && !a->done && !a->failed) {
    size_t made=DSD_ADAPTER_PCM_FRAMES, used=0, j;
    sox_dsd_status_t rc;
    if (made>frames-total) made=frames-total;
    if (!a->eof && !a->broken[0] && a->cursor==a->pending) {
      size_t samples=0;
      sox_dsd_status_t read_status=SOX_DSD_OK;
      if (a->use_packed) {
        read_status=sox_dsd_read_packed(f->ft,DSD_ADAPTER_NATIVE_FRAMES,&a->packed);
        if (read_status==SOX_DSD_OK)
          samples=a->packed.frames*a->channels;
        else if (read_status==SOX_DSD_DONE)
          samples=0;
        else {
          snprintf(a->broken,sizeof(a->broken),"P16: packed input read failed for '%s' (%d)",
              f->filename,(int)read_status);
          continue;
        }
      } else
        samples=sox_read(f->ft,a->native,DSD_ADAPTER_NATIVE_FRAMES*a->channels);
      if (samples%a->channels || (!samples && f->ft->sox_errno)) {
        snprintf(a->broken,sizeof(a->broken),"P08: input read failed for '%s': %s",f->filename,
            f->ft->sox_errno?sox_strerror(f->ft->sox_errno):"incomplete channel frame");
        a->cursor=a->pending=0;
        continue;
      }
      if (!a->use_packed && !dsd_observe_input(f,a->native,samples)) {
        lsx_fail("P14: native source observation counter failed");
        a->failed=sox_true;break;
      }
      a->cursor=0;
      a->pending=samples/a->channels;
      if (a->native_length_known &&
          (a->native_seen>a->native_expected ||
           a->pending>a->native_expected-a->native_seen)) {
        lsx_fail("P08: native input exceeded its declared length in '%s'",f->filename);
        a->failed=sox_true;break;
      }
      a->native_seen+=a->pending;
      if (!samples) {
        if (a->native_length_known && a->native_seen!=a->native_expected) {
          snprintf(a->broken,sizeof(a->broken),"P08: premature native EOF in '%s' (read %" PRIu64
              " of %" PRIu64 " frames)",f->filename,a->native_seen,a->native_expected);
          continue;
        }
        a->eof=sox_true;
      }
    }
    if (a->broken[0]) {
      /* A failed source, after all PCM of what came: at the same place for
       * every read-ahead. */
      rc=lsx_dsd_f64_decode_flush_ref(&a->decoder,a->pcm,out_ref?a->pcm_ref:NULL,&made);
      if (rc!=SOX_DSD_OK || !made) {
        lsx_fail("%s",a->broken);
        a->failed=sox_true;break;
      }
    } else if (a->eof && a->cursor==a->pending) {
      rc=lsx_dsd_f64_decode_finish_ref(&a->decoder,a->pcm,out_ref?a->pcm_ref:NULL,&made);
      if (rc!=SOX_DSD_NEED_OUTPUT && rc!=SOX_DSD_DONE) {
        lsx_fail("P08: input decoder finalization failed for '%s' (%d)",
            f->filename,(int)rc);
        a->failed=sox_true;break;
      }
      if (rc==SOX_DSD_DONE) a->done=sox_true;
    } else {
      used=a->pending-a->cursor;
      rc=a->use_packed ? lsx_dsd_f64_decode_process_packed_ref(&a->decoder,
          &a->packed,a->cursor,&used,a->pcm,out_ref?a->pcm_ref:NULL,&made) :
          lsx_dsd_f64_decode_process_ref(&a->decoder,
              a->native+a->cursor*a->channels,&used,a->pcm,out_ref?a->pcm_ref:NULL,&made);
      if ((rc!=SOX_DSD_NEED_INPUT && rc!=SOX_DSD_NEED_OUTPUT) ||
          (!made && !used)) {
        lsx_fail("P08: input decoder stalled for '%s' (%d)",f->filename,(int)rc);
        a->failed=sox_true;break;
      }
      a->cursor+=used;
    }
    for (j=0;j<made*a->channels;j++) {
      double sample=a->pcm[j]*f->volume;
      double magnitude=fabs(sample);
      if (!isfinite(sample)) {
        lsx_fail("P08: nonfinite sample in input adapter for '%s'",f->filename);
        a->failed=sox_true;break;
      }
      if (magnitude>a->peak) a->peak=magnitude;
      if (sample>=1. || sample< -1.) {
        ++a->clips;
        if (f->dsd_clip==LSX_DSD_CLIP_ERROR) {
          lsx_fail("P08: --dsd-clip error in input adapter '%s' (magnitude %.9g)",
              f->filename,magnitude);
          a->decoder.pcm_seen-=made-j/a->channels;
          a->failed=sox_true;break;
        }
      }
      out[total*a->channels+j]=SOX_FLOAT_64BIT_TO_SAMPLE(sample,f->volume_clips);
      if (out_ref) {
        sox_uint64_t ref_clips=0;
        out_ref[total*a->channels+j]=
            SOX_FLOAT_64BIT_TO_SAMPLE(a->pcm_ref[j]*f->volume,ref_clips);
        (void)ref_clips;
      }
    }
    if (a->failed) break;
    total+=made;
  }
  return total;
}

static int progress_to_next_input_file(file_t * f, sox_effect_t * effp)
{
  uint64_t native_frames;
  read_wide_samples = 0;
  native_frames = f->ft->signal.length / f->ft->signal.channels;
  input_wide_samples = native_frames;
  if (f->dsd_target_hz && f->ft->signal.length != SOX_UNKNOWN_LEN &&
      !lsx_dsd_count_convert(native_frames,(uint32_t)f->ft->signal.rate,
          f->dsd_target_hz,&input_wide_samples)) {
    lsx_fail("P08: effective input length overflow");return SOX_EOF;
  }
  if (show_progress && (sox_globals.verbosity < 3 ||
                        (is_serial(combine_method) && input_count > 1)))
    display_file_info(f->ft, f, sox_false);
  if (f->volume == HUGE_VAL)
    f->volume = 1;
  if (f->replay_gain != HUGE_VAL)
    f->volume *= pow(10.0, f->replay_gain / 20);
  if (effp && f->volume != floor(f->volume))
    effp->out_signal.precision = SOX_SAMPLE_PRECISION;
  f->ft->sox_errno = errno = 0;
  return dsd_adapter_start(f);
}

/* Lengths and return values here are *effective* wide frames, while native
 * reader metadata and its sample counter retain the original clock. */
static size_t sox_read_wide_ref(file_t *f, sox_sample_t *buf, sox_sample_t *ref, size_t max)
{
  sox_format_t *ft=f->ft;
  size_t len=max/combiner_signal.channels;
  if (f->dsd_adapter) return dsd_adapter_read(f,buf,ref,len);
  len=sox_read(ft,buf,len*ft->signal.channels)/ft->signal.channels;
  if (!dsd_observe_input(f,buf,len*ft->signal.channels)) {
    lsx_fail("P14: native source observation counter failed");
    ft->sox_errno=SOX_EOF;
    return 0;
  }
  if (!len && ft->sox_errno)
    lsx_fail("`%s' %s: %s",ft->filename,ft->sox_errstr,sox_strerror(ft->sox_errno));
  /* A PCM input has no edge continuation: its reference words are its words. */
  if (ref && len) memcpy(ref,buf,len*ft->signal.channels*sizeof(*buf));
  return len;
}

static void balance_input_counted(sox_sample_t *buf,size_t ws,file_t *f,
    sox_uint64_t *clips)
{
  size_t s=ws*f->ft->signal.channels;
  if (f->dsd_adapter) return; /* binary64 decoder already consumed file gain */
  if (f->volume!=1) while (s--) {
    double d=f->volume**buf;
    *buf++=SOX_ROUND_CLIP_COUNT(d,*clips);
  }
}
static void balance_input(sox_sample_t *buf,size_t ws,file_t *f)
{
  balance_input_counted(buf,ws,f,&f->volume_clips);
}

/* The input combiner: contains one sample buffer per input file, but only
 * needed if is_parallel(combine_method) */
typedef struct {
  sox_sample_t * * ibuf;
  size_t *         ilen;
  /* Zero-spill lane: reference words per input, and the two combined
   * streams before they are interleaved into lane frames. */
  sox_sample_t * * ibuf_ref;
  sox_sample_t *   lane[2];
} input_combiner_t;

static void combiner_release(input_combiner_t *z)
{
  size_t i;
  if (z->ibuf) {
    for (i=0;i<input_count;i++) lsx_dsd_free(z->ibuf[i]);
    lsx_dsd_free(z->ibuf);
    z->ibuf=NULL;
  }
  if (z->ibuf_ref) {
    for (i=0;i<input_count;i++) lsx_dsd_free(z->ibuf_ref[i]);
    lsx_dsd_free(z->ibuf_ref);
    z->ibuf_ref=NULL;
  }
  lsx_dsd_free(z->lane[0]);lsx_dsd_free(z->lane[1]);
  z->lane[0]=z->lane[1]=NULL;
  lsx_dsd_free(z->ilen);z->ilen=NULL;
  for (i=0;i<input_count;i++) dsd_adapter_destroy(files[i]);
}

static int combiner_start(sox_effect_t *effp)
{
  input_combiner_t * z = (input_combiner_t *) effp->priv;
  uint64_t ws;
  size_t i;

  if (is_serial(combine_method)) {
    if (progress_to_next_input_file(files[current_input],effp)!=SOX_SUCCESS)
      goto failed;
  } else {
    ws = 0;
    z->ibuf=lsx_dsd_calloc(input_count,sizeof(*z->ibuf));
    if (!z->ibuf) goto failed;
    if (dsd_input_lane) {
      z->ibuf_ref=lsx_dsd_calloc(input_count,sizeof(*z->ibuf_ref));
      if (!z->ibuf_ref) goto failed;
    }
    for (i = 0; i < input_count; i++) {
      z->ibuf[i]=lsx_dsd_calloc(sox_globals.bufsiz,sizeof(*z->ibuf[i]));
      if (z->ibuf_ref)
        z->ibuf_ref[i]=lsx_dsd_calloc(sox_globals.bufsiz,sizeof(*z->ibuf_ref[i]));
      if (!z->ibuf[i] || (z->ibuf_ref && !z->ibuf_ref[i]) ||
          progress_to_next_input_file(files[i],effp)!=SOX_SUCCESS)
        goto failed;
      ws = max(ws, input_wide_samples);
    }
    input_wide_samples = ws; /* Output length is that of longest input file. */
  }
  if (dsd_input_lane) {
    z->lane[0]=lsx_dsd_calloc(sox_globals.bufsiz,sizeof(*z->lane[0]));
    z->lane[1]=lsx_dsd_calloc(sox_globals.bufsiz,sizeof(*z->lane[1]));
    if (!z->lane[0] || !z->lane[1]) goto failed;
  }
  z->ilen=lsx_dsd_calloc(input_count,sizeof(*z->ilen));
  if (!z->ilen) goto failed;
  return SOX_SUCCESS;
failed:
  combiner_release(z);
  return SOX_EOF;
}

static sox_bool can_segue(size_t i)
{
  /* A sequence reconstructs each native input with a fresh finite-file
   * filter.  Graph decoding needs the same restart even when the adjacent
   * native signals happen to have equal rates and channel counts. */
  return
    !(dsd_runtime_active && dsd_runtime_plan.graph_decode_count) &&
    !files[i]->dsd_target_hz && !files[i-1]->dsd_target_hz &&
    files[i]->ft->signal.channels == files[i - 1]->ft->signal.channels &&
    files[i]->ft->signal.rate     == files[i - 1]->ft->signal.rate;
}

/* Combine one parallel block of wide samples into p. */
static void combine_parallel(sox_effect_t *effp, sox_sample_t * const *ibuf,
    const size_t *ilen, size_t olen, sox_sample_t *p, sox_uint64_t *clips)
{
  size_t ws, s, i;
  for (ws = 0; ws < olen; ++ws) { /* wide samples */
    if (combine_method == sox_mix || combine_method == sox_mix_power) {
      for (s = 0; s < effp->in_signal.channels; ++s, ++p) { /* sum samples */
        *p = 0;
        for (i = 0; i < input_count; ++i)
          if (ws < ilen[i] && s < files[i]->ft->signal.channels) {
            /* Cast to double prevents integer overflow */
            double sample = *p + (double)ibuf[i][ws * files[i]->ft->signal.channels + s];
            *p = SOX_ROUND_CLIP_COUNT(sample, *clips);
          }
      }
    } /* sox_mix */ else if (combine_method == sox_multiply)  {
      for (s = 0; s < effp->in_signal.channels; ++s, ++p) { /* multiply samples */
        i = 0;
        *p = ws < ilen[i] && s < files[i]->ft->signal.channels?
          ibuf[i][ws * files[i]->ft->signal.channels + s] : 0;
        for (++i; i < input_count; ++i) {
          double sample = *p * (-1. / SOX_SAMPLE_MIN) * (ws < ilen[i] && s < files[i]->ft->signal.channels? ibuf[i][ws * files[i]->ft->signal.channels + s] : 0);
          *p = SOX_ROUND_CLIP_COUNT(sample, *clips);
        }
      }
    } /* sox_multiply */ else { /* sox_merge: like a multi-track recorder */
      for (i = 0; i < input_count; ++i)
        for (s = 0; s < files[i]->ft->signal.channels; ++s)
          *p++ = (ws < ilen[i]) * ibuf[i][ws * files[i]->ft->signal.channels + s];
    } /* sox_merge */
  } /* wide samples */
}

static int combiner_drain(sox_effect_t *effp, sox_sample_t * obuf, size_t * osamp)
{
  input_combiner_t * z = (input_combiner_t *) effp->priv;
  size_t i;
  size_t olen = 0;
  /* Zero-spill lane: combine the continued and the reference words in two
   * passes of the same arithmetic, then emit N + N words per frame. */
  const sox_bool lane = dsd_input_lane;
  const size_t ch = effp->in_signal.channels;
  size_t cap = lane ? *osamp / (2 * ch) * ch : *osamp;
  sox_sample_t *cont = lane ? z->lane[0] : obuf, *ref = lane ? z->lane[1] : NULL;

  if (lane && cap > sox_globals.bufsiz) cap = sox_globals.bufsiz / ch * ch;
  if (is_serial(combine_method)) {
    while (sox_true) {
      if (!user_skip)
        olen = sox_read_wide_ref(files[current_input], cont, ref, cap);
      if (files[current_input]->dsd_adapter &&
          files[current_input]->dsd_adapter->failed) return LSX_EFF_FATAL;
      if (olen == 0) {   /* If EOF, go to the next input file. */
        if (++current_input < input_count) {
          if (combine_method == sox_sequence && !can_segue(current_input))
            break;
          if (progress_to_next_input_file(files[current_input],NULL)!=SOX_SUCCESS) {
            *osamp=0;return LSX_EFF_FATAL;
          }
          continue;
        }
      }
      if (files[current_input]->dsd_adapter &&
          files[current_input]->dsd_adapter->failed) return LSX_EFF_FATAL;
      balance_input(cont, olen, files[current_input]);
      if (ref) {
        sox_uint64_t ref_clips = 0;
        balance_input_counted(ref, olen, files[current_input], &ref_clips);
      }
      break;
    } /* while */
  } /* is_serial */ else { /* else is_parallel() */
    for (i = 0; i < input_count; ++i) {
      z->ilen[i] = sox_read_wide_ref(files[i], z->ibuf[i],
          lane ? z->ibuf_ref[i] : NULL, cap);
      if (files[i]->dsd_adapter && files[i]->dsd_adapter->failed)
        return LSX_EFF_FATAL;
      balance_input(z->ibuf[i], z->ilen[i], files[i]);
      if (lane) {
        sox_uint64_t ref_clips = 0;
        balance_input_counted(z->ibuf_ref[i], z->ilen[i], files[i], &ref_clips);
      }
      olen = max(olen, z->ilen[i]);
    }
    combine_parallel(effp, z->ibuf, z->ilen, olen, cont, &mixing_clips);
    if (lane) {
      sox_uint64_t ref_clips = 0;
      combine_parallel(effp, z->ibuf_ref, z->ilen, olen, ref, &ref_clips);
    }
  } /* is_parallel */
  if (lane) {
    size_t ws, s;
    for (ws = 0; ws < olen; ++ws)
      for (s = 0; s < ch; ++s) {
        obuf[ws * 2 * ch + s] = cont[ws * ch + s];
        obuf[ws * 2 * ch + ch + s] = ref[ws * ch + s];
      }
  }
  read_wide_samples += olen;
  *osamp = olen * ch * (lane ? 2 : 1);
  olen *= ch;

  input_eof = olen ? sox_false : sox_true;

  if (input_eof && is_parallel(combine_method))
    current_input += input_count;

  return olen? SOX_SUCCESS : SOX_EOF;
}

static int combiner_stop(sox_effect_t *effp)
{
  combiner_release(effp->priv);
  return SOX_SUCCESS;
}

static sox_effect_handler_t const * input_combiner_effect_fn(void)
{
  static sox_effect_handler_t handler = {
    "input", NULL, SOX_EFF_MCHAN |
    SOX_EFF_MODIFY, 0, combiner_start, 0, combiner_drain,
    combiner_stop, 0,
    sizeof(input_combiner_t),
    NULL, NULL, NULL,
  };
  return &handler;
}

static int ostart(sox_effect_t *effp)
{
  unsigned prec = effp->out_signal.precision;
  if (effp->in_signal.mult && effp->in_signal.precision > prec)
    *effp->in_signal.mult *= 1 - (1 << (31 - prec)) * (1. / SOX_SAMPLE_MAX);
  return SOX_SUCCESS;
}

static int output_flow(sox_effect_t UNUSED *effp, sox_sample_t const * ibuf,
    sox_sample_t UNUSED * obuf, size_t * isamp, size_t * osamp)
{
  size_t len;

  if (show_progress) for (len = 0; len < *isamp; len += effp->in_signal.channels) {
    omax[0] = max(omax[0], ibuf[len]);
    omin[0] = min(omin[0], ibuf[len]);
    if (effp->in_signal.channels > 1) {
      omax[1] = max(omax[1], ibuf[len + 1]);
      omin[1] = min(omin[1], ibuf[len + 1]);
    }
    else {
      omax[1] = omax[0];
      omin[1] = omin[0];
    }
  }
  *osamp = 0;
  len = *isamp? sox_write(ofile->ft, ibuf, *isamp) : 0;
  output_samples += len / ofile->ft->signal.channels;
  output_eof = (len != *isamp) ? sox_true: sox_false;
  if (len != *isamp) {
    /* A short write proves failure even if the format cleared sox_errno.
     * Ordinary EOF, trim and intentional effect termination still use EOF. */
    if (ofile->ft->sox_errno)
      lsx_fail("`%s' output write failed (%zu of %zu samples): %s: %s",
          ofile->ft->filename, len, *isamp, ofile->ft->sox_errstr,
          sox_strerror(ofile->ft->sox_errno));
    else
      lsx_fail("`%s' output write failed (%zu of %zu samples)",
          ofile->ft->filename, len, *isamp);
    return LSX_EFF_FATAL;
  }
  return SOX_SUCCESS;
}

static sox_effect_handler_t const * output_effect_fn(void)
{
  static sox_effect_handler_t handler = {"output", NULL,
    SOX_EFF_MCHAN | SOX_EFF_MODIFY | SOX_EFF_PREC,
    NULL, ostart, output_flow, NULL, NULL, NULL,
    0,
    NULL, NULL, NULL,
  };
  return &handler;
}

static void auto_effect(sox_effects_chain_t *, char const *, int, char **,
    sox_signalinfo_t *, int *);

static int add_effect(sox_effects_chain_t * chain, sox_effect_t * effp,
    sox_signalinfo_t * in, sox_signalinfo_t const * out, int * guard) {
  int no_guard = -1;
  switch (*guard) {
    case 0: if (!(effp->handler.flags & SOX_EFF_GAIN)) {
      char * arg = "-h";
      auto_effect(chain, "gain", 1, &arg, in, &no_guard);
      ++*guard;
    }
    break;
    case 1: if (effp->handler.flags & SOX_EFF_GAIN) {
      char * arg = "-r";
      auto_effect(chain, "gain", 1, &arg, in, &no_guard);
      --*guard;
    }
    break;
    case 2: if (!(effp->handler.flags & SOX_EFF_MODIFY)) {
      lsx_warn("%s: effects that modify audio should not follow dither",
        effp->handler.name);
    }
    break;
  }
  return sox_add_effect(chain, effp, in, out);
}

static void auto_effect(sox_effects_chain_t *chain, char const *name, int argc,
    char *argv[], sox_signalinfo_t *signal, int * guard)
{
  sox_effect_t * effp;

  effp = sox_create_effect(sox_find_effect(name)); /* Should always succeed. */

  if (sox_effect_options(effp, argc, argv) == SOX_EOF)
    exit(1); /* The failing effect should have displayed an error message */

  if (add_effect(chain, effp, signal, &graph_output()->signal, guard) != SOX_SUCCESS)
    exit(2); /* The effects chain should have displayed an error message */
  free(effp);
}

/* add_eff_chain() - NOTE: this only adds memory for one
 * additional effects chain beyond value of eff_chain_count.  It
 * does not unconditionally increase size of effects chain.
 */
static void add_eff_chain(void)
{
  lsx_revalloc(user_effargs, eff_chain_count+1);
  user_effargs[eff_chain_count] = lsx_malloc(sizeof(**user_effargs));

  lsx_revalloc(user_effargs_size, eff_chain_count+1);
  user_effargs_size[eff_chain_count] = 0;
  lsx_revalloc(nuser_effects, eff_chain_count+1);
  nuser_effects[eff_chain_count] = 0;
} /* add_eff_chain */

/* free_eff_chain() - the inverse of add_eff_chain().  Frees
 * one effects chain (with index eff_chain_count) such that
 * there are eff_chain_count left, the last having index
 * eff_chain_count-1.
 */
static void free_eff_chain(void)
{
  size_t j;
  int k;
  for (j = 0; j < nuser_effects[eff_chain_count]; j++)
  {
    free(user_effargs[eff_chain_count][j].name);
    user_effargs[eff_chain_count][j].name = NULL;
    for (k = 0; k < user_effargs[eff_chain_count][j].argc; k++)
    {
      free(user_effargs[eff_chain_count][j].argv[k]);
      user_effargs[eff_chain_count][j].argv[k] = NULL;
    }
    user_effargs[eff_chain_count][j].argc = 0;
    free(user_effargs[eff_chain_count][j].argv);
    user_effargs[eff_chain_count][j].argv = NULL;
    user_effargs[eff_chain_count][j].argv_size = 0;
  }
  nuser_effects[eff_chain_count] = 0;
  free(user_effargs[eff_chain_count]);
} /* free_eff_chain */

static void delete_eff_chains(void)
{
  while (eff_chain_count > 0) {
    eff_chain_count--;
    free_eff_chain();
  }
  free(user_effargs);
  free(user_effargs_size);
  free(nuser_effects);
  user_effargs = NULL;
  user_effargs_size = NULL;
  nuser_effects = NULL;
} /* delete_eff_chains */

static sox_bool is_pseudo_effect(const char *s)
{
  if (s)
  if (strcmp("newfile", s) == 0 ||
      strcmp("restart", s) == 0 ||
      strcmp(":", s) == 0)
    return sox_true;
  return sox_false;
} /* is_pseudo_effect */

static void parse_effects(int argc, char ** argv)
{
  while (optstate.ind < argc) {
    size_t eff_offset, j;
    int newline_mode = 0;

    eff_offset = nuser_effects[eff_chain_count];
    if (eff_offset == user_effargs_size[eff_chain_count]) {
      size_t i = user_effargs_size[eff_chain_count];
      user_effargs_size[eff_chain_count] += EFFARGS_STEP;
      lsx_revalloc(user_effargs[eff_chain_count], user_effargs_size[eff_chain_count]);
      for (; i < user_effargs_size[eff_chain_count]; i++) {
        user_effargs[eff_chain_count][i].argv = NULL;
        user_effargs[eff_chain_count][i].argv_size = 0;
      }
    }

    /* pseudo-effect ":" is used to create a new effects chain */
    if (strcmp(argv[optstate.ind], ":") == 0)
    {
      /* Only create a new chain if current one has effects.
       * Error checking will be done when loop is restarted.
       */
      if (nuser_effects[eff_chain_count] != 0)
      {
        eff_chain_count++;
        add_eff_chain();
      }
      optstate.ind++;
      continue;
    }

    if (strcmp(argv[optstate.ind], "newfile") == 0)
    {
      /* Start a new effect chain for newfile if user doesn't
       * manually do it.  Restart loop without advancing
       * optstate.ind to do error checking.
       */
      if (nuser_effects[eff_chain_count] != 0)
      {
        eff_chain_count++;
        add_eff_chain();
        continue;
      }
      newline_mode = 1;
      output_method = sox_multiple;
    }
    else if (strcmp(argv[optstate.ind], "restart") == 0)
    {
      /* Start a new effect chain for restart if user doesn't
       * manually do it.  Restart loop without advancing
       * optstate.ind to do error checking.
       */
      if (nuser_effects[eff_chain_count] != 0)
      {
        eff_chain_count++;
        add_eff_chain();
        continue;
      }
      newline_mode = 1;
    }

    /* Name should always be correct! */
    user_effargs[eff_chain_count][eff_offset].name = lsx_strdup(argv[optstate.ind]);
    optstate.ind++;
    for (j = 0; j < (size_t)(argc - optstate.ind) && !sox_find_effect(argv[optstate.ind + j]) &&
         !is_pseudo_effect(argv[optstate.ind + j]); ++j) {
      if (j >= user_effargs[eff_chain_count][eff_offset].argv_size) {
        user_effargs[eff_chain_count][eff_offset].argv_size += EFFARGS_STEP;
        lsx_revalloc(user_effargs[eff_chain_count][eff_offset].argv,
            user_effargs[eff_chain_count][eff_offset].argv_size);
      }
      user_effargs[eff_chain_count][eff_offset].argv[j] = lsx_strdup(argv[optstate.ind + j]);
    }
    user_effargs[eff_chain_count][eff_offset].argc = j;

    optstate.ind += j; /* Skip past the effect arguments */
    nuser_effects[eff_chain_count]++;
    if (newline_mode)
    {
      eff_chain_count++;
      add_eff_chain();
    }
  }
} /* parse_effects */

static char * * strtoargv(char * s, int * argc)
{
  sox_bool squote = sox_false;   /* Single quote mode (') is in effect. */
  sox_bool dquote = sox_false;   /* Double quote mode (") is in effect. */
  sox_bool esc    = sox_false;   /* Escape mode (\) is in effect. */
  char * t, * * argv = NULL;

  for (*argc = 0; *s;) {
    for (; isspace((int)*s); ++s);    /* Skip past any (more) white space. */
    if (*s) {                    /* Found an arg. */
      lsx_revalloc(argv, *argc + 1);
      argv[(*argc)++] = s;       /* Store pointer to start of arg. */
                                 /* Find the end of the arg: */
      for (t = s; *s && (esc || squote || dquote || !isspace((int)*s)); ++s)
        if (!esc && !squote && *s == '"')
          dquote = !dquote;      /* Toggle double quote mode. */
        else if (!esc && !dquote && *s == '\'')
          squote = !squote;      /* Toggle single quote mode. */
        else if (!(esc = !esc && *s == '\\' && s[1] &&
              (!squote && (s[1] == '"' || !dquote))))
          *t++ = *s;             /* Only copy if not an active ', ", or \ */
      s = *s ? s + 1 : s;        /* Skip the 1st white space char. */
      *t = '\0';                 /* Terminate the arg. */
    }
  }
  return argv;
}                                /* strtoargv */

static void read_user_effects(char const *filename)
{
    FILE *file = lsx_fopen(filename, "r");
    const size_t buffer_size_step = 1024;
    size_t buffer_size = buffer_size_step;
    char *s = lsx_malloc(buffer_size); /* buffer for one input line */
    int pos = 0;
    int argc;
    char * * argv;
    sox_bool last_was_colon = sox_false; /* last line read consisted of ":" only */

    /* Free any command line options and then re-initialize to
     * starter user_effargs.
     */
    delete_eff_chains();
    current_eff_chain = 0;
    add_eff_chain();

    if (!file) {
        lsx_fail("cannot open effects file `%s': %s", filename, strerror(errno));
        exit(1);
    }

    lsx_report("reading effects from file `%s'", filename);

    while(fgets(s + pos, (int) (buffer_size - pos), file)) {
      int len = strlen(s + pos);
      if (len && s[pos+len-1] == '\n')
        s[pos+len-1] = '\0', pos = 0; /* we've read a complete line */
      else if (len == (int)(buffer_size - pos - 1)) {
        /* line was longer than buffer size */
        buffer_size += buffer_size_step;
        s = lsx_realloc(s, buffer_size);
        pos += len;
        continue; /* read next part */
      } else {
        /* something strange happened; the file might have ended
           without a '\n', might contain '\0', or a read error
           occurred */
        if (ferror(file))
          break; /* use error reporting after loop */
        lsx_fail("error reading effects file `%s' (not a text file?)", filename);
        exit(1);
      }

      last_was_colon = sox_false;

      argv = strtoargv(s, &argc);

      if (argv && argc == 1 && strcmp(argv[0], ":") == 0)
        last_was_colon = sox_true;

      if (argv) {
        /* The real reader owns a one-shot effects stream. Check its parsed
         * operands before any effect can execute or a report can publish. */
        if (dsd_report_path && dsd_report_effect_args_conflict(
                argc, argv, 0, dsd_report_path)) {
          dsd_report_active=sox_false;
          lsx_fail("--report conflicts with an effects-file operand");
          exit(2);
        }
        /* Make sure first option is an effect name. */
        if (!sox_find_effect(argv[0]) && !is_pseudo_effect(argv[0]))
        {
          lsx_fail("cannot find an effect called `%s'.", argv[0]);
          exit(1);
        }

        /* parse_effects normally parses options from command line.
         * Reset opt index so it thinks its back at beginning of
         * main()'s argv[].
         */
        optstate.ind = 0;
        parse_effects(argc, argv);

        /* Advance to next effect but only if current chain has been
         * filled in.  This recovers from side affects of pseudo-effects.
         */
        if (nuser_effects[eff_chain_count] > 0) {
          eff_chain_count++;
          add_eff_chain();
        }

        free(argv);
      }
    }
    if (ferror(file)) {
      lsx_fail("error reading effects file `%s': %s", filename, strerror(errno));
      exit(1);
    }
    fclose(file);
    free(s);
    dsd_report_effects_unverified=sox_false;

    if (last_was_colon || eff_chain_count == 0) {
      /* user explicitly wanted an empty last effects chain,
         or didn't specify any chains at all */
      eff_chain_count++;
    } else {
      /* there's one unneeded effects chain */
      free_eff_chain();
    }
} /* read_user_effects */

/* --dop is syntax for the existing terminal dop effect, not a second path.
 * Reject chained files/effects for which there is no single terminal stage. */
static void append_requested_dop(void)
{
  size_t n;
  if (!dsd_dop_requested) return;
  if (eff_chain_count!=1) {
    lsx_fail("--dop requires a single effects chain; use the dop effect explicitly for complex chains");
    exit(1);
  }
  n=nuser_effects[0];
  if (n && !strcmp(user_effargs[0][n-1].name,"dop")) {
    lsx_fail("--dop was also selected as an effect; specify it only once");
    exit(1);
  }
  if (n==user_effargs_size[0]) {
    size_t i=user_effargs_size[0];
    user_effargs_size[0]+=EFFARGS_STEP;
    lsx_revalloc(user_effargs[0],user_effargs_size[0]);
    for (;i<user_effargs_size[0];i++) {
      user_effargs[0][i].argv=NULL;
      user_effargs[0][i].argv_size=0;
    }
  }
  user_effargs[0][n].name=lsx_strdup("dop");
  user_effargs[0][n].argc=0;
  ++nuser_effects[0];
}

/* Creates users effects and passes in user specified options.
 * This is done without putting anything into the effects chain
 * because an effect may set the effp->in_format and we may want
 * to copy that back into the input/combiner before opening and
 * inserting it.
 * Similarly, we may want to use effp->out_format to override the
 * default values of output file before we open it.
 * To keep things simple, we create all user effects.  Later, when
 * we add them, some may already be in the chain and we will need to free
 * them.
 */
static void create_user_effects(void)
{
  size_t i;
  sox_effect_t *effp;
  size_t num_effects = nuser_effects[current_eff_chain];

  /* extend user_efftab, if needed */
  if (user_efftab_size < num_effects) {
    user_efftab_size = num_effects;
    lsx_revalloc(user_efftab, num_effects);
  }

  user_effects_created = 0;
  for (i = 0; i < num_effects; i++) {
    sox_effect_handler_t const *handler =
        sox_find_effect(user_effargs[current_eff_chain][i].name);
    if (!handler) {
      lsx_fail("can't find an effect called `%s'",
               user_effargs[current_eff_chain][i].name);
      exit(1);
    }
    effp = sox_create_effect(handler);
    user_efftab[i] = effp;
    user_effects_created = i + 1;

    if (effp->handler.flags & SOX_EFF_INTERNAL) {
      lsx_fail("`%s' is a libSoX-only effect", effp->handler.name);
      exit(1);
    }

    /* The failing effect should have displayed an error message */
    if (sox_effect_options(effp, user_effargs[current_eff_chain][i].argc,
          user_effargs[current_eff_chain][i].argv) == SOX_EOF)
      exit(1);

  }
}

/* Add all user effects to the chain.  If the output effect's rate or
 * channel count do not match the end of the effects chain then
 * insert effects to correct this.
 *
 * This can be called with the input effect already in the effects
 * chain from a previous run.  Also, it use a pre-existing
 * output effect if its been saved into save_output_eff.
 */
/* Build each implicit graph boundary from the resolved step's rate and
 * global decoder policy.  This is only used for actual implicit_dsdpcm nodes. */
/* The only legacy graph eligible for a side-by-side reference is an
 * adjacent implicit decoder and encoder. Never bypass arbitrary effects. */
static int dsd_legacy_pair(void)
{
  const lsx_dsd_plan *p=&dsd_runtime_plan;
  if (input_count!=1 || nuser_effects[current_eff_chain] || is_guarded ||
      p->step_count!=2 || p->input_decode_count || p->graph_decode_count!=1 ||
      p->encode_count!=1 || p->inputs[0].volume!=1. ||
      strcmp(p->steps[0].name,"implicit_dsdpcm") || strcmp(p->steps[1].name,"implicit_pcmdsd"))
    return 0;
  return lsx_dsd_f64_transcode_pair_supported((uint32_t)p->steps[0].rate_before,
      (sox_dsd_decode_profile_t)dsd_policy.decode,(uint32_t)p->steps[0].rate_after,
      p->native_output_hz,p->encoder_id);
}
/* Zero-spill reference lane (dsd_lane.c): a single DSD input decoded once
 * in the graph, to a PCM output or to one encoder (which the adjacent
 * decoder/encoder pair does not already cover). The lane opens at the
 * decoder and closes after the encoder or the output effect. */
static int dsd_lane_eligible(void)
{
  const lsx_dsd_plan *p=&dsd_runtime_plan;
  return dsd_runtime_active && !dsd_native_pcm_active && eff_chain_count==1 &&
      p->graph_decode_count==1 && !p->input_decode_count && p->encode_count<=1 &&
      !dsd_legacy_pair();
}
/* The same lane when the inputs are decoded before the combiner (input
 * volume, mix, merge, multiply, PCM and DSD together): the combiner is the
 * lane's source. Sequence mode restarts the lane with each segment. */
static int dsd_input_lane_eligible(void)
{
  const lsx_dsd_plan *p=&dsd_runtime_plan;
  return dsd_runtime_active && !dsd_native_pcm_active && eff_chain_count==1 &&
      p->input_decode_count && !p->graph_decode_count && p->encode_count<=1;
}
static void dsd_insert_boundary(sox_effects_chain_t *chain,
    sox_signalinfo_t *signal,int *guard,size_t index)
{
  size_t n, count;
  if (!dsd_runtime_active || !dsd_decode_before) return;
  /* An effect split by the automatic dither/rate section is visited twice.
   * Consume each boundary exactly once, before the earliest such operation. */
  count=dsd_decode_before[index];
  dsd_decode_before[index]=0;
  for (n=0;n<count;n++) {
    sox_effect_t *e=sox_create_effect(sox_find_effect("dsdpcm"));
    char rate[32];
    char *argv[5];
    double destination=0;
    size_t k;
    for (k=0;k<dsd_runtime_plan.step_count;k++)
      if (!strcmp(dsd_runtime_plan.steps[k].name,"implicit_dsdpcm") &&
          dsd_runtime_plan.steps[k].rate_before==signal->rate) {
        destination=dsd_runtime_plan.steps[k].rate_after;
        break;
      }
    if (!destination) {
      lsx_fail("P08: missing planned implicit reconstruction at %.0f Hz",signal->rate);
      exit(2);
    }
    snprintf(rate,sizeof(rate),"%.0f",destination);
    argv[0]="-p";
    argv[1]=dsd_policy.decode==LSX_DSD_PROFILE_WIDEBAND?"wideband":"mastering";
    argv[2]="-l";
    argv[3]=dsd_policy.level==LSX_DSD_LEVEL_SACD?"sacd":"preserve";
    argv[4]=rate;
    if (sox_effect_options(e,5,argv)!=SOX_SUCCESS) exit(2);
    lsx_dsd_effect_apply_policy(e,&dsd_policy);
    if (dsd_legacy_pair()) lsx_dsdpcm_enable_reference(e);
    if (dsd_lane_eligible()) {
      lsx_dsd_lane_open(chain);
      lsx_debug("DSD zero-spill lane: open");
    }
    if (add_effect(chain,e,signal,&graph_output()->signal,guard)!=SOX_SUCCESS) exit(2);
    free(e);
  }
  /* Guard headroom belongs to PCM, not to the native input of dsdpcm.
   * Restore the ordinary -G insertion policy only after reconstruction. */
  if (count && is_guarded && *guard < 0 &&
      dsd_runtime_plan.combiner_domain==LSX_DSD_NATIVE)
    *guard=0;
}

/* Finalize PCM gain before a composite boundary, never after its pulses.
 * The plan still decides whether normalization belongs before this boundary. */
static int dsd_normalize_before_step(size_t step)
{
  size_t j;
  for (j=0;j<step;j++)
    if (!strcmp(dsd_runtime_plan.steps[j].name,"auto_normalize")) return 1;
  return 0;
}
static void dsd_finalize_encode_gain(sox_effects_chain_t *chain,
    sox_signalinfo_t *signal,int *guard,int normalize,int *normalized)
{
  if (is_guarded && *guard>=0 &&
      ((do_guarded_norm && normalize && !*normalized) ||
       !(signal->mult && *signal->mult==1))) {
    char *args[2];int no_guard=-1;
    args[0]=do_guarded_norm && normalize && !*normalized?"-nh":*guard?"-rh":"-h";
    args[1]=norm_level;
    auto_effect(chain,"gain",norm_level?2:1,args,signal,&no_guard);
    if (do_guarded_norm && normalize) *normalized=1;
  }
}
static void dsd_insert_encoder(sox_effects_chain_t *chain,
    sox_signalinfo_t *signal,int *guard,size_t index,int *normalized)
{
  size_t step;
  lsx_dsd_plan_step const *plan;
  sox_effect_t *e;
  char rate[32],*args[1];
  int no_guard=-1;
  if (!dsd_runtime_active || !dsd_encode_before || !dsd_encode_before[index]) return;
  step=dsd_encode_before[index]-1;
  plan=&dsd_runtime_plan.steps[step];
  if (signal->rate!=plan->rate_before || signal->channels!=plan->channels_before) {
    lsx_fail("P10: composite encoder input disagrees with its resolved plan");exit(2);
  }
  dsd_finalize_encode_gain(chain,signal,guard,dsd_normalize_before_step(step),normalized);
  e=sox_create_effect(sox_find_effect("pcmdsd"));
  snprintf(rate,sizeof(rate),"%.0f",plan->rate_after);args[0]=rate;
  if (sox_effect_options(e,1,args)!=SOX_SUCCESS) exit(2);
  lsx_dsd_effect_apply_policy(e,&dsd_policy);
  lsx_pcmdsd_set_reference(e,plan->reference);
  /* Observable route admission for the transcode pairing regression. */
  if (dsd_runtime_plan.graph_decode_count || dsd_runtime_plan.input_decode_count)
    lsx_debug("DSD transcode reference: %s",dsd_legacy_pair()?"paired":"unpaired");
  if (dsd_legacy_pair()) {
    sox_effect_t *decoder=chain->length?chain->effects[chain->length-1]:NULL;
    if (!decoder || strcmp(decoder->handler.name,"dsdpcm") ||
        decoder->flows!=signal->channels || !((lsx_dsdpcm_private *)decoder->priv)->paired_reference) {
      lsx_fail("pcmdsd: adjacent reference decoder unavailable");exit(2);
    }
    ((lsx_pcmdsd_private *)e->priv)->reference_source=decoder;
  }
  if (add_effect(chain,e,signal,&graph_output()->signal,&no_guard)!=SOX_SUCCESS) exit(2);
  free(e);dsd_encode_before[index]=0;*guard=-1;
}
static int dsd_composite_pending(size_t index)
{
  size_t i;
  if (!dsd_runtime_active) return 0;
  for (i=index;i<=nuser_effects[current_eff_chain];i++) {
    if (dsd_encode_before && dsd_encode_before[i]) return 1;
    if (i<nuser_effects[current_eff_chain] &&
        !strcmp(user_efftab[i]->handler.name,"pcmdsd")) return 1;
  }
  return 0;
}
static void dsd_prepare_explicit_encoder(sox_effects_chain_t *chain,
    sox_signalinfo_t *signal,int *guard,size_t index,int *normalized)
{
  size_t i,k=0;
  if (!dsd_runtime_active || strcmp(user_efftab[index]->handler.name,"pcmdsd")) return;
  for (i=0;i<dsd_runtime_plan.step_count;i++) {
    const lsx_dsd_plan_step *p=&dsd_runtime_plan.steps[i];
    if (!p->implicit && p->input_index<0) {
      if (k++==index) {
        dsd_finalize_encode_gain(chain,signal,guard,dsd_normalize_before_step(i),normalized);
        break;
      }
    }
  }
  *guard=-1;
}

static int add_effects(sox_effects_chain_t *chain)
{
  sox_signalinfo_t signal = combiner_signal;
  int guard = is_guarded - 1;
  int p10_normalized=0;
  size_t i;
  sox_effect_t * effp;
  char * rate_arg = is_player ? (play_rate_arg ? play_rate_arg : "-l") : NULL;

  /* The resolved combiner is still native DSD.  Do not insert a generic
   * guarded gain until a planned decoder has switched it to PCM.  Pure
   * native repacking and terminal DoP never reach that point. */
  if (dsd_runtime_active &&
      dsd_runtime_plan.combiner_domain==LSX_DSD_NATIVE)
    guard=-1;

  /* 1st `effect' in the chain is the input combiner_signal.
   * add it only if its not there from a previous run.  */
  if (chain->length == 0) {
    dsd_input_lane = dsd_input_lane_eligible() ? sox_true : sox_false;
    if (dsd_input_lane) {
      lsx_dsd_lane_open(chain);
      lsx_debug("DSD zero-spill lane: open");
    }
    effp = sox_create_effect(input_combiner_effect_fn());
    if (sox_add_effect(chain, effp, &signal, &graph_output()->signal)!=SOX_SUCCESS)
      return LSX_EFF_FATAL;
    free(effp);
  }

  /* Add user specified effects; stop before `dither' */
  for (i = 0; i < nuser_effects[current_eff_chain] &&
      strcmp(user_efftab[i]->handler.name, "dither"); i++) {
    dsd_insert_boundary(chain,&signal,&guard,i);
    dsd_insert_encoder(chain,&signal,&guard,i,&p10_normalized);
    dsd_prepare_explicit_encoder(chain,&signal,&guard,i,&p10_normalized);
    if (i==0 && dsd_consume_leading) {
      free(user_efftab[i]);
      user_efftab[i] = NULL;
      continue;
    }
    /* An explicit graph decoder is the lane's source, like an implicit one. */
    if (!strcmp(user_efftab[i]->handler.name,"dsdpcm") && dsd_lane_eligible() &&
        !lsx_dsd_lane_is_open(chain)) {
      lsx_dsd_lane_open(chain);
      lsx_debug("DSD zero-spill lane: open");
    }
    if (add_effect(chain, user_efftab[i], &signal, &graph_output()->signal,
          &guard) != SOX_SUCCESS) {
      /* sox_add_effect() has already freed a rejected start object. */
      user_efftab[i] = NULL;
      exit(2); /* Effects chain should have displayed an error message */
    }
    /* An explicitly requested dsdpcm is also a domain boundary.  It must
     * execute before automatic gain, just like an implicit decoder. */
    if (dsd_runtime_active && is_guarded && guard < 0 &&
        !strcmp(user_efftab[i]->handler.name,"dsdpcm"))
      guard=0;
    free(user_efftab[i]);
    user_efftab[i] = NULL;
  }

  /* A pending decoder precedes every automatic operation, even when the
   * first explicit effect is dither (which splits the two user loops). */
  dsd_insert_boundary(chain,&signal,&guard,i);

  /* Add auto effects if still needed at this point */
  if (!dsd_composite_pending(i) &&
      signal.channels < graph_output()->signal.channels &&
      signal.rate != graph_output()->signal.rate)
    auto_effect(chain, "rate", rate_arg != NULL, &rate_arg, &signal, &guard);
  if (signal.channels != graph_output()->signal.channels)
    auto_effect(chain, "channels", 0, NULL, &signal, &guard);
  if (!dsd_composite_pending(i) && signal.rate != graph_output()->signal.rate)
    auto_effect(chain, "rate", rate_arg != NULL, &rate_arg, &signal, &guard);

  if (is_guarded && guard >= 0 &&
      ((do_guarded_norm && !p10_normalized) || !(signal.mult && *signal.mult == 1))) {
    char *args[2];
    int no_guard = -1;
    args[0] = do_guarded_norm? "-nh" : guard? "-rh" : "-h";
    args[1] = norm_level;
    auto_effect(chain, "gain", norm_level ? 2 : 1, args, &signal, &no_guard);
    guard = 1;
    if (do_guarded_norm) p10_normalized=1;
  }
  if (i==nuser_effects[current_eff_chain])
    dsd_insert_encoder(chain,&signal,&guard,i,&p10_normalized);

  /* A null sink has no output precision.  Its fabricated one-bit default
   * cannot request low-level sigma-delta modulation of decoded PCM. */
  if (i == nuser_effects[current_eff_chain] && !no_dither &&
      !dsd_composite_pending(i) &&
      !(dsd_runtime_active &&
        !strcmp(graph_output()->handler.names[0],"null")) &&
      signal.precision > graph_output()->signal.precision &&
      graph_output()->signal.precision < 24)
    auto_effect(chain, "dither", 0, NULL, &signal, &guard);

  /* Add user specified effects from `dither' onwards */
  for (; i < nuser_effects[current_eff_chain]; i++, guard = 2) {
    dsd_insert_boundary(chain,&signal,&guard,i);
    dsd_insert_encoder(chain,&signal,&guard,i,&p10_normalized);
    dsd_prepare_explicit_encoder(chain,&signal,&guard,i,&p10_normalized);
    if (add_effect(chain, user_efftab[i], &signal, &graph_output()->signal,
          &guard) != SOX_SUCCESS) {
      /* sox_add_effect() has already freed a rejected start object. */
      user_efftab[i] = NULL;
      exit(2); /* Effects chain should have displayed an error message */
    }
    free(user_efftab[i]);
    user_efftab[i] = NULL;
  }

  dsd_insert_encoder(chain,&signal,&guard,nuser_effects[current_eff_chain],&p10_normalized);

  /* An output WAV mask describes the wire-order samples, not just labels.
   * Insert the matching pure remix before the output effect.  All role
   * work happened before the output header was opened. */
  if (dsd_output_permutation_count) {
    unsigned j, count=dsd_output_permutation_count;
    char **args=lsx_calloc(count+1,sizeof(*args));
    args[0]="-m";
    for (j=0;j<count;++j) {
      args[j+1]=lsx_malloc(24);
      snprintf(args[j+1],24,"%u",dsd_output_permutation[j]+1);
    }
    auto_effect(chain,"remix",(int)count+1,args,&signal,&guard);
    for (j=0;j<count;++j)free(args[j+1]);
    free(args);
    free(dsd_output_permutation);
    dsd_output_permutation=NULL;
    dsd_output_permutation_count=0;
  }

  if (!save_output_eff)
  {
    /* Last `effect' in the chain is the output file */
    effp = sox_create_effect(output_effect_fn());
    if (sox_add_effect(chain, effp, &signal, &graph_output()->signal) != SOX_SUCCESS)
      exit(2);
    free(effp);
  }
  else
  {
    if ((combine_method==sox_sequence && !lsx_dsd_lane_reuse_sink(chain,&save_output_eff,&signal)) ||
        (combine_method!=sox_sequence && lsx_dsd_lane_is_open(chain))) {
      lsx_fail("DSD zero-spill lane: incompatible reused output effect");
      exit(2);
    }
    sox_push_effect_last(chain, save_output_eff);
    save_output_eff = NULL;
  }
  lsx_dsd_lane_close();

  for (i = 0; i < chain->length; ++i) {
    char const * format = sox_globals.verbosity > 3?
      "effects chain: %-10s %7gHz %2u channels %7s %2u bits %s" :
      "effects chain: %-10s %7gHz %2u channels";
    sox_effect_t const * effp = &chain->effects[i][0];
    lsx_report(format, effp->handler.name, effp->out_signal.rate,
        effp->out_signal.channels,
        (effp->handler.flags & SOX_EFF_MCHAN)? "(multi)" : "",
        effp->out_signal.precision,
        effp->out_signal.length != SOX_UNKNOWN_LEN ?
          str_time(effp->out_signal.length/effp->out_signal.channels/effp->out_signal.rate) :
          "unknown length"
        );
  }
  return SOX_SUCCESS;
}

static int advance_eff_chain(void)
{
  sox_bool reuse_output = sox_true;

  very_first_effchain = sox_false;

  /* If input file reached EOF then delete all effects in current
   * chain and restart the current chain.
   *
   * This is only used with sox_sequence combine mode even though
   * we do not specifically check for that method.
   */
  if (input_eof) {
    /* P08 sequence boundaries reset the reconstructed DSD filter, not the
     * already-open output stream.  Preserve the output effect and writer
     * only when each segment's preflight certified the same output header.
     * Other sequence and newfile behavior remains unchanged. */
    if (combine_method==sox_sequence && current_input<input_count &&
        output_method==sox_single && dsd_runtime_active &&
        (dsd_runtime_plan.graph_decode_count ||
         dsd_runtime_plan.input_decode_count || dsd_runtime_plan.output_domain==LSX_PCM_AUDIO))
      save_output_eff=sox_pop_effect_last(effects_chain);
    sox_delete_effects(effects_chain);
  } else
  {
    /* If user requested to restart this effect chain then
     * do not advance to next.  Usually, this is because
     * an option to current effect was changed.
     */
    if (user_restart_eff)
      user_restart_eff = sox_false;
    /* Effect chain stopped so advance to next effect chain but
     * quite if no more chains exist.
     */
    else if (++current_eff_chain >= eff_chain_count)
      return SOX_EOF;

    while (nuser_effects[current_eff_chain] == 1 &&
           is_pseudo_effect(user_effargs[current_eff_chain][0].name))
    {
      if (strcmp("newfile", user_effargs[current_eff_chain][0].name) == 0)
      {
        if (++current_eff_chain >= eff_chain_count)
          return SOX_EOF;
        reuse_output = sox_false;
      }
      else if (strcmp("restart", user_effargs[current_eff_chain][0].name) == 0)
        current_eff_chain = 0;
    }

    if (reuse_output)
      save_output_eff = sox_pop_effect_last(effects_chain);

    while (effects_chain->length > 1)
      sox_delete_effect_last(effects_chain);
  }
  return SOX_SUCCESS;
} /* advance_eff_chain */

static uint64_t total_clips(void)
{
  size_t i;
  uint64_t clips = 0;
  for (i = 0; i < file_count; ++i)
    clips += files[i]->ft->clips + files[i]->volume_clips;
  return clips + mixing_clips + sox_effects_clips(effects_chain);
}

static sox_bool since(struct timeval * then, double secs, sox_bool always_reset)
{
  sox_bool ret;
  struct timeval now;
  time_t d;
  gettimeofday(&now, NULL);
  d = now.tv_sec - then->tv_sec;
  ret = d > ceil(secs) || now.tv_usec - then->tv_usec + d * TIME_FRAC >= secs * TIME_FRAC;
  if (ret || always_reset)
    *then = now;
  return ret;
}

static unsigned termwidth = 80;

#ifdef TIOCGWINSZ
static void get_termwidth(int s UNUSED)
{
  struct winsize w;

  if (!ioctl(2, TIOCGWINSZ, &w))
    termwidth = w.ws_col;
  else
    /* If stderr is redirected to a file, don't leave failure in errno,
     * which will be picked up later by a file-reading routine
     */
    errno = 0;
}
#endif

#define MIN_HEADROOM 6.
static double min_headroom = MIN_HEADROOM;

static char const * vu(unsigned channel)
{
  static struct timeval then;
  static char const * const text[][2] = {
    /* White: 2dB steps */
    {"", ""}, {"-", "-"}, {"=", "="}, {"-=", "=-"},
    {"==", "=="}, {"-==", "==-"}, {"===", "==="}, {"-===", "===-"},
    {"====", "===="}, {"-====", "====-"}, {"=====", "====="},
    {"-=====", "=====-"}, {"======", "======"},
    /* Red: 1dB steps */
    {"!=====", "=====!"},
  };
  int const red = 1, white = array_length(text) - red;
  double const MAX = SOX_SAMPLE_MAX, MIN = SOX_SAMPLE_MIN;
  double linear = max(omax[channel] / MAX, omin[channel] / MIN);
  double dB = linear_to_dB(linear);
  int vu_dB = linear? floor(2 * white + red + dB) : 0;
  int index = vu_dB < 2 * white? max(vu_dB / 2, 0) : min(vu_dB - white, red + white - 1);
  omax[channel] = omin[channel] = 0;
  if (-dB < min_headroom) {
    gettimeofday(&then, NULL);
    min_headroom = -dB;
  }
  else if (since(&then, 3., sox_false))
    min_headroom = -dB;

  return text[index][channel];
}

static char * headroom(void)
{
  if (min_headroom < MIN_HEADROOM) {
    static char buff[16];
    unsigned h = (unsigned)(min_headroom * 10);
    sprintf(buff, "Hd:%u.%u", h /10, h % 10);
    return buff;
  }
  return "      ";
}

static void display_status(sox_bool all_done)
{
  static struct timeval then;
  if (!show_progress)
    return;
  if (all_done || since(&then, .1, sox_false)) {
    double read_time = (double)read_wide_samples / combiner_signal.rate;
    double left_time = 0, in_time = 0, percentage = 0;
    char buf[80]; /* actually uses 78 + '\0' */
    int nchars = min(termwidth + 2, sizeof(buf));

    if (input_wide_samples) {
      in_time = (double)input_wide_samples / combiner_signal.rate;
      left_time = max(in_time - read_time, 0);
      percentage = max(100. * read_wide_samples / input_wide_samples, 0);
    }
    sprintf(buf,
      "\rIn:%-5s %s [%s] Out:%-5s [%6s|%-6s] %s Clip:%-5s",
      lsx_sigfigs3p(percentage), str_time(read_time), str_time(left_time),
      lsx_sigfigs3((double)output_samples),
      vu(0), vu(1), headroom(), lsx_sigfigs3((double)total_clips()));
    buf[nchars - 1] = '\0';
    fputs(buf, stderr);
  }
  if (all_done)
    fputc('\n', stderr);
  fflush(stderr);
}

#ifdef HAVE_TERMIOS_H
static int kbhit(void)
{
  struct timeval time_val = {0, 0};
  fd_set fdset;

  FD_ZERO(&fdset);
  FD_SET(fileno(stdin), &fdset);
  select(fileno(stdin) + 1, &fdset, NULL, NULL, &time_val);
  return FD_ISSET(fileno(stdin), &fdset);
}
#elif !defined(HAVE_CONIO_H)
#define kbhit() 0
#endif

#ifdef HAVE_SOUNDCARD_H
static void adjust_volume(int delta)
{
  char * from_env;
  int vol1 = 0, vol2 = 0, fd;

  if (lsx_adjust_softvol(delta) == SOX_SUCCESS) return;
  from_env = getenv("MIXERDEV");
  fd = open(from_env? from_env : "/dev/mixer", O_RDWR);
  if (fd >= 0) {
    if (ioctl(fd, MIXER_READ(SOUND_MIXER_PCM), &vol1) != -1) {
      int side1 = vol1 & 0xff, side2 = (vol1 >> 8) & 0xff;
      delta = delta < 0?  max(delta, -min(side1, side2)) :
          min(delta, 100 - max(side1, side2));
      vol2 = ((side2 + delta) << 8) + side1 + delta;
      lsx_debug("%04x %04x", vol1, vol2);
      if (vol1 != vol2 && ioctl(fd, MIXER_WRITE(SOUND_MIXER_PCM), &vol2) < 0)
        vol2 = vol1;
    }
    close(fd);
  }
  if (vol1 == vol2)
    putc('\a', stderr);
}
#elif defined(HAVE_SUN_AUDIO)
static void adjust_volume(int delta)
{
  int vol1 = 0, vol2 = 0, fd;
  fd = ofile->ft->fp != NULL ? *((int *)ofile->ft->fp) : -1;
  if (lsx_adjust_softvol(delta) == SOX_SUCCESS) return;
  if (fd >= 0) {
    audio_info_t audio_info;
    if (ioctl(fd, AUDIO_GETINFO, &audio_info) >= 0) {
      vol1 = (audio_info.play.gain * 100 + (AUDIO_MAX_GAIN >> 1)) / AUDIO_MAX_GAIN;
      vol2 = range_limit(vol1 + delta, 0, 100);
      AUDIO_INITINFO(&audio_info);
      audio_info.play.gain = (vol2 * AUDIO_MAX_GAIN + 50) / 100;
#if defined(__sun)
      audio_info.output_muted = 0;
#endif
      lsx_debug("%04x %04x", vol1, vol2);
      if (vol1 != vol2 && ioctl(fd, AUDIO_SETINFO, &audio_info) < 0)
        vol2 = vol1;
    }
  }
  if (vol1 == vol2)
    putc('\a', stderr);
}
#else
static void adjust_volume(int delta)
{
  if (lsx_adjust_softvol(delta))
    putc('\a', stderr);
}
#endif

/* Convert CLI frame positions to the public interleaved-sample offset. */
static sox_bool seek_offset_for_frames(sox_format_t const *ft,
    uint64_t frames, uint64_t *samples)
{
  if (!ft->signal.channels || frames > UINT64_MAX / ft->signal.channels)
    return sox_false;
  *samples = frames * ft->signal.channels;
  return sox_true;
}

static int update_status(sox_bool all_done, void * client_data)
{
  char key[2];

  (void)client_data;
  if (interactive) while (kbhit()) {
#ifdef HAVE_CONIO_H
    int ch = _getch();
#else
    int ch = getchar();
#endif

    /* See if the key is claimed by an effect parameter-changing key */
    key[0] = ch; key[1] = '\0';
    if (sox_is_keymapped(key))
      (void) sox_keymap_apply(effects_chain, key);
    else switch (ch) {

    case '>':
    case '<':
    if (!files[current_input]->dsd_target_hz &&
        (!dsd_runtime_active || dsd_runtime_plan.trim_native_seek) &&
        files[current_input]->ft->handler.seek &&
        files[current_input]->ft->seekable) {
      sox_format_t *ft = files[current_input]->ft;
      double seconds = ft->signal.rate * 30; /* 30 seconds in frames. */
      uint64_t jump, candidate, offset;
      if (!(seconds >= 0 && seconds < (double)UINT64_MAX)) {
        lsx_warn("seeking failed: invalid sample rate");
        break;
      }
      jump = (uint64_t)seconds;
      if (ch == '>') {
        if (jump > UINT64_MAX - read_wide_samples)
          break;
        candidate = read_wide_samples + jump;
        if (input_wide_samples && candidate >= input_wide_samples)
          break;
      } else
        candidate = jump < read_wide_samples ? read_wide_samples - jump : 0;
      if (!seek_offset_for_frames(ft, candidate, &offset) ||
          sox_seek(ft, offset, SOX_SEEK_SET) != SOX_SUCCESS)
        lsx_warn("seeking failed");
      else
        read_wide_samples = ft->olength / ft->signal.channels;
    } else /* FIXME: Seek forward by discarding samples */
      lsx_warn("this file type is not seekable");
    break;

    case 'R':
      /* Not very useful, eh!  Sample though of the place you
       * could change the value to effects options
       * like vol or speed or remix.
       * Modify values in user_effargs[current_eff_chain][xxx]
       * and then chain will be drain()ed and restarted whence
       * this function is existed.
       */
      user_restart_eff = sox_true;
      break;

    case 'n':
      user_skip = sox_true;
      break;

    case 'q': case 27: /* Escape key */
      user_abort = sox_true;
      break;

    case 'V': adjust_volume(+7); break;
    case 'v': adjust_volume(-7); break;
      break;

    default:
      lsx_warn("key `%s' doesn't do anything", key);
    }
  }

  display_status(all_done || user_abort);
  return (user_abort || user_restart_eff) ? SOX_EOF : SOX_SUCCESS;
}

static void optimize_trim(void)
{
  /* Speed hack.  If the "trim" effect is the first effect then peek inside its
   * "effect descriptor" and see what the start location is.  This has to be
   * done after its start() is called to have the correct location.  Also, only
   * do this when only working with one input file.  This is because the logic
   * to do it for multiple files is complex and seldom used.  The same
   * is true for a restarted or additional effects chain (relative positioning
   * within the file and possible samples still buffered in the input effect
   * would have to be taken into account).  This hack is a huge time savings
   * when trimming gigs of audio data into managable chunks.  */
  if ((!dsd_runtime_active || dsd_runtime_plan.trim_native_seek) &&
      input_count == 1 && very_first_effchain && effects_chain->length > 1 &&
      strcmp(effects_chain->effects[1][0].handler.name, "trim") == 0) {
    if (files[0]->ft->handler.seek && files[0]->ft->seekable){
      uint64_t offset = sox_trim_get_start(&effects_chain->effects[1][0]);
      if (offset && sox_seek(files[0]->ft, offset, SOX_SEEK_SET) == SOX_SUCCESS) {
        read_wide_samples = files[0]->ft->olength / files[0]->ft->signal.channels;
        /* Assuming a failed seek stayed where it was.  If the seek worked then
         * reset the start location of trim so that it thinks user didn't
         * request a skip.  */
        sox_trim_clear_start(&effects_chain->effects[1][0]);
        lsx_debug("optimize_trim successful");
      }
    }
  }
}

static sox_bool overwrite_permitted(char const * filename)
{
  char c;

  if (!no_clobber) {
    lsx_report("overwriting `%s'", filename);
    return sox_true;
  }
  lsx_warn("output file `%s' already exists", filename);
  if (!stdin_is_a_tty)
    return sox_false;
  do fprintf(stderr, "%s: overwrite `%s' (y/n)? ", sox_globals.myname, filename);
  while (scanf(" %c%*[^\n]", &c) != 1 || !strchr("yYnN", c));
  return c == 'y' || c == 'Y';
}

static char *fndup_with_count(const char *filename, size_t count)
{
    char *expand_fn, *efn;
    const char *fn, *ext, *end;
    sox_bool found_marker = sox_false;

    fn = filename;

#ifndef FILENAME_MAX
/* Undefined on Sortix */
# define FILENAME_MAX 4096
#endif
    efn = expand_fn = lsx_malloc((size_t)FILENAME_MAX);

    /* Find extension in case user didn't specify a substitution
     * marker.
     */
    end = ext = filename + strlen(filename);
    while (ext > filename && *ext != '.')
        ext--;

    /* In case extension not found, point back to end of string to do less
     * copying later.
     */
    if (*ext != '.')
        ext = end;

    while (fn < end)
    {
        /* Look for %n. If found, replace with count.  Can specify an
         * option width of 1-9.
         */
        if (fn[0] == '%' &&
            (fn[1] == 'n' ||
             (fn[1] >= '1' && fn[1] <= '9' && fn[2] == 'n')))
        {
            char width = 0;
            char format[5];

            fn++;
            if (*fn >= '1' && *fn <= '9')
                width = *fn++;
            /* *fn == 'n' */
            found_marker = sox_true;

            if (width)
                sprintf(format, "%%0%cd", width), width -= '0';
            else
                strcpy(format, "%02d"), width = 2;

            sprintf(efn, format, count);
            efn += width;
            fn++;
        }
        else
            *efn++ = *fn++;
    }

    *efn = 0;

    /* If user didn't tell us what to do then default to putting
     * the count right before file extension.
     */
    if (!found_marker)
    {
        efn -= strlen (ext);

        sprintf(efn, "%03lu", (unsigned long)count);
        efn = efn + 3;
        strcat(efn, ext);
    }

    return expand_fn;
}

/* A role list is an output assignment, not a claim about WSD/DSDIFF IDs.
 * Reject extra, missing or unknown spellings before opening the output. */
static sox_dsd_layout_t *dsd_assign_roles(sox_dsd_layout_t *layout,
    unsigned channels, char const *csv)
{
  static struct { char const *name; sox_dsd_role_t role; } const roles[] = {
    {"unknown", SOX_DSD_ROLE_UNKNOWN}, {"MONO", SOX_DSD_ROLE_MONO},
    {"FL", SOX_DSD_ROLE_FL}, {"FR", SOX_DSD_ROLE_FR},
    {"FC", SOX_DSD_ROLE_FC}, {"LFE", SOX_DSD_ROLE_LFE},
    {"BL", SOX_DSD_ROLE_BL}, {"BR", SOX_DSD_ROLE_BR},
    {"SL", SOX_DSD_ROLE_SL}, {"SR", SOX_DSD_ROLE_SR}
  };
  size_t len;
  unsigned i, j;
  char *text, *part, *next;
  sox_dsd_layout_t *result;
  if (!csv || !(len = strlen(csv)) || len > 65535) return NULL;
  text = lsx_strdup(csv);
  result = layout && sox_dsd_layout_channels(layout) == channels ?
      sox_dsd_layout_copy(layout) : sox_dsd_layout_new(channels);
  if (!result) { free(text); return NULL; }
  part = text;
  for (i=0;i<channels;++i) {
    next = strchr(part, ',');
    if (next) *next++=0;
    for (j=0;j<sizeof(roles)/sizeof(roles[0]);++j)
      if (!strcasecmp(part,roles[j].name))break;
    if (!*part || j==sizeof(roles)/sizeof(roles[0]) ||
        sox_dsd_layout_set_role(result,i,roles[j].role)!=SOX_DSD_OK)break;
    if (i+1==channels && next)break;
    if (i+1<channels && !next)break;
    part=next;
  }
  free(text);
  if (i != channels) { sox_dsd_layout_free(result);return NULL; }
  return result;
}

static sox_dsd_layout_t *dsd_default_layout(unsigned channels)
{
  sox_dsd_layout_t *p = sox_dsd_layout_new(channels);
  if (!p)return NULL;
  if (channels == 1)sox_dsd_layout_set_dsf_type(p,1);
  else if (channels == 2)sox_dsd_layout_set_dsf_type(p,2);
  return p;
}

/* FLAC and WavPack carry lossless PCM under their own encoding names, so
 * they accept none of the plain PCM encodings that preflight tries first.
 * Take the codec's integer encoding at the first precision that it writes,
 * in the same order: 24, 32, 16, 8 bits.  Failing that, take a lossy codec
 * (MPEG audio, Vorbis, Opus), which has no sample precision. */
static sox_bool dsd_codec_encoding(sox_format_handler_t const *handler,
    sox_encoding_t *encoding, unsigned *bits)
{
  static unsigned const precisions[]={24,32,16,8};
  unsigned const *formats=handler->write_formats;
  size_t k, i;
  for (k=0;formats && k<sizeof(precisions)/sizeof(precisions[0]);k++)
    for (i=0;formats[i];) {
      unsigned e=formats[i++];
      sox_bool listed=sox_false;
      for (;formats[i];i++) if (formats[i]==precisions[k]) listed=sox_true;
      i++;
      if (listed && (e==SOX_ENCODING_FLAC || e==SOX_ENCODING_WAVPACK)) {
        *encoding=(sox_encoding_t)e;
        *bits=precisions[k];
        return sox_true;
      }
    }
  for (i=0;formats && formats[i];) {
    unsigned e=formats[i++];
    sox_bool precise=formats[i]!=0;
    while (formats[i]) i++;
    i++;
    if (!precise && (e==SOX_ENCODING_MP2 || e==SOX_ENCODING_MP3 ||
        e==SOX_ENCODING_VORBIS || e==SOX_ENCODING_OPUS)) {
      *encoding=(sox_encoding_t)e;
      *bits=0;
      return sox_true;
    }
  }
  return sox_false;
}

/* The rate that the format layer substitutes for one that the handler
 * cannot write (formats.c, set_output_format): the lowest higher rate in
 * its list, else the highest. */
static sox_rate_t dsd_write_rate(sox_format_handler_t const *handler,
    sox_rate_t given)
{
  sox_rate_t r, pick=HUGE_VAL, max=0;
  size_t i;
  for (i=0;(r=handler->write_rates[i]);i++) {
    if (r==given) return given;
    if (r>given && r<pick) pick=r;
    if (r>max) max=r;
  }
  return pick==HUGE_VAL? max: pick;
}

/* The speaker mask of the channel order that a destination without a layout
 * field implies for a channel count, 0 when it implies none.  Mono and
 * stereo (left, right) are the convention of every destination, raw PCM
 * included.  FLAC has a default order for each channel count (RFC 9639,
 * channel bits of the frame header), and SoX writes no channel-mask tag:
 * these are the masks that libFLAC 1.5 assigns on decoding (side, not back,
 * left and right for 5 and 6 channels; 7 channels need back centre, which
 * has no role).  The WavPack writer writes the mask (1 << channels) - 1
 * for more than 2 channels. */
static uint32_t dsd_implied_mask(char const *kind, unsigned channels)
{
  static uint32_t const flac[9]={0,0x4,0x3,0x7,0x33,0x607,0x60f,0,0x63f};
  if (channels==1) return 0x4;
  if (channels==2) return 0x3;
  if (!strcmp(kind,"flac")) return channels<9? flac[channels]:0;
  if (!strcmp(kind,"wv")) return channels<32? (1U<<channels)-1: 0;
  return 0;
}

/* Whether the destination's implied order states every channel's role:
 * the roles form the implied mask, in ascending mask order. */
static sox_bool dsd_layout_implied(sox_dsd_layout_t const *layout,
    char const *kind)
{
  unsigned i, channels=sox_dsd_layout_channels(layout), *order;
  uint32_t mask, implied=dsd_implied_mask(kind,channels);
  sox_bool same;
  if (!implied) return sox_false;
  order=lsx_malloc(channels*sizeof(*order));
  same=sox_dsd_layout_wav_mask(layout,&mask,order,channels)==SOX_DSD_OK &&
      mask==implied;
  for (i=0;same && i<channels;++i) if (order[i]!=i) same=sox_false;
  free(order);
  return same;
}

/* An output plan consumes a private snapshot, never borrowed handler memory.
 * Results are checked against the chosen file handler before opening it. */
static sox_dsd_layout_t *dsd_plan_output(char const *path,
    char const *type)
{
  sox_format_handler_t const *handler=sox_write_handler(path,type,NULL);
  sox_dsd_layout_t *layout=NULL, *replacement;
  char const *kind;
  sox_bool native_input, native_output, wav_output, has_identity;
  unsigned i, channels;
  if (!handler)return NULL; /* The normal open path reports unsupported type. */
  kind = handler->names[0];
  native_output = !strcmp(kind,"dsf") || !strcmp(kind,"dff");
  wav_output = (!strcmp(kind,"wav") || !strcmp(kind,"w64")) &&
      (!type || strcmp(type,"wavpcm")) &&
      (!ofile->encoding.encoding || ofile->encoding.encoding==SOX_ENCODING_SIGN2 ||
       ofile->encoding.encoding==SOX_ENCODING_UNSIGNED ||
       ofile->encoding.encoding==SOX_ENCODING_FLOAT);
  native_input = files[0]->ft->encoding.encoding == SOX_ENCODING_DSD;
  /* P04 is a DSD provenance bridge, not a change of policy for ordinary
   * PCM-to-PCM processing, including a WAV source with an extensible mask. */
  if (!native_input && !native_output && !dsd_layout_assignment &&
      !dsd_native_pcm_active)
    return NULL;
  /* A binary64 PCM conversion keeps a WAV speaker mask in WAV and W64 only. */
  if (dsd_native_pcm_active && !native_input && !dsd_layout_assignment &&
      !native_output && !wav_output)
    return NULL;
  /* wavpcm is explicitly a classic, unassigned WAV header. It cannot
   * preserve input speaker metadata; the native writer keeps audio order
   * and drops metadata in the same manner as the ordinary wavpcm route. */
  if (dsd_native_pcm_active && !native_input && !dsd_layout_assignment &&
      type && !strcasecmp(type,"wavpcm"))
    return NULL;
  /* With no source WAV speaker mask, PCM output must remain unassigned.
   * A pure remix still changes the *audio* stream (handled by the native
   * coordinator), but it does not invent an extensible WAV role assignment.
   * A present mask, including a nonstandard unrecognized mask, remains in
   * the native WAV writer’s raw-mask preservation path. */
  if (dsd_native_pcm_active && !native_input && !dsd_layout_assignment) {
    lsx_pcm_f64_wav_facts facts;
    if (lsx_pcm_f64_wav_query(files[0]->ft,&facts)!=PCM_F64_OK ||
        !facts.has_speaker_mask)
      return NULL;
  }
  if (sox_dsd_get_layout(files[0]->ft,&layout) != SOX_DSD_OK)
    layout = NULL;
  if (!layout && native_output)
    layout=dsd_default_layout(combiner_signal.channels);
  /* Ordinary mono/stereo PCM WAV has no mask but its reader correctly
   * supplies an unknown-role layout.  Assign the conventional PCM roles only
   * when encoding to DSD; a nonzero, unrepresentable extensible mask is not
   * an absent assignment and must not be guessed. */
  if (native_output && !native_input && layout &&
      (combiner_signal.channels == 1 || combiner_signal.channels == 2) &&
      sox_dsd_layout_channels(layout) == combiner_signal.channels &&
      lsx_dsd_layout_wav_without_assignment(layout)) {
    replacement = dsd_default_layout(combiner_signal.channels);
    sox_dsd_layout_free(layout);
    layout = replacement;
  }
  if (!layout && dsd_native_pcm_active && !native_input) {
    lsx_pcm_f64_wav_facts facts;
    if (lsx_pcm_f64_wav_query(files[0]->ft,&facts)==PCM_F64_OK &&
        facts.has_speaker_mask)
      layout=sox_dsd_layout_new(combiner_signal.channels);
  }
  if (!layout && !dsd_layout_assignment)return NULL;

  /* The combiner's parallel arithmetic changes identity.  Serial files
   * retain identity only when all ordered input role/ID vectors agree. */
  if (layout && input_count > 1) {
    sox_bool consistent = is_serial(combine_method);
    for (i=1;consistent && i<input_count;++i) {
      sox_dsd_layout_t *other=NULL;
      unsigned j;
      if (sox_dsd_get_layout(files[i]->ft,&other)!=SOX_DSD_OK ||
          sox_dsd_layout_channels(other)!=sox_dsd_layout_channels(layout))
        consistent=sox_false;
      else for (j=0;j<sox_dsd_layout_channels(layout);++j) {
        sox_dsd_channel_info_t a={0}, b={0};
        a.size=b.size=sizeof(a);
        a.version=b.version=1;
        sox_dsd_layout_channel(layout,j,&a);
        sox_dsd_layout_channel(other,j,&b);
        if (a.role!=b.role || a.dff_id_valid!=b.dff_id_valid ||
            (a.dff_id_valid && memcmp(a.dff_id,b.dff_id,4))) {
          consistent=sox_false;break;
        }
      }
      sox_dsd_layout_free(other);
    }
    if (!consistent) sox_dsd_layout_invalidate(layout);
  }

  channels=sox_dsd_layout_channels(layout);
  for (i=0;layout && i<nuser_effects[current_eff_chain];++i) {
    sox_effect_t *effect=user_efftab[i];
    /* PCM-only native WAV preserves the source mask and applies the user
     * permutation to samples, not to its WAV layout. Native DSD instead
     * serializes channel identities in sample order: remix must permute
     * both the PCM signal and its DFF/DSF speaker identities, just as the
     * legacy writer does. An explicit --dsd-layout still overrides roles. */
    if (dsd_native_pcm_active && wav_output && !dsd_layout_assignment)
      continue;
    if (effect->handler.flags & SOX_EFF_CHAN) {
      /* channels N returns SOX_EFF_NULL for input N: there is no map or mix.
       * The effect has not started yet, so the planned channel count is its
       * input count; getopts already records the requested output count. */
      if (!strcmp(effect->handler.name,"channels") &&
          effect->out_signal.channels == channels)
        continue;
      unsigned *map = lsx_malloc((size_t)channels*sizeof(*map));
      if (lsx_remix_pure_map(effect,channels,map,channels)) {
        unsigned count=effect->out_signal.channels;
        replacement=sox_dsd_layout_map(layout,map,count);
        sox_dsd_layout_free(layout);
        layout=replacement;
        if (layout) channels=sox_dsd_layout_channels(layout);
      } else {
        /* Unknown channel transformation: all derived identities are stale. */
        sox_dsd_layout_invalidate(layout);
      }
      free(map);
    }
  }

  if (layout && sox_dsd_layout_channels(layout)!=ofile->signal.channels) {
    /* Implicit "channels" effect has no known one-to-one map. */
    sox_dsd_layout_free(layout);
    layout=sox_dsd_layout_new(ofile->signal.channels);
  }
  if (dsd_layout_assignment) {
    replacement=dsd_assign_roles(layout,ofile->signal.channels,
        dsd_layout_assignment);
    if (!replacement) {
      lsx_fail("--dsd-layout requires exactly %u comma-separated known roles",
          ofile->signal.channels);
      sox_dsd_layout_free(layout);
      exit(2);
    }
    sox_dsd_layout_free(layout);
    layout=replacement;
  }
  if (!layout)return NULL;
  channels=sox_dsd_layout_channels(layout);
  has_identity=sox_false;
  for (i=0;i<channels;++i) {
    sox_dsd_channel_info_t info={0};
    info.size=sizeof(info);info.version=1;
    if (sox_dsd_layout_channel(layout,i,&info)==SOX_DSD_OK &&
        (info.role!=SOX_DSD_ROLE_UNKNOWN || info.dff_id_valid))
      has_identity=sox_true;
  }
  if (!native_output && !wav_output) {
    if (has_identity && dsd_layout_implied(layout,kind)) {
      sox_dsd_layout_free(layout);
      return NULL;
    }
    if (has_identity && !dsd_layout_loss_warn) {
      lsx_fail("destination `%s' cannot carry named channel identity; use --dsd-layout-loss warn to allow loss",kind);
      sox_dsd_layout_free(layout);
      exit(2);
    }
    if (has_identity)
      lsx_warn("discarding DSD channel layout for `%s' (--dsd-layout-loss warn)",kind);
    sox_dsd_layout_free(layout);
    return NULL;
  }
  if (!dsd_native_pcm_active && !native_output && !native_input && !has_identity) {
    /* Do not rewrite ordinary PCM files simply for an unknown layout. */
    sox_dsd_layout_free(layout);
    return NULL;
  }
  if (wav_output) {
    uint32_t mask;
    unsigned *order=lsx_malloc(channels*sizeof(*order));
    sox_dsd_status_t status=sox_dsd_layout_wav_mask(layout,&mask,order,channels);
    if (status!=SOX_DSD_OK) {
      if (has_identity && !dsd_layout_loss_warn) {
        lsx_fail("WAV cannot represent this speaker assignment without losing identity");
        free(order);
        sox_dsd_layout_free(layout);
        exit(2);
      }
      if (has_identity)
        lsx_warn("writing WAV with unspecified channel mask (--dsd-layout-loss warn)");
      /* Strict64 DSD output follows the same accepted unspecified-mask
       * policy as the classic writer.  The native writer interprets NULL
       * as an unassigned WAV layout, without changing audio sample order.
       * Do not relax the native writer's PCM masked-source contract. */
      if (dsd_native_pcm_active && (native_input ||
            channels!=files[0]->ft->signal.channels)) {
        free(order);
        sox_dsd_layout_free(layout);
        return NULL;
      }
    } else {
      for (i=0;i<channels;++i)if(order[i]!=i)break;
      if (i<channels) {
        replacement=sox_dsd_layout_map(layout,order,channels);
        if (!replacement) {
          free(order);sox_dsd_layout_free(layout);exit(2);
        }
        sox_dsd_layout_free(layout);
        layout=replacement;
        dsd_output_permutation=order;
        dsd_output_permutation_count=channels;
        order=NULL;
      }
    }
    free(order);
  }
  return layout;
}

/* Only known nonregular destinations bypass the native output-extent
 * admission. An uninspectable or nonexistent path follows the original
 * check, which handles filesystem and descriptor errors. */
static int native_dsd_nonregular_output(const char *path)
{
#if defined(__linux__)
  struct stat st;
  if (!strcmp(path,"-"))
    return !fstat(fileno(stdout),&st) && !S_ISREG(st.st_mode);
  return !stat(path,&st) && !S_ISREG(st.st_mode);
#else
  (void)path;
  return 0;
#endif
}

/* WAV's PCM reader enforces its known frame extent. For a single direct
 * conversion, every input frame reaches the implicit encoder, and every
 * AUTO lane has its own int32 spool. Do not infer the extent of arbitrary
 * user effects or a different codec from container metadata. */
static int legacy_dsd_disk_admission(const char *path,
    const sox_dsd_layout_t *layout)
{
#if defined(__linux__)
  lsx_pcm_f64_wav_facts facts;
  const sox_format_handler_t *handler;
  uint64_t frames,output_bytes,spool_bytes=0;
  unsigned lanes=0;
  FILE *probe=NULL;
  int rc,saved;
  struct stat st;
  if (!dsd_runtime_active || dsd_native_pcm_active ||
      input_count!=1 || nuser_effects[current_eff_chain] ||
      output_method==sox_multiple || dsd_runtime_plan.output_domain!=LSX_DSD_NATIVE ||
      dsd_runtime_plan.encode_count!=1 || dsd_runtime_plan.input_decode_count ||
      dsd_runtime_plan.graph_decode_count ||
      !strcmp(path,"-") || path[0]=='|' ||
      (!stat(path,&st) && !S_ISREG(st.st_mode)))
    return 0;
  if (lsx_pcm_f64_wav_query(files[0]->ft,&facts)!=PCM_F64_OK ||
      !facts.stream.length_known ||
      facts.stream.channels!=ofile->signal.channels)
    return 0;
  handler=sox_write_handler(path,ofile->filetype,NULL);
  if (!handler || (strcmp(handler->names[0],"dsf") &&
      strcmp(handler->names[0],"dff"))) return 0;
  if (!lsx_dsd_count_convert(facts.stream.total_frames,facts.stream.rate_hz,
       dsd_runtime_plan.native_output_hz,&frames) ||
      !lsx_dsd_output_file_extent(handler->names[0],frames,
       facts.stream.channels,sox_dsd_layout_dff_lsco(layout,NULL),&output_bytes)) {
    errno=EOVERFLOW;
    return -1;
  }
  if (dsd_policy.headroom==LSX_DSD_HEADROOM_AUTO) {
    lanes=facts.stream.channels;
    if (facts.stream.total_frames>(uint64_t)INT64_MAX/sizeof(sox_sample_t)) {
      errno=EOVERFLOW;
      return -1;
    }
    spool_bytes=facts.stream.total_frames*sizeof(sox_sample_t);
    /* Probe the same temporary-file route as pcmdsd. Do not reserve the
     * full extent or leave the probe open when the encoder starts. */
    probe=lsx_tmpfile();
    if (!probe) return -1;
  }
  rc=lsx_dsd_job_disk_admit_files(probe,spool_bytes,lanes,path,output_bytes);
  saved=errno;
  if (probe && lsx_close_tmpfile_checked(probe) && !rc) return -1;
  errno=saved;
  return rc;
#else
  (void)path;
  (void)layout;
  return 0;
#endif
}

static void prepare_output_file(void)
{
  double factor;
  int i;
  sox_comments_t p = ofile->oob.comments;
  sox_oob_t oob = files[0]->ft->oob;
  char *expand_fn;

  assert(!pending_output.path && !save_output_eff);

  oob.comments = sox_copy_comments(files[0]->ft->oob.comments);

  if (!oob.comments && !p)
    sox_append_comment(&oob.comments, "Processed by SoX");
  else if (p) {
    if (!(*p)[0]) {
      sox_delete_comments(&oob.comments);
      ++p;
    }
    while (*p)
      sox_append_comment(&oob.comments, *p++);
  }

  /* Copy loop info, resizing appropriately it's in samples, so # channels
   * don't matter FIXME: This doesn't work for multi-file processing or effects
   * that change file length.  */
  factor = (double) ofile->signal.rate / combiner_signal.rate;
  for (i = 0; i < SOX_MAX_NLOOPS; i++) {
    oob.loops[i].start = oob.loops[i].start * factor;
    oob.loops[i].length = oob.loops[i].length * factor;
  }

  if (output_method == sox_multiple)
    expand_fn = fndup_with_count(ofile->filename, ++output_count);
  else
    expand_fn = lsx_strdup(ofile->filename);
  pending_output.layout=dsd_plan_output(expand_fn,ofile->filetype);
  if (lsx_dsd_memory_refused() || /* not the same as no layout */
      legacy_dsd_disk_admission(expand_fn,pending_output.layout)) {
    if (!lsx_dsd_memory_refused())
      lsx_fail("legacy PCM-to-DSD: disk admission before output open: %s",strerror(errno));
    sox_dsd_layout_free(pending_output.layout);
    pending_output.layout=NULL;
    sox_delete_comments(&oob.comments);
    free(expand_fn);
    exit(2);
  }
  pending_output.path=expand_fn;
  pending_output.oob=oob;
}

static void discard_pending_output(void)
{
  lsx_dsd_memory_release(pending_output.writer_hold);
  pending_output.writer_hold=0;
  sox_dsd_layout_free(pending_output.layout);
  sox_delete_comments(&pending_output.oob.comments);
  free(pending_output.path);
  pending_output.path=NULL;
  pending_output.layout=NULL;
  pending_output.graph_started=0;
}

static int prepare_graph_output(void)
{
  const sox_format_handler_t *handler;
  const char *type=NULL;
  sox_format_t *ft=&pending_output.preview;
  prepare_output_file();
  handler=sox_write_handler(pending_output.path,ofile->filetype,&type);
  if (!handler) return 0;
  memset(ft,0,sizeof(*ft));
  ft->filename=pending_output.path;
  ft->filetype=(char *)type;
  ft->handler=*handler;
  ft->signal=ofile->signal;
  ft->encoding=ofile->encoding;
  if (!lsx_pcm_f64_resolve_output(handler,ft->filename,&ft->signal,&ft->encoding))
    return 0;
  if (ofile->signal.rate && ofile->signal.channels)
    ft->signal.length=ft->signal.length*ft->signal.rate/ofile->signal.rate*
        ft->signal.channels/ofile->signal.channels+.5;
  /* Hold exactly the writer's explicit startup claims while the real
   * graph acquires its effect instances and flow buffers. No speculative
   * decoder construction is required for those graph-start charges. */
  return lsx_dsd_writer_start_hold(ft,pending_output.layout,&pending_output.writer_hold);
}

static int commit_output_file(void)
{
  /* Transfer the writer hold at the immediately following real acquisition.
   * All graph startup claims remain live across this transfer. */
  sox_int32_t rng_after_graph=sox_globals.ranqd1;
  lsx_dsd_memory_release(pending_output.writer_hold);
  pending_output.writer_hold=0;
  /* The graph has already consumed its historical draws. Let the real
   * writer see its original starting state, then resume the graph's
   * sequence (which already includes the reserved writer draw). */
  if (pending_output.graph_started)
    sox_globals.ranqd1=pending_output.rng_at_open;
  ofile->ft = pending_output.layout ?
      sox_open_write_dsd(pending_output.path,&ofile->signal,&ofile->encoding,
          ofile->filetype,&pending_output.oob,overwrite_permitted,pending_output.layout) :
      sox_open_write(pending_output.path,&ofile->signal,&ofile->encoding,
          ofile->filetype,&pending_output.oob,overwrite_permitted);
  if (pending_output.graph_started)
    sox_globals.ranqd1=rng_after_graph;
  discard_pending_output();
  if (!ofile->ft) return 0;
  if (show_progress==sox_option_default)
    show_progress=(ofile->ft->handler.flags&SOX_FILE_DEVICE)!=0 &&
        (ofile->ft->handler.flags&SOX_FILE_PHONY)==0;
  report_file_info(ofile);
  return 1;
}

static void open_output_file(void)
{
  if (save_output_eff) return;
  prepare_output_file();
  if (!commit_output_file()) exit(2);
}

static void setsig(int sig, void (*handler)(int))
{
#ifdef HAVE_SIGACTION
  struct sigaction sa;

  sa.sa_handler = handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;

  sigaction(sig, &sa, NULL);
#else
  signal(sig, handler);
#endif
}

static void sigint(int s)
{
  static struct timeval then;
  if (input_count > 1 && show_progress && s == SIGINT &&
      is_serial(combine_method) && since(&then, 1.0, sox_true))
  {
    setsig(SIGINT, sigint);
    user_skip = sox_true;
  }
  else user_abort = sox_true;
}

static void calculate_combiner_signal_parameters(void)
{
  size_t i;

  /* If user didn't specify # of channels then see if an effect
   * is specifying them.  This is of most use currently with the
   * synth effect were user can use null input handler and specify
   * channel counts directly in effect.  Forcing to use -c with
   * -n isn't as convenient.
   */
  for (i = 0; i < input_count; i++) {
    size_t j;
    for (j =0; j < nuser_effects[current_eff_chain] &&
               !files[i]->ft->signal.channels; ++j)
      files[i]->ft->signal.channels = user_efftab[j]->in_signal.channels;
    /* For historical reasons, default to one channel if not specified. */
    if (!files[i]->ft->signal.channels)
      files[i]->ft->signal.channels = 1;
  }

  /* Set the combiner output signal attributes to those of the 1st/next input
   * file.  If we are in sox_sequence mode then we don't need to check the
   * attributes of the other inputs, otherwise, it is mandatory that all input
   * files have the same sample rate, and for sox_concatenate, it is mandatory
   * that they have the same number of channels, otherwise, the number of
   * channels at the output of the combiner is calculated according to the
   * combiner mode. */
  combiner_signal = files[current_input]->ft->signal;
  if (combine_method == sox_sequence) {
    /* Report all input files; do this only the 1st time process() is called: */
    if (!current_input) for (i = 0; i < input_count; i++)
      report_file_info(files[i]);
    combiner_signal.length = SOX_UNKNOWN_LEN;
  } else {
    size_t total_channels = 0;
    size_t min_channels = SOX_SIZE_MAX;
    size_t max_channels = 0;
    size_t min_rate = SOX_SIZE_MAX;
    size_t max_rate = 0;
    uint64_t total_length = 0, max_length_ws = 0;

    /* Report all input files and gather info on differing rates & numbers of
     * channels, and on the resulting output audio length: */
    for (i = 0; i < input_count; i++) {
      report_file_info(files[i]);
      total_channels += files[i]->ft->signal.channels;
      min_channels = min(min_channels, files[i]->ft->signal.channels);
      max_channels = max(max_channels, files[i]->ft->signal.channels);
      min_rate     = min(min_rate    , files[i]->ft->signal.rate);
      max_rate     = max(max_rate    , files[i]->ft->signal.rate);
      max_length_ws = files[i]->ft->signal.length ?
          max(max_length_ws, files[i]->ft->signal.length / files[i]->ft->signal.channels) :
          SOX_UNKNOWN_LEN;
      if (total_length != SOX_UNKNOWN_LEN && files[i]->ft->signal.length)
        total_length += files[i]->ft->signal.length;
      else
        total_length = SOX_UNKNOWN_LEN;
    }

    /* The combiner ordinarily requires matching source clocks. Planned DSD
     * reconstruction, in either auto or legacy mode, can first bring native
     * inputs to the common PCM clock. Native-only mode cannot do that. Keep
     * the traditional restriction for every PCM-only command. */
    if (min_rate != max_rate) {
      sox_bool has_native=sox_false;
      for (i=0;i<input_count;i++)
        if (files[i]->ft->encoding.encoding==SOX_ENCODING_DSD)
          has_native=sox_true;
      if (!is_parallel(combine_method) || !has_native ||
          (dsd_mode_explicit && dsd_policy.mode==LSX_DSD_MODE_NATIVE))
        lsx_fail("input files must have the same sample-rate");
      else min_rate=max_rate; /* preflight authorizes the common PCM graph */
    }
  if (min_channels != max_channels) {
    if (combine_method == sox_concatenate) {
      lsx_fail("input files must have the same number of channels");
      exit(1);
    } else if (combine_method != sox_merge)
      lsx_warn("input files don't have the same number of channels");
  }
  if (min_rate != max_rate)
    exit(1);

  /* Store the calculated # of combined channels: */
    combiner_signal.channels =
      combine_method == sox_merge? total_channels : max_channels;

    if (combine_method == sox_concatenate)
      combiner_signal.length = total_length;
    else if (is_parallel(combine_method))
      combiner_signal.length = max_length_ws != SOX_UNKNOWN_LEN ?
          max_length_ws * combiner_signal.channels : SOX_UNKNOWN_LEN;
  }
} /* calculate_combiner_signal_parameters */

static void calculate_output_signal_parameters(void)
{
  sox_bool known_length = combine_method != sox_sequence;
  size_t i;
  uint64_t olen = 0;

  /* Report all input files and gather info on differing rates & numbers of
   * channels, and on the resulting output audio length: */
  for (i = 0; i < input_count; i++) {
    known_length = known_length && files[i]->ft->signal.length != SOX_UNSPEC;
    if (combine_method == sox_concatenate)
      olen += files[i]->ft->signal.length / files[i]->ft->signal.channels;
    else
      olen = max(olen, files[i]->ft->signal.length / files[i]->ft->signal.channels);
  }

  /* Determine the output file signal attributes; set from user options
   * if given: */
  ofile->signal = ofile_signal_options;

  /* If no user option for output rate or # of channels, set from the last
   * effect that sets these, or from the input combiner if there is none such */
  for (i = 0; i < nuser_effects[current_eff_chain] && !ofile->signal.rate; ++i)
    ofile->signal.rate = user_efftab[nuser_effects[current_eff_chain] - 1 - i]->out_signal.rate;
  for (i = 0; i < nuser_effects[current_eff_chain] && !ofile->signal.channels; ++i)
    ofile->signal.channels = user_efftab[nuser_effects[current_eff_chain] - 1 - i]->out_signal.channels;
  if (!ofile->signal.rate)
    ofile->signal.rate = combiner_signal.rate;
  if (!ofile->signal.channels)
    ofile->signal.channels = combiner_signal.channels;

  /* FIXME: comment this: */
  ofile->signal.precision = combiner_signal.precision;

  /* If any given user effect modifies the audio length, then we assume that
   * we don't know what the output length will be.  FIXME: in most cases,
   * an effect that modifies length will be able to determine by how much from
   * its getopts parameters, so olen should be calculable. */
  for (i = 0; i < nuser_effects[current_eff_chain]; i++)
    known_length = known_length && !(user_efftab[i]->handler.flags & SOX_EFF_LENGTH);

  if (!known_length)
    olen = 0;
  ofile->signal.length = (uint64_t)(olen * ofile->signal.channels * ofile->signal.rate / combiner_signal.rate + .5);
}

static void set_combiner_and_output_encoding_parameters(void)
{
  /* The input encoding parameters passed to the effects chain are those of
   * the first input file (for each segued block if sox_sequence):*/
  combiner_encoding = files[current_input]->ft->encoding;

  /* Determine the output file encoding attributes; set from user options
   * if given: */
  ofile->encoding = ofile_encoding_options;

  /* Get unspecified output file encoding attributes from the input file and
   * set the output file to the resultant encoding if this is supported by the
   * output file type; if not, the output file handler should select an
   * encoding suitable for the output signal and its precision. */
  {
    sox_encodinginfo_t t = ofile->encoding;
    if (!t.encoding)
      t.encoding = combiner_encoding.encoding;
    if (!t.bits_per_sample)
      t.bits_per_sample = combiner_encoding.bits_per_sample;
    if (sox_format_supports_encoding(ofile->filename, ofile->filetype, &t))
      ofile->encoding = t;
  }
}

/* A sequence can restart the processing chain on a change of input domain,
 * rate or channel layout. Certify every segment before creating the first
 * output: a later failure must not leave an incomplete audio file. */
static void dsd_free_sequence(lsx_dsd_plan *series, size_t count)
{
  size_t i;
  for (i=0;i<count;i++) lsx_dsd_plan_free(&series[i]);
  free(series);
}

/* P05 preflight snapshots metadata before open_output_file().  Effect getopts
 * has already run, but no effect start() has run.  In native-only mode the
 * existing (unmodified) flow graph remains responsible for sample I/O.
 */
/* Where add_effects inserts the planned decoders and encoders. */
static void dsd_place_boundaries(const lsx_dsd_plan_spec *spec)
{
  const lsx_dsd_effect_spec *effect=spec->effects;
  size_t k=0,j;
  dsd_decode_before=lsx_calloc(spec->effect_count+1,sizeof(*dsd_decode_before));
  dsd_encode_before=lsx_calloc(spec->effect_count+1,sizeof(*dsd_encode_before));
  dsd_consume_leading=dsd_runtime_plan.input_decode_count && spec->effect_count &&
      !strcmp(effect[0].name,"dsdpcm");
  if (dsd_consume_leading) k=1;
  for (j=0;j<dsd_runtime_plan.step_count;j++) {
    char const *name=dsd_runtime_plan.steps[j].name;
    if (!strcmp(name,"implicit_dsdpcm")) ++dsd_decode_before[k];
    else if (!strcmp(name,"implicit_pcmdsd")) dsd_encode_before[k]=j+1;
    else if (k<spec->effect_count && !strcmp(name,effect[k].name)) {
      if (!strcmp(name,"pcmdsd"))
        lsx_pcmdsd_set_reference(user_efftab[k],dsd_runtime_plan.steps[j].reference);
      ++k;
    }
  }
}

/* An input that is decoded before the combiner gives PCM to the graph. */
static void dsd_decoded_combiner(void)
{
  if (!dsd_runtime_plan.input_decode_count) return;
  combiner_signal.rate=dsd_runtime_plan.combiner_rate;
  combiner_signal.channels=dsd_runtime_plan.combiner_channels;
  combiner_signal.precision=SOX_SAMPLE_PRECISION;
  combiner_signal.length=SOX_UNKNOWN_LEN;
  combiner_encoding.encoding=SOX_ENCODING_SIGN2;
  combiner_encoding.bits_per_sample=32;
}

/* The WAV files that the descriptor-preserving binary64 writer makes. Every
 * other output goes through its ordinary SoX writer. */
static int pcm64_native_wav(const sox_format_handler_t *handler,sox_encoding_t encoding)
{
  const sox_format_handler_t *wav=lsx_wav_format_fn();
  return handler->startwrite==wav->startwrite && handler->priv_size==wav->priv_size &&
      (encoding==SOX_ENCODING_SIGN2 || encoding==SOX_ENCODING_UNSIGNED ||
       encoding==SOX_ENCODING_FLOAT);
}

static void preflight_dsd(void)
{
  lsx_dsd_plan_spec spec;
  lsx_dsd_plan plan;
  lsx_dsd_plan *series=NULL, *active=&plan;
  size_t segments=0;
  lsx_dsd_input_spec *input;
  lsx_dsd_effect_spec *effect;
  sox_format_handler_t const *handler;
  sox_encodinginfo_t test_enc;
  sox_signalinfo_t pcm_output_signal={0};
  sox_encodinginfo_t pcm_output_encoding={0};
  sox_bool pcm_output_resolved=sox_false;
  sox_bool pcm_strict_options_supported=sox_true;
  char error[256];
  size_t i;
  int has_new_effect=0, has_dsd_input=0;
  char const *kind;
  FILE *report=NULL;

  lsx_dsd_plan_free(&dsd_runtime_plan);
  dsd_runtime_active=sox_false;
  dsd_native_pcm_active=sox_false;
  free(dsd_decode_before);
  dsd_decode_before=NULL;
  free(dsd_encode_before);
  dsd_encode_before=NULL;
  dsd_consume_leading=sox_false;
  for (i=0;i<nuser_effects[current_eff_chain];i++) {
    char const *name=user_efftab[i]->handler.name;
    if (!strcmp(name,"dsdpcm") || !strcmp(name,"pcmdsd") ||
        !strcmp(name,"dsdstat") || !strcmp(name,"dop"))
      has_new_effect=1;
  }
  if (!dsd_preflight_enabled() && !has_new_effect) {
    sox_bool dsd_endpoint=sox_false;
    sox_format_handler_t const *out=sox_write_handler(ofile->filename,ofile->filetype,NULL);
    for (i=0;i<input_count;i++)
      if (files[i]->ft->encoding.encoding==SOX_ENCODING_DSD)
        dsd_endpoint=sox_true;
    if (out && (!strcmp(out->names[0],"dsf") ||
        !strcmp(out->names[0],"dff") || !strcmp(out->names[0],"wsd")))
      dsd_endpoint=sox_true;
    if (!dsd_endpoint) return;
  }
  if (!dsd_mode_explicit) dsd_policy.mode=LSX_DSD_MODE_AUTO;
  dsd_policy.kernel_fir=getenv("SOX_DSD_KERNEL_FIR");
  dsd_policy.kernel_sdm=getenv("SOX_DSD_KERNEL_SDM");
  dsd_policy.layout_loss_warn=dsd_layout_loss_warn;
  dsd_policy.guarded=is_guarded;
  dsd_policy.normalizing=do_guarded_norm;
  dsd_policy.dither_disabled=no_dither;
  memset(&spec,0,sizeof(spec));
  memset(&plan,0,sizeof(plan));
  spec.policy=dsd_policy;
  spec.precision=precision_requested;
  spec.arithmetic_compiled_capable=lsx_pcm_f64_check_dsp_env()==PCM_F64_OK;
  spec.combine=(lsx_dsd_combine)combine_method;
  spec.effect_chain_count=eff_chain_count;
  input=lsx_calloc(input_count,sizeof(*input));
  effect=lsx_calloc(nuser_effects[current_eff_chain]+1,sizeof(*effect));
  spec.inputs=input;spec.input_count=input_count;
  spec.effects=effect;spec.effect_count=nuser_effects[current_eff_chain];
  for (i=0;i<spec.effect_count;i++)
    lsx_dsd_effect_apply_policy(user_efftab[i],&spec.policy);
  spec.requested_output_rate=ofile_signal_options.rate;
  spec.requested_output_channels=ofile_signal_options.channels;
  spec.requested_encoding=ofile_encoding_options;
  {
    const sox_format_handler_t *writer=ofile->filename?
        sox_write_handler(ofile->filename,ofile->filetype,NULL):NULL;
    const char *issue=writer?lsx_encoding_issue(writer,&ofile_encoding_options):NULL;
    if (issue) { lsx_fail("%s; no output created",issue); exit(2); }
    if (writer) lsx_encoding_map_float(writer,&spec.requested_encoding);
  }
  spec.output_path=ofile->filename;
  spec.output_type=ofile->filetype;
  /* The historical PCM-only open path owns its own codec-not-found error.
   * Explicit auto/32 must not turn it into a Phase 04 preflight error. */
  if (!has_new_effect && !dsd_plan_only && !dsd_report_path &&
      spec.policy.headroom==LSX_DSD_HEADROOM_NONE &&
      !spec.policy.decode_specified && !spec.policy.encode_specified &&
      !spec.policy.sdm12_workers_specified && !spec.policy.sdm7_workers_specified &&
      precision_requested!=LSX_PRECISION_64) {
    sox_bool pcm_only=sox_true;
    for (i=0;i<input_count;i++)
      if (files[i]->ft->encoding.encoding==SOX_ENCODING_DSD)
        pcm_only=sox_false;
    if (pcm_only) {
      sox_format_handler_t const *candidate=sox_write_handler(
          ofile->filename,ofile->filetype,NULL);
      if (!candidate || (strcmp(candidate->names[0],"dsf") &&
          strcmp(candidate->names[0],"dff") && strcmp(candidate->names[0],"wsd"))) {
        free(input);free(effect);return;
      }
    }
  }
  handler=sox_write_handler(ofile->filename,ofile->filetype,NULL);
  if (!handler) {lsx_fail("P05: cannot resolve output handler before header open");exit(2);}
  kind=handler->names[0];
  {
    const sox_format_handler_t *wav=lsx_wav_format_fn();
    spec.output_pcm64_wav_capable=wav &&
        handler->startwrite==wav->startwrite &&
        handler->priv_size==wav->priv_size;
  }
  spec.output_native_capable=!strcmp(kind,"dsf") || !strcmp(kind,"dff") || !strcmp(kind,"wsd");
  spec.output_native64_dsd_capable=!strcmp(kind,"dsf") || !strcmp(kind,"dff");
  /* A plan is forbidden to open the audio output. Match the native writer's
   * static path/descriptor constraints using existing source fds and metadata.
   * The writer still revalidates atomically when it acquires O_RDWR. */
  spec.output_path_native_eligible=1;
  spec.output_path_status="actual output descriptor not acquired";
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
  if (ofile->filename && !strcmp(ofile->filename,"-")) {
    struct stat descriptor;
    int fd=fileno(stdout), flags=fd<0?-1:fcntl(fd,F_GETFL);
    sox_bool streaming=sox_false;
    size_t source_index;
    if (fd<0 || fstat(fd,&descriptor) || flags<0) {
      spec.output_path_native_eligible=0;
      spec.output_path_status="stdout has no inspectable descriptor";
    } else {
      streaming=S_ISFIFO(descriptor.st_mode) || S_ISCHR(descriptor.st_mode);
      if (flags & O_APPEND) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="native stdout descriptor is in append mode";
      } else if ((flags & O_ACCMODE)==O_RDONLY) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="native stdout descriptor is read-only";
      } else if (!S_ISREG(descriptor.st_mode) && !streaming) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="native stdout descriptor type is unsupported";
      } else if (S_ISREG(descriptor.st_mode) && descriptor.st_size!=0) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="native stdout regular file is not empty";
      } else if (streaming) {
        /* The native WAV writer needs a known final frame count when it
         * cannot seek back to update a streaming header. */
        for (source_index=0;source_index<input_count;source_index++) {
          sox_format_t const *source=files[source_index]->ft;
          if (source->signal.length==SOX_UNSPEC ||
              source->signal.length==SOX_UNKNOWN_LEN) {
            lsx_pcm_f64_wav_facts wav_facts;
            lsx_pcm_f64_flac_facts flac_facts;
            /* A zero-length WAV can be an exactly known empty stream.
             * signal.length alone cannot distinguish it from unknown. */
            if ((lsx_pcm_f64_wav_query(source,&wav_facts)==PCM_F64_OK &&
                 wav_facts.stream.length_known) ||
                (lsx_pcm_f64_flac_query(source,&flac_facts)==PCM_F64_OK &&
                 flac_facts.stream.length_known))
              continue;
            spec.output_path_native_eligible=0;
            spec.output_path_status="native stdout stream requires known input length";
            break;
          }
        }
      }
      if (spec.output_path_native_eligible)
        spec.output_path_status=streaming?
            "known-length native stdout stream":"empty non-appending stdout regular file";
    }
  } else if (ofile->filename) {
    struct stat link_st, target;
    const char *path=ofile->filename;
    if (lstat(path,&link_st)==0) {
      if (stat(path,&target)) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="dangling symlink or inaccessible output destination";
      } else if (!S_ISREG(target.st_mode)) {
        spec.output_path_native_eligible=0;
        spec.output_path_status=S_ISFIFO(target.st_mode)?
            "named FIFO output is native-ineligible":
            "native output requires a regular-file destination";
      } else {
        size_t source_index;
        /* The real writer retains an O_RDWR descriptor, not O_WRONLY. */
        if (!(target.st_mode & 0222) || access(path,R_OK|W_OK)) {
          spec.output_path_native_eligible=0;
          spec.output_path_status="destination is not readable and writable";
        }
        /* A noninteractive --no-clobber run refuses before writer commit.
         * Make its metadata-only plan reach the same conclusion. */
        if (no_clobber && !stdin_is_a_tty) {
          spec.output_path_native_eligible=0;
          spec.output_path_status="--no-clobber refuses existing destination";
        }
        for (source_index=0;source_index<input_count;source_index++) {
          struct stat source_st;
          const sox_format_t *source=files[source_index]->ft;
          if (source && source->fp &&
              !fstat(fileno((FILE *)source->fp),&source_st) &&
              source_st.st_dev==target.st_dev && source_st.st_ino==target.st_ino) {
            spec.output_path_native_eligible=0;
            spec.output_path_status="output destination aliases input descriptor";
            break;
          }
        }
        if (spec.output_path_native_eligible)
          spec.output_path_status=S_ISLNK(link_st.st_mode)?
              "symlink to writable regular file: descriptor not yet acquired":
              "writable regular file: descriptor not yet acquired";
      }
    } else if (errno==ENOENT) {
      char *parent=lsx_strdup(path), *slash=strrchr(parent,'/');
      struct stat dir;
      if (slash) {
        if (slash==parent) slash[1]='\0';
        else *slash='\0';
      } else {free(parent);parent=lsx_strdup(".");}
      if (stat(parent,&dir) || !S_ISDIR(dir.st_mode)) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="output parent directory does not exist or is not a directory";
      } else if (!(dir.st_mode & 0222) || access(parent,W_OK|X_OK)) {
        spec.output_path_native_eligible=0;
        spec.output_path_status="output parent directory is not writable";
      } else spec.output_path_status="new regular-file candidate: descriptor not yet acquired";
      free(parent);
    } else {
      spec.output_path_native_eligible=0;
      spec.output_path_status="destination pathname cannot be inspected";
    }
  }
#endif
  spec.output_is_null=!strcmp(kind,"null");
  sox_init_encodinginfo(&test_enc);
  /* Prefer signed 24-bit.  For a PCM-only codec, select another ordinary
   * lossless PCM precision instead of treating every other output as invalid. */
  {
    static struct {sox_encoding_t e; unsigned bits;} const choices[]={
      {SOX_ENCODING_SIGN2,24},{SOX_ENCODING_SIGN2,32},
      {SOX_ENCODING_FLOAT,32},{SOX_ENCODING_SIGN2,16},
      {SOX_ENCODING_FLOAT,64},{SOX_ENCODING_UNSIGNED,16},
      {SOX_ENCODING_SIGN2,8},{SOX_ENCODING_UNSIGNED,8}
    };
    size_t k;
    for (k=0;k<sizeof(choices)/sizeof(choices[0]);k++) {
      test_enc.encoding=choices[k].e;
      test_enc.bits_per_sample=choices[k].bits;
      if (sox_format_supports_encoding(ofile->filename,ofile->filetype,&test_enc)) {
        spec.output_pcm_capable=1;
        spec.fallback_encoding=choices[k].e;
        spec.fallback_bits=choices[k].bits;
        break;
      }
    }
  }
  if (!spec.output_pcm_capable) {
    sox_bool dsd_route=has_new_effect;
    for (i=0;i<input_count;i++)
      if (files[i]->ft->encoding.encoding==SOX_ENCODING_DSD) dsd_route=sox_true;
    if (dsd_route)
      spec.output_pcm_capable=dsd_codec_encoding(handler,
          &spec.fallback_encoding,&spec.fallback_bits);
  }
  /* The DSD fallback table above intentionally is not a generic SoX codec
   * list. A PCM-only --plan can report a valid legacy writer even when that
   * writer uses an encoding such as FLAC rather than signed PCM. Native64
   * eligibility remains independently restricted to the WAV handler. */
  if (!spec.output_pcm_capable && handler->write_formats &&
      !spec.output_native_capable && !has_new_effect) {
    sox_bool pcm_only=sox_true;
    for (i=0;i<input_count;i++)
      if (files[i]->ft->encoding.encoding==SOX_ENCODING_DSD)
        pcm_only=sox_false;
    if (pcm_only) spec.output_pcm_capable=1;
  }
  spec.output_dop_capable=spec.output_pcm_capable &&
      spec.fallback_encoding==SOX_ENCODING_SIGN2 &&
      spec.fallback_bits==24 && !spec.output_is_null;
  for (i=0;i<input_count;i++) {
    file_t const *f=files[i];
    sox_dsd_layout_t *layout=NULL;
    input[i].native_signal=f->ft->signal;
    input[i].encoding=f->ft->encoding.encoding;
    input[i].input_volume=f->volume==HUGE_VAL?1:f->volume;
    if (f->replay_gain!=HUGE_VAL)
      input[i].input_volume*=pow(10.,f->replay_gain/20.);
    input[i].layout_known=1;
    if (input[i].encoding==SOX_ENCODING_DSD) {
      input[i].pcm64_reader_eligible=1;
      input[i].pcm64_source_kind="native DSD bits";
    } else {
      lsx_pcm_f64_wav_facts wav_facts;
      lsx_pcm_f64_flac_facts flac_facts;
      const char *issue=lsx_pcm_f64_source_precommit_issue(f->ft);
      if (lsx_pcm_f64_wav_query(f->ft,&wav_facts)==PCM_F64_OK) {
        input[i].pcm64_reader_eligible=issue==NULL;
        input[i].pcm64_container_bits=wav_facts.container_bits;
        input[i].pcm64_source_kind=issue?issue:wav_facts.encoding==SOX_ENCODING_FLOAT?
            "WAV IEEE float exact": "WAV integer exact power-of-two normalization";
      } else if (lsx_pcm_f64_flac_query(f->ft,&flac_facts)==PCM_F64_OK) {
        input[i].pcm64_reader_eligible=issue==NULL;
        input[i].pcm64_source_kind=issue?issue:
            "built-in FLAC integer exact power-of-two normalization";
      } else input[i].pcm64_source_kind=issue;
    }
    if (input[i].encoding==SOX_ENCODING_DSD) {
      has_dsd_input=1;
      input[i].layout_known=sox_dsd_get_layout(f->ft,&layout)==SOX_DSD_OK;
      sox_dsd_layout_free(layout);
    }
  }
  /* Compatible native concatenation must not silently relabel the next
   * file.  Compare ordered role/ID identities, not just channel counts. */
  if (spec.combine==LSX_DSD_COMBINE_CONCAT && has_dsd_input && input_count>1) {
    sox_dsd_layout_t *first=NULL;
    size_t j;
    if (sox_dsd_get_layout(files[0]->ft,&first)!=SOX_DSD_OK || !first) {
      lsx_fail("P05 native concatenation lacks the initial channel identity");exit(2);
    }
    for (i=1;i<input_count;i++) {
      sox_dsd_layout_t *other=NULL;
      sox_bool match=sox_dsd_get_layout(files[i]->ft,&other)==SOX_DSD_OK &&
          other && sox_dsd_layout_channels(other)==sox_dsd_layout_channels(first);
      for (j=0;match && j<sox_dsd_layout_channels(first);j++) {
        sox_dsd_channel_info_t a={0},b={0};
        a.version=b.version=1;a.size=b.size=sizeof(a);
        if (sox_dsd_layout_channel(first,(unsigned)j,&a)!=SOX_DSD_OK ||
            sox_dsd_layout_channel(other,(unsigned)j,&b)!=SOX_DSD_OK ||
            a.role!=b.role || a.dff_id_valid!=b.dff_id_valid ||
            (a.dff_id_valid && memcmp(a.dff_id,b.dff_id,4)))
          match=sox_false;
      }
      sox_dsd_layout_free(other);
      if (!match) {
        lsx_fail("P05 native concatenation requires identical ordered channel identities");
        sox_dsd_layout_free(first);free(input);free(effect);exit(2);
      }
    }
    sox_dsd_layout_free(first);
  }
  /* The report is for DSD operations; it cannot change a PCM-only route. */
  if (dsd_report_path && !has_dsd_input && !spec.output_native_capable &&
      !has_new_effect && precision_requested!=LSX_PRECISION_64) {
    lsx_fail("--report applies to DSD conversions; omit it for PCM-only audio");
    free(input);free(effect);exit(2);
  }
  /* Profile selectors must not appear to work when no corresponding
   * DSD phase is present. Ordinary PCM commands still use legacy SoX. */
  if (!has_dsd_input && !spec.output_native_capable && !has_new_effect &&
      (spec.policy.decode_specified || spec.policy.encode_specified)) {
    lsx_fail("--decode/--encode require a DSD reconstruction or encoding operation");
    free(input);free(effect);exit(2);
  }
  /* Restore the historical PCM-only headroom refusal precedence. The
   * proposed encoder-only headroom has no DSD endpoint here. */
  if (!has_dsd_input && !spec.output_native_capable && !has_new_effect &&
      spec.policy.headroom!=LSX_DSD_HEADROOM_NONE) {
    lsx_fail("DSD routing: destination cannot encode the selected DSD/PCM format");
    free(input);free(effect);exit(2);
  }
  /* An explicit auto/32 choice does not turn ordinary PCM into a DSD
   * conversion. Keep the historical codec negotiation and output-open path;
   * only strict64 and --plan require the PCM capability resolver. */
  if (!has_dsd_input && !spec.output_native_capable && !has_new_effect &&
      !dsd_plan_only && !dsd_report_path &&
      spec.policy.headroom==LSX_DSD_HEADROOM_NONE &&
      !spec.policy.sdm12_workers_specified && !spec.policy.sdm7_workers_specified &&
      precision_requested!=LSX_PRECISION_64) {
    free(input);free(effect);return;
  }
  /* The ordinary SoX writer owns output coding negotiation. Resolve the
   * same selected handler on metadata only, *after* inherited source coding
   * and signal precision have been established. Never open an output in a
   * plan. Native strict64 may use the result only when explicit -e/-b are
   * representable without silently replacing either requested attribute. */
  if (!has_dsd_input && !has_new_effect && !spec.output_native_capable &&
      !spec.output_is_null) {
    pcm_output_signal=ofile->signal;
    pcm_output_encoding=ofile->encoding;
    if (!lsx_pcm_f64_resolve_output(handler,ofile->filename,
          &pcm_output_signal,&pcm_output_encoding)) {
      lsx_fail("P05: cannot negotiate output format without opening writer");
      free(input);free(effect);exit(2);
    }
    pcm_output_resolved=sox_true;
    /* The PCM graph must use the same endpoint that the selected writer
     * will use. Keep the original -r/-c options for requested_* reporting. */
    spec.effective_pcm_output_rate=pcm_output_signal.rate;
    spec.effective_pcm_output_channels=pcm_output_signal.channels;
    pcm_strict_options_supported=
        (!spec.requested_encoding.encoding ||
          spec.requested_encoding.encoding==pcm_output_encoding.encoding) &&
        (!spec.requested_encoding.bits_per_sample ||
          spec.requested_encoding.bits_per_sample==pcm_output_encoding.bits_per_sample);
    if (spec.output_pcm64_wav_capable) {
      /* Classic wavpcm cannot encode a known speaker assignment. Unlike
       * generic WAV, that conflict must be rejected before output commit. */
      const char *type=ofile->filetype ? ofile->filetype :
          lsx_find_file_extension(ofile->filename);
      if (type && !strcasecmp(type,"wavpcm") && dsd_layout_assignment)
        pcm_strict_options_supported=sox_false;
    }
  }
  {
    unsigned current_channels=input_count?input[0].native_signal.channels:0;
  for (i=0;i<spec.effect_count;i++) {
    sox_effect_t *e=user_efftab[i];
    effect[i].name=e->handler.name;
    effect[i].flags=e->handler.flags;
    effect[i].out_rate=e->out_signal.rate;
    effect[i].out_channels=e->out_signal.channels;
    effect[i].dsd=lsx_dsd_effect_get_options(e);
    effect[i].dither_precision_one=lsx_dither_explicit_one_bit(e);
    if (!strcmp(e->handler.name,"gain"))
      effect[i].plain_fixed_gain=lsx_gain_plain_fixed(e,&effect[i].gain_factor);
    if (!strcmp(e->handler.name,"sdm"))
      effect[i].sdm_filter_name=lsx_sdm_effect_filter_name(e);
    if (!strcmp(e->handler.name,"remix") && e->out_signal.channels &&
        e->out_signal.channels <= 64) {
      unsigned count=e->out_signal.channels, *map=lsx_calloc(count,sizeof(*map));
      effect[i].native_permutation=lsx_remix_pure_map(e,
          current_channels,map,count);
      if (effect[i].native_permutation) {
        effect[i].native_map_count=count;
        memcpy(effect[i].native_map,map,count*sizeof(*map));
      }
      free(map);
    }
    if (e->out_signal.channels) current_channels=e->out_signal.channels;
  }
  }
  /* DSD endpoints always follow the executable plan, including in explicit
   * legacy mode.  Only PCM-only commands take the ordinary SoX path above.
   * In particular, reporting must never switch native pulses from the
   * historical sample-rate path to planned reconstruction/modulation.
   * A handler with a list of rates (MPEG audio) gets the rate that the
   * format layer would substitute, as if given with -r: the plan is built
   * a second time. */
 replan:
  if (spec.combine==LSX_DSD_COMBINE_SEQUENCE && input_count>1 &&
      (current_input==0 || dsd_plan_only)) {
    lsx_dsd_plan_spec part=spec;
    segments=input_count;
    series=lsx_calloc(segments,sizeof(*series));
    for (i=0;i<segments;i++) {
      part.inputs=&input[i];part.input_count=1;
      if (!lsx_dsd_plan_build(&part,&series[i],error,sizeof(error))) {
        lsx_fail("DSD routing, segment %lu: %s",(unsigned long)i,error);
        dsd_free_sequence(series,segments);free(input);free(effect);exit(2);
      }
      if (series[i].output_domain==LSX_PCM_AUDIO) {
        uint32_t hz;
        if (pcm_output_resolved) {
          series[i].output_rate=pcm_output_signal.rate;
          series[i].output_channels=pcm_output_signal.channels;
          series[i].output_bits=pcm_output_encoding.bits_per_sample;
          series[i].output_encoding=pcm_output_encoding.encoding;
        } else if (!series[i].output_bits) {
          series[i].output_bits=ofile->encoding.bits_per_sample;
          if (ofile->encoding.encoding)
            series[i].output_encoding=ofile->encoding.encoding;
        }
        part.output_pcm64_issue=spec.output_is_null?"a null output has no sample format":
            lsx_pcm_f64_writer_issue(handler,series[i].output_encoding,series[i].output_bits);
        part.output_wav_header_feasible=lsx_dsd_integer_rate(series[i].output_rate,&hz) &&
            (!pcm64_native_wav(handler,series[i].output_encoding) ||
             lsx_pcm_f64_wav_static_write_capable(handler,hz,
                series[i].output_channels,series[i].output_encoding,series[i].output_bits)) &&
            pcm_strict_options_supported;
      }
      lsx_dsd_precision_resolve(&part,&series[i]);
    }
    active=&series[0];
  } else {
    if (spec.combine==LSX_DSD_COMBINE_SEQUENCE && input_count>1) {
      spec.inputs=&input[current_input];spec.input_count=1;
    }
    if (!lsx_dsd_plan_build(&spec,&plan,error,sizeof(error))) {
      lsx_fail("DSD routing: %s",error);
      lsx_dsd_plan_free(&plan);free(input);free(effect);exit(2);
    }
  }
  if (!series) {
    if (plan.output_domain==LSX_PCM_AUDIO) {
      uint32_t hz;
      if (pcm_output_resolved) {
        plan.output_rate=pcm_output_signal.rate;
        plan.output_channels=pcm_output_signal.channels;
        plan.output_bits=pcm_output_encoding.bits_per_sample;
        plan.output_encoding=pcm_output_encoding.encoding;
      } else if (!plan.output_bits) {
        plan.output_bits=ofile->encoding.bits_per_sample;
        if (ofile->encoding.encoding) plan.output_encoding=ofile->encoding.encoding;
      }
      spec.output_pcm64_issue=spec.output_is_null?"a null output has no sample format":
          lsx_pcm_f64_writer_issue(handler,plan.output_encoding,plan.output_bits);
      spec.output_wav_header_feasible=lsx_dsd_integer_rate(plan.output_rate,&hz) &&
          (!pcm64_native_wav(handler,plan.output_encoding) ||
           lsx_pcm_f64_wav_static_write_capable(handler,hz,
              plan.output_channels,plan.output_encoding,plan.output_bits)) &&
          pcm_strict_options_supported;
    }
    lsx_dsd_precision_resolve(&spec,&plan);
  }
  if (handler->write_rates && !spec.requested_output_rate &&
      !pcm_output_resolved && active->output_domain==LSX_PCM_AUDIO &&
      !spec.output_is_null && active->output_rate &&
      dsd_write_rate(handler,active->output_rate)!=active->output_rate) {
    sox_rate_t given=active->output_rate;
    spec.requested_output_rate=dsd_write_rate(handler,given);
    lsx_warn("%s can't encode at %gHz; using %gHz",kind,given,
        spec.requested_output_rate);
    /* The planner owns only checked allocations; free the proposed plan
     * before allocating the replacement. Admission occurs after preflight. */
    if (series) dsd_free_sequence(series,segments);
    else lsx_dsd_plan_free(&plan);
    series=NULL;segments=0;active=&plan;
    goto replan;
  }
  /* Segments are compared after a substituted rate applies to all. */
  for (i=0;series && i<segments;i++) {
    if (i && output_method!=sox_multiple &&
        (series[i].output_rate!=series[0].output_rate ||
         series[i].output_channels!=series[0].output_channels ||
         series[i].output_bits!=series[0].output_bits ||
         series[i].output_encoding!=series[0].output_encoding)) {
      lsx_fail("DSD sequence segments need matching output rates and formats; select compatible inputs or separate outputs");
      dsd_free_sequence(series,segments);free(input);free(effect);exit(2);
    }
    if (!series[i].executable && !dsd_plan_only) {
      lsx_fail("DSD routing, segment %lu: %s; no output created",(unsigned long)i,
          series[i].unavailable_reason?series[i].unavailable_reason:"unimplemented DSP");
      dsd_free_sequence(series,segments);free(input);free(effect);exit(2);
    }
  }
  /* An explicit profile cannot be silently ignored by native repacking,
   * DoP, or a conversion that has no matching reconstruction/encoding. */
  for (i=0;i<(series?segments:1);i++) {
    lsx_dsd_plan const *chosen=series?&series[i]:&plan;
    if ((spec.policy.decode_specified &&
         !(chosen->graph_decode_count || chosen->input_decode_count)) ||
        (spec.policy.encode_specified && !chosen->encode_count)) {
      lsx_fail("--decode requires reconstruction; --encode requires DSD encoding. Remove the unused profile option for native repacking or DoP");
      if (series) dsd_free_sequence(series,segments);
      else lsx_dsd_plan_free(&plan);
      free(input);free(effect);exit(2);
    }
  }
  /* Verify format negotiation against the actual selected output handler.
   * A handler adjustment after opening is not an acceptable DSD plan. */
  if (!spec.output_is_null &&
      (has_dsd_input || spec.output_native_capable || has_new_effect)) {
    sox_encodinginfo_t resolved=ofile->encoding;
    unsigned wanted=active->output_channels;
    size_t k;
    sox_bool rate_ok=handler->write_rates==NULL;
    resolved.encoding=active->output_encoding;
    resolved.bits_per_sample=active->output_bits;
    if (handler->write_formats && !sox_format_supports_encoding(
          ofile->filename,ofile->filetype,&resolved)) {
      lsx_fail("DSD output encoding or sample precision is unsupported by %s",kind);
      if (series) dsd_free_sequence(series,segments);
      else lsx_dsd_plan_free(&plan);
      free(input);free(effect);exit(2);
    }
    if (handler->write_rates) for (k=0;handler->write_rates[k];k++)
      if (handler->write_rates[k]==active->output_rate) rate_ok=sox_true;
    /* Codec limits that the writers check only when they start: FLAC's
     * STREAMINFO block holds at most 8 channels and a 20-bit rate (libFLAC
     * before 1.4 accepts at most 655350 Hz), libvorbis encodes at most
     * 255 channels and 200000 Hz, MPEG audio at most 2 channels, and the
     * Opus writer (mapping family 1 above 2 channels) at most 8. */
    {
      unsigned max_channels=0;
      double max_rate=0;
      if (!strcmp(kind,"flac")) {max_channels=8;max_rate=1048575;}
      else if (!strcmp(kind,"vorbis")) {max_channels=255;max_rate=200000;}
      else if (!strcmp(kind,"mp3") || !strcmp(kind,"mp2")) max_channels=2;
      else if (!strcmp(kind,"opus")) max_channels=8;
      if ((max_channels && wanted>max_channels) ||
          (max_rate && active->output_rate>max_rate)) {
        if (max_channels && wanted>max_channels)
          lsx_fail("%s encodes at most %u channels; this decode has %u",
              kind,max_channels,wanted);
        else
          lsx_fail("%s encodes at most %.0f Hz; this decode has %.0f Hz%s",
              kind,max_rate,active->output_rate,
              ofile_signal_options.rate?"":" (give -r)");
        if (series) dsd_free_sequence(series,segments);
        else lsx_dsd_plan_free(&plan);
        free(input);free(effect);exit(2);
      }
    }
    if (!rate_ok || ((handler->flags & SOX_FILE_CHANS) &&
        !((wanted==1 && (handler->flags & SOX_FILE_MONO)) ||
          (wanted==2 && (handler->flags & SOX_FILE_STEREO)) ||
          (wanted==4 && (handler->flags & SOX_FILE_QUAD))))) {
      lsx_fail("DSD output cannot use the requested rate or channel count");
      if (series) dsd_free_sequence(series,segments);
      else lsx_dsd_plan_free(&plan);
      free(input);free(effect);exit(2);
    }
  }
  /* Reuse P04's established layout contract.  This call only constructs
   * metadata and does not open a file or start an effect.  Its temporary
   * WAV permutation is recomputed by the actual output open path. */
  {
    sox_signalinfo_t saved_signal=ofile->signal;
    sox_encodinginfo_t saved_encoding=ofile->encoding;
    sox_dsd_layout_t *layout;
    ofile->signal.channels=active->output_channels;
    ofile->signal.rate=active->output_rate;
    ofile->encoding.encoding=active->output_encoding;
    ofile->encoding.bits_per_sample=active->output_bits;
    layout=dsd_plan_output(ofile->filename,ofile->filetype);
    sox_dsd_layout_free(layout);
    free(dsd_output_permutation);
    dsd_output_permutation=NULL;
    dsd_output_permutation_count=0;
    ofile->signal=saved_signal;
    ofile->encoding=saved_encoding;
  }

  /* The plan is published before starting any DSP or opening the audio header.
   * Sequence reporting contains all independently validated segments. */
  if (dsd_plan_only) {
    /* Planning never opens audio, but publishing its JSON is still a file
     * write: apply the same input/overwrite policy as execution reports. */
    dsd_report_validate_destination();
    if (dsd_report_path && strcmp(dsd_report_path,"-")) {
      /* The plan writes JSON too. Admit its FIFO without waiting for a
       * reader, and keep the admitted descriptor until publication. */
      if (dsd_report_preflight_writable()!=SOX_SUCCESS) exit(2);
      report=dsd_report_retained_stream ? dsd_report_retained_stream :
          lsx_fopen(dsd_report_path,"w");
      if (!report) {lsx_fail("cannot open --report destination");exit(2);}
    } else report=stdout;
    if (series) {
      fputs("{\n  \"schema\": \"sox.dsd.sequence.v1\",\n  \"segments\": [\n",report);
      for (i=0;i<segments;i++) {
        lsx_dsd_plan_spec part=spec;
        part.inputs=&input[i];part.input_count=1;
        lsx_dsd_plan_json(report,&part,&series[i]);
        fputs(i+1<segments?",\n":"\n",report);
      }
      fputs("  ]\n}\n",report);
    } else lsx_dsd_plan_json(report,&spec,active);
    /* Ordinary --plan preserves the legacy nonfatal stdout-write route.
     * Only opted-in binary64/report commands promise a published artifact. */
    if (report==stdout &&
        (precision_requested==LSX_PRECISION_64 || dsd_report_path) &&
        (ferror(report) || fflush(report))) {
      lsx_fail("cannot write --plan JSON to stdout");exit(2);
    }
    if (report!=stdout) {
      /* fclose transfers ownership from preflight before atexit cleanup. */
      if (report==dsd_report_retained_stream) dsd_report_retained_stream=NULL;
      if (fclose(report)) {lsx_fail("cannot write --report");exit(2);}
    }
  }
  if (dsd_plan_only) {
    if (series) dsd_free_sequence(series,segments);
    else lsx_dsd_plan_free(&plan);
    free(input);free(effect);
    success=1;exit(0);
  }
  /* Plans rejected before output have no runtime owner. Retain their
   * owned annotations in the report until cleanup publishes the refusal. */
  if (dsd_report_active && !dsd_plan_only &&
      (active->precision_refused || !active->executable)) {
    dsd_report_refused=precision_requested==LSX_PRECISION_64;
    dsd_report_plan=*active;
    memset(active,0,sizeof(*active));
    active=&dsd_report_plan;
  }
  if (active->precision_refused) {
    lsx_fail("--precision 64 unavailable: %s; no output created",
        active->precision_reason?active->precision_reason:"native binary64 runner unavailable");
    if (series) dsd_free_sequence(series,segments);
    else lsx_dsd_plan_free(&plan);
    free(input);free(effect);exit(2);
  }
  if (!active->executable) {
    lsx_fail("DSD conversion unavailable: %s; inspect with --plan (no output created)",
        active->unavailable_reason?active->unavailable_reason:"DSP is not yet implemented");
    if (series) dsd_free_sequence(series,segments);
    else lsx_dsd_plan_free(&plan);
    free(input);free(effect);exit(2);
  }
  if (has_dsd_input || active->output_domain==LSX_DOP_TRANSPORT || active->encode_count) {
    if (active->output_domain==LSX_PCM_AUDIO &&
        !ofile_encoding_options.encoding && !ofile_encoding_options.bits_per_sample &&
        active->output_bits && active->output_bits!=24 && !spec.output_is_null)
      lsx_warn("P05: signed 24-bit unavailable; selecting %u-bit PCM encoding %u",
          active->output_bits,(unsigned)active->output_encoding);
    ofile->signal.rate=active->output_rate;
    ofile->signal.channels=active->output_channels;
    if (active->output_bits) ofile->encoding.bits_per_sample=active->output_bits;
    ofile->encoding.encoding=active->output_encoding;
  }
  /* The SDM1024 retest status is visible even without a report. With an
   * active report, publication records and emits the same warning once. */
  if (!dsd_report_active && active->encoder_id &&
      !strcmp(active->encoder_id,"encode.sdm1024.v1.dsd1024"))
    lsx_warn("encoder %s: stability not yet retested with the 1.1.2 front end",
        active->encoder_id);
  /* Transfer the executable plan, not a second independently guessed graph.
   * Keep the source format's native signal/encoding untouched. */
  if (precision_requested==LSX_PRECISION_64 &&
      active->precision_runner_available &&
      active->precision_route &&
      (!strcmp(active->precision_route,"native-binary64-pcm") ||
       !strcmp(active->precision_route,"native-binary64-encode") ||
       !strcmp(active->precision_route,"native-binary64-graph") ||
       !strcmp(active->precision_route,"native-binary64-transcode"))) {
    dsd_native_pcm_active=sox_true;
    lsx_dsd_stage_allow();
    dsd_runtime_plan=*active;
    memset(active,0,sizeof(*active));
    dsd_runtime_active=sox_true;
    ofile->signal.rate=dsd_runtime_plan.output_rate;
    ofile->signal.channels=dsd_runtime_plan.output_channels;
    ofile->encoding.encoding=dsd_runtime_plan.output_encoding;
    ofile->encoding.bits_per_sample=dsd_runtime_plan.output_bits;
    /* This was already resolved with the actual WAV handler's byte order.
     * The native bridge must not lose -B/-L/-x on its way to the serializer. */
    if (pcm_output_resolved)
      ofile->encoding.reverse_bytes=pcm_output_encoding.reverse_bytes;
    if (dsd_runtime_plan.precision_graph) {
      dsd_place_boundaries(&spec);
      dsd_decoded_combiner();
    }
  } else if (dsd_policy.mode!=LSX_DSD_MODE_NATIVE) {
    size_t j;
    dsd_runtime_plan=*active;
    memset(active,0,sizeof(*active));
    dsd_runtime_active=sox_true;
    dsd_place_boundaries(&spec);
    for (j=0;j<input_count;j++) {
      lsx_dsd_plan_input const *in;
      size_t index=spec.combine==LSX_DSD_COMBINE_SEQUENCE && input_count>1?
          current_input:j;
      if (spec.combine==LSX_DSD_COMBINE_SEQUENCE && input_count>1 && j!=current_input)
        continue;
      in=&dsd_runtime_plan.inputs[spec.combine==LSX_DSD_COMBINE_SEQUENCE &&
          input_count>1?0:index];
      files[j]->dsd_target_hz=in->decoder_before_combiner?
          (uint32_t)in->effective_rate:0;
      files[j]->dsd_profile=spec.policy.decode;
      files[j]->dsd_level=spec.policy.level;
      files[j]->dsd_bandwidth=spec.policy.bandwidth;
      files[j]->dsd_clip=spec.policy.clip;
      if (dsd_consume_leading && in->decoder_before_combiner) {
        files[j]->dsd_profile=effect[0].dsd.profile_specified?
            effect[0].dsd.profile:spec.policy.decode;
        files[j]->dsd_level=effect[0].dsd.level_specified?
            effect[0].dsd.level:spec.policy.level;
      }
    }
    dsd_decoded_combiner();
    if (dsd_runtime_plan.input_decode_count || dsd_runtime_plan.graph_decode_count ||
        dsd_runtime_plan.encode_count)
      ofile->signal.length=SOX_UNKNOWN_LEN;
  }
  /* Retain authoritative preflight facts without enabling graph routing
   * for the explicit NATIVE mode. */
  if (dsd_report_path && !dsd_plan_only &&
      dsd_policy.mode==LSX_DSD_MODE_NATIVE) {
    dsd_report_plan=*active;
    memset(active,0,sizeof(*active));
  }
  if (series) dsd_free_sequence(series,segments);
  else lsx_dsd_plan_free(&plan);
  free(input);free(effect);
}


/* P14: source statistics are collected at the actual native reader boundary,
 * before volume, the P08 adapter, graph FIR or any mastering bandwidth loss.
 * The hot path is an empty branch when reporting was not selected. */
static int dsd_observe_input(file_t *f,const sox_sample_t *bits,size_t samples)
{
  uint32_t hz;
  if (!dsd_report_active || f->ft->encoding.encoding!=SOX_ENCODING_DSD)
    return 1;
  if (!lsx_dsd_integer_rate(f->ft->signal.rate,&hz) ||
      (samples % f->ft->signal.channels)) return 0;
  if (!f->dsd_source_stats) {
    f->dsd_source_stats=lsx_dsd_stats_create(f->ft->signal.channels,hz,0);
    if (!f->dsd_source_stats) return 0;
  }
  return lsx_dsd_stats_feed(f->dsd_source_stats,bits,
      samples/f->ft->signal.channels);
}

/* Resolve direct stdout and /dev/stdout-style aliases by name and by stream
 * identity. The audio and JSON must never share the same output byte stream.
 * The names come first: on macOS, stat() of /dev/stdout or /dev/fd/1 does
 * not report the identity of a pipe or socket on standard output. */
static int dsd_path_is_stdout(const char *path)
{
  struct stat stream,path_stat;
  char fd_path[32];
  if (!path) return 0;
  if (!strcmp(path,"-") || !strcmp(path,"/dev/stdout")) return 1;
  sprintf(fd_path,"/dev/fd/%d",fileno(stdout));
  if (!strcmp(path,fd_path)) return 1;
  return !fstat(fileno(stdout),&stream) && !lsx_stat(path,&path_stat) &&
      stream.st_dev==path_stat.st_dev && stream.st_ino==path_stat.st_ino;
}

static sox_bool dsd_report_stdin_shares_stdout(void)
{
  struct stat in,out;
  return !fstat(fileno(stdin),&in) && !fstat(fileno(stdout),&out) &&
      in.st_dev==out.st_dev && in.st_ino==out.st_ino;
}

/* Destination validation is shared by P05 plan-only JSON and P14 execution
 * JSON.  It deliberately does not activate a runtime observer or open files. */
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
static sox_bool dsd_report_missing_paths_alias(const char *,const char *);
#endif
static void dsd_report_validate_destination(void)
{
  struct stat target,source;
  size_t i;
  if (!dsd_report_path) return;
  /* Input-position '-' and -p borrow descriptor 0, which may name a
   * regular report pathname even when stdout is wholly independent. */
  for (i=0;i<input_count;i++)
    if (files[i]->filename && !strcmp(files[i]->filename,"-") &&
        dsd_report_stdin_alias(dsd_report_path)) {
      lsx_fail("--report cannot overwrite an input carrier");
      dsd_report_active=sox_false;
      exit(2);
    }
  if (dsd_path_is_stdout(dsd_report_path) &&
      dsd_report_stdout_cli_conflict) {
    lsx_fail("--report conflicts with another stdout operand; select a separate file");
    dsd_report_active=sox_false;
    exit(2);
  }
  if (dsd_path_is_stdout(dsd_report_path) &&
      (!ofile->filename || dsd_path_is_stdout(ofile->filename) ||
       (ofile->ft && dsd_path_is_stdout(ofile->ft->filename)))) {
    lsx_fail("--report conflicts with audio on stdout; select a separate file");
    /* Cleanup must not turn a refused audio stream into a JSON stream. */
    dsd_report_active=sox_false;
    exit(2);
  }
  /* A parsed input '-' (also supplied by -p) reads descriptor 0.  If it
   * names the same underlying carrier as descriptor 1, a stdout report
   * would overwrite input bytes. This backstop also covers early-scan gaps. */
  if (dsd_path_is_stdout(dsd_report_path))
    for (i=0;i<input_count;i++)
      if (files[i]->filename &&
          ((!strcmp(files[i]->filename,"-") &&
            dsd_report_stdin_shares_stdout()) ||
           (strcmp(files[i]->filename,"-") &&
            dsd_path_is_stdout(files[i]->filename)))) {
        lsx_fail("--report conflicts with an input on stdout; select a separate file");
        dsd_report_active=sox_false;
        exit(2);
      }
  if (output_method==sox_multiple && ofile->filename &&
      dsd_report_multiple_output_alias(dsd_report_path,ofile->filename)) {
    lsx_fail("--report conflicts with a numbered audio output");
    dsd_report_active=sox_false;
    exit(2);
  }
  if (!strcmp(dsd_report_path,"-")) {
    if (dsd_report_cli_carrier_conflict) {
      lsx_fail("--report conflicts with a file or stream operand; select a separate destination");
      dsd_report_active=sox_false;
      exit(2);
    }
    return; /* JSON to stdout. */
  }
  for (i=0;i<input_count;i++)
    if (files[i]->filename && !strcmp(dsd_report_path,files[i]->filename)) {
      lsx_fail("--report cannot overwrite an input carrier");exit(2);
    }
  if (ofile->filename && !strcmp(dsd_report_path,ofile->filename)) {
    lsx_fail("--report cannot replace the audio output");exit(2);
  }
  if (!lsx_stat(dsd_report_path,&target)) {
    for (i=0;i<input_count;i++)
      if (((files[i]->ft && files[i]->ft->filename &&
            !lsx_stat(files[i]->ft->filename,&source)) ||
           (files[i]->filename && !lsx_stat(files[i]->filename,&source))) &&
          source.st_dev==target.st_dev && source.st_ino==target.st_ino) {
        lsx_fail("--report cannot overwrite an input carrier");exit(2);
      }
    if (ofile->filename && !lsx_stat(ofile->filename,&source) &&
        source.st_dev==target.st_dev && source.st_ino==target.st_ino) {
      lsx_fail("--report cannot overwrite the audio output");exit(2);
    }
    if (!overwrite_permitted(dsd_report_path)) {
      lsx_fail("--report overwrite refused");exit(2);
    }
  }
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
  /* No inode exists yet. Resolve dangling links and parent directories to
   * reject an alias before the plan or failure cleanup can create audio. */
  if (ofile->filename && dsd_report_missing_paths_alias(
          dsd_report_path,ofile->filename)) {
    lsx_fail("--report cannot replace the audio output (aliased destination)");exit(2);
  }
  for (i=0;i<input_count;i++)
    if (files[i]->filename && dsd_report_missing_paths_alias(
            dsd_report_path,files[i]->filename)) {
      lsx_fail("--report cannot overwrite an input carrier");exit(2);
    }
#endif
  /* Preserve the established input/output alias diagnostics above. The
   * remaining read-only scan covers option and effect carriers. */
  if (dsd_report_cli_carrier_conflict) {
    lsx_fail("--report conflicts with a file or stream operand; select a separate destination");
    dsd_report_active=sox_false;
    exit(2);
  }
}

#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
/* Follow dangling report symlinks without ever creating/truncating the
 * requested destination. A plain sibling probe of the symlink itself tests
 * the wrong directory when its target is elsewhere. */
static char *dsd_report_missing_target(const char *name)
{
  char *path=lsx_strdup(name);
  unsigned depth;
  for (depth=0;depth<40;depth++) {
    struct stat st;
    char *target, *next, *slash;
    size_t size, length;
    ssize_t got;
    if (lstat(path,&st)) {
      if (errno==ENOENT) return path;
      free(path);return NULL;
    }
    if (!S_ISLNK(st.st_mode)) {free(path);errno=EEXIST;return NULL;}
    size=st.st_size>0 ? (size_t)st.st_size+1 : 256;
    for (;;) {
      if (size>1024*1024) {free(path);errno=ENAMETOOLONG;return NULL;}
      target=lsx_malloc(size+1);
      got=readlink(path,target,size);
      if (got<0) {int saved=errno;free(target);free(path);errno=saved;return NULL;}
      if ((size_t)got<size) break;
      free(target);size*=2;
    }
    target[got]=0;
    slash=strrchr(path,'/');
    length=target[0]=='/' || !slash ? 0 : (size_t)(slash-path)+1;
    next=lsx_malloc(length+(size_t)got+1);
    if (length) memcpy(next,path,length);
    memcpy(next+length,target,(size_t)got+1);
    free(target);free(path);path=next;
  }
  free(path);errno=ELOOP;return NULL;
}

/* For an absent file, resolve symlinks at the leaf and in its existing
 * parent. The basename is kept intact; neither destination is opened. */
static char *dsd_report_normalized_missing(const char *name)
{
  char *missing=dsd_report_missing_target(name), *parent, *slash, *dir, *full;
  const char *base;
  size_t size;
  if (!missing) return NULL;
  slash=strrchr(missing,'/');
  if (slash) {
    parent=lsx_strdup(missing);
    parent[slash==missing?1:(size_t)(slash-missing)]=0;
    base=slash+1;
  } else {
    parent=lsx_strdup(".");
    base=missing;
  }
  dir=realpath(parent,NULL);
  free(parent);
  if (!dir) {free(missing);return NULL;}
  size=strlen(dir)+strlen(base)+2;
  full=lsx_malloc(size);
  snprintf(full,size,"%s/%s",dir,base);
  free(dir);free(missing);
  return full;
}

static sox_bool dsd_report_missing_paths_alias(const char *report,
    const char *other)
{
  struct stat st;
  char *a, *b;
  sox_bool alias;
  if (!report || !other || !strcmp(other,"-")) return sox_false;
  if (!lsx_stat(report,&st) || errno!=ENOENT ||
      !lsx_stat(other,&st) || errno!=ENOENT) return sox_false;
  a=dsd_report_normalized_missing(report);
  b=dsd_report_normalized_missing(other);
  alias=a && b && !strcmp(a,b);
  free(a);free(b);
  return alias;
}

static int dsd_report_probe_parent(const char *name)
{
  char *missing=dsd_report_missing_target(name);
  char *probe, *slash;
  size_t size;
  int fd;
  if (!missing) {
    lsx_fail("--report destination cannot be resolved: %s",strerror(errno));
    return SOX_EOF;
  }
  /* mkstemp exercises the target directory's creation permissions, not the
   * symlink's containing directory, without modifying either target. */
  size=strlen(missing)+40;
  probe=lsx_malloc(size);
  strcpy(probe,missing);
  slash=strrchr(probe,'/');
  if (slash) strcpy(slash+1,".sox-report-XXXXXX");
  else strcpy(probe,".sox-report-XXXXXX");
  fd=mkstemp(probe);
  if (fd<0) {
    lsx_fail("--report parent directory cannot create report: %s",strerror(errno));
    free(probe);free(missing);return SOX_EOF;
  }
  close(fd);unlink(probe);free(probe);free(missing);
  return SOX_SUCCESS;
}
#endif

/* Failure publication can run inside atexit cleanup. Keep this admission
 * nonfatal so a refused FIFO cannot recursively exit or block in cleanup. */
static int dsd_report_preflight_writable(void)
{
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
  struct stat st;
  int fd;
  if (!dsd_report_path || !strcmp(dsd_report_path,"-")) return SOX_SUCCESS;
  if (!stat(dsd_report_path,&st)) {
    /* /dev/stdout into a pipe, writable FIFOs and character devices can
     * carry JSON. Restrict regular files by permissions, and prove that the
     * real destination accepts a nontruncating write descriptor. */
    if (!(S_ISREG(st.st_mode) || S_ISFIFO(st.st_mode) || S_ISCHR(st.st_mode)) ||
        (S_ISREG(st.st_mode) && !(st.st_mode & 0222))) {
      lsx_fail("--report destination cannot be written");return SOX_EOF;
    }
    fd=open(dsd_report_path,O_WRONLY|O_NONBLOCK);
    if (fd<0) {
      lsx_fail("--report destination cannot be opened for writing: %s",strerror(errno));
      /* An unread FIFO fails ENXIO here, including during early-error
       * publication. Never fall back to a blocking fopen on failure. */
      return SOX_EOF;
    }
    if (S_ISFIFO(st.st_mode) || S_ISCHR(st.st_mode)) {
      int flags=fcntl(fd,F_GETFL);
      if (flags<0 || fcntl(fd,F_SETFL,flags & ~O_NONBLOCK)<0 ||
          !(dsd_report_retained_stream=fdopen(fd,"w"))) {
        int saved=errno;
        close(fd);
        lsx_fail("--report destination cannot retain writer: %s",strerror(saved));
        return SOX_EOF;
      }
    } else close(fd);
    return SOX_SUCCESS;
  }
  if (errno!=ENOENT) {
    lsx_fail("--report destination cannot be inspected: %s",strerror(errno));
    return SOX_EOF;
  }
  return dsd_report_probe_parent(dsd_report_path);
#endif
  return SOX_SUCCESS;
}

static void dsd_report_preflight_destination(void)
{
  if (!dsd_report_path) return;
  if (!dsd_report_destination_checked) {
    dsd_report_validate_destination();
    if (!dsd_plan_only && dsd_report_preflight_writable()!=SOX_SUCCESS) {
      /* A normal precommit refusal must not publish through cleanup. */
      dsd_report_active=sox_false;
      exit(2);
    }
    dsd_report_destination_checked=sox_true;
  }
  if (!dsd_report_active) {
    dsd_report_ctx=lsx_dsd_report_create();
    if (!dsd_report_ctx) {lsx_fail("cannot allocate --report context");exit(2);}
    lsx_dsd_report_enable(dsd_report_ctx);
    dsd_report_active=sox_true;
    dsd_report_previous_message_handler=sox_get_globals()->output_message_handler;
    sox_get_globals()->output_message_handler=dsd_report_message;
  }
}

/* Capture even early parser errors, using exactly the option spellings and
 * argument consumption of lsx_getopt. SOX_OPTS is scanned first, as in the
 * actual parser; the command line can override its report and precision.
 * This is read-only discovery, never a substitute for validation. */
static void dsd_report_prepare_cli_errors(int argc, char **argv)
{
  char *path=NULL, *effects=NULL, *env_copy=NULL, **env_argv=NULL;
  char const *env_opts=getenv(SOX_OPTS);
  sox_bool strict64=sox_false, plan_only=sox_false;
  int env_argc=0;

  if (env_opts && *env_opts) {
    env_copy=lsx_malloc(strlen(argv[0])+strlen(env_opts)+2);
    strcpy(env_copy,argv[0]);strcat(env_copy," ");strcat(env_copy,env_opts);
    env_argv=strtoargv(env_copy,&env_argc);
    dsd_report_discover_options(env_argc,env_argv,&strict64,&path,&plan_only,&effects);
  }
  dsd_report_discover_options(argc,argv,&strict64,&path,&plan_only,&effects);
  if (path && *path) {
    dsd_report_stdout_cli_conflict=dsd_path_is_stdout(path) &&
        (dsd_report_cli_audio_on_stdout(argc,argv,path,effects) ||
         (env_argv && dsd_report_cli_audio_on_stdout(env_argc,env_argv,path,effects)));
    dsd_report_cli_carrier_conflict=dsd_report_stdout_cli_conflict ||
        dsd_report_cli_path_conflict(argc,argv,path,effects) ||
        (env_argv && dsd_report_cli_path_conflict(env_argc,env_argv,path,effects)) ||
        (effects && dsd_report_effects_file_conflict(effects,path));
  }
  if (!strict64 || !path || !*path || plan_only ||
      dsd_report_cli_carrier_conflict)
    goto done;
  if (dsd_report_effects_unverified) {
    /* There can be no early report until the real effects reader checks
     * a nonseekable stream. Keep its destination for early-success exits. */
    free(dsd_report_path);
    dsd_report_path=lsx_strdup(path);
    goto done;
  }

  free(dsd_report_path);
  dsd_report_path=lsx_strdup(path);
  dsd_report_ctx=lsx_dsd_report_create();
  if (!dsd_report_ctx) goto done;
  lsx_dsd_report_enable(dsd_report_ctx);
  dsd_report_active=sox_true;
  dsd_report_previous_message_handler=sox_get_globals()->output_message_handler;
  sox_get_globals()->output_message_handler=dsd_report_message;
done:
  free(path);free(effects);free(env_argv);free(env_copy);
}

/* In an ordinary command the output is opened only after P05 planning.
 * Relative spellings such as ./out.dsf and out.dsf can name the same
 * not-yet-existing file. Compare their identities as soon as the audio
 * writer has created the destination, before processing a single sample.
 * Failure uses normal cleanup, which removes the uncompleted output. */
static void dsd_report_check_open_output_alias(void)
{
  struct stat audio,report;
  if (!dsd_report_path || !strcmp(dsd_report_path,"-") ||
      !ofile->ft || !ofile->ft->filename) return;
  if (!lsx_stat(ofile->ft->filename,&audio) &&
      !lsx_stat(dsd_report_path,&report) &&
      audio.st_dev==report.st_dev && audio.st_ino==report.st_ino) {
    lsx_fail("--report cannot replace the audio output (aliased destination)");
    /* No report may be written during failure cleanup to the same open
     * stream. Cleanup still destroys the observer and unlinks partial audio. */
    dsd_report_active=sox_false;
    exit(2);
  }
}

static int dsd_report_publish(char const *status)
{
  FILE *out;
  size_t i;
  const lsx_dsd_stats **stats;
  sox_dsd_stream_info_t *infos;
  const sox_dsd_layout_t **layouts;
  const sox_format_t **source_formats;
  uint64_t writer_clips=dsd_output_clip_total;
  int ok;
  if (!dsd_report_active || dsd_report_published) return SOX_SUCCESS;
  /* Effects chains are not parsed at the early file-option preflight.
   * Recheck generated names immediately before report publication, including
   * failure/atexit publication after the native runner refuses newfile. */
  if (output_method==sox_multiple && ofile && ofile->filename &&
      dsd_report_multiple_output_alias(dsd_report_path,ofile->filename)) {
    lsx_fail("--report conflicts with a numbered audio output");
    return SOX_EOF;
  }
  /* An early error must not write through an effects operand that has not
   * been read yet. A pipe cannot be safely consumed by the CLI preflight. */
  if (dsd_report_effects_unverified) return SOX_EOF;
  stats=calloc(input_count?input_count:1,sizeof(*stats));
  infos=calloc(input_count?input_count:1,sizeof(*infos));
  layouts=calloc(input_count?input_count:1,sizeof(*layouts));
  source_formats=calloc(input_count?input_count:1,sizeof(*source_formats));
  if (!stats || !infos || !layouts || !source_formats) {
    free(stats);free(infos);free(layouts);free(source_formats);return SOX_EOF;
  }
  for (i=0;i<input_count;i++) {
    stats[i]=files[i]->dsd_source_stats;
    source_formats[i]=files[i]->ft;
    infos[i].version=1;infos[i].size=sizeof(*infos);
    if (!files[i]->ft ||
        sox_dsd_get_stream_info(files[i]->ft,&infos[i])!=SOX_DSD_OK)
      memset(&infos[i],0,sizeof(*infos));
    /* Strict64 FLAC metadata comes from the admitted built-in reader's
     * STREAMINFO, not the DSD-layout bridge or inferred output length. */
    if (precision_requested == LSX_PRECISION_64 && files[i]->ft) {
      lsx_pcm_f64_flac_facts flac_facts;
      if (lsx_pcm_f64_flac_query(files[i]->ft,&flac_facts)==PCM_F64_OK) {
        infos[i].length_known=flac_facts.stream.length_known;
        infos[i].frames=flac_facts.stream.total_frames;
      }
    }
    if (files[i]->ft) {
      sox_dsd_layout_t *copy=NULL;
      if (sox_dsd_get_layout(files[i]->ft,&copy)==SOX_DSD_OK)
        layouts[i]=copy;
    }
  }
  if (file_count && ofile->ft) writer_clips=ofile->ft->clips;
  /* Aborted option parsing has not classified input/output yet. Never
   * publish JSON into any successfully parsed audio pathname or its inode. */
  if (!dsd_report_destination_checked && dsd_report_path &&
      strcmp(dsd_report_path,"-")) {
    struct stat report_stat, audio_stat;
    for (i=0;i<file_count;i++)
      if (files[i]->filename &&
          (!strcmp(dsd_report_path,files[i]->filename) ||
           (!lsx_stat(dsd_report_path,&report_stat) &&
            !lsx_stat(files[i]->filename,&audio_stat) &&
            report_stat.st_dev==audio_stat.st_dev &&
            report_stat.st_ino==audio_stat.st_ino))) {
        free(stats);free(infos);free(layouts);free(source_formats);
        return SOX_EOF;
      }
  }
  /* Early option errors reach this path from atexit, before normal
   * destination preflight. Admit their report using the same nonblocking
   * FIFO check, with an error return rather than a recursive exit. */
  if (!dsd_report_destination_checked && dsd_report_path &&
      strcmp(dsd_report_path,"-") &&
      dsd_report_preflight_writable()!=SOX_SUCCESS) {
    for(i=0;i<input_count;i++)sox_dsd_layout_free((sox_dsd_layout_t *)layouts[i]);
    free(stats);free(infos);free(layouts);free(source_formats);
    return SOX_EOF;
  }
  out=dsd_report_retained_stream ? dsd_report_retained_stream :
      !strcmp(dsd_report_path,"-")?stdout:lsx_fopen(dsd_report_path,"w");
  if (!out) {
    lsx_fail("cannot open --report destination: %s",strerror(errno));
    ok=SOX_EOF;
  } else {
    /* AM5: the high-rate encoders remain available, but old-front-end
     * stability data do not qualify the 1.1.2 front end. The report warning
     * is a factual evidence status, not an encoder failure or DSP mutation.
     * Keep the D13-pinned reporter/source files unchanged. */
    {
      const lsx_dsd_plan *rp=dsd_runtime_active?&dsd_runtime_plan:
          dsd_report_plan.output_channels?&dsd_report_plan:NULL;
      if (rp && rp->encoder_id && rp->native_output_hz>=11289600 &&
          (!strcmp(rp->encoder_id,"encode.mastering.v1.dsd256") ||
           !strcmp(rp->encoder_id,"encode.mastering.v2.dsd512") ||
           !strcmp(rp->encoder_id,"encode.mastering.v2.dsd1024") ||
           !strcmp(rp->encoder_id,"encode.sdm1024.v1.dsd1024")))
        lsx_warn("encoder %s: stability not yet retested with the 1.1.2 front end",
            rp->encoder_id);
    }
#ifndef _WIN32
    /* Early option errors publish before the ordinary post-input-open
     * SIGPIPE policy takes effect. Suppress a disconnected report reader
     * here, not before popen() can spawn an ordinary |command input: that
     * producer must inherit SIGPIPE's normal disposition. */
    setsig(SIGPIPE, SIG_IGN);
#endif
    lsx_dsd_report_json(out,dsd_report_ctx,
        dsd_runtime_active?&dsd_runtime_plan:
        dsd_report_plan.output_channels?&dsd_report_plan:NULL,stats,input_count,
        infos,layouts,source_formats,output_samples,writer_clips,
        dsd_adapter_clips_total,mixing_clips,status,VERSION);
    ok=ferror(out)?SOX_EOF:SOX_SUCCESS;
    if (out==stdout) {
      if (fflush(out)) ok=SOX_EOF;
    } else {
      if (dsd_report_retained_stream==out) dsd_report_retained_stream=NULL;
      if (fclose(out)) ok=SOX_EOF;
    }
    if (ok!=SOX_SUCCESS)
      lsx_fail("failed to write --report destination");
  }
  for(i=0;i<input_count;i++)sox_dsd_layout_free((sox_dsd_layout_t *)layouts[i]);
  free(stats);free(infos);free(layouts);free(source_formats);
  if (ok==SOX_SUCCESS)dsd_report_published=sox_true;
  return ok;
}

/* Informational handlers write to stdout before their early-success exit.
 * Reject an overlapping report destination before either writer touches it.
 * Disabling publication also protects the same carrier during atexit. */
static void dsd_report_check_information_stdout(void)
{
  if (dsd_report_path && dsd_path_is_stdout(dsd_report_path)) {
    dsd_report_active=sox_false;
    lsx_fail("--report conflicts with informational output on stdout; select a separate destination");
    exit(2);
  }
}

/* Success exits during argument parsing otherwise publish only from atexit,
 * where a failed report cannot change exit(0). Keep the same early-failure
 * report status as cleanup, but propagate its publication result. */
static void dsd_report_early_success_exit(void)
{
  if (dsd_report_effects_unverified && dsd_report_path) {
    lsx_fail("--report effects stream cannot be inspected before early exit");
    exit(2);
  }
  if (dsd_report_cli_carrier_conflict) {
    lsx_fail("--report conflicts with a file or stream operand; select a separate destination");
    exit(2);
  }
  if (dsd_report_active && dsd_report_publish("failed")!=SOX_SUCCESS) {
    dsd_report_active=sox_false; /* Do not retry a failed FIFO writer. */
    lsx_fail("--report publication failed");
    exit(2);
  }
  exit(0);
}

/* The native binary64 runners share one worker team per job, the caller
 * included: their work divides into more tasks than there are channels.
 * NULL: serial, with the same output.
 * Called once the job has all its own memory, except for what it claims as it
 * goes: frames of channels samples of width bytes in the spool, and frames of
 * the output in the same terms (0 frames: unknown). */
static lsx_dsd_team *dsd_native_team(unsigned channels,FILE *spool,uint64_t spool_frames,
    size_t width,uint64_t frames,double bytes_per_sample)
{
  const double limit=4e18,spooled=(double)spool_frames*channels*width,
      written=(double)frames*channels*bytes_per_sample+channels*16384.+1048576.;
  lsx_dsd_memory_optional(channels,spool,spool_frames && spooled<limit?(uint64_t)spooled:UINT64_MAX,
      ofile->filename,frames && written<limit?(uint64_t)written:UINT64_MAX);
  return lsx_dsd_team_create(lsx_dsd_team_threads());
}
static void dsd_native_team_report(const char *kind,const lsx_dsd_team *team,int active)
{
  lsx_dsd_memory_mark();
  if (sox_globals.use_threads)
    lsx_report("native %s: %u thread(s)",kind,active?lsx_dsd_team_size(team):1);
}

/* The native decoder reads packed decisions unless SOX_DSD_PACKED_INPUT=0:
 * no expansion to one 32-bit word per decision, same output. */
static int native_packed_input(void)
{
  const char *v=getenv("SOX_DSD_PACKED_INPUT");
  return !v || strcmp(v,"0");
}

/* A failed job's report does not depend on buffering, and so not on the thread
 * count: the source statistics are those of the native frames before the
 * failure, read again. */
static void dsd_source_report_at(file_t *f,uint64_t frames)
{
  const unsigned channels=f->ft->signal.channels;
  sox_sample_t block[4096];
  const size_t most=channels?sizeof(block)/sizeof(*block)/channels:0;
  lsx_dsd_stats *reached=f->dsd_source_stats;
  if (!dsd_report_active || !reached || !most || sox_seek(f->ft,0,SOX_SEEK_SET)!=SOX_SUCCESS) return;
  f->dsd_source_stats=NULL;
  if (!dsd_observe_input(f,block,0)) frames=1;  /* no frame at all is a record too */
  else while (frames) {
    const size_t want=(size_t)min(frames,(uint64_t)most)*channels,got=sox_read(f->ft,block,want);
    if (got!=want || !dsd_observe_input(f,block,got)) break;
    frames-=got/channels;
  }
  if (!frames) lsx_dsd_stats_destroy(reached);
  else {
    lsx_dsd_stats_destroy(f->dsd_source_stats);f->dsd_source_stats=reached;
  }
}
/* The same after the effects graph ended before its source, over the inputs
 * that the combiner put after each other. */
static void dsd_graph_source_report(void)
{
  uint64_t left;
  size_t i;
  if (!lsx_dsd_graph_stopped(&left) || !is_serial(combine_method)) return;
  for (i=0;i<input_count;++i) {
    const sox_signalinfo_t *signal=&files[i]->ft->signal;
    const uint64_t length=signal->length==SOX_UNSPEC || signal->length==SOX_UNKNOWN_LEN ||
        !signal->channels?UINT64_MAX:signal->length/signal->channels;
    if (left<length) dsd_source_report_at(files[i],left);
    left-=min(left,length);
  }
}
/* The job failed downstream of the decoder, at its PCM frame pcm. */
static void dsd_decode_failed_at(file_t *f,lsx_dsd_f64_decode *d,uint64_t pcm)
{
  dsd_source_report_at(f,lsx_dsd_f64_decode_report_at(d,pcm));
}
/* The encoder's source frames before its failure, as PCM frames of d. */
static void dsd_encode_failed(file_t *f,lsx_dsd_f64_decode *d,const lsx_dsd_f64_encoder *e)
{
  uint64_t pcm;
  if (e->error && d->api && lsx_dsd_count_convert(e->source_frames,e->source_hz,d->options.output_hz,&pcm))
    dsd_decode_failed_at(f,d,pcm);
}

/* Phase 05A bridge: one input, an ordered finite PCM64 stream and one native
 * WAV sink. Preflight has proved the fixed graph shape and selected the
 * private runner; no legacy int32 effects-chain object is constructed. */
static int dsd_run_native_pcm(void)
{
  sox_format_t *source=files[0]->ft;
  lsx_pcm_f64_wav_facts wav_facts;
  lsx_pcm_f64_flac_facts flac_facts;
  pcm_f64_format input_format;
  lsx_dsd_f64_stream engine={0};
  lsx_dsd_f64_decode decoder={0};
  lsx_dsd_plan const *plan=&dsd_runtime_plan;
  sox_dsd_layout_t *layout=NULL;
  double *input=NULL,*output=NULL,*factors=NULL;
  sox_sample_t *native=NULL;
  sox_dsd_packed_block_t packed;
  sox_dsd_decode_options_t decode_opt;
  sox_dsd_stream_info_t info={0};
  lsx_dsd_decode selected_profile=LSX_DSD_PROFILE_MASTERING;
  uint32_t native_hz=0;
  int use_packed=0, dsd_input=source->encoding.encoding==SOX_ENCODING_DSD;
  size_t factor_count=0, max_factors, i, capacity=4096, words, bytes;
  unsigned channels, map[64], composed[64];
  uint64_t nominal_clips=0, decoder_nominal_clips=0;
  double decoder_peak=0.;
  lsx_dsd_team *team=NULL;
  int wav_input, native_wav, finished=0, rc=LSX_EFF_FATAL;
  pcm_f64_status status;
  struct timeval status_then={0};
  if (dsd_input) {
    uint64_t total=0, expected_pcm=0;
    unsigned k;
    const lsx_dsd_decode choices[] = {
      LSX_DSD_PROFILE_MASTERING, LSX_DSD_PROFILE_WIDEBAND
    };
    sox_bool matched=sox_false;
    info.size=sizeof(info);info.version=1;
    if (sox_dsd_get_stream_info(source,&info)!=SOX_DSD_OK ||
        !lsx_dsd_integer_rate(source->signal.rate,&native_hz) ||
        !lsx_dsd_frontend_profile_find(native_hz,LSX_DSD_PROFILE_MASTERING) ||
        info.native_hz!=native_hz || info.channels!=source->signal.channels ||
        !lsx_dsd_integer_rate(plan->output_rate,&input_format.rate_hz)) {
      lsx_fail("native PCM64: actual native DSD handler, clock or metadata is unsupported");
      return rc;
    }
    for (k=0;k<sizeof(choices)/sizeof(choices[0]);k++) {
      const lsx_dsd_frontend_profile *profile=
          lsx_dsd_frontend_profile_find(native_hz,choices[k]);
      if (profile && plan->decoder_id &&
          !strcmp(plan->decoder_id,profile->canonical_id)) {
        matched=sox_true;selected_profile=choices[k];break;
      }
    }
    if (!matched || (plan->decoder_gain!=1. && plan->decoder_gain!=2.) ||
        source->signal.channels==0 || source->signal.channels>64 ||
        (source->signal.length!=SOX_UNKNOWN_LEN &&
         source->signal.length!=SOX_UNSPEC &&
         source->signal.length%source->signal.channels)) {
      lsx_fail("native PCM64: unresolved DSD decode profile, level or frame count");
      return rc;
    }
    input_format.channels=source->signal.channels;
    input_format.length_known=source->signal.length!=SOX_UNKNOWN_LEN &&
        source->signal.length!=SOX_UNSPEC;
    if (input_format.length_known) {
      total=source->signal.length/input_format.channels;
      if (!lsx_dsd_count_convert(total,native_hz,input_format.rate_hz,
            &expected_pcm)) {
        lsx_fail("native PCM64: source sample-count conversion overflow");
        return rc;
      }
    }
    input_format.total_frames=expected_pcm;
    wav_input=-1;
    sox_dsd_decode_options_init_extended(&decode_opt);
    decode_opt.native_hz=native_hz;
    decode_opt.output_hz=input_format.rate_hz;
    decode_opt.channels=input_format.channels;
    decode_opt.profile=(sox_dsd_decode_profile_t)selected_profile;
    decode_opt.level=plan->decoder_gain==2. ? SOX_DSD_LEVEL_SACD :
        SOX_DSD_LEVEL_PRESERVE;
    decode_opt.bandwidth=(sox_dsd_decode_bandwidth_t)dsd_policy.bandwidth;
    decode_opt.kernel_fir=dsd_policy.kernel_fir;
  } else if (lsx_pcm_f64_wav_query(source,&wav_facts)==PCM_F64_OK) {
    input_format=wav_facts.stream;
    wav_input=1;
  } else if (lsx_pcm_f64_flac_query(source,&flac_facts)==PCM_F64_OK) {
    input_format=flac_facts.stream;
    wav_input=0;
  } else {
    lsx_fail("native PCM64: actual input handler/header is unsupported");
    return rc;
  }
  channels=input_format.channels;
  if (!channels || channels>64 || plan->input_count!=1 ||
      plan->output_rate!=(double)input_format.rate_hz ||
      plan->output_channels!=channels ||
      plan->output_domain!=LSX_PCM_AUDIO ||
      plan->encode_count ||
      ((plan->graph_decode_count+plan->input_decode_count)!=
       (dsd_input?1:0)) ||
      pcm_f64_frame_storage(capacity,channels,&words,&bytes)!=PCM_F64_OK ||
      plan->step_count>SIZE_MAX/sizeof(double)-1) {
    lsx_fail("native PCM64: resolved shape or frame arithmetic is invalid");
    return rc;
  }
  max_factors=plan->step_count+1;
  factors=lsx_dsd_calloc(max_factors,sizeof(*factors));
  input=lsx_dsd_malloc(bytes);
  output=lsx_dsd_malloc(bytes);
  if (dsd_input) {
    use_packed=native_packed_input() &&
        sox_dsd_packed_supported(source) && !dsd_report_active &&
        source->signal.length!=0 &&
        source->signal.length!=SOX_UNSPEC &&
        source->signal.length!=SOX_UNKNOWN_LEN;
    sox_dsd_packed_block_init(&packed);
    if (!use_packed) native=lsx_dsd_malloc(capacity*channels*sizeof(*native));
  }
  if (!factors || !input || !output || (dsd_input && !use_packed && !native)) {
    lsx_fail("native PCM64: bounded stream allocation failed");
    goto done;
  }
  /* The planner's volume is already the single resolved product of -v and
   * replay-gain. It precedes each independent, parsed gain occurrence. */
  factors[factor_count++]=plan->inputs[0].volume;
  for (i=0;i<channels;i++) map[i]=i;
  for (i=0;i<plan->step_count;i++) {
    const lsx_dsd_plan_step *step=&plan->steps[i];
    if (!strcmp(step->name,"gain")) {
      if (!step->plain_fixed_gain) {
        lsx_fail("native PCM64: non-fixed gain passed preflight");
        goto done;
      }
      factors[factor_count++]=step->gain_factor;
    } else if (!strcmp(step->name,"remix")) {
      size_t k;
      if (!step->native_permutation || step->native_map_count!=channels) {
        lsx_fail("native PCM64: unqualified channel remap");
        goto done;
      }
      for (k=0;k<channels;k++) {
        if (step->native_map[k]>=channels) goto done;
        composed[k]=map[step->native_map[k]];
      }
      memcpy(map,composed,channels*sizeof(*map));
    } else if (strcmp(step->name,"channels") &&
        !(dsd_input && (!strcmp(step->name,"dsdpcm") ||
          !strcmp(step->name,"implicit_dsdpcm") ||
          !strcmp(step->name,"input_dsdpcm")))) {
      lsx_fail("native PCM64: unsupported effect escaped eligibility: %s",step->name);
      goto done;
    }
  }
  /* Phase 01's runtime arithmetic guard is precommit for ALL numerical
   * operations. FLOAT64 identity without arithmetic accepts hostile fenv. */
  if ((dsd_input || !wav_input || wav_facts.encoding!=SOX_ENCODING_FLOAT ||
       wav_facts.container_bits!=64 ||
       plan->output_encoding!=SOX_ENCODING_FLOAT || plan->output_bits!=64) &&
      lsx_pcm_f64_check_dsp_env()!=PCM_F64_OK) {
    lsx_fail("native PCM64: arithmetic environment is unsupported before output");
    goto done;
  }
  /* Compose the output role-order permutation BEFORE initializing the
   * coordinator. Changing role_map after init bypasses its permuted flag,
   * leaving the samples in their original order under --dsd-layout. */
  native_wav=pcm64_native_wav(sox_write_handler(ofile->filename,ofile->filetype,NULL),
      plan->output_encoding);
  if (native_wav) layout=dsd_plan_output(ofile->filename,ofile->filetype);
  else {
    /* The length of a decode is set when the file is closed, as in the
     * standard graph. */
    if (dsd_input) ofile->signal.length=SOX_UNKNOWN_LEN;
    prepare_output_file();
  }
  if (lsx_dsd_memory_refused()) goto done; /* not the same as no layout */
  if (dsd_output_permutation_count) {
    if (dsd_output_permutation_count!=channels) {
      lsx_fail("native PCM64: output role map length mismatch"); goto done;
    }
    for (i=0;i<channels;i++) {
      if (dsd_output_permutation[i]>=channels) {
        lsx_fail("native PCM64: invalid output role map"); goto done;
      }
      composed[i]=map[dsd_output_permutation[i]];
    }
    memcpy(map,composed,channels*sizeof(*map));
  }
  free(dsd_output_permutation);
  dsd_output_permutation=NULL;
  dsd_output_permutation_count=0;
  if (native_wav && dsd_input && input_format.length_known && strcmp(ofile->filename,"-")) {
    const char *type=ofile->filetype?ofile->filetype:
        lsx_find_file_extension(ofile->filename);
    int classic=type && !strcasecmp(type,"wavpcm");
    int ext=!classic && (layout || ((plan->output_encoding==SOX_ENCODING_SIGN2 ||
        plan->output_encoding==SOX_ENCODING_UNSIGNED) &&
        (plan->output_bits>16 || channels>2)));
    int floating=plan->output_encoding==SOX_ENCODING_FLOAT;
    lsx_wav_native_sizes_t sizes;
    if (!lsx_wav_native_sizes(input_format.total_frames,channels*(plan->output_bits/8),
        ext?40:floating?18:16,ext||floating,
        ofile->encoding.reverse_bytes==MACHINE_IS_LITTLEENDIAN,&sizes) ||
        lsx_dsd_job_disk_admit(NULL,0,ofile->filename,sizes.file_bytes)) {
      lsx_fail("native PCM64: WAV disk or memory admission before decoder: %s",strerror(errno));
      goto done;
    }
  }
  if (dsd_input) {
    sox_dsd_status_t decode_status=lsx_dsd_f64_decode_init(&decoder,&decode_opt,
        input_format.length_known,
        input_format.length_known?source->signal.length/channels:0);
    if (decode_status!=SOX_DSD_OK) {
      lsx_fail("native PCM64: DSD decoder initialization failed (%d)",
          (int)decode_status);
      goto done;
    }
    team=dsd_native_team(channels,NULL,0,0,input_format.length_known?input_format.total_frames:0,8.);
    dsd_native_team_report("DSD decode",team,lsx_dsd_f64_decode_threads(&decoder,team));
  }
  status=lsx_dsd_f64_init(&engine,&input_format,factors,factor_count,map);
  if (status!=PCM_F64_OK) {
    lsx_fail("native PCM64: stream init: %s",pcm_f64_status_name(status));
    goto done;
  }
  /* Existing descriptor-preserving Phase 02A/03 safe-open function is the
   * ONLY writer acquisition. All static input arithmetic/format rejection
   * and alias/no-clobber/report checks occur before its commit boundary. */
  if (!native_wav) {
    if (!commit_output_file()) goto done;
    if (ofile->ft->signal.rate!=plan->output_rate ||
        ofile->ft->signal.channels!=plan->output_channels ||
        ofile->ft->encoding.encoding!=plan->output_encoding ||
        ofile->ft->encoding.bits_per_sample!=plan->output_bits) {
      lsx_fail("native PCM64: output handler changed the planned format");goto done;
    }
  } else {
    const char *type=ofile->filetype ? ofile->filetype :
        lsx_find_file_extension(ofile->filename);
    const char *subtype=type && !strcasecmp(type,"wavpcm") ? "wavpcm" :
        type && !strcasecmp(type,"amb") ? "amb" : "wav";
    ofile->ft=lsx_pcm_f64_wav_open_write(ofile->filename,&input_format,
      plan->output_encoding,plan->output_bits,
      ofile->encoding.reverse_bytes==MACHINE_IS_LITTLEENDIAN,
      subtype,layout,dsd_input?NULL:source,
      dsd_input?(FILE *)source->fp:NULL,
      dsd_report_path,overwrite_permitted);
  }
  if (!ofile->ft) goto done;
  /* A retained output has crossed the native writer's commit boundary.
   * Subsequent errors are failures, not pre-output refusals. */
  dsd_report_refused=sox_false;
  dsd_report_observe_output(ofile->ft);
  if (show_progress==sox_option_default) show_progress=sox_option_no;
  if (show_progress) {
    input_wide_samples=input_format.length_known?input_format.total_frames:0;
    read_wide_samples=0;
  }
  if (native_wav) report_file_info(ofile);
  /* SIGTERM/SIGINT are sampled between bounded frame blocks. */
  setsig(SIGTERM,sigint);
  setsig(SIGINT,sigint);
  if (dsd_input) {
    size_t cursor=0,pending=0;
    uint64_t native_seen=0;
    int eof=0,stop=0;  /* stop: the source failed; what it gave is still decoded */
    for (;;) {
      sox_dsd_status_t dec_rc;
      size_t used=0,made=capacity;
      pcm_f64_progress compute,write;
      size_t frame,ch;
      if (user_abort || user_skip) {
        lsx_fail("native PCM64: DSD decode cancelled");goto done;
      }
      if (!eof && !stop && cursor==pending) {
        size_t got=0;
        if (use_packed) {
          dec_rc=sox_dsd_read_packed(source,capacity,&packed);
          if (dec_rc!=SOX_DSD_OK && dec_rc!=SOX_DSD_DONE) {
            lsx_fail("native PCM64: packed DSD source read failed (%d)",
                (int)dec_rc);stop=1;
          } else got=dec_rc==SOX_DSD_DONE?0:packed.frames*channels;
        } else {
          got=sox_read(source,native,capacity*channels);
          if (!dsd_observe_input(files[0],native,got)) {
            lsx_fail("native PCM64: DSD source observation failed");goto done;
          }
        }
        if (!stop && (got%channels || (!got && source->sox_errno))) {
          lsx_fail("native PCM64: DSD source read failed: %s",
              source->sox_errno?sox_strerror(source->sox_errno):
              "incomplete channel frame");stop=1;
        }
        pending=stop?0:got/channels;
        cursor=0;
        if ((uint64_t)pending>UINT64_MAX-native_seen ||
            (decoder.length_known &&
             (uint64_t)pending>decoder.native_expected-native_seen)) {
          lsx_fail("native PCM64: DSD source exceeded declared count");goto done;
        }
        native_seen+=pending;
        if (!pending && !stop) eof=1;
      }
      if (stop) {
        dec_rc=lsx_dsd_f64_decode_flush_ref(&decoder,input,NULL,&made);
        if (dec_rc!=SOX_DSD_OK || !made) goto done;
        dec_rc=SOX_DSD_NEED_INPUT;
      } else if (eof) {
        dec_rc=lsx_dsd_f64_decode_finish(&decoder,input,&made);
      } else {
        used=pending-cursor;
        dec_rc=use_packed ? lsx_dsd_f64_decode_process_packed(
            &decoder,&packed,cursor,&used,input,&made) :
            lsx_dsd_f64_decode_process(&decoder,native+cursor*channels,
                &used,input,&made);
        cursor+=used;
      }
      if (dec_rc!=SOX_DSD_NEED_INPUT && dec_rc!=SOX_DSD_NEED_OUTPUT &&
          dec_rc!=SOX_DSD_DONE) {
        lsx_fail("native PCM64: DSD decoder failed (%d)",(int)dec_rc);
        goto done;
      }
      if (!eof && !used && !made) {
        lsx_fail("native PCM64: DSD decoder made no progress");goto done;
      }
      if (made) {
        /* Clip-error is a property of reconstruction, not of the final
         * container precision or a gain applied after the decoder.  The
         * ordinary dsdpcm adapter checks these pre-gain values for every
         * output encoding, including floating-point WAV. */
        /* The warning is observable even with no --report. Do not gate
         * finite-value checks, excursion counts or peak tracking on receipt
         * collection: native binary64 preserves finite over-unity words but
         * the user must still see their out-of-range reconstruction. */
        {
          size_t word=0;
          /* Without an excursion only the peak is of interest. Rounding is
           * monotonic: the largest product is that of the largest word. */
          double most=lsx_dsd_abs_max(input,made*channels,0.);
          if (factors[0]!=1.) most*=fabs(factors[0]);
          if (most<1.) {
            if (most>decoder_peak) decoder_peak=most;
            word=made*channels;
          }
          for (;word<made*channels;word++) {
            /* The ordinary DSD input adapter checks the reconstructed
             * sample AFTER the per-input -v/replay gain, before effects.
             * The native coordinator applies that gain in its first stage;
             * mirror the adapter here without changing the PCM words. */
            double adapted=factors[0]==1. ? input[word] : input[word]*factors[0];
            double magnitude=fabs(adapted);
            if (!isfinite(adapted)) {
              lsx_fail("native PCM64: nonfinite sample in DSD input adapter");
              goto done;
            }
            if (magnitude>decoder_peak) decoder_peak=magnitude;
            if (adapted>=1. || adapted< -1.) {
              if (decoder_nominal_clips!=UINT64_MAX) decoder_nominal_clips++;
              if (dsd_policy.clip==LSX_DSD_CLIP_ERROR) {
                const uint64_t at=decoder.pcm_seen-made+word/channels;
                lsx_fail("native PCM64: --dsd-clip error, reconstructed PCM excursion at frame %" PRIu64 " channel %zu (magnitude %.9g)",
                    at,word%channels,magnitude);
                /* The frames before it, as in every block before this one. */
                made=word/channels;
                compute=lsx_dsd_f64_process(&engine,(pcm_f64_input){input,made},
                    (pcm_f64_output){output,capacity});
                if (made && !pcm_f64_is_failure(compute.status)) {
                  write=lsx_pcm_f64_write(ofile->ft,(pcm_f64_input){output,made});
                  output_samples+=write.consumed_frames;
                }
                lsx_dsd_f64_decode_quiesce(&decoder);
                dsd_decode_failed_at(files[0],&decoder,at);
                goto done;
              }
            }
          }
        }
        compute=lsx_dsd_f64_process(&engine,(pcm_f64_input){input,made},
            (pcm_f64_output){output,capacity});
        if (pcm_f64_is_failure(compute.status) ||
            compute.consumed_frames!=made ||
            compute.produced_frames!=made) {
          lsx_fail("native PCM64: decoded PCM stage failed: %s",
              pcm_f64_status_name(compute.status));goto done;
        }
        if (plan->output_encoding!=SOX_ENCODING_FLOAT) {
          for (frame=0;frame<made;frame++)
            for (ch=0;ch<channels;ch++) {
              double v=output[frame*channels+ch];
              if (v>=1. || v < -1.) {
                /* This is after gain effects. --dsd-clip error applies at
                 * the DSD input adapter, not at integer serialization. */
                if (nominal_clips!=UINT64_MAX)++nominal_clips;
              }
            }
        }
        write=lsx_pcm_f64_write(ofile->ft,(pcm_f64_input){output,made});
        if (write.consumed_frames!=made || pcm_f64_is_failure(write.status)) {
          lsx_fail("native PCM64: failed decoded PCM write (%zu/%zu): %s",
              write.consumed_frames,made,pcm_f64_status_name(write.status));
          goto done;
        }
        if (UINT64_MAX-output_samples<made) {
          lsx_fail("native PCM64: decoded output frame counter overflow");
          goto done;
        }
        output_samples+=made;
        read_wide_samples+=made;
      }
      if (show_progress && since(&status_then,.1,sox_false)) {
        fprintf(stderr,"\rNative PCM64 DSD: %.1f%%, %" PRIu64 " frames written",
            input_wide_samples?100.*read_wide_samples/input_wide_samples:0.,
            (uint64_t)output_samples);
        fflush(stderr);
      }
      if (eof && dec_rc==SOX_DSD_DONE) {
        pcm_f64_progress end=lsx_dsd_f64_finish(&engine,
            (pcm_f64_output){NULL,0});
        if (end.status!=PCM_F64_DONE || end.produced_frames) {
          lsx_fail("native PCM64: decoded PCM stage finish failed: %s",
              pcm_f64_status_name(end.status));goto done;
        }
        finished=1;break;
      }
    }
  } else for (;;) {
    pcm_f64_progress read_result;
    size_t consumed=0;
    if (user_abort || user_skip) {
      lsx_fail("native PCM64: conversion cancelled");
      goto done;
    }
    read_result=wav_input?
        lsx_pcm_f64_wav_read(source,(pcm_f64_output){input,capacity}):
        lsx_pcm_f64_flac_read(source,(pcm_f64_output){input,capacity});
    if (pcm_f64_is_failure(read_result.status) ||
        read_result.produced_frames>capacity) {
      if (!wav_input && source->sox_errno && source->sox_errstr[0])
        lsx_fail("native PCM64: input read failed: %s (%s)",
            pcm_f64_status_name(read_result.status),source->sox_errstr);
      else
        lsx_fail("native PCM64: input read failed: %s",
            pcm_f64_status_name(read_result.status));
      goto done;
    }
    while (consumed<read_result.produced_frames) {
      pcm_f64_progress compute, write;
      size_t frame, ch;
      compute=lsx_dsd_f64_process(&engine,
          (pcm_f64_input){input+consumed*channels,
              read_result.produced_frames-consumed},
          (pcm_f64_output){output,capacity});
      if (pcm_f64_is_failure(compute.status) || !compute.consumed_frames ||
          compute.produced_frames!=compute.consumed_frames) {
        lsx_fail("native PCM64: DSP failed: %s",pcm_f64_status_name(compute.status));
        goto done;
      }
      /* Explicit nominal excursion is separate from target saturation. */
      if (plan->output_encoding!=SOX_ENCODING_FLOAT) {
        for (frame=0;frame<compute.produced_frames;frame++)
          for (ch=0;ch<channels;ch++) {
            double v=output[frame*channels+ch];
            if (v>=1. || v < -1.) {
              if (dsd_policy.clip==LSX_DSD_CLIP_ERROR) {
                lsx_fail("native PCM64: --dsd-clip error, nominal PCM excursion at frame %" PRIu64 " channel %zu",
                    engine.output_frames-compute.produced_frames+frame,ch);
                goto done;
              }
              if (nominal_clips!=UINT64_MAX) ++nominal_clips;
            }
          }
      }
      write=lsx_pcm_f64_write(ofile->ft,
          (pcm_f64_input){output,compute.produced_frames});
      if (write.consumed_frames > compute.produced_frames ||
          pcm_f64_is_failure(write.status) ||
          write.consumed_frames != compute.produced_frames) {
        if (write.status==PCM_F64_NUMERIC)
          lsx_fail("native PCM64: numeric output cannot be represented at the selected endpoint (%zu/%zu frames)",
              write.consumed_frames,compute.produced_frames);
        else
          lsx_fail("native PCM64: short or failed physical output write (%zu/%zu frames): %s",
              write.consumed_frames,compute.produced_frames,
              pcm_f64_status_name(write.status));
        goto done;
      }
      output_samples+=write.consumed_frames;
      read_wide_samples+=compute.consumed_frames;
      consumed+=compute.consumed_frames;
    }
    if (show_progress && since(&status_then,.1,sox_false)) {
      double percent=input_wide_samples?
          100.*read_wide_samples/input_wide_samples:0.;
      fprintf(stderr,"\rNative PCM64: %.1f%%, %" PRIu64 " frames written",
          percent,(uint64_t)output_samples);
      fflush(stderr);
    }
    if (read_result.status==PCM_F64_DONE) {
      pcm_f64_progress end=lsx_dsd_f64_finish(&engine,(pcm_f64_output){NULL,0});
      if (end.status!=PCM_F64_DONE || end.produced_frames) {
        lsx_fail("native PCM64: finish failed: %s",pcm_f64_status_name(end.status));
        goto done;
      }
      finished=1;
      break;
    }
    if (!read_result.produced_frames) {
      /* Zero output from a decoder is not EOF. Without a ready frame or a
       * DONE signal, no source progress can be verified. Fail, not spin. */
      lsx_fail("native PCM64: reader made no progress without EOF");
      goto done;
    }
  }
  if (show_progress)
    fprintf(stderr,"\rNative PCM64: 100.0%%, %" PRIu64 " frames written\n",
        (uint64_t)output_samples);
  if (dsd_input && decoder_nominal_clips && dsd_policy.clip==LSX_DSD_CLIP_WARN)
    lsx_warn("native PCM64: %" PRIu64 " reconstructed PCM excursions (peak %.9g); finite float values preserved, integer endpoint may clip",
        decoder_nominal_clips,decoder_peak);
  if (nominal_clips)
    lsx_warn("native PCM64: %" PRIu64 " nominal PCM excursions (clipped/quantized only at integer endpoint)",nominal_clips);
  rc=SOX_EOF;

done:
  if (!finished && rc!=SOX_EOF) {
    output_eof=sox_true;
    rc=LSX_EFF_FATAL;
  }
  /* On a clip-error refusal the public decoder has already produced the
   * offending frames but finish() is intentionally not called.  Preserve
   * its actual partial-decode record in the failed report. */
  lsx_dsd_f64_decode_quiesce(&decoder);
  if (dsd_input && decoder.api && (decoder.finished || decoder.pcm_seen))
    lsx_dsd_report_note_decode(decoder.api,selected_profile,
        decode_opt.level==SOX_DSD_LEVEL_SACD?
            LSX_DSD_LEVEL_SACD:LSX_DSD_LEVEL_PRESERVE,
        decoder_nominal_clips,decoder_peak);
  lsx_dsd_f64_decode_destroy(&decoder);
  lsx_dsd_team_destroy(team);
  lsx_dsd_f64_destroy(&engine);
  sox_dsd_layout_free(layout);
  lsx_dsd_free(factors);lsx_dsd_free(input);lsx_dsd_free(output);lsx_dsd_free(native);
  return rc;
}

/* Phase 08: the checked DSF/DFF commit path polls the same interrupt
 * state as the AUTO scan and replay. Do not do I/O in this callback. */
static sox_bool dsd_p08_cancel_requested(void)
{
  return user_abort || user_skip;
}

/* Test build only. Each stage sends a real POSIX signal through SoX's
 * installed handler. Ordinary binaries contain no test hook or branch. */
#if defined(SOX_P08_CANCEL_TEST_BUILD) && !defined(_WIN32)
static void dsd_p08_test_stage(const char *stage)
{
  const char *selected=getenv("SOX_P08_CANCEL_AT");
  const char *signal_name=getenv("SOX_P08_CANCEL_SIGNAL");
  if (selected && !strcmp(stage,selected) && signal_name) {
    if (!strcmp(signal_name,"SIGINT"))raise(SIGINT);
    else if (!strcmp(signal_name,"SIGTERM"))raise(SIGTERM);
  }
}
#define DSD_P08_TEST_STAGE(stage) dsd_p08_test_stage(stage)
#else
#define DSD_P08_TEST_STAGE(stage) ((void)0)
#endif

/* Phase 07: one source-rate finite spool, one exact encoder frontend model.
 * All physical DSD samples originate in the replay pass. The source reader
 * and native DSD decoder are never consulted after scan. */
static double dsd_p07_seconds(const struct timeval *a,const struct timeval *b)
{
  double seconds=(double)(b->tv_sec-a->tv_sec)+
      (double)(b->tv_usec-a->tv_usec)*1e-6;
  return seconds>0. && isfinite(seconds)?seconds:0.;
}

static unsigned dsd_workers_for(const char *profile_id)
{
  return profile_id && !strcmp(profile_id,lsx_dsd_encode_id_SDM7)?
      dsd_policy.sdm7_workers:dsd_policy.sdm12_workers;
}

static int dsd_p07_same_model(const lsx_dsd_f64_encoder *encoder,
    const char *profile,const char *backend)
{
  unsigned i;
  for (i=0;i<encoder->channels;i++) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(encoder,i);
    const lsx_pcmdsd_profile *p=lsx_pcmdsd_profile_of(core);
    const char *b=lsx_pcmdsd_kernel_name(core);
    if (!p || !b || strcmp(p->id,profile) || strcmp(b,backend))return 0;
  }
  return 1;
}

/* The binary64 routes report a failed composite by status only. Name the
 * first failed channel and its cause, as the legacy pcmdsd effect does
 * (src/pcmdsd.c effect_failure). Prints nothing if no channel latched. */
static void dsd_f64_fail_detail(const char *kind,const lsx_dsd_f64_encoder *e)
{
  static const char *const failures[]={"none","nonfinite input",
    "interpolation overload","nonfinite modulator state","state guard exceeded",
    "stream error","SDM-12 encoder failure","SDM-10 encoder failure","SDM-7 encoder failure","R5 DSD256 encoder failure","DSD1024 SDM-8 encoder failure","R15 DSD512 encoder failure"};
  static const char *const reasons[]={"ok","argument","floating-point environment",
    "input domain","state","search exhaustion","invariant breach"};
  unsigned i,first=UINT_MAX;
  uint64_t at=0;
  for (i=0;e && i<e->channels;i++) {
    lsx_pcmdsd_report r={0};
    if (lsx_pcmdsd_report_get(lsx_dsd_f64_encode_channel(e,i),&r)==SOX_DSD_OK &&
        r.failure!=LSX_PCMDSD_NO_ERROR && (first==UINT_MAX || r.first_bad_frame<at)) {
      first=i;at=r.first_bad_frame;
    }
  }
  for (i=first;e && i<e->channels;i++) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(e,i);
    lsx_pcmdsd_report r={0};
    unsigned f;
    if (!core || lsx_pcmdsd_report_get(core,&r)!=SOX_DSD_OK)continue;
    f=(unsigned)r.failure;
    if (r.failure==LSX_PCMDSD_SDM1024_FAILURE) {
      lsx_fail("native %s: DSD1024 SDM-8 %s (status %u) at native frame %" PRIu64
          ", channel %u, coordinate %u; output block discarded",kind,
          lsx_sdm1024_status_reason(r.sdm1024_status),r.sdm1024_status,r.first_bad_frame,i,r.coordinate);
    } else if (r.failure==LSX_PCMDSD_SDM512_FAILURE) {
      lsx_fail("native %s: R15 DSD512 %s (status %d, depth %u) at native frame %" PRIu64
          ", channel %u; output block discarded",kind,lsx_sdm512_status_reason(r.sdm512_status),
          r.sdm512_status,r.sdm512_failed_depth,r.first_bad_frame,i);
    } else if (r.failure==LSX_PCMDSD_SDM256_FAILURE) {
      lsx_fail("native %s: R5 DSD256 %s (status %d) at native frame %" PRIu64
          ", channel %u; output block discarded",kind,lsx_sdm256_status_reason(r.sdm256_status),
          r.sdm256_status,r.first_bad_frame,i);
    } else if (r.failure==LSX_PCMDSD_SDM7_FAILURE) {
      lsx_fail("native %s: SDM-7 %s (status %d) at native frame %" PRIu64
          ", channel %u; output block discarded",kind,lsx_sdm7_status_reason(r.sdm7_status),
          r.sdm7_status,r.first_bad_frame,i);
    } else if (r.failure==LSX_PCMDSD_SDM12_FAILURE) {
      unsigned s=(unsigned)r.sdm12_status;
      lsx_fail("native %s: SDM-12 %s (R16 status %u) at native frame %" PRIu64
          ", channel %u; output block discarded",kind,s<array_length(reasons)?reasons[s]:"unknown failure",
          s,r.first_bad_frame,i);
    } else if (r.failure==LSX_PCMDSD_INTERPOLATION_OVERLOAD) {
      lsx_fail("native %s: %s (failure %u) at native frame %" PRIu64
          ", channel %u, coordinate %u, value %.17g, observed peak %.17g; "
          "minimum explicit attenuation %.9g dB (lower bound from first "
          "overloaded sample; later peaks may require more); output block discarded",
          kind,failures[f],f,r.first_bad_frame,i,r.coordinate,
          r.failure_value,r.peak,r.minimum_attenuation_db);
    } else {
      lsx_fail("native %s: %s (failure %u) at native frame %" PRIu64
          ", channel %u, coordinate %u, value %.17g, observed peak %.17g; "
          "no attenuation estimate for this failure; output block discarded",
          kind,f<array_length(failures)?failures[f]:"unknown failure",f,
          r.first_bad_frame,i,r.coordinate,r.failure_value,r.peak);
    }
    return;
  }
}

static int dsd_p07_replay(lsx_dsd_f64_spool *spool,
    lsx_dsd_f64_encoder *encoder,double *pcm,sox_sample_t *bits,
    uint64_t *written,const char *kind)
{
  struct timeval progress_then={0};
  uint64_t expected;
  sox_dsd_packed_block_t packed;
  int use_packed;
  if (!spool || !encoder || !pcm || !bits || !written || !ofile->ft ||
      !spool->sealed || spool->channels!=encoder->channels*(encoder->edge_planar?2u:1u) ||
      spool->source_hz!=encoder->source_hz || *written)return 0;
  use_packed=lsx_dsd_packed_write_supported(ofile->ft) &&
      lsx_dsd_f64_encode_packed_supported(encoder);
  DSD_P08_TEST_STAGE("replay");
  for (;;) {
    pcm_f64_progress read;
    size_t consumed=0;
    if (user_abort || user_skip) {
      lsx_fail("native %s: cancelled during AUTO replay",kind);return 0;
    }
    read=lsx_dsd_f64_spool_read(spool,pcm,LSX_DSD_F64_ENCODE_INPUT);
    if (pcm_f64_is_failure(read.status) ||
        read.produced_frames>LSX_DSD_F64_ENCODE_INPUT) {
      lsx_fail("native %s: source-rate binary64 replay read failed (%s)",
          kind,pcm_f64_status_name(read.status));return 0;
    }
    const uint64_t generation=encoder->source_frames;
    while (consumed<read.produced_frames) {
      size_t taken=read.produced_frames-consumed;
      size_t made=lsx_dsd_f64_encode_capacity(encoder,use_packed),n;
      sox_dsd_status_t st=use_packed?lsx_dsd_f64_encode_process_owned_packed(encoder,
          pcm+consumed*encoder->channels*(encoder->edge_planar?2u:1u),&taken,generation,consumed,&packed,&made):
          lsx_dsd_f64_encode_process_owned(encoder,
          pcm+consumed*encoder->channels*(encoder->edge_planar?2u:1u),&taken,generation,consumed,bits,&made);
      if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT) {
        lsx_fail("native %s: replay DSP failed (%d)",kind,(int)st);
        dsd_f64_fail_detail(kind,encoder);return 0;
      }
      if (made) {
        n=use_packed?lsx_dsd_write_packed(ofile->ft,&packed):
          sox_write(ofile->ft,bits,made*encoder->channels);
        if (n!=made*encoder->channels || made>UINT64_MAX-*written) {
          lsx_fail("native %s: replay output write failed",kind);return 0;
        }
        *written+=made;output_samples+=made;
      }
      consumed+=taken;
      if (!taken && !made) {
        lsx_fail("native %s: replay encoder stalled",kind);return 0;
      }
      if (user_abort || user_skip) {
        lsx_fail("native %s: cancelled after replay write",kind);return 0;
      }
    }
    if (show_progress && since(&progress_then,.1,sox_false)) {
      fprintf(stderr,"\rNative %s AUTO replay: %.1f%%, %" PRIu64 " frames",
          kind,spool->frames?100.*spool->read_frames/spool->frames:100.,
          *written);fflush(stderr);
    }
    if (read.status==PCM_F64_DONE)break;
    if (!read.produced_frames) {
      lsx_fail("native %s: spool reader stalled",kind);return 0;
    }
  }
  DSD_P08_TEST_STAGE("replay_eof");
  for (;;) {
    size_t made=lsx_dsd_f64_encode_capacity(encoder,use_packed),n;
    sox_dsd_status_t st;
    if (user_abort || user_skip) {
      lsx_fail("native %s: cancelled during replay EOF drain",kind);return 0;
    }
    st=use_packed?lsx_dsd_f64_encode_finish_packed(encoder,&packed,&made):
        lsx_dsd_f64_encode_finish(encoder,bits,&made);
    if (st!=SOX_DSD_DONE && st!=SOX_DSD_NEED_OUTPUT) {
      lsx_fail("native %s: replay EOF drain failed (%d)",kind,(int)st);
      dsd_f64_fail_detail(kind,encoder);return 0;
    }
    if (made) {
      n=use_packed?lsx_dsd_write_packed(ofile->ft,&packed):
          sox_write(ofile->ft,bits,made*encoder->channels);
      if (n!=made*encoder->channels || made>UINT64_MAX-*written) {
        lsx_fail("native %s: final output write failed",kind);return 0;
      }
      *written+=made;output_samples+=made;
    }
    if (st==SOX_DSD_DONE)break;
    if (!made) {
      lsx_fail("native %s: EOF drain stalled",kind);return 0;
    }
  }
  if (encoder->source_frames!=spool->frames ||
      encoder->encoded_frames!=*written ||
      !lsx_dsd_count_convert(spool->frames,spool->source_hz,
        encoder->native_hz,&expected) || expected!=*written) {
    lsx_fail("native %s: source-rate replay count mismatch",kind);return 0;
  }
  if (show_progress)
    fprintf(stderr,"\rNative %s AUTO replay: 100%%, %" PRIu64 " frames\n",
        kind,*written);
  return 1;
}

/* Phase 08 qualification: absent from ordinary binaries. This callback sees
 * the actual ordered, post-clip binary64 words at the modulator boundary.
 * There is no production tracing branch and no per-sample allocation. */
#ifdef SOX_P08_ADMISSION_TEST_BUILD
typedef struct {
  FILE *stream;
  uint64_t frames;
  int failed;
} dsd_p08_admission_channel;

static void dsd_p08_admission_write(void *opaque,const double *words,size_t count)
{
  dsd_p08_admission_channel *channel=(dsd_p08_admission_channel *)opaque;
  if (!channel || !channel->stream || channel->failed)return;
  if ((uint64_t)count>UINT64_MAX-channel->frames ||
      fwrite(words,sizeof(*words),count,channel->stream)!=count) {
    channel->failed=1;return;
  }
  channel->frames+=(uint64_t)count;
}

static int dsd_p08_admission_start(lsx_dsd_f64_encoder *encoder,
    dsd_p08_admission_channel channels[64])
{
  const char *prefix=getenv("SOX_P08_ADMITTED_PREFIX");
  unsigned i;
  if (!prefix || !*prefix)return 1;
  for (i=0;i<encoder->channels;i++) {
    char path[2048];
    int n=snprintf(path,sizeof(path),"%s.ch%u.f64",prefix,i);
    if (n<0 || (size_t)n>=sizeof(path))return 0;
    channels[i].stream=fopen(path,"wb");
    if (!channels[i].stream)return 0;
    lsx_dsd_f64_encode_observe_admitted(encoder,i,dsd_p08_admission_write,
        &channels[i]);
  }
  return 1;
}

static int dsd_p08_admission_close(dsd_p08_admission_channel channels[64],
    unsigned count,uint64_t expected,int succeeded)
{
  unsigned i;int ok=1;
  for (i=0;i<count;i++) {
    dsd_p08_admission_channel *p=&channels[i];
    if (!p->stream)continue;
    if (p->failed || (succeeded && p->frames!=expected))ok=0;
    if (fclose(p->stream))ok=0;
    p->stream=NULL;
  }
  return ok;
}
#endif

/* Phase 06A: native binary64 ingress, ordered finite PCM operations, frozen
 * DSD64/128 composite, and original DSF/DFF bit writers. The legacy effects
 * graph never gets a sox_sample_t representation of a PCM value. */
static int dsd_run_native_encode(void)
{
  sox_format_t *source=files[0]->ft;
  lsx_pcm_f64_wav_facts wav_facts;
  lsx_pcm_f64_flac_facts flac_facts;
  pcm_f64_format format;
  lsx_dsd_f64_stream pcm={0};
  lsx_dsd_f64_encoder encoder={0};
  lsx_dsd_f64_spool spool={0};
#ifdef SOX_P08_ADMISSION_TEST_BUILD
  dsd_p08_admission_channel p08_admission[64]={{0}};
#endif
  lsx_dsd_plan const *plan=&dsd_runtime_plan;
  sox_dsd_layout_t *layout=NULL;
  double *input=NULL,*converted=NULL,*factors=NULL;
  sox_sample_t *bits=NULL;
  sox_dsd_packed_block_t packed;
  int use_packed=0;
  size_t capacity=LSX_DSD_F64_ENCODE_INPUT,words,bytes,bit_words,bit_bytes;
  size_t factor_count=0,max_factors,i;
  unsigned channels,map[64],composed[64];
  uint64_t expected=0,committed=0,scanned=0;
  uint32_t source_hz,native_hz=plan->native_output_hz;
  double headroom=1.,measured_peak=0.;
  char scan_profile[96]={0},scan_backend[48]={0};
  const int auto_headroom=dsd_policy.headroom==LSX_DSD_HEADROOM_AUTO;
  lsx_dsd_team *team=NULL;
  int wav_input,finished=0,rc=LSX_EFF_FATAL;
  pcm_f64_status status;
  struct timeval status_then={0};
  struct timeval scan_started={0},scan_finished={0},replay_finished={0};
  if (lsx_pcm_f64_wav_query(source,&wav_facts)==PCM_F64_OK) {
    format=wav_facts.stream;wav_input=1;
  } else if (lsx_pcm_f64_flac_query(source,&flac_facts)==PCM_F64_OK) {
    format=flac_facts.stream;wav_input=0;
  } else {
    lsx_fail("native PCM-to-DSD: source must use the built-in WAV or FLAC PCM reader");
    return rc;
  }
  source_hz=format.rate_hz;channels=format.channels;
  if (!channels || channels>64 || plan->input_count!=1 ||
      plan->output_domain!=LSX_DSD_NATIVE || plan->encode_count!=1 ||
      plan->input_decode_count || plan->graph_decode_count ||
      !lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(native_hz,plan->encoder_id)) ||
      plan->output_rate!=(double)native_hz ||
      plan->output_channels!=channels ||
      plan->output_encoding!=SOX_ENCODING_DSD || plan->output_bits!=1 ||
      (plan->modulator_input_scale!=.5 && plan->modulator_input_scale!=1.) ||
      pcm_f64_frame_storage(capacity,channels,&words,&bytes)!=PCM_F64_OK ||
      pcm_f64_frame_storage(LSX_DSD_F64_ENCODE_OUTPUT,channels,
          &bit_words,&bit_bytes)!=PCM_F64_OK ||
      plan->step_count>SIZE_MAX/sizeof(double)-1) {
    lsx_fail("native PCM-to-DSD: executable graph shape or buffer count is invalid");
    return rc;
  }
  if (lsx_pcm_f64_source_precommit_issue(source)) {
    lsx_fail("native PCM-to-DSD: source fails precommit extent check: %s",
        lsx_pcm_f64_source_precommit_issue(source));
    return rc;
  }
  if (format.length_known &&
      (!lsx_dsd_count_convert(format.total_frames,source_hz,native_hz,&expected) ||
       expected>UINT64_MAX/channels)) {
    lsx_fail("native PCM-to-DSD: source to native frame count overflows");
    return rc;
  }
  /* The certified encoder always performs floating-point DSP, even for
   * exact binary64 source words and unity gain. Require a supported FENV. */
  if (lsx_pcm_f64_check_dsp_env()!=PCM_F64_OK) {
    lsx_fail("native PCM-to-DSD: unsupported arithmetic model before output commit");
    return rc;
  }
  if (dsd_policy.headroom==LSX_DSD_HEADROOM_FIXED)
    headroom=dsd_coremath_gain_from_db(-dsd_policy.headroom_db);
  else if (!auto_headroom && dsd_policy.clip==LSX_DSD_CLIP_WARN) {
    /* The selected profile's ceiling, as the legacy pcmdsd effect uses. */
    const lsx_pcmdsd_profile *selected=
        lsx_pcmdsd_profile_find_id(native_hz,plan->encoder_id);
    if (!selected) {
      lsx_fail("native PCM-to-DSD: selected encoder profile unavailable");
      return rc;
    }
    headroom=lsx_pcmdsd_profile_clip_ceiling(selected)/.5;
  }
  if (!isfinite(headroom) || headroom<=0. || headroom>1.) {
    lsx_fail("native PCM-to-DSD: invalid explicit headroom multiplier");
    return rc;
  }
  /* Native PCM admission enforces the declared frame extent with
   * pcm_f64_advance, not just a header estimate. Check the entire known
   * AUTO spool against available disk before starting any encoder or
   * allocating its DSP buffers, without eagerly allocating it.
   * Unknown extents retain the checked per-block reservation. */
  if (auto_headroom) {
    if (format.length_known &&
        format.total_frames>(uint64_t)INT64_MAX/(channels*sizeof(double))) {
      lsx_fail("native PCM-to-DSD: known binary64 spool extent exceeds signed file offsets");
      goto done;
    }
    if (lsx_dsd_f64_spool_open(&spool,source_hz,channels)!=PCM_F64_OK) {
      lsx_fail("native PCM-to-DSD: cannot open source-rate binary64 spool");
      goto done;
    }
    if (format.length_known &&
        lsx_dsd_spool_check_extent(spool.file,format.total_frames*channels*sizeof(double))) {
      if (errno==ENOSPC)
        lsx_fail("native PCM-to-DSD: known source-rate binary64 spool exceeds available disk before encoder startup");
      else
        lsx_fail("native PCM-to-DSD: cannot check known binary64 spool disk before encoder startup: %s",strerror(errno));
      goto done;
    }
  }
  layout=dsd_plan_output(ofile->filename,ofile->filetype);
  if (format.length_known && !native_dsd_nonregular_output(ofile->filename)) {
    const sox_format_handler_t *handler=sox_write_handler(
        ofile->filename,ofile->filetype,NULL);
    uint64_t output_bytes;
    if (!handler || !lsx_dsd_output_file_extent(handler->names[0],expected,
        channels,sox_dsd_layout_dff_lsco(layout,NULL),&output_bytes)) {
      lsx_fail("native PCM-to-DSD: disk admission: output extent is unrepresentable");
      goto done;
    }
    if (lsx_dsd_job_disk_admit(spool.file,
        auto_headroom?format.total_frames*channels*sizeof(double):0,
        ofile->filename,output_bytes)) {
      lsx_fail("native PCM-to-DSD: disk admission before encoder startup: %s",strerror(errno));
      goto done;
    }
  }
  max_factors=plan->step_count+1;
  factors=lsx_dsd_calloc(max_factors,sizeof(*factors));
  input=lsx_dsd_malloc(bytes);converted=lsx_dsd_malloc(bytes);bits=lsx_dsd_malloc(bit_bytes);
  if (!factors || !input || !converted || !bits) {
    lsx_fail("native PCM-to-DSD: bounded input/output allocation failed");
    goto done;
  }
  factors[factor_count++]=plan->inputs[0].volume;
  for (i=0;i<channels;i++)map[i]=(unsigned)i;
  for (i=0;i<plan->step_count;i++) {
    const lsx_dsd_plan_step *step=&plan->steps[i];
    if (!strcmp(step->name,"gain")) {
      if (!step->plain_fixed_gain || factor_count>=max_factors) {
        lsx_fail("native PCM-to-DSD: non-fixed source gain escaped planning");goto done;
      }
      factors[factor_count++]=step->gain_factor;
    } else if (!strcmp(step->name,"remix")) {
      size_t k;
      if (!step->native_permutation || step->native_map_count!=channels) {
        lsx_fail("native PCM-to-DSD: unqualified channel remapping");goto done;
      }
      for (k=0;k<channels;k++) {
        if (step->native_map[k]>=channels) goto done;
        composed[k]=map[step->native_map[k]];
      }
      memcpy(map,composed,channels*sizeof(*map));
    } else if (strcmp(step->name,"channels") &&
               strcmp(step->name,"pcmdsd") &&
               strcmp(step->name,"implicit_pcmdsd")) {
      lsx_fail("native PCM-to-DSD: unsupported effect reached encoder: %s",step->name);
      goto done;
    }
  }
  if (dsd_output_permutation_count) {
    if (dsd_output_permutation_count!=channels) {
      lsx_fail("native PCM-to-DSD: output role map size mismatch");goto done;
    }
    for (i=0;i<channels;i++) {
      if (dsd_output_permutation[i]>=channels) goto done;
      composed[i]=map[dsd_output_permutation[i]];
    }
    memcpy(map,composed,channels*sizeof(*map));
  }
  free(dsd_output_permutation);
  dsd_output_permutation=NULL;dsd_output_permutation_count=0;
  status=lsx_dsd_f64_init(&pcm,&format,factors,factor_count,map);
  if (status!=PCM_F64_OK) {
    lsx_fail("native PCM-to-DSD: ordered PCM stage failed: %s",pcm_f64_status_name(status));
    goto done;
  }
  {
    sox_dsd_status_t init=lsx_dsd_f64_encode_init_selected(&encoder,source_hz,
        native_hz,channels,plan->modulator_input_scale,headroom,
        dsd_policy.clip==LSX_DSD_CLIP_WARN,plan->encoder_id,dsd_workers_for(plan->encoder_id));
    if (init!=SOX_DSD_OK) {
      lsx_fail("native PCM-to-DSD: selected encoder could not start (%d)",(int)init);
      goto done;
    }
  }
#ifdef SOX_P08_ADMISSION_TEST_BUILD
  if (!auto_headroom && !dsd_p08_admission_start(&encoder,p08_admission)) {
    lsx_fail("native PCM-to-DSD: test admission observation open failed");goto done;
  }
#endif
  if (auto_headroom) {
    if (lsx_dsd_f64_encode_scan_begin(&encoder)!=SOX_DSD_OK) {
      lsx_fail("native PCM-to-DSD: cannot begin source-rate binary64 scan");
      goto done;
    }
  }
  team=dsd_native_team(channels,spool.file,format.length_known?format.total_frames:0,sizeof(double),
      format.length_known?expected:0,.125);
  dsd_native_team_report("DSD encode",team,lsx_dsd_f64_encode_threads(&encoder,team));
  if (!auto_headroom) {
    sox_signalinfo_t signal=ofile->signal;
    sox_encodinginfo_t encoding=ofile->encoding;
    signal.rate=native_hz;signal.channels=channels;signal.precision=1;
    signal.length=format.length_known?expected*channels:0;
    encoding.encoding=SOX_ENCODING_DSD;encoding.bits_per_sample=1;
    ofile->ft=lsx_pcm_f64_dsd_open_write(ofile->filename,&signal,&encoding,
        ofile->filetype,layout,source,dsd_report_path,overwrite_permitted,dsd_p08_cancel_requested);
    if (!ofile->ft)goto done;
    dsd_report_refused=sox_false;
    dsd_report_observe_output(ofile->ft);
    report_file_info(ofile);
  }
  use_packed=!auto_headroom && lsx_dsd_packed_write_supported(ofile->ft) &&
      lsx_dsd_f64_encode_packed_supported(&encoder);
  if (show_progress==sox_option_default)show_progress=sox_option_no;
  if (show_progress)input_wide_samples=format.length_known?format.total_frames:0;
  setsig(SIGTERM,sigint);setsig(SIGINT,sigint);
  if (auto_headroom)gettimeofday(&scan_started,NULL);
  if (auto_headroom)DSD_P08_TEST_STAGE("scan_capture");
  for (;;) {
    pcm_f64_progress read_result;
    size_t consumed=0;
    if (user_abort || user_skip) {
      lsx_fail("native PCM-to-DSD: conversion cancelled");goto done;
    }
    read_result=wav_input?
        lsx_pcm_f64_wav_read(source,(pcm_f64_output){input,capacity}):
        lsx_pcm_f64_flac_read(source,(pcm_f64_output){input,capacity});
    if (pcm_f64_is_failure(read_result.status) ||
        read_result.produced_frames>capacity) {
      if (!wav_input && source->sox_errno && source->sox_errstr[0])
        lsx_fail("native PCM-to-DSD: source read: %s (%s)",
            pcm_f64_status_name(read_result.status),source->sox_errstr);
      else
        lsx_fail("native PCM-to-DSD: source read: %s",
            pcm_f64_status_name(read_result.status));
      /* The decisions of the frames that came. */
      for (;;) {
        size_t produced=lsx_dsd_f64_encode_capacity(&encoder,use_packed),n;
        const sox_dsd_status_t status=lsx_dsd_f64_encode_flush(&encoder,use_packed?NULL:bits,
            use_packed?&packed:NULL,&produced);
        if ((status!=SOX_DSD_NEED_INPUT && status!=SOX_DSD_NEED_OUTPUT) || !produced) break;
        if (auto_headroom) continue;
        n=use_packed?lsx_dsd_write_packed(ofile->ft,&packed):sox_write(ofile->ft,bits,produced*channels);
        if (n!=produced*channels) break;
        committed+=produced;output_samples+=produced;
      }
      goto done;
    }
    if (read_result.produced_frames) {
      pcm_f64_progress gain=lsx_dsd_f64_process(&pcm,
          (pcm_f64_input){input,read_result.produced_frames},
          (pcm_f64_output){converted,capacity});
      if (pcm_f64_is_failure(gain.status) ||
          gain.consumed_frames!=read_result.produced_frames ||
          gain.produced_frames!=read_result.produced_frames) {
        lsx_fail("native PCM-to-DSD: PCM stage failed: %s",
            pcm_f64_status_name(gain.status));goto done;
      }
    }
    if (auto_headroom && read_result.produced_frames &&
        lsx_dsd_f64_spool_append(&spool,converted,
            read_result.produced_frames)!=PCM_F64_OK) {
      lsx_fail("native PCM-to-DSD: binary64 source spool write failed");goto done;
    }
    const uint64_t generation=encoder.source_frames;
    while (consumed<read_result.produced_frames) {
      size_t taken=read_result.produced_frames-consumed;
      size_t produced=lsx_dsd_f64_encode_capacity(&encoder,use_packed);
      sox_dsd_status_t status=use_packed?lsx_dsd_f64_encode_process_owned_packed(&encoder,
          converted+consumed*channels,&taken,generation,consumed,&packed,&produced):
          lsx_dsd_f64_encode_process_owned(&encoder,
          converted+consumed*channels,&taken,generation,consumed,bits,&produced);
      if (status!=SOX_DSD_NEED_INPUT && status!=SOX_DSD_NEED_OUTPUT) {
        lsx_fail("native PCM-to-DSD: composite failure (%d) at source frame %" PRIu64,
            (int)status,encoder.source_frames);
        dsd_f64_fail_detail("PCM-to-DSD",&encoder);
        goto done;
      }
      if (produced) {
        if (auto_headroom) {
          if (produced>UINT64_MAX-scanned)goto done;
          scanned+=produced;
        } else {
          size_t n=use_packed?lsx_dsd_write_packed(ofile->ft,&packed):
              sox_write(ofile->ft,bits,produced*channels);
          if (n!=produced*channels || produced>UINT64_MAX-committed) {
            lsx_fail("native PCM-to-DSD: short/failed physical bit write (%zu/%zu)",
                n,produced*channels);goto done;
          }
          committed+=produced;output_samples+=produced;
        }
      }
      consumed+=taken;
      if (!taken && !produced) {
        lsx_fail("native PCM-to-DSD: composite made no progress with pending input");
        goto done;
      }
      if (user_abort || user_skip) {
        lsx_fail(auto_headroom?
            "native PCM-to-DSD: conversion cancelled during AUTO scan":
            "native PCM-to-DSD: conversion cancelled after commit");goto done;
      }
    }
    if (show_progress && since(&status_then,.1,sox_false)) {
      fprintf(stderr,auto_headroom?
          "\rNative DSD64/128 AUTO scan: %.1f%%, %" PRIu64 " DSD frames":
          "\rNative DSD64/128: %.1f%%, %" PRIu64 " DSD frames",
          input_wide_samples?100.*pcm.input_frames/input_wide_samples:0.,
          auto_headroom?scanned:committed);
      fflush(stderr);
    }
    if (read_result.status==PCM_F64_DONE) break;
    if (!read_result.produced_frames) {
      lsx_fail("native PCM-to-DSD: reader stalled without EOF");goto done;
    }
  }
  {
    pcm_f64_progress end=lsx_dsd_f64_finish(&pcm,(pcm_f64_output){NULL,0});
    if (end.status!=PCM_F64_DONE || end.produced_frames) {
      lsx_fail("native PCM-to-DSD: PCM upstream did not finish");goto done;
    }
  }
  if (auto_headroom)DSD_P08_TEST_STAGE("scan_eof");
  for (;;) {
    size_t produced=lsx_dsd_f64_encode_capacity(&encoder,use_packed);
    sox_dsd_status_t status;
    if (user_abort || user_skip) {
      lsx_fail("native PCM-to-DSD: cancellation during final interpolation");goto done;
    }
    status=use_packed?lsx_dsd_f64_encode_finish_packed(&encoder,&packed,&produced):
        lsx_dsd_f64_encode_finish(&encoder,bits,&produced);
    if (status!=SOX_DSD_NEED_OUTPUT && status!=SOX_DSD_DONE) {
      lsx_fail("native PCM-to-DSD: composite finish failure (%d)",(int)status);
      dsd_f64_fail_detail("PCM-to-DSD",&encoder);
      goto done;
    }
    if (produced) {
      if (auto_headroom) {
        if (produced>UINT64_MAX-scanned)goto done;
        scanned+=produced;
      } else {
        size_t n=use_packed?lsx_dsd_write_packed(ofile->ft,&packed):
              sox_write(ofile->ft,bits,produced*channels);
        if (n!=produced*channels || produced>UINT64_MAX-committed) {
            lsx_fail("native PCM-to-DSD: short final bit write (%zu/%zu)",
                n,produced*channels);goto done;
        }
        committed+=produced;output_samples+=produced;
      }
    }
    if (status==SOX_DSD_DONE) break;
    if (!produced) {
      lsx_fail("native PCM-to-DSD: EOF interpolation made no progress");goto done;
    }
  }
  if ((format.length_known && pcm.input_frames!=format.total_frames) ||
      encoder.source_frames!=pcm.input_frames ||
      encoder.encoded_frames!=(auto_headroom?scanned:committed) ||
      !lsx_dsd_count_convert(pcm.input_frames,source_hz,native_hz,&expected) ||
      (auto_headroom?scanned:committed)!=expected ||
      (auto_headroom && spool.frames!=pcm.input_frames)) {
    lsx_fail("native PCM-to-DSD: source-derived bit-count invariant failed");
    goto done;
  }
  if (auto_headroom) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(&encoder,0);
    const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_of(core);
    const char *backend=lsx_pcmdsd_kernel_name(core);
    gettimeofday(&scan_finished,NULL);
    if (lsx_dsd_f64_encode_scan_peak(&encoder,&measured_peak)!=SOX_DSD_OK ||
        lsx_dsd_f64_encode_headroom_gain(&encoder,measured_peak,&headroom)!=SOX_DSD_OK ||
        !profile || !backend ||
        strlen(profile->id)>=sizeof(scan_profile) ||
        strlen(backend)>=sizeof(scan_backend) ||
        !dsd_p07_same_model(&encoder,profile->id,backend)) {
      lsx_fail("native PCM-to-DSD: scan peak or frontend identity invalid");goto done;
    }
    strcpy(scan_profile,profile->id);strcpy(scan_backend,backend);
    DSD_P08_TEST_STAGE("precommit");
    if (dsd_p08_cancel_requested()) {
      lsx_fail("native PCM-to-DSD: cancelled before AUTO replay commit");goto done;
    }
    if (lsx_dsd_f64_spool_rewind(&spool)!=PCM_F64_OK) {
      lsx_fail("native PCM-to-DSD: cannot rewind source-rate spool");goto done;
    }
    if (dsd_p08_cancel_requested()) {
      lsx_fail("native PCM-to-DSD: cancelled before AUTO replay commit");goto done;
    }
    lsx_dsd_f64_encode_destroy(&encoder);
    if (lsx_dsd_f64_encode_init_selected(&encoder,source_hz,native_hz,channels,
          plan->modulator_input_scale,headroom,
          dsd_policy.clip==LSX_DSD_CLIP_WARN,plan->encoder_id,
          dsd_workers_for(plan->encoder_id))!=SOX_DSD_OK ||
        !dsd_p07_same_model(&encoder,scan_profile,scan_backend)) {
      lsx_fail("native PCM-to-DSD: exact replay model changed");goto done;
    }
#ifdef SOX_P08_ADMISSION_TEST_BUILD
    if (!dsd_p08_admission_start(&encoder,p08_admission)) {
      lsx_fail("native PCM-to-DSD: test replay admission observation open failed");goto done;
    }
#endif
    {
      sox_signalinfo_t signal=ofile->signal;
      sox_encodinginfo_t encoding=ofile->encoding;
      signal.rate=native_hz;signal.channels=channels;signal.precision=1;
      signal.length=format.length_known?expected*channels:0;
      encoding.encoding=SOX_ENCODING_DSD;encoding.bits_per_sample=1;
      ofile->ft=lsx_pcm_f64_dsd_open_write(ofile->filename,&signal,&encoding,
          ofile->filetype,layout,source,dsd_report_path,overwrite_permitted,dsd_p08_cancel_requested);
      if (!ofile->ft)goto done;
      dsd_report_refused=sox_false;
      dsd_report_observe_output(ofile->ft);
      report_file_info(ofile);
    }
    lsx_dsd_report_note_headroom(measured_peak,headroom,spool.frames,scanned,
        source_hz,channels,scan_profile,scan_backend,
        dsd_p07_seconds(&scan_started,&scan_finished),-1.);
    lsx_dsd_f64_encode_threads(&encoder,team);
    if (!dsd_p07_replay(&spool,&encoder,converted,bits,&committed,"PCM encode") ||
        committed!=expected)goto done;
    gettimeofday(&replay_finished,NULL);
    lsx_dsd_report_note_headroom(measured_peak,headroom,spool.frames,scanned,
        source_hz,channels,scan_profile,scan_backend,
        dsd_p07_seconds(&scan_started,&scan_finished),
        dsd_p07_seconds(&scan_finished,&replay_finished));
    if (lsx_dsd_f64_spool_close(&spool)!=PCM_F64_OK) {
      lsx_fail("native PCM-to-DSD: binary64 spool close failed");goto done;
    }
  }
  if (show_progress && !auto_headroom)
    fprintf(stderr,"\rNative DSD64/128: 100%%, %" PRIu64 " DSD frames\n",committed);
  finished=1;rc=SOX_EOF;
done:
  lsx_dsd_f64_encode_quiesce(&encoder);
  /* The report records each certified kernel's actual admitted peak, clipped
   * native count, recovery counters and failure, even after partial output. */
  for (i=0;i<encoder.channels;i++) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(&encoder,(unsigned)i);
    lsx_pcmdsd_report record={0};
    if (!core) continue;
    if (lsx_pcmdsd_report_get(core,&record)==SOX_DSD_OK) {
      lsx_dsd_report_note_encode(core);
      lsx_pcmdsd_warn_workers(core);
      lsx_pcmdsd_warn_sdm10(core);
      if (record.clipped_native_samples)
        lsx_warn("native PCM-to-DSD: clipped %" PRIu64 " admitted native samples on channel %zu",
            record.clipped_native_samples,i+1);
    }
  }
#ifdef SOX_P08_ADMISSION_TEST_BUILD
  if (!dsd_p08_admission_close(p08_admission,channels,committed,finished)) {
    lsx_fail("native PCM-to-DSD: test admission trace write/count/close failed");
    finished=0;
  }
#endif
  if (!finished) {output_eof=sox_true;rc=LSX_EFF_FATAL;}
  lsx_dsd_f64_encode_destroy(&encoder);
  lsx_dsd_team_destroy(team);
  if (spool.file)(void)lsx_dsd_f64_spool_close(&spool);
  lsx_dsd_f64_destroy(&pcm);
  sox_dsd_layout_free(layout);
  lsx_dsd_free(factors);lsx_dsd_free(input);lsx_dsd_free(converted);lsx_dsd_free(bits);
  return rc;
}

static void transcode_failure(const lsx_dsd_f64_transcode *t,sox_dsd_status_t st)
{
  if (t->excursion)
    lsx_fail("native DSD transcode: --dsd-clip error, reconstructed PCM excursion at frame %" PRIu64
        " channel %u (magnitude %.9g)",t->excursion_at,t->excursion_channel,t->decoder_peak);
  else if (t->encoder.error)
    lsx_fail("native DSD transcode: encoder failed (%d) at source frame %" PRIu64,
        (int)st,t->encoder.source_frames);
  else lsx_fail("native DSD transcode: decoder failed (%d)",(int)st);
  dsd_f64_fail_detail("DSD transcode",&t->encoder);
}

/* Phase 06B: explicit binary64 DSD -> PCM -> DSD. No integer PCM stage.
 * The two qualified stages retain their own independent timebase and flush. */
static int dsd_run_native_transcode(void)
{
  sox_format_t *source=files[0]->ft;
  const lsx_dsd_plan *plan=&dsd_runtime_plan;
  sox_dsd_stream_info_t info={0};
  sox_dsd_decode_options_t options;
  lsx_dsd_decode selected=LSX_DSD_PROFILE_MASTERING;
  const lsx_dsd_decode choices[]={LSX_DSD_PROFILE_MASTERING,
      LSX_DSD_PROFILE_WIDEBAND};
  lsx_dsd_f64_transcode pipeline={0};
  lsx_dsd_f64_spool spool={0};
  sox_dsd_packed_block_t packed;
  sox_dsd_layout_t *layout=NULL;
  sox_sample_t *expanded=NULL,*bits=NULL;
  double *factors=NULL;
  unsigned map[64],composed[64],channels;
  size_t i,k,factor_count=0,max_factors;
  const size_t native_capacity=4096,bit_capacity=LSX_DSD_F64_ENCODE_OUTPUT;
  uint32_t in_hz=0,pcm_hz=0,out_hz=plan->native_output_hz;
  uint64_t native_total=0,pcm_total=0,bit_total=0,read_total=0,written=0,scanned=0;
  int source_failed=0,have_length=0,use_packed=0,decoder_step=0,encoder_step=0;
  int done=0,rc=LSX_EFF_FATAL,paired=0;
  lsx_dsd_team *team=NULL;
  double headroom=1.,measured_peak=0.;
  const int auto_headroom=dsd_policy.headroom==LSX_DSD_HEADROOM_AUTO;
  char scan_profile[96]={0},scan_backend[48]={0};
  sox_dsd_status_t st;
  struct timeval status_then={0};
  struct timeval scan_started={0},scan_finished={0},replay_finished={0};

  info.size=sizeof(info);info.version=1;
  if (source->encoding.encoding!=SOX_ENCODING_DSD ||
      sox_dsd_get_stream_info(source,&info)!=SOX_DSD_OK ||
      !lsx_dsd_integer_rate(source->signal.rate,&in_hz) ||
      info.native_hz!=in_hz || info.channels!=source->signal.channels ||
      !lsx_dsd_frontend_profile_find(in_hz,LSX_DSD_PROFILE_MASTERING) ||
      !lsx_pcmdsd_f64_profile_supported(lsx_pcmdsd_profile_find_id(out_hz,plan->encoder_id)) ||
      !source->signal.channels || source->signal.channels>64 ||
      plan->input_count!=1 ||
      plan->input_decode_count+plan->graph_decode_count!=1 ||
      plan->encode_count!=1 || plan->output_domain!=LSX_DSD_NATIVE ||
      plan->output_encoding!=SOX_ENCODING_DSD || plan->output_bits!=1 ||
      plan->output_channels!=source->signal.channels ||
      plan->output_rate!=(double)out_hz ||
      (plan->modulator_input_scale!=.5 &&
       plan->modulator_input_scale!=1.) ||
      (plan->decoder_gain!=1. && plan->decoder_gain!=2.) ||
      !plan->decoder_id || !plan->encoder_id ||
      !lsx_pcmdsd_profile_selectable(lsx_pcmdsd_profile_find_id(out_hz,plan->encoder_id)) ||
      (source->signal.length!=SOX_UNKNOWN_LEN &&
       source->signal.length!=SOX_UNSPEC &&
       source->signal.length%source->signal.channels) ||
      plan->step_count>SIZE_MAX/sizeof(double)-1) {
    lsx_fail("native DSD transcode: invalid input, profile, graph or destination");
    return rc;
  }
  channels=source->signal.channels;
  for (i=0;i<sizeof(choices)/sizeof(choices[0]);i++) {
    const lsx_dsd_frontend_profile *profile=
        lsx_dsd_frontend_profile_find(in_hz,choices[i]);
    if (profile && !strcmp(plan->decoder_id,profile->canonical_id)) {
      selected=choices[i];break;
    }
  }
  if (i==sizeof(choices)/sizeof(choices[0])) {
    lsx_fail("native DSD transcode: decoder profile is not qualified");
    return rc;
  }
  for (i=0;i<channels;i++)map[i]=(unsigned)i;
  max_factors=plan->step_count+1;
  factors=lsx_dsd_calloc(max_factors,sizeof(*factors));
  if (!factors) {lsx_fail("native DSD transcode: gain allocation failed");goto cleanup;}
  factors[factor_count++]=plan->inputs[0].volume;
  for (i=0;i<plan->step_count;i++) {
    const lsx_dsd_plan_step *step=&plan->steps[i];
    if (!strcmp(step->name,"dsdpcm") ||
        !strcmp(step->name,"implicit_dsdpcm") ||
        !strcmp(step->name,"input_dsdpcm")) {
      if (decoder_step || encoder_step ||
          !lsx_dsd_integer_rate(step->rate_after,&pcm_hz) ||
          step->rate_before!=(double)in_hz) goto unqualified;
      ++decoder_step;
    } else if (!strcmp(step->name,"pcmdsd") ||
               !strcmp(step->name,"implicit_pcmdsd")) {
      if (!decoder_step || encoder_step ||
          step->rate_before!=(double)pcm_hz ||
          step->rate_after!=(double)out_hz) goto unqualified;
      ++encoder_step;
    } else if (!strcmp(step->name,"gain")) {
      if (!decoder_step || encoder_step || !step->plain_fixed_gain ||
          factor_count>=max_factors) goto unqualified;
      factors[factor_count++]=step->gain_factor;
    } else if (!strcmp(step->name,"remix")) {
      if (encoder_step || !step->native_permutation ||
          step->native_map_count!=channels ||
          (!decoder_step && (i+1>=plan->step_count ||
            strcmp(plan->steps[i+1].name,"implicit_dsdpcm")))) goto unqualified;
      for (k=0;k<channels;k++) {
        if (step->native_map[k]>=channels) goto unqualified;
        composed[k]=map[step->native_map[k]];
      }
      memcpy(map,composed,channels*sizeof(*map));
    } else if (!strcmp(step->name,"channels")) {
      if (!decoder_step || encoder_step ||
          step->channels_before!=channels ||
          step->channels_after!=channels) goto unqualified;
    } else goto unqualified;
  }
  if (decoder_step!=1 || encoder_step!=1) goto unqualified;
  have_length=source->signal.length!=SOX_UNKNOWN_LEN &&
      source->signal.length!=SOX_UNSPEC;
  if (have_length) {
    native_total=source->signal.length/channels;
    if (!lsx_dsd_count_convert(native_total,in_hz,pcm_hz,&pcm_total) ||
        !lsx_dsd_count_convert(pcm_total,pcm_hz,out_hz,&bit_total) ||
        bit_total>UINT64_MAX/channels) {
      lsx_fail("native DSD transcode: two-stage bit-count overflow");goto cleanup;
    }
  }
  if (lsx_pcm_f64_check_dsp_env()!=PCM_F64_OK) {
    lsx_fail("native DSD transcode: unsupported floating-point controls");goto cleanup;
  }
  if (dsd_policy.headroom==LSX_DSD_HEADROOM_FIXED)
    headroom=dsd_coremath_gain_from_db(-dsd_policy.headroom_db);
  else if (!auto_headroom && dsd_policy.clip==LSX_DSD_CLIP_WARN) {
    /* The selected profile's ceiling, as the legacy pcmdsd effect uses. */
    const lsx_pcmdsd_profile *selected=
        lsx_pcmdsd_profile_find_id(out_hz,plan->encoder_id);
    if (!selected) {
      lsx_fail("native DSD transcode: selected encoder profile unavailable");
      goto cleanup;
    }
    headroom=lsx_pcmdsd_profile_clip_ceiling(selected)/.5;
  }
  if (!isfinite(headroom) || headroom<=0. || headroom>1.) {
    lsx_fail("native DSD transcode: invalid headroom multiplier");goto cleanup;
  }
  /* Match output channel-role handling to the legacy writer, before any
   * output descriptor is opened. The PCM stage performs the same permutation. */
  layout=dsd_plan_output(ofile->filename,ofile->filetype);
  if (dsd_output_permutation_count) {
    if (dsd_output_permutation_count!=channels) goto unqualified;
    for (k=0;k<channels;k++) {
      if (dsd_output_permutation[k]>=channels) goto unqualified;
      composed[k]=map[dsd_output_permutation[k]];
    }
    memcpy(map,composed,channels*sizeof(*map));
  }
  free(dsd_output_permutation);
  dsd_output_permutation=NULL;dsd_output_permutation_count=0;

  /* Both stages have independently checked counts. The capture file and
   * destination can coexist during replay, so admit their combined extent. */
  paired=lsx_dsd_f64_transcode_pair_supported(in_hz,(sox_dsd_decode_profile_t)selected,pcm_hz,out_hz,plan->encoder_id);
  lsx_debug("DSD transcode reference: %s",paired?"paired":"unpaired");
  const size_t spool_frame_bytes=channels*sizeof(double)*(paired?2u:1u);
  if (auto_headroom) {
    if (have_length && pcm_total>(uint64_t)INT64_MAX/spool_frame_bytes) {
      lsx_fail("native DSD transcode: known binary64 spool extent exceeds signed file offsets");
      goto cleanup;
    }
    if ((paired?lsx_dsd_f64_spool_open_pair:lsx_dsd_f64_spool_open)(&spool,pcm_hz,channels)!=PCM_F64_OK) {
      lsx_fail("native DSD transcode: cannot open binary64 spool");
      goto cleanup;
    }
  }
  if (have_length && !native_dsd_nonregular_output(ofile->filename)) {
    const sox_format_handler_t *handler=sox_write_handler(
        ofile->filename,ofile->filetype,NULL);
    uint64_t output_bytes;
    if (!handler || !lsx_dsd_output_file_extent(handler->names[0],bit_total,
        channels,sox_dsd_layout_dff_lsco(layout,NULL),&output_bytes)) {
      lsx_fail("native DSD transcode: disk admission: output extent is unrepresentable");
      goto cleanup;
    }
    if (lsx_dsd_job_disk_admit(spool.file,
        auto_headroom?pcm_total*spool_frame_bytes:0,
        ofile->filename,output_bytes)) {
      lsx_fail("native DSD transcode: disk admission before coordinator startup: %s",strerror(errno));
      goto cleanup;
    }
  }
  sox_dsd_decode_options_init_extended(&options);
  options.native_hz=in_hz;
  options.output_hz=pcm_hz;
  options.channels=channels;
  options.profile=(sox_dsd_decode_profile_t)selected;
  options.level=plan->decoder_gain==2. ? SOX_DSD_LEVEL_SACD : SOX_DSD_LEVEL_PRESERVE;
  options.bandwidth=(sox_dsd_decode_bandwidth_t)dsd_policy.bandwidth;
  options.kernel_fir=dsd_policy.kernel_fir;
  st=lsx_dsd_f64_transcode_init_selected(&pipeline,&options,have_length,native_total,
      factors,factor_count,map,out_hz,plan->modulator_input_scale,
      headroom,dsd_policy.clip==LSX_DSD_CLIP_WARN,
      dsd_policy.clip==LSX_DSD_CLIP_ERROR,LSX_DSD_F64_TRANSCODE_FIFO_MAX,
      plan->encoder_id,dsd_workers_for(plan->encoder_id));
  if (st!=SOX_DSD_OK) {
    lsx_fail("native DSD transcode: coordinator initialization failed (%d)",(int)st);
    goto cleanup;
  }
  if (auto_headroom) {
    if (lsx_dsd_f64_encode_scan_begin(&pipeline.encoder)!=SOX_DSD_OK) {
      lsx_fail("native DSD transcode: cannot establish AUTO binary64 scan");
      goto cleanup;
    }
    lsx_dsd_f64_transcode_capture(&pipeline,&spool);
  }
  team=dsd_native_team(channels,spool.file,have_length?pcm_total:0,spool_frame_bytes/channels,
      have_length?bit_total:0,.125);
  {
    const int decode=lsx_dsd_f64_decode_threads(&pipeline.decoder,team);
    const int encode=lsx_dsd_f64_encode_threads(&pipeline.encoder,team);
    dsd_native_team_report("DSD transcode",team,decode || encode);
  }
  use_packed=native_packed_input() &&
      sox_dsd_packed_supported(source) && !dsd_report_active &&
      have_length && native_total!=0;
  sox_dsd_packed_block_init(&packed);
  if (!use_packed) {
    if (native_capacity>SIZE_MAX/channels/sizeof(*expanded))goto cleanup;
    expanded=lsx_dsd_malloc(native_capacity*channels*sizeof(*expanded));
  }
  if (bit_capacity>SIZE_MAX/channels/sizeof(*bits))goto cleanup;
  bits=lsx_dsd_malloc(bit_capacity*channels*sizeof(*bits));
  if ((!use_packed && !expanded) || !bits) {
    lsx_fail("native DSD transcode: bounded stream allocation failed");goto cleanup;
  }
  if (!auto_headroom) {
    sox_signalinfo_t signal=ofile->signal;
    sox_encodinginfo_t encoding=ofile->encoding;
    signal.rate=out_hz;signal.channels=channels;signal.precision=1;
    signal.length=have_length?bit_total*channels:0;
    encoding.encoding=SOX_ENCODING_DSD;encoding.bits_per_sample=1;
    ofile->ft=lsx_pcm_f64_dsd_open_write(ofile->filename,&signal,&encoding,
        ofile->filetype,layout,source,dsd_report_path,overwrite_permitted,dsd_p08_cancel_requested);
    if (!ofile->ft)goto cleanup;
    dsd_report_refused=sox_false;
    dsd_report_observe_output(ofile->ft);
    report_file_info(ofile);
  }
  if (show_progress==sox_option_default)show_progress=sox_option_no;
  if (show_progress)input_wide_samples=have_length?native_total:0;
  setsig(SIGTERM,sigint);setsig(SIGINT,sigint);
  if (auto_headroom)gettimeofday(&scan_started,NULL);
  if (auto_headroom)DSD_P08_TEST_STAGE("scan_capture");
  {
    size_t cursor=0,pending=0;
    int at_eof=0;
    while (!at_eof) {
      size_t taken,produced=bit_capacity,n;
      if (user_abort || user_skip) {
        lsx_fail("native DSD transcode: cancelled");goto cleanup;
      }
      if (cursor==pending) {
        size_t got;
        if (use_packed) {
          st=sox_dsd_read_packed(source,native_capacity,&packed);
          if (st!=SOX_DSD_OK && st!=SOX_DSD_DONE) {
            lsx_fail("native DSD transcode: packed source read failed (%d)",(int)st);
            source_failed=1;break;
          }
          got=st==SOX_DSD_DONE?0:packed.frames*channels;
        } else {
          got=sox_read(source,expanded,native_capacity*channels);
          if (!dsd_observe_input(files[0],expanded,got)) {
            lsx_fail("native DSD transcode: DSD source observation failed");goto cleanup;
          }
        }
        if (got%channels || (!got && source->sox_errno)) {
          lsx_fail("native DSD transcode: invalid or truncated native DSD input");
          source_failed=1;break;
        }
        cursor=0;pending=got/channels;
        if ((uint64_t)pending>UINT64_MAX-read_total ||
            (have_length && (uint64_t)pending>native_total-read_total)) {
          lsx_fail("native DSD transcode: input exceeds its native-bit count");
          goto cleanup;
        }
        read_total+=pending;
        if (!pending) {at_eof=1;break;}
      }
      taken=pending-cursor;
      st=lsx_dsd_f64_transcode_process(&pipeline,
          use_packed?NULL:expanded+cursor*channels,
          use_packed?&packed:NULL,use_packed?cursor:0,&taken,bits,&produced);
      if (st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT) {
        transcode_failure(&pipeline,st);
        goto cleanup;
      }
      cursor+=taken;
      if (produced) {
        if (auto_headroom) {
          if (produced>UINT64_MAX-scanned)goto cleanup;
          scanned+=produced;
        } else {
          n=sox_write(ofile->ft,bits,produced*channels);
          if (n!=produced*channels || produced>UINT64_MAX-written) {
            lsx_fail("native DSD transcode: short or failed native bit write (%zu/%zu)",
                n,produced*channels);
            goto cleanup;
          }
          written+=produced;output_samples+=produced;
        }
      }
      if (!taken && !produced) {
        lsx_fail("native DSD transcode: no progress with pending input");
        goto cleanup;
      }
      if (show_progress && since(&status_then,.1,sox_false))
        fprintf(stderr,auto_headroom?
            "\rNative DSD transcode AUTO scan: %" PRIu64 " input frames":
            "\rNative DSD transcode: %" PRIu64 " input frames",read_total);
    }
  }
  if (auto_headroom)DSD_P08_TEST_STAGE("scan_eof");
  for (;;) {
    size_t produced=bit_capacity,n;
    if (user_abort || user_skip) {
      lsx_fail("native DSD transcode: cancelled during flush");goto cleanup;
    }
    if (source_failed) {
      /* What the source gave, without an end of the stream. */
      st=lsx_dsd_f64_transcode_flush(&pipeline,bits,&produced);
      if (st!=SOX_DSD_NEED_OUTPUT || !produced) goto cleanup;
    } else st=lsx_dsd_f64_transcode_finish(&pipeline,bits,&produced);
    if (st!=SOX_DSD_DONE && st!=SOX_DSD_NEED_OUTPUT) {
      transcode_failure(&pipeline,st);
      goto cleanup;
    }
    if (produced) {
      if (auto_headroom) {
        if (produced>UINT64_MAX-scanned)goto cleanup;
        scanned+=produced;
      } else {
        n=sox_write(ofile->ft,bits,produced*channels);
        if (n!=produced*channels || produced>UINT64_MAX-written) {
          lsx_fail("native DSD transcode: short final bit write (%zu/%zu)",
              n,produced*channels);goto cleanup;
        }
        written+=produced;output_samples+=produced;
      }
    }
    if (st==SOX_DSD_DONE)break;
    if (!produced) {
      lsx_fail("native DSD transcode: drain made no progress");goto cleanup;
    }
  }
  if ((have_length && (read_total!=native_total ||
       pipeline.decoder.native_seen!=native_total ||
       pipeline.decoder.pcm_seen!=pcm_total ||
       (auto_headroom?scanned:written)!=bit_total)) ||
      pipeline.encoder.source_frames!=pipeline.decoder.pcm_seen ||
      pipeline.pcm.input_frames!=pipeline.decoder.pcm_seen ||
      pipeline.pcm.output_frames!=pipeline.encoder.source_frames ||
      pipeline.encoder.encoded_frames!=(auto_headroom?scanned:written) ||
      !lsx_dsd_count_convert(pipeline.decoder.pcm_seen,pcm_hz,out_hz,&bit_total) ||
      (auto_headroom?scanned:written)!=bit_total ||
      (auto_headroom && spool.frames!=pipeline.encoder.source_frames) ||
      !pipeline.decoder.finished || !pipeline.done) {
    lsx_fail("native DSD transcode: independent timebase/count invariant failed");
    goto cleanup;
  }
  if (auto_headroom) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(&pipeline.encoder,0);
    const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_of(core);
    const char *backend=lsx_pcmdsd_kernel_name(core);
    gettimeofday(&scan_finished,NULL);
    if (lsx_dsd_f64_encode_scan_peak(&pipeline.encoder,&measured_peak)!=SOX_DSD_OK ||
        lsx_dsd_f64_encode_headroom_gain(&pipeline.encoder,measured_peak,&headroom)!=SOX_DSD_OK ||
        !profile || !backend ||
        strlen(profile->id)>=sizeof(scan_profile) ||
        strlen(backend)>=sizeof(scan_backend) ||
        !dsd_p07_same_model(&pipeline.encoder,profile->id,backend)) {
      lsx_fail("native DSD transcode: complete scan peak/model invalid");
      goto cleanup;
    }
    strcpy(scan_profile,profile->id);strcpy(scan_backend,backend);
    DSD_P08_TEST_STAGE("precommit");
    if (dsd_p08_cancel_requested()) {
      lsx_fail("native DSD transcode: cancelled before AUTO replay commit");
      goto cleanup;
    }
    if (lsx_dsd_f64_spool_rewind(&spool)!=PCM_F64_OK) {
      lsx_fail("native DSD transcode: binary64 spool flush/rewind failed");
      goto cleanup;
    }
    if (dsd_p08_cancel_requested()) {
      lsx_fail("native DSD transcode: cancelled before AUTO replay commit");
      goto cleanup;
    }
    lsx_dsd_f64_encode_destroy(&pipeline.encoder);
    if ((paired?lsx_dsd_f64_encode_init_selected_pair:lsx_dsd_f64_encode_init_selected)(&pipeline.encoder,pcm_hz,out_hz,channels,
          plan->modulator_input_scale,headroom,
          dsd_policy.clip==LSX_DSD_CLIP_WARN,plan->encoder_id,
          dsd_workers_for(plan->encoder_id))!=SOX_DSD_OK ||
        !dsd_p07_same_model(&pipeline.encoder,scan_profile,scan_backend)) {
      lsx_fail("native DSD transcode: exact replay model unavailable");
      goto cleanup;
    }
    {
      sox_signalinfo_t signal=ofile->signal;
      sox_encodinginfo_t encoding=ofile->encoding;
      signal.rate=out_hz;signal.channels=channels;signal.precision=1;
      signal.length=have_length?bit_total*channels:0;
      encoding.encoding=SOX_ENCODING_DSD;encoding.bits_per_sample=1;
      ofile->ft=lsx_pcm_f64_dsd_open_write(ofile->filename,&signal,&encoding,
          ofile->filetype,layout,source,dsd_report_path,overwrite_permitted,dsd_p08_cancel_requested);
      if (!ofile->ft)goto cleanup;
      dsd_report_refused=sox_false;
      dsd_report_observe_output(ofile->ft);
      report_file_info(ofile);
    }
    lsx_dsd_report_note_headroom(measured_peak,headroom,spool.frames,scanned,
        pcm_hz,channels,scan_profile,scan_backend,
        dsd_p07_seconds(&scan_started,&scan_finished),-1.);
    lsx_dsd_f64_encode_threads(&pipeline.encoder,team);
    if (!dsd_p07_replay(&spool,&pipeline.encoder,paired?pipeline.edge_words:pipeline.decoded,bits,
          &written,"DSD transcode") || written!=bit_total)goto cleanup;
    gettimeofday(&replay_finished,NULL);
    lsx_dsd_report_note_headroom(measured_peak,headroom,spool.frames,scanned,
        pcm_hz,channels,scan_profile,scan_backend,
        dsd_p07_seconds(&scan_started,&scan_finished),
        dsd_p07_seconds(&scan_finished,&replay_finished));
    if (lsx_dsd_f64_spool_close(&spool)!=PCM_F64_OK) {
      lsx_fail("native DSD transcode: binary64 spool close failed");goto cleanup;
    }
  }
  if (show_progress && !auto_headroom)
    fprintf(stderr,"\rNative DSD transcode: 100%%, %" PRIu64 " output bits\n",written);
  done=1;rc=SOX_EOF;
  goto cleanup;
unqualified:
  lsx_fail("native DSD transcode: unqualified ordered decoder/gain/encoder graph");
cleanup:
  lsx_dsd_f64_decode_quiesce(&pipeline.decoder);
  lsx_dsd_f64_encode_quiesce(&pipeline.encoder);
  if (pipeline.excursion) dsd_decode_failed_at(files[0],&pipeline.decoder,pipeline.excursion_at);
  else if (pipeline.encoder.channels && pipeline.error)
    dsd_encode_failed(files[0],&pipeline.decoder,&pipeline.encoder);
  if (pipeline.decoder.api && (pipeline.decoder.pcm_seen || pipeline.decoder.finished))
    lsx_dsd_report_note_decode(pipeline.decoder.api,selected,
        options.level==SOX_DSD_LEVEL_SACD?
            LSX_DSD_LEVEL_SACD:LSX_DSD_LEVEL_PRESERVE,
        pipeline.decoder_nominal_clips,pipeline.decoder_peak);
  for (i=0;i<pipeline.encoder.channels;i++) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(&pipeline.encoder,(unsigned)i);
    lsx_pcmdsd_report record={0};
    if (core && lsx_pcmdsd_report_get(core,&record)==SOX_DSD_OK) {
      lsx_dsd_report_note_encode(core);
      lsx_pcmdsd_warn_workers(core);
      lsx_pcmdsd_warn_sdm10(core);
      if (record.clipped_native_samples)
        lsx_warn("native DSD transcode: channel %zu clipped %" PRIu64 " admitted samples",
            i+1,record.clipped_native_samples);
    }
  }
  if (!done) {output_eof=sox_true;rc=LSX_EFF_FATAL;}
  lsx_dsd_f64_transcode_destroy(&pipeline);
  lsx_dsd_team_destroy(team);
  if (spool.file)(void)lsx_dsd_f64_spool_close(&spool);
  sox_dsd_layout_free(layout);
  lsx_dsd_free(factors);lsx_dsd_free(expanded);lsx_dsd_free(bits);
  return rc;
}

/* ---- The binary64 effects graph (OI-PREC-01) ----
 * One source (DSD decode, WAV or FLAC), the SoX effects chain on binary64
 * samples (dsd_f64_chain.c, ordered by add_effects as for the integer graph),
 * and one sink (a PCM writer, or the composite encoder to DSF, DFF or DoP). */
typedef struct {
  sox_format_t *ft;
  pcm_f64_format format;              /* of the PCM that it gives */
  int dsd,wav,eof,use_packed;
  int stop;                           /* 1: failed, 2: and all that came is out */
  int excursion;
  uint64_t excursion_at;              /* PCM frame */
  lsx_dsd_f64_decode decoder;
  sox_dsd_decode_options_t options;
  lsx_dsd_decode profile;
  sox_dsd_packed_block_t packed;
  sox_sample_t *native;
  size_t capacity,cursor,pending;
  uint64_t native_seen,clips;
  double *cont,*ref,volume,peak;      /* ref: the reference words of a decode */
} graph_source;

static int graph_source_open(graph_source *s,int paired,size_t capacity)
{
  const lsx_dsd_plan *plan=&dsd_runtime_plan;
  lsx_pcm_f64_wav_facts wav;
  lsx_pcm_f64_flac_facts flac;
  size_t words,bytes;
  s->ft=files[0]->ft;
  s->volume=plan->inputs[0].volume;
  s->capacity=capacity;
  s->dsd=s->ft->encoding.encoding==SOX_ENCODING_DSD;
  if (s->dsd) {
    static const lsx_dsd_decode choices[]={LSX_DSD_PROFILE_MASTERING,LSX_DSD_PROFILE_WIDEBAND};
    const unsigned channels=s->ft->signal.channels;
    uint32_t native_hz=0;
    uint64_t total=0;
    size_t k;
    int known=s->ft->signal.length!=SOX_UNKNOWN_LEN && s->ft->signal.length!=SOX_UNSPEC,found=0;
    for (k=0;k<plan->step_count && !found;++k) {
      const lsx_dsd_plan_step *step=&plan->steps[k];
      found=(!strcmp(step->name,"dsdpcm") || !strcmp(step->name,"implicit_dsdpcm") ||
          !strcmp(step->name,"input_dsdpcm")) &&
          lsx_dsd_integer_rate(step->rate_after,&s->format.rate_hz);
    }
    if (!found || !lsx_dsd_integer_rate(s->ft->signal.rate,&native_hz) || !channels || channels>64 ||
        (known && s->ft->signal.length%channels)) {
      lsx_fail("binary64 graph: DSD clock or frame count is unsupported");return 0;
    }
    for (found=0,k=0;k<array_length(choices) && !found;++k) {
      const lsx_dsd_frontend_profile *f=lsx_dsd_frontend_profile_find(native_hz,choices[k]);
      found=f && plan->decoder_id && !strcmp(plan->decoder_id,f->canonical_id);
      if (found) s->profile=choices[k];
    }
    if (!found || (plan->decoder_gain!=1. && plan->decoder_gain!=2.)) {
      lsx_fail("binary64 graph: this decode profile has no binary64 front end");return 0;
    }
    s->format.channels=channels;s->format.length_known=known;s->format.total_frames=0;
    if (known) {
      total=s->ft->signal.length/channels;
      if (!lsx_dsd_count_convert(total,native_hz,s->format.rate_hz,&s->format.total_frames)) {
        lsx_fail("binary64 graph: source sample count overflows");return 0;
      }
    }
    sox_dsd_decode_options_init_extended(&s->options);
    s->options.native_hz=native_hz;
    s->options.output_hz=s->format.rate_hz;
    s->options.channels=channels;
    s->options.profile=(sox_dsd_decode_profile_t)s->profile;
    s->options.level=plan->decoder_gain==2.?SOX_DSD_LEVEL_SACD:SOX_DSD_LEVEL_PRESERVE;
    s->options.bandwidth=(sox_dsd_decode_bandwidth_t)dsd_policy.bandwidth;
    s->options.kernel_fir=dsd_policy.kernel_fir;
    if ((paired?lsx_dsd_f64_decode_init_paired:lsx_dsd_f64_decode_init)(&s->decoder,
          &s->options,known,total)!=SOX_DSD_OK) {
      lsx_fail("binary64 graph: DSD decoder initialization failed");return 0;
    }
    s->use_packed=native_packed_input() && sox_dsd_packed_supported(s->ft) &&
        !dsd_report_active && known && total;
    sox_dsd_packed_block_init(&s->packed);
    if (!s->use_packed && !(s->native=lsx_dsd_malloc(capacity*channels*sizeof(*s->native)))) return 0;
  } else if (lsx_pcm_f64_wav_query(s->ft,&wav)==PCM_F64_OK) {
    s->format=wav.stream;s->wav=1;
  } else if (lsx_pcm_f64_flac_query(s->ft,&flac)==PCM_F64_OK) s->format=flac.stream;
  else {
    lsx_fail("binary64 graph: the input needs the built-in WAV or FLAC reader");return 0;
  }
  if (!s->dsd && lsx_pcm_f64_source_precommit_issue(s->ft)) {
    lsx_fail("binary64 graph: %s",lsx_pcm_f64_source_precommit_issue(s->ft));return 0;
  }
  if (pcm_f64_frame_storage(capacity,s->format.channels,&words,&bytes)!=PCM_F64_OK ||
      !(s->cont=lsx_dsd_malloc(bytes)) || (paired && !(s->ref=lsx_dsd_malloc(bytes)))) {
    lsx_fail("binary64 graph: buffer allocation failed");return 0;
  }
  return 1;
}

/* DSD to up to capacity frames in cont and ref. */
static int graph_decode_step(graph_source *s,size_t *frames)
{
  const unsigned channels=s->format.channels;
  size_t used,made=s->capacity;
  sox_dsd_status_t st;
  if (s->stop) {
    if (lsx_dsd_f64_decode_flush_ref(&s->decoder,s->cont,s->ref,&made)!=SOX_DSD_OK || !made) {
      s->stop=2;made=0;
    }
    *frames=made;
    return 1;
  }
  if (s->cursor==s->pending && !s->eof) {
    size_t got;
    if (s->use_packed) {
      st=sox_dsd_read_packed(s->ft,s->capacity,&s->packed);
      if (st!=SOX_DSD_OK && st!=SOX_DSD_DONE) {
        lsx_fail("binary64 graph: packed DSD source read failed (%d)",(int)st);
        s->stop=1;return 1;
      }
      got=st==SOX_DSD_DONE?0:s->packed.frames*channels;
    } else {
      got=sox_read(s->ft,s->native,s->capacity*channels);
      if (!dsd_observe_input(files[0],s->native,got)) return 0;
    }
    if (got%channels || (!got && s->ft->sox_errno)) {
      lsx_fail("binary64 graph: DSD source read failed: %s",
          s->ft->sox_errno?sox_strerror(s->ft->sox_errno):"incomplete channel frame");
      s->stop=1;return 1;
    }
    s->cursor=0;s->pending=got/channels;
    if (s->decoder.length_known &&
        (uint64_t)s->pending>s->decoder.native_expected-s->native_seen) {
      lsx_fail("binary64 graph: DSD source exceeded its declared count");return 0;
    }
    s->native_seen+=s->pending;
    s->eof=!s->pending;
  }
  used=s->pending-s->cursor;
  st=s->eof?lsx_dsd_f64_decode_finish_ref(&s->decoder,s->cont,s->ref,&made):
      s->use_packed?lsx_dsd_f64_decode_process_packed_ref(&s->decoder,&s->packed,s->cursor,
          &used,s->cont,s->ref,&made):
      lsx_dsd_f64_decode_process_ref(&s->decoder,s->native+s->cursor*channels,
          &used,s->cont,s->ref,&made);
  if ((st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT && st!=SOX_DSD_DONE) ||
      (!s->eof && !used && !made) || (s->eof && st!=SOX_DSD_DONE && !made)) {
    lsx_fail("binary64 graph: DSD decoder failed (%d)",(int)st);return 0;
  }
  if (!s->eof) s->cursor+=used;
  else if (st==SOX_DSD_DONE) s->eof=2;
  *frames=made;
  return 1;
}

/* The next frames, with the input volume; 0 frames and *done at the end. */
static int graph_source_read(graph_source *s,size_t *frames,int *done)
{
  size_t i,words;
  *frames=0;*done=0;
  if (s->dsd) {
    while (!*frames && s->eof<2 && s->stop<2) if (!graph_decode_step(s,frames)) return 0;
    *done=s->eof==2;
  } else {
    pcm_f64_progress r=s->wav?lsx_pcm_f64_wav_read(s->ft,(pcm_f64_output){s->cont,s->capacity}):
        lsx_pcm_f64_flac_read(s->ft,(pcm_f64_output){s->cont,s->capacity});
    if (pcm_f64_is_failure(r.status) || (!r.produced_frames && r.status!=PCM_F64_DONE)) {
      lsx_fail("binary64 graph: input read failed: %s",pcm_f64_status_name(r.status));
      s->stop=2;return 1;
    }
    *frames=r.produced_frames;*done=r.status==PCM_F64_DONE;
  }
  words=*frames*s->format.channels;
  if (s->volume!=1.) for (i=0;i<words;++i) {
    s->cont[i]*=s->volume;
    if (s->ref) s->ref[i]*=s->volume;
  }
  /* As the ordinary DSD input adapter: the reconstructed sample after the
   * input volume, before the effects. */
  if (s->dsd) for (i=0;i<words;++i) {
    const double v=s->cont[i];
    if (!isfinite(v)) {lsx_fail("binary64 graph: nonfinite decoded sample");return 0;}
    if (fabs(v)>s->peak) s->peak=fabs(v);
    if (v>=1. || v< -1.) {
      if (s->clips!=UINT64_MAX) ++s->clips;
      if (dsd_policy.clip==LSX_DSD_CLIP_ERROR) {
        s->excursion=1;s->excursion_at=s->decoder.pcm_seen-*frames+i/s->format.channels;
        lsx_fail("binary64 graph: --dsd-clip error, reconstructed PCM excursion at frame %" PRIu64
            " channel %zu (magnitude %.9g)",s->excursion_at,i%s->format.channels,fabs(v));
        *frames=i/s->format.channels; /* those before it go on */
        s->stop=2;*done=0;
        return 1;
      }
    }
  }
  return 1;
}

static void graph_source_close(graph_source *s)
{
  lsx_dsd_f64_decode_quiesce(&s->decoder);
  if (s->dsd && s->decoder.api && (s->decoder.finished || s->decoder.pcm_seen))
    lsx_dsd_report_note_decode(s->decoder.api,s->profile,
        s->options.level==SOX_DSD_LEVEL_SACD?LSX_DSD_LEVEL_SACD:LSX_DSD_LEVEL_PRESERVE,
        s->clips,s->peak);
  if (s->dsd && s->clips && dsd_policy.clip==LSX_DSD_CLIP_WARN)
    lsx_warn("binary64 graph: %" PRIu64 " reconstructed PCM excursions (peak %.9g); values preserved for the effects",
        s->clips,s->peak);
  lsx_dsd_f64_decode_destroy(&s->decoder);
  lsx_dsd_free(s->native);lsx_dsd_free(s->cont);lsx_dsd_free(s->ref);
}

typedef enum {ROUND_UP,ROUND_AWAY,ROUND_EVEN} graph_half;
typedef struct {
  unsigned channels,round;            /* round: bits of an integer file, or 0 */
  graph_half half;
  int paired,encode,scan,reference;   /* reference: a test reads those words */
  double *pcm;                        /* frames without references, or encoder words */
  lsx_dsd_f64_encoder encoder;
  lsx_dsd_f64_spool spool;
  sox_sample_t *bits,*carrier;
  size_t carrier_samples;
  sox_effect_t *dop;
  uint64_t frames,decisions;          /* PCM frames taken, DSD frames made */
} graph_sink;

/* Sample data in one-bit frames: to the DSF/DFF writer, or packed as DoP. */
static int graph_write_bits(graph_sink *k,size_t frames)
{
  size_t at=0,total=frames*k->channels;
  if (k->scan) return 1;
  if (!k->dop) {
    if (sox_write(ofile->ft,k->bits,total)!=total) goto failed;
    output_samples+=frames;
    return 1;
  }
  while (at<total) {
    size_t in=total-at,out=k->carrier_samples;
    if (k->dop->handler.flow(k->dop,k->bits+at,k->carrier,&in,&out)!=SOX_SUCCESS || (!in && !out)) break;
    if (out && sox_write(ofile->ft,k->carrier,out)!=out) goto failed;
    output_samples+=out/k->channels;
    at+=in;
  }
  if (at==total) return 1;
failed:
  lsx_fail("binary64 graph: short or failed output write");
  return 0;
}

static int graph_drain_dop(graph_sink *k)
{
  size_t out;
  int st;
  if (!k->dop || k->scan) return 1;
  do {
    out=k->carrier_samples;
    st=k->dop->handler.drain(k->dop,k->carrier,&out);
    if (out && sox_write(ofile->ft,k->carrier,out)!=out) {
      lsx_fail("binary64 graph: short or failed output write");return 0;
    }
    output_samples+=out/k->channels;
  } while (st==SOX_SUCCESS && out);
  return 1;
}

/* Up to LSX_DSD_F64_ENCODE_INPUT frames of encoder words; 0 frames: the end. */
static int graph_encode(graph_sink *k,const double *words,size_t frames)
{
  const unsigned width=k->channels*(k->paired?2u:1u);
  const uint64_t generation=k->encoder.source_frames;
  size_t at=0;
  sox_dsd_status_t st;
  do {
    size_t taken=frames-at,made=lsx_dsd_f64_encode_capacity(&k->encoder,0);
    if (frames) st=lsx_dsd_f64_encode_process_owned(&k->encoder,words+at*width,&taken,
        generation,at,k->bits,&made);
    else {st=lsx_dsd_f64_encode_finish(&k->encoder,k->bits,&made);taken=0;}
    if ((st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT && st!=SOX_DSD_DONE) ||
        (!taken && !made && st!=SOX_DSD_DONE) || made>UINT64_MAX-k->decisions) {
      lsx_fail("binary64 graph: composite encoder failed (%d) at source frame %" PRIu64,
          (int)st,k->encoder.source_frames);
      dsd_f64_fail_detail("encode",&k->encoder);
      return 0;
    }
    if (made && !graph_write_bits(k,made)) return 0;
    k->decisions+=made;
    at+=taken;
    if (user_abort || user_skip) {lsx_fail("binary64 graph: cancelled");return 0;}
  } while (frames?at<frames:st!=SOX_DSD_DONE);
  return 1;
}
/* After a failed source: the decisions of the words that came. */
static void graph_encode_flush(graph_sink *k)
{
  size_t made;
  do {
    sox_dsd_status_t st;
    made=lsx_dsd_f64_encode_capacity(&k->encoder,0);
    st=lsx_dsd_f64_encode_flush(&k->encoder,k->bits,NULL,&made);
    if ((st!=SOX_DSD_NEED_INPUT && st!=SOX_DSD_NEED_OUTPUT) || (made && !graph_write_bits(k,made))) return;
    k->decisions+=made;
  } while (made);
}

/* An integer file gets SoX's rounding to the nearest code, so that one effect,
 * or dither, on 32-bit integers gives SoX's bytes. Only a half matters: below
 * 32 bits a writer rounds it up; at 32 bits the effects round it away from
 * zero, but rate rounds it to even. */
static void graph_round(double *pcm,size_t words,unsigned bits,graph_half half)
{
  const double full=(double)(UINT64_C(1)<<(bits-1)),step=1./full;
  size_t i;
  for (i=0;i<words;++i) {
    const double v=pcm[i]*full;
    double code=half==ROUND_EVEN?rint(v):half==ROUND_AWAY?round(v):floor(v);
    if (half==ROUND_UP && v-code>=.5) ++code;
    if (code>full-1) {code=full-1;++ofile->ft->clips;}
    else if (code< -full) {code=-full;++ofile->ft->clips;}
    pcm[i]=code*step;
  }
}

/* Output frames of the chain: the continued words, then the references. */
static int graph_sink_take(graph_sink *k,const double *frames,size_t n)
{
  const unsigned ch=k->channels,width=k->paired?2*ch:ch;
  const size_t step=k->encode?LSX_DSD_F64_ENCODE_INPUT:n;
  size_t at,i;
  unsigned c;
  for (at=0;at<n;at+=step) {
    const size_t take=min(step,n-at);
    const double *from=frames+at*width;
    if (k->paired) {
      if (k->encode) for (i=0;i<take;++i) for (c=0;c<ch;++c) {
        k->pcm[2*(i*ch+c)]=from[i*width+ch+c];
        k->pcm[2*(i*ch+c)+1]=from[i*width+c];
      } else for (i=0;i<take;++i)
        memcpy(k->pcm+i*ch,from+i*width+(k->reference?ch:0),ch*sizeof(*from));
      from=k->pcm;
    }
    if (!k->encode && k->round) {
      if (from!=k->pcm) memcpy(k->pcm,from,take*ch*sizeof(*from));
      graph_round(k->pcm,take*ch,k->round,k->half);
      from=k->pcm;
    }
    if (!k->encode) {
      pcm_f64_progress w=lsx_pcm_f64_write(ofile->ft,(pcm_f64_input){from,take});
      if (w.consumed_frames!=take || pcm_f64_is_failure(w.status)) {
        lsx_fail("binary64 graph: failed PCM write (%zu/%zu): %s %s",w.consumed_frames,take,
            pcm_f64_status_name(w.status),ofile->ft->sox_errstr);
        return 0;
      }
      output_samples+=take;
    } else {
      if (k->scan && lsx_dsd_f64_spool_append(&k->spool,from,take)!=PCM_F64_OK) {
        lsx_fail("binary64 graph: spool write failed");return 0;
      }
      if (!graph_encode(k,from,take)) return 0;
    }
    k->frames+=take;
  }
  return 1;
}

static sox_dsd_status_t graph_encoder_start(graph_sink *k,uint32_t source_hz,double headroom)
{
  const lsx_dsd_plan *plan=&dsd_runtime_plan;
  return (k->paired?lsx_dsd_f64_encode_init_selected_pair:lsx_dsd_f64_encode_init_selected)(
      &k->encoder,source_hz,plan->native_output_hz,k->channels,plan->modulator_input_scale,headroom,
      dsd_policy.clip==LSX_DSD_CLIP_WARN,plan->encoder_id,dsd_workers_for(plan->encoder_id));
}

/* Nothing touches the output path before this. */
static int graph_open_output(const graph_source *source,const sox_signalinfo_t *signal)
{
  const lsx_dsd_plan *plan=&dsd_runtime_plan;
  /* A WAV source gives its raw speaker mask to as many channels only. */
  const sox_format_t *alias=source->dsd || signal->channels!=source->ft->signal.channels?
      NULL:source->ft;
  const char *type=ofile->filetype?ofile->filetype:lsx_find_file_extension(ofile->filename);
  const sox_format_handler_t *handler=sox_write_handler(ofile->filename,ofile->filetype,NULL);
  if (plan->output_domain==LSX_DSD_NATIVE) {
    sox_signalinfo_t out=ofile->signal;
    sox_encodinginfo_t encoding=ofile->encoding;
    out.rate=plan->native_output_hz;out.channels=plan->output_channels;out.precision=1;out.length=0;
    encoding.encoding=SOX_ENCODING_DSD;encoding.bits_per_sample=1;
    lsx_dsd_memory_release(pending_output.writer_hold);pending_output.writer_hold=0;
    ofile->ft=lsx_pcm_f64_dsd_open_write(ofile->filename,&out,&encoding,ofile->filetype,
        pending_output.layout,source->ft,dsd_report_path,overwrite_permitted,dsd_p08_cancel_requested);
    discard_pending_output();
  } else if (plan->output_domain==LSX_PCM_AUDIO && pcm64_native_wav(handler,plan->output_encoding)) {
    pcm_f64_format format;
    /* A pipe needs the length first. SoX knows it unless an effect does not. */
    const int pipe=!strcmp(ofile->filename,"-") && signal->length!=SOX_UNKNOWN_LEN &&
        signal->length!=SOX_UNSPEC;
    uint32_t hz;
    if (!lsx_dsd_integer_rate(signal->rate,&hz) ||
        pcm_f64_format_init(&format,hz,signal->channels,pipe,
          pipe?signal->length/signal->channels:0)!=PCM_F64_OK) return 0;
    lsx_dsd_memory_release(pending_output.writer_hold);pending_output.writer_hold=0;
    ofile->ft=lsx_pcm_f64_wav_open_write(ofile->filename,&format,plan->output_encoding,
        plan->output_bits,ofile->encoding.reverse_bytes==MACHINE_IS_LITTLEENDIAN,
        type && !strcasecmp(type,"wavpcm")?"wavpcm":type && !strcasecmp(type,"amb")?"amb":"wav",
        pending_output.layout,alias,alias?NULL:(FILE *)source->ft->fp,
        dsd_report_path,overwrite_permitted);
    discard_pending_output();
  } else {
    if (!commit_output_file()) return 0;
    if (ofile->ft->signal.rate!=plan->output_rate ||
        ofile->ft->signal.channels!=plan->output_channels ||
        ofile->ft->encoding.encoding!=plan->output_encoding ||
        ofile->ft->encoding.bits_per_sample!=plan->output_bits) {
      lsx_fail("binary64 graph: output handler changed the planned format");return 0;
    }
    return 1;
  }
  if (ofile->ft) report_file_info(ofile);
  return ofile->ft!=NULL;
}

static int dsd_run_native_graph(void)
{
  const lsx_dsd_plan *plan=&dsd_runtime_plan;
  const int auto_headroom=dsd_policy.headroom==LSX_DSD_HEADROOM_AUTO && plan->encode_count;
  graph_source source={0};
  graph_sink sink={0};
  lsx_f64_chain *chain=NULL;
  lsx_dsd_team *team=NULL;
  sox_signalinfo_t signal;
  size_t i,capacity=0;
  uint32_t pcm_hz=0;
  uint64_t expected;
  double decoded_hz=0,headroom=1.,peak=0.;
  struct timeval progress_then={0},started={0},scanned={0},replayed={0};
  int finished=0,done=0;
  if (lsx_pcm_f64_check_dsp_env()!=PCM_F64_OK) {
    lsx_fail("binary64 graph: arithmetic environment is unsupported before output");
    return LSX_EFF_FATAL;
  }
  for (i=0;i<plan->step_count;++i)
    if (!strcmp(plan->steps[i].name,"dsdpcm") || !strcmp(plan->steps[i].name,"implicit_dsdpcm") ||
        !strcmp(plan->steps[i].name,"input_dsdpcm")) decoded_hz=plan->steps[i].rate_after;
  sink.channels=plan->output_channels;
  sink.encode=plan->encode_count!=0;
  sink.round=lsx_pcm_writer_bits(plan->output_encoding,plan->output_bits);
  sink.paired=plan->precision_graph_pairs;
  sink.reference=getenv("SOX_DSD_F64_REFERENCE")!=NULL; /* docs/dsd/DSD_DESIGN.md */
  if (sink.encode || decoded_hz) ofile->signal.length=SOX_UNKNOWN_LEN;
  /* The effects negotiate against the output's signal before it is opened.
   * A refusal below leaves the output path alone. */
  if (!prepare_graph_output()) {
    lsx_fail("DSD memory admission: writer startup cannot be admitted before graph construction");
    goto done;
  }
  if (!(chain=lsx_f64_chain_create(sink.paired,decoded_hz,plan->native_output_hz))) goto done;
  if (!effects_chain)
    effects_chain=sox_create_effects_chain(&combiner_encoding,&graph_output()->encoding);
  lsx_f64_chain_open(chain,effects_chain);
  i=add_effects(effects_chain)==SOX_SUCCESS;
  lsx_f64_chain_close();
  if (!i) goto done;
  signal=*lsx_f64_chain_signal(chain);
  sink.half=sink.round<32?ROUND_UP:lsx_f64_chain_ends_with_rate(chain)?ROUND_EVEN:ROUND_AWAY;
  if (signal.channels!=sink.channels || !lsx_dsd_integer_rate(signal.rate,&pcm_hz) ||
      (!sink.encode && signal.rate!=plan->output_rate)) {
    lsx_fail("binary64 graph: effects give %u channels at %g Hz, not the planned output",
        signal.channels,signal.rate);
    goto done;
  }
  if (!lsx_f64_chain_start(chain,&capacity) || !graph_source_open(&source,sink.paired,capacity)) goto done;
  if (!(sink.pcm=lsx_dsd_malloc((sink.encode?LSX_DSD_F64_ENCODE_INPUT:capacity)*2*
          sink.channels*sizeof(double)))) goto done;
  if (sink.encode) {
    if (dsd_policy.headroom==LSX_DSD_HEADROOM_FIXED)
      headroom=dsd_coremath_gain_from_db(-dsd_policy.headroom_db);
    else if (!auto_headroom && dsd_policy.clip==LSX_DSD_CLIP_WARN)
      headroom=lsx_pcmdsd_profile_clip_ceiling(
          lsx_pcmdsd_profile_find_id(plan->native_output_hz,plan->encoder_id))/.5;
    if (!(headroom>0.) || headroom>1. ||
        graph_encoder_start(&sink,pcm_hz,headroom)!=SOX_DSD_OK) {
      lsx_fail("binary64 graph: selected encoder could not start");goto done;
    }
    if (auto_headroom) {
      sink.scan=1;
      if ((sink.paired?lsx_dsd_f64_spool_open_pair:lsx_dsd_f64_spool_open)(&sink.spool,pcm_hz,
            sink.channels)!=PCM_F64_OK || lsx_dsd_f64_encode_scan_begin(&sink.encoder)!=SOX_DSD_OK) {
        lsx_fail("binary64 graph: cannot begin the AUTO headroom scan");goto done;
      }
    }
    if (!(sink.bits=lsx_dsd_malloc((size_t)sink.channels*LSX_DSD_F64_ENCODE_OUTPUT*sizeof(*sink.bits)))) goto done;
    if (plan->dop_count) {
      sox_effect_t *e=sox_create_effect(sox_find_effect("dop"));
      sox_signalinfo_t in=signal,out=graph_output()->signal;
      in.rate=plan->native_output_hz;in.precision=1;in.mult=NULL;in.length=SOX_UNKNOWN_LEN;
      if (lsx_effect_instantiate(effects_chain,e,&in,&out,&sink.dop)!=SOX_SUCCESS) goto done;
      free(e);
      sink.carrier_samples=(size_t)sink.channels*(LSX_DSD_F64_ENCODE_OUTPUT/16+2);
      if (!(sink.carrier=lsx_dsd_malloc(sink.carrier_samples*sizeof(*sink.carrier)))) goto done;
    }
  }
  {
    const int known=signal.length!=SOX_UNKNOWN_LEN && signal.length!=SOX_UNSPEC;
    /* rounding and effects that change their length as they run */
    const uint64_t n=known?signal.length/signal.channels+pcm_hz:0;
    team=dsd_native_team(sink.channels,sink.spool.file,n,sizeof(double)*(sink.paired?2u:1u),n,
        sink.encode?(double)plan->native_output_hz/pcm_hz*(sink.dop?.25:.125):8.);
  }
  i=source.dsd && lsx_dsd_f64_decode_threads(&source.decoder,team);
  if (sink.encode) i|=lsx_dsd_f64_encode_threads(&sink.encoder,team);
  dsd_native_team_report("binary64 graph",team,(int)i);
  if (!auto_headroom) {
    if (!graph_open_output(&source,&signal)) goto done;
    dsd_report_refused=sox_false;
    dsd_report_observe_output(ofile->ft);
  }
  if (show_progress==sox_option_default) show_progress=sox_option_no;
  input_wide_samples=source.format.length_known?source.format.total_frames:0;
  setsig(SIGTERM,sigint);setsig(SIGINT,sigint);
  gettimeofday(&started,NULL);
  while (!finished) {
    const double *frames;
    size_t n;
    if (user_abort || user_skip) {lsx_fail("binary64 graph: cancelled");goto done;}
    switch (lsx_f64_chain_pull(chain,&frames,&n)) {
    case LSX_F64_CHAIN_OUTPUT:
      if (!graph_sink_take(&sink,frames,n)) goto done;
      break;
    case LSX_F64_CHAIN_NEED_INPUT:
      if (done) {lsx_f64_chain_eof(chain);break;}
      if (source.stop==2) {
        if (sink.encode) graph_encode_flush(&sink);
        goto done;
      }
      if (!graph_source_read(&source,&n,&done)) goto done;
      read_wide_samples+=n;
      if (n && !lsx_f64_chain_push(chain,source.cont,source.ref,n)) {
        lsx_fail("binary64 graph: nonfinite input sample");goto done;
      }
      break;
    case LSX_F64_CHAIN_DONE: finished=1;break;
    default: goto done;
    }
    if (show_progress && since(&progress_then,.1,sox_false)) {
      fprintf(stderr,"\rbinary64 graph: %.1f%%, %" PRIu64 " frames written",
          input_wide_samples?100.*read_wide_samples/input_wide_samples:0.,(uint64_t)output_samples);
      fflush(stderr);
    }
  }
  finished=0;
  if (sink.encode && !graph_encode(&sink,NULL,0)) goto done;
  if (auto_headroom) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(&sink.encoder,0);
    const lsx_pcmdsd_profile *profile=lsx_pcmdsd_profile_of(core);
    char backend[48]={0};
    const char *kernel=lsx_pcmdsd_kernel_name(core);
    const uint64_t scanned_bits=sink.decisions;
    pcm_f64_progress read;
    gettimeofday(&scanned,NULL);
    if (kernel) strncpy(backend,kernel,sizeof(backend)-1);
    if (!profile || !kernel || lsx_dsd_f64_encode_scan_peak(&sink.encoder,&peak)!=SOX_DSD_OK ||
        lsx_dsd_f64_encode_headroom_gain(&sink.encoder,peak,&headroom)!=SOX_DSD_OK ||
        sink.spool.frames!=sink.frames || lsx_dsd_f64_spool_rewind(&sink.spool)!=PCM_F64_OK) {
      lsx_fail("binary64 graph: AUTO headroom scan failed");goto done;
    }
    lsx_dsd_f64_encode_destroy(&sink.encoder);
    if (graph_encoder_start(&sink,pcm_hz,headroom)!=SOX_DSD_OK ||
        !dsd_p07_same_model(&sink.encoder,profile->id,backend) ||
        !graph_open_output(&source,&signal)) goto done;
    dsd_report_refused=sox_false;
    dsd_report_observe_output(ofile->ft);
    lsx_dsd_f64_encode_threads(&sink.encoder,team);
    sink.scan=0;sink.decisions=0;
    do {
      read=lsx_dsd_f64_spool_read(&sink.spool,sink.pcm,LSX_DSD_F64_ENCODE_INPUT);
      if (pcm_f64_is_failure(read.status) ||
          (read.produced_frames && !graph_encode(&sink,sink.pcm,read.produced_frames))) goto done;
    } while (read.status!=PCM_F64_DONE);
    if (!graph_encode(&sink,NULL,0) || sink.decisions!=scanned_bits) goto done;
    gettimeofday(&replayed,NULL);
    lsx_dsd_report_note_headroom(peak,headroom,sink.spool.frames,scanned_bits,pcm_hz,
        sink.channels,profile->id,backend,dsd_p07_seconds(&started,&scanned),
        dsd_p07_seconds(&scanned,&replayed));
  }
  if (sink.encode && (!graph_drain_dop(&sink) ||
      !lsx_dsd_count_convert(sink.frames,pcm_hz,plan->native_output_hz,&expected) ||
      expected!=sink.decisions)) {
    lsx_fail("binary64 graph: encoded frame count differs from the source");goto done;
  }
  if (show_progress)
    fprintf(stderr,"\rbinary64 graph: 100.0%%, %" PRIu64 " frames written\n",(uint64_t)output_samples);
  finished=1;
done:
  lsx_dsd_f64_encode_quiesce(&sink.encoder);
  for (i=0;i<sink.encoder.channels;++i) {
    const lsx_pcmdsd *core=lsx_dsd_f64_encode_channel(&sink.encoder,(unsigned)i);
    lsx_pcmdsd_report record={0};
    if (!core || lsx_pcmdsd_report_get(core,&record)!=SOX_DSD_OK) continue;
    lsx_dsd_report_note_encode(core);
    lsx_pcmdsd_warn_workers(core);
    lsx_pcmdsd_warn_sdm10(core);
    if (record.clipped_native_samples)
      lsx_warn("binary64 graph: clipped %" PRIu64 " admitted native samples on channel %zu",
          record.clipped_native_samples,i+1);
  }
  lsx_dsd_f64_decode_quiesce(&source.decoder);
  if (source.excursion) dsd_decode_failed_at(files[0],&source.decoder,source.excursion_at);
  else if (sink.encoder.channels && source.decoder.api)
    dsd_encode_failed(files[0],&source.decoder,&sink.encoder);
  graph_source_close(&source);
  lsx_dsd_f64_encode_destroy(&sink.encoder);
  lsx_dsd_team_destroy(team);
  if (sink.spool.file) (void)lsx_dsd_f64_spool_close(&sink.spool);
  if (sink.dop) sox_delete_effect(sink.dop);
  lsx_f64_chain_destroy(chain);
  lsx_dsd_free(sink.pcm);lsx_dsd_free(sink.bits);lsx_dsd_free(sink.carrier);
  if (!finished) output_eof=sox_true;
  return finished?SOX_EOF:LSX_EFF_FATAL;
}

/* Reserve the writer's accounted instance and format storage while the
 * direct implicit decoder is constructed. The real graph starts only
 * after this check; no output descriptor is acquired by this probe.
 * The paired decoder is per-channel, so probe all channels concurrently
 * in the ledger (not one channel at a time). The extra graph allowance
 * covers the output/combiner/effect/interleave buffers, and a separately
 * derived conservative allowance for the common nonidentity SRC.
 *
 * This is limited to the single implicit decoder: arbitrary effect chains
 * and native runners need their own complete flow allocation bounds. */
static int direct_decode_memory_admit(void)
{
  const lsx_dsd_plan *p=&dsd_runtime_plan;
  const sox_format_handler_t *handler;
  const lsx_dsd_plan_step *step=NULL;
  const lsx_dsd_frontend_profile *profile;
  sox_dsd_decode_options_t opts;
  sox_dsd_decoder_t *probe[64]={0};
  const char *type=NULL;
  uint64_t used=lsx_dsd_memory_used(),hold=0,graph,format_bytes;
  size_t i, made=0;
  int ok=0;
  if (!lsx_dsd_memory_active() || !dsd_runtime_active || dsd_native_pcm_active ||
      input_count!=1 || eff_chain_count!=1 || nuser_effects[current_eff_chain] ||
      p->graph_decode_count!=1 || p->input_decode_count || p->encode_count ||
      p->dop_count || p->output_domain!=LSX_PCM_AUDIO ||
      p->combiner_channels!=p->output_channels || !p->combiner_channels ||
      p->combiner_channels>array_length(probe) || is_guarded)
    return 1;
  handler=sox_write_handler(ofile->filename,ofile->filetype,&type);
  if (!handler || !type || (!lsx_dsd_codec_handler(handler) &&
      strcmp(handler->names[0],"wav"))) return 1;
  for(i=0;i<p->step_count;++i)
    if(!strcmp(p->steps[i].name,"implicit_dsdpcm")) {step=&p->steps[i];break;}
  if(!step || !isfinite(step->rate_before) || !isfinite(step->rate_after) ||
      step->rate_before<1 || step->rate_before>UINT32_MAX ||
      step->rate_after<1 || step->rate_after>UINT32_MAX) return 1;
  profile=lsx_dsd_frontend_profile_find((uint32_t)step->rate_before,dsd_policy.decode);
  if(!profile) return 1;
  /* Match open_write's format object, metadata, private handler storage
   * and stdio claim. The five graph buffers cover input, decoder,
   * optional dither, output and interleave (including allocation headers
   * and small layout/permutation metadata in the separate 64 KiB margin). */
  if(sox_globals.bufsiz>(UINT64_MAX-65536)/(5*sizeof(sox_sample_t)))
    return 0;
  graph=(uint64_t)sox_globals.bufsiz*5*sizeof(sox_sample_t)+65536;
  format_bytes=sizeof(sox_format_t)+strlen(ofile->filename)+strlen(type)+2;
  if(handler->priv_size>UINT64_MAX-format_bytes)return 0;
  format_bytes+=handler->priv_size;
  if(!(handler->flags&SOX_FILE_NOSTDIO)) {
    uint64_t stream=max(sox_globals.bufsiz,(size_t)BUFSIZ);
    if(stream>UINT64_MAX-format_bytes)return 0;
    format_bytes+=stream;
  }
  if(format_bytes>UINT64_MAX-graph)return 0;
  graph+=format_bytes;
  if(step->rate_after!=profile->intermediate_hz) {
    /* For this direct decoder the SRC feeds one intermediate frame at a
     * time and flushes in 128-frame batches. Retain an additional MiB
     * per channel for stage FIFO, paired input/output scratch and realloc
     * overlap. This is not a universal rate-stage bound. */
    if((uint64_t)p->combiner_channels*1024*1024>UINT64_MAX-graph)return 0;
    graph+=(uint64_t)p->combiner_channels*1024*1024;
  }
  if(!lsx_dsd_memory_claim(graph))return 0;
  hold=graph;
  if(!lsx_dsd_codec_admit(handler,&ofile->signal,0))goto done;
  hold=lsx_dsd_memory_used()-used;
  sox_dsd_decode_options_init(&opts);
  opts.native_hz=(uint32_t)step->rate_before;
  opts.output_hz=(uint32_t)step->rate_after;
  opts.channels=1;
  opts.profile=(sox_dsd_decode_profile_t)dsd_policy.decode;
  opts.level=(sox_dsd_decode_level_t)dsd_policy.level;
  opts.bandwidth=(sox_dsd_decode_bandwidth_t)dsd_policy.bandwidth;
  for(i=0;i<p->combiner_channels;++i) {
    if(lsx_dsd_decoder_create_paired(&opts,&probe[i])!=SOX_DSD_OK) {
      /* Preserve the ordinary handling of non-admission failures. */
      ok=!lsx_dsd_memory_refused();goto done;
    }
    ++made;
  }
  ok=1;
done:
  while(made)sox_dsd_decoder_destroy(probe[--made]);
  lsx_dsd_memory_release(hold);
  return ok;
}

/* For the decoders, before the first input: whether the source may use other
 * blocks, and for their worker team what the graph can still claim. An output in memory counts with its
 * size; with an effect that can make it longer, the size is unknown. */
static void standard_graph_decoders(void)
{
  static char const *const kept[]={"allpass","band","bandpass","bandreject","bass","biquad",
    "channels","compand","contrast","dcshift","deemph","dither","dsdpcm","equalizer","fade","fir",
    "firfit","gain","highpass","hilbert","loudness","lowpass","mcompand","norm","overdrive","pcmdsd",
    "rate","remix","riaa","sinc","stat","stats","swap","treble","tremolo","trim","vol"};
  const sox_format_t *out=ofile->ft;
  const unsigned bits=out->encoding.bits_per_sample;
  unsigned channels=out->signal.channels;
  double seconds=0.,bytes;
  /* Two writers make other bytes of the same samples in other blocks, and a
   * plugin may: there the decoder's flows keep their blocks, without the
   * team. Every other writer and effect was compared. */
  int any_blocks=strcmp(out->handler.names[0],"vorbis") && strcmp(out->handler.names[0],"mul");
  size_t i,j;
  for (i=0;i<input_count;++i) {
    const sox_signalinfo_t *in=&files[i]->ft->signal;
    const double one=(double)in->length/max(in->channels,1u)/in->rate;
    channels=max(channels,in->channels);
    if (!in->length || in->length==SOX_UNSPEC || in->length==SOX_UNKNOWN_LEN) seconds=HUGE_VAL;
    else seconds=is_serial(combine_method)?seconds+one:max(seconds,one);
  }
  for (i=1;i+1<effects_chain->length;++i) {  /* not the input and the output */
    for (j=0;j<array_length(kept) && strcmp(kept[j],effects_chain->effects[i]->handler.name);++j);
    if (j==array_length(kept)) seconds=HUGE_VAL;
    if (!strcmp(effects_chain->effects[i]->handler.name,"ladspa")) any_blocks=0;
  }
  bytes=seconds*out->signal.rate*out->signal.channels*(bits?bits:64)/8+out->signal.channels*16384.+1048576.;
  lsx_dsd_memory_optional(channels,NULL,0,ofile->filename,bytes<4e18?(uint64_t)bytes:UINT64_MAX);
  lsx_dsdpcm_engine_allow(any_blocks);
}

static int process(void)
{         /* Input(s) -> Balancing -> Combiner -> Effects -> Output */
  int flow_status, graph_prepared=0;

  /* Activate report capture before effect parsing/preflight so a rejected
   * strict64 graph produces a truthful refusal receipt. Report preflight
   * never touches the audio output, and remains idempotent below. */
  if (precision_requested==LSX_PRECISION_64 && dsd_report_path && !dsd_plan_only) {
    dsd_report_preflight_destination();
  }
  create_user_effects();

  calculate_combiner_signal_parameters();
  set_combiner_and_output_encoding_parameters();
  calculate_output_signal_parameters();
  preflight_dsd();
  if (dsd_runtime_active && lsx_dsd_memory_active()) {
    /* P86 owner physical cgroup peaks were 5.5 MiB encode, 9.1
     * MiB WAV/8.7 MiB FLAC decode, and 12.9 MiB high-rate transcode
     * (including the other unit processes). Keep 10/13/24 MiB floors:
     * the 13 MiB decode floor exceeds both cgroup peaks, while full RSS
     * includes mapped file pages already accounted as external charges.
     * The tiered admission reserve and 8 MiB per opt-in additional
     * worker remain conservative: the owner measurements do not bound
     * arbitrary worker stacks. Charge runtime, dirty cache and untracked
     * worker/graph allocations, not the whole-resident floor itself. */
    const uint64_t mib=UINT64_C(1024)*1024;
    uint64_t minimum=10*mib, allowance=4*mib, buffers, workers=0;
    unsigned max_channels=dsd_runtime_plan.output_channels;
    size_t j;
    for (j=0;j<input_count;++j) {
      if (files[j]->ft->signal.channels>max_channels)
        max_channels=files[j]->ft->signal.channels;
      if (files[j]->ft->encoding.encoding==SOX_ENCODING_DSD &&
          dsd_runtime_plan.output_domain!=LSX_DSD_NATIVE)minimum=13*mib;
      if (files[j]->ft->encoding.encoding==SOX_ENCODING_DSD &&
          files[j]->ft->signal.rate>=22579200)minimum=24*mib;
    }
    if (dsd_runtime_plan.output_domain==LSX_DSD_NATIVE &&
        dsd_runtime_plan.output_rate>=22579200)minimum=24*mib;
#ifdef HAVE_OPENMP
    /* The native binary64 runners fall back to serial operation; their
     * team charges its own workers and buffers when it starts. */
    if (sox_globals.use_threads && !dsd_native_pcm_active)
      workers=(uint64_t)max(0,min((int)max_channels,min(omp_get_max_threads(),omp_get_num_procs()))-1);
#endif
    if (dsd_runtime_plan.encoder_id &&
        (!strcmp(dsd_runtime_plan.encoder_id,lsx_dsd_encode_id_SDM7) ||
         !strcmp(dsd_runtime_plan.encoder_id,lsx_dsd_encode_id_SDM12)))
      workers+=(uint64_t)max_channels*dsd_workers_for(dsd_runtime_plan.encoder_id);
    if (input_count>=UINT64_MAX/sizeof(sox_sample_t)-2 ||
        (uint64_t)sox_globals.bufsiz>UINT64_MAX/((input_count+2)*sizeof(sox_sample_t))) {
      lsx_fail("DSD resident admission: buffer extent overflow");exit(2);
    }
    /* Native coordinator buffers are individually charged at allocation.
     * Keep only the legacy graph allowance on other paths. */
    buffers=dsd_native_pcm_active?0:(uint64_t)sox_globals.bufsiz*(input_count+2)*sizeof(sox_sample_t);
    if (workers>(UINT64_MAX-allowance)/(8*mib) ||
        buffers>UINT64_MAX-allowance-workers*8*mib ||
        !lsx_dsd_resident_admit(minimum,allowance+workers*8*mib+buffers))exit(2);
  }
  dsd_report_preflight_destination();
  if (dsd_native_pcm_active) {
    int result=dsd_runtime_plan.precision_graph?dsd_run_native_graph():
        dsd_runtime_plan.output_domain!=LSX_DSD_NATIVE?
        dsd_run_native_pcm():
        dsd_runtime_plan.precision_route &&
        !strcmp(dsd_runtime_plan.precision_route,"native-binary64-transcode")?
            dsd_run_native_transcode():dsd_run_native_encode();
    size_t i;
    for (i=0;i<nuser_effects[current_eff_chain];i++) {
      discard_user_effect(user_efftab[i]);
      user_efftab[i]=NULL;
    }
    return result;
  }
  if (!direct_decode_memory_admit()) {
    lsx_fail("DSD memory admission: direct codec decode graph cannot fit before output open");
    exit(2);
  }
  if (dsd_runtime_active && lsx_dsd_memory_active() && !save_output_eff) {
    size_t e,f;
    if (!prepare_graph_output()) {
      lsx_fail("DSD memory admission: writer startup cannot be admitted before graph construction");
      exit(2);
    }
    /* In the historical order the writer starts before the effects.
     * Vorbis is the only output handler consuming sox_globals.ranqd1:
     * one draw for its Ogg serial. Reserve that draw before starting any
     * effects; all other writers consume none. The real open replays
     * only its part of the sequence after admission. This also preserves
     * dither's per-flow seeds and the lane's shadow save/restore. */
    pending_output.rng_at_open=sox_globals.ranqd1;
    if (!strcmp(pending_output.preview.handler.names[0],"vorbis"))
      (void)RANQD1;
    pending_output.graph_started=1;
    if (!effects_chain)
      effects_chain=sox_create_effects_chain(&combiner_encoding,&graph_output()->encoding);
    else effects_chain->out_enc=&graph_output()->encoding;
    if (add_effects(effects_chain)!=SOX_SUCCESS) return LSX_EFF_FATAL;
    if (lsx_effects_prepare_buffers(effects_chain)!=SOX_SUCCESS) return LSX_EFF_FATAL;
    graph_prepared=1;
    if (!commit_output_file()) exit(2);
    /* The prepared effects refer to equivalent negotiated metadata.
     * Rebind their public encoding pointers to the actual writer. */
    effects_chain->out_enc=&ofile->ft->encoding;
    for (e=0;e<effects_chain->length;++e)
      for (f=0;f<effects_chain->effects[e]->flows;++f)
        effects_chain->effects[e][f].out_encoding=effects_chain->out_enc;
  } else open_output_file();
  dsd_report_observe_output(ofile->ft);
  dsd_report_check_open_output_alias();
  if (dsd_runtime_active &&
      (ofile->ft->signal.rate!=dsd_runtime_plan.output_rate ||
       ofile->ft->signal.channels!=dsd_runtime_plan.output_channels ||
       ofile->ft->encoding.encoding!=dsd_runtime_plan.output_encoding ||
       ofile->ft->encoding.bits_per_sample!=dsd_runtime_plan.output_bits)) {
    lsx_fail("P08: output handler disagrees with preflight domain/rate/channel/encoding");
    exit(2);
  }

  if (!graph_prepared) {
    if (!effects_chain)
      effects_chain = sox_create_effects_chain(&combiner_encoding,
                                               &ofile->ft->encoding);
    if (add_effects(effects_chain)!=SOX_SUCCESS) return LSX_EFF_FATAL;
  }

  if (very_first_effchain)
    optimize_trim();

#if defined(HAVE_TERMIOS_H) || defined(HAVE_CONIO_H)
  if (stdin_is_a_tty) {
    if (show_progress && is_player && !interactive) {
      lsx_debug("automatically entering interactive mode");
      interactive = sox_true;
    }
  } else if (interactive) {
    /* User called for interactive mode, but ... */
    lsx_warn("standard input has to be a terminal for interactive mode");
    interactive = sox_false;
  }
#endif
#ifdef HAVE_TERMIOS_H
  /* Prepare terminal for interactive mode and save the original termios
     settings. Do this only once, otherwise the "original" settings won't
     be original anymore after a second call to process() (next/restarted
     effects chain). */
  if (interactive && !original_termios_saved) {
    struct termios modified_termios;

    original_termios_saved = sox_true;
    tcgetattr(fileno(stdin), &original_termios);
    modified_termios = original_termios;
    modified_termios.c_lflag &= ~(ICANON | ECHO);
    modified_termios.c_cc[VMIN] = modified_termios.c_cc[VTIME] = 0;
    tcsetattr(fileno(stdin), TCSANOW, &modified_termios);
  }
#endif
#if defined(F_GETFL) && defined(F_SETFL) && defined(O_NONBLOCK)
  if (interactive) {
    int fd = fileno(stdin);
    int flags = fcntl(fd, F_GETFL);
    if (flags == -1) {
      lsx_warn("error getting flags on stdin descriptor: %s", strerror(errno));
    } else if (!(flags & O_NONBLOCK)) {
      if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1)
        lsx_warn("error setting non-blocking on stdin: %s", strerror(errno));
    }
  }
#endif

#ifdef TIOCGWINSZ
  get_termwidth(0);
#ifdef SIGWINCH
  setsig(SIGWINCH, get_termwidth);
#endif
#endif

  if (dsd_runtime_active) standard_graph_decoders();
  setsig(SIGTERM, sigint); /* Stop gracefully, as soon as we possibly can. */
  setsig(SIGINT , sigint); /* Either skip current input or behave as SIGTERM. */
  if (very_first_effchain) {
    struct timeval now;
    double d;
    gettimeofday(&now, NULL);
    d = now.tv_sec - load_timeofday.tv_sec + (now.tv_usec - load_timeofday.tv_usec) / TIME_FRAC;
    lsx_debug("start-up time = %g", d);
  }
  flow_status = graph_prepared ?
      lsx_flow_effects_prepared(effects_chain,update_status,NULL) :
      sox_flow_effects(effects_chain, update_status, NULL);
  {
    size_t j;
    for(j=0;j<input_count;++j)
      if(lsx_dff_dst_failed(files[j]->ft))return LSX_EFF_FATAL;
  }

  /* Don't return SOX_EOF if
   * 1) input reach EOF and there are more input files to process or
   * 2) output didn't return EOF (disk full?) there are more
   *    effect chains.
   * For case #2, something else must decide when to stop processing.
   */
  if (flow_status != LSX_EFF_FATAL &&
      ((input_eof && current_input < input_count) ||
      (!output_eof && current_eff_chain < eff_chain_count)))
    flow_status = SOX_SUCCESS;

  return flow_status;
}

static void display_SoX_version(FILE * file)
{
#if HAVE_SYS_UTSNAME_H
  struct utsname uts;
#endif
  const sox_version_info_t* info = sox_version_info();

  /* SoX DSD numbers its own releases; the sox_ng release this tree was
   * synchronised with is tracked separately in configure.ac. */
#ifdef VERSION
  fprintf(file, "%s:      SoX DSD v%s\n",
      sox_globals.myname, VERSION);
#else
  fprintf(file, "%s:      SoX DSD v%s%s%s\n",
      sox_globals.myname,
      info->version,
      info->version_extra ? "-" : "",
      info->version_extra ? info->version_extra : "");
#endif

  if (sox_globals.verbosity > 3) {
    if (info->distro)
      fprintf(file, "issue:    %s\n", info->distro);
#if HAVE_SYS_UTSNAME_H
    if (!uname(&uts))
      fprintf(file, "uname:    %s %s %s %s %s\n", uts.sysname, uts.nodename,
          uts.release, uts.version, uts.machine);
#endif
    if (info->compiler)
        fprintf(file, "compiler: %s\n", info->compiler);
    if (info->arch)
        fprintf(file, "arch:     %s\n", info->arch);
  }
}

static int strcmp_p(const void *p1, const void *p2)
{
  return strcmp(*(const char **)p1, *(const char **)p2);
}

static void display_supported_formats(void)
{
  size_t i, formats;
  char const * * format_list;
  char const * const * names;

  sox_format_init();
  for (i = formats = 0; sox_format_fns[i].fn; ++i) {
    char const * const *names = sox_format_fns[i].fn()->names;
    while (*names++)
      formats++;
  }
  lsx_valloc(format_list, formats);

  printf("AUDIO FILE FORMATS:");
  for (i = formats = 0; sox_format_fns[i].fn; ++i) {
    sox_format_handler_t const * handler = sox_format_fns[i].fn();
    if (!(handler->flags & SOX_FILE_DEVICE))
      for (names = handler->names; *names; ++names)
        if (!strchr(*names, '/'))
          format_list[formats++] = *names;
  }
  qsort((void*)format_list, formats, sizeof(*format_list), strcmp_p);
  for (i = 0; i < formats; i++)
    /* Only list duplicates once */
    if (i == 0 || (i > 0 && strcmp(format_list[i], format_list[i - 1])))
      printf(" %s", format_list[i]);
  putchar('\n');

  printf("PLAYLIST FORMATS: m3u pls\nAUDIO DEVICE DRIVERS:");
  for (i = formats = 0; sox_format_fns[i].fn; ++i) {
    sox_format_handler_t const * handler = sox_format_fns[i].fn();
    if ((handler->flags & SOX_FILE_DEVICE) && !(handler->flags & SOX_FILE_PHONY))
      for (names = handler->names; *names; ++names)
        format_list[formats++] = *names;
  }
  qsort((void*)format_list, formats, sizeof(*format_list), strcmp_p);
  for (i = 0; i < formats; i++)
    printf(" %s", format_list[i]);
  putchar('\n');

  free((void*)format_list);
}

static void display_supported_effects(void)
{
  size_t i;
  const sox_effect_handler_t *e;

  printf("EFFECTS:");
  for (i = 0; sox_effect_fns[i]; i++) {
    e = sox_effect_fns[i]();
    if (e && e->name && !(e->flags & SOX_EFF_INTERNAL))
      printf(" %s", e->name);
  }
  putchar('\n');
}

static void display_dsd_help(void)
{
  puts("SoX DSD: ordinary SoX syntax, automatic DSD conversion\n"
       "  sox input.dsf output.wav               Reconstruct DSD as PCM\n"
       "  sox input.dsf -r 96k -b 24 output.wav  Set PCM output rate and depth\n"
       "  sox input.wav -r dsd128 output.dsf    Encode DSD128\n"
       "  sox --headroom 2 in.wav out.dsf      Cut encoder input by 2 dB\n"
       "  sox --auto-headroom in.wav out.dsf   Measure and prevent encoder clipping\n"
       "  sox input.dsf output.dff               Repack native DSD bits\n"
       "  sox --dop input.dsf output.wav        Package DSD over PCM (24-bit)\n"
       "  sox --plan input.dsf output.wav       Inspect the processing graph\n"
       "  sox --precision 64 input.dsf output.wav  Process in binary64 (see sox(1))\n"
       "  sox --report run.json input.dsf output.wav  Convert and report\n"
       "\n"
       "Automatic decoding uses unified mastering filters (1.1.2 at DSD256+). Advanced\n"
       "controls: --decode PROFILE, --encode PROFILE, --dsd-bandwidth adapt|strict,\n"
       "--dsd-level preserve|sacd, --dsd-clip warn|error, --dsd-mode auto|native.\n"
       "--encode " LSX_DSD_ENCODE_HELP "\n"
       "Default/mastering selects the per-rate default; sdm8 selects v3 at DSD64/128.\n"
       "SDM-7 (R13) at DSD64: development-selectable; --sdm7-workers 0..3 per channel (default 3).\n"
       "SDM-10 (R9) at DSD64 only; owner-qualified, sustained near-full-scale DC may be unstable.\n"
       "SDM-12 (R16) at DSD64: --sdm12-workers 0..3 per channel (default 3).\n"
       "Legacy sdm -f sdm-8 is a separate low-level effect.\n"
       "Use --help-effect dsdpcm or pcmdsd for explicit effects.\n"
       "DoP carrier rate = DSD bit clock / 16; no resampling or PCM effects.\n"
       "Supported native clock labels: dsd64, dsd128, dsd256, dsd512, dsd1024.");
}

static void usage(void)
{
  const sox_version_info_t * info = sox_version_info();
  size_t i;
  static char const * const lines1[] = {
"SPECIAL FILENAMES (infile, outfile):",
"-                        Pipe/redirect input/output (stdin/stdout); may need -t",
"-d, --default-device     Use the default audio device (where available)",
"-n, --null               Use the `null' file handler; e.g. with synth effect",
"-p, --sox-pipe           Alias for `-t sox -'"
  };
  static char const * const linesPopen[] = {
"\nSPECIAL FILENAMES (infile only):",
"\"|program [options] ...\" Pipe input from external program (where supported)",
"http://server/file       Use the given URL as input file (where supported)"
  };
  static char const * const lines2[] = {
"",
"GLOBAL OPTIONS (gopts) (can be specified at any point before the first effect):",
"--buffer BYTES           Set the size of all processing buffers (default 8192)",
"--clobber                Don't prompt to overwrite output file (default)",
"--no-clobber             Prompt to overwrite output file",
"--combine concatenate    Concatenate all input files (default for sox, rec)",
"--combine sequence       Sequence all input files (default for play)",
"--combine mix, -m        Mix multiple input files",
"--combine mix-power      Mix to equal power",
"--combine merge, -M      Merge multiple input files",
"-D, --no-dither          Don't dither automatically",
"--dft-min NUM            Minimum size (log2) for DFT processing (default 10)",
"--dsd-layout ROLES       Comma-separated output role assignment: FL,FR,FC,LFE,BL,BR,SL,SR,MONO",
"--dsd-layout-loss error|warn  Reject channel-identity loss (default), or warn",
"--dsd-mode auto|native|legacy  DSD planning is mandatory in all modes; native forbids PCM",
"--precision auto|64|32 Native PCM precision policy; -b remains file encoding",
"--sdm-guard on|off       Fail-closed legacy 1-bit modulator check; costs CPU (default off)",
"--decode mastering|wideband|decode.<profile>.dsdNNN",
"                         DSD reconstruction profile (default unified mastering)",
"--encode " LSX_DSD_ENCODE_HELP "  DSD modulation profile",
"--sdm7-workers 0|1|2|3   Speculative workers per SDM-7 channel (default 3)",
"--sdm12-workers 0|1|2|3  Speculative workers per SDM-12 channel (default 3)",
"                         Up to 4 physical cores per concurrent channel; shortfall warns, encoding continues",
"                         Mastering encoding is active for native DSD64 to DSD1024; guards remain enforced",
"--dsd-level preserve|sacd  Decoder level convention",
"--dsd-clip warn|error    Warn/clip interpolated DSD overs (default) or refuse",
"--headroom DB            Cut PCM-to-DSD level by DB (nonnegative dB, no normalization)",
"--auto-headroom          Measure peak and cut to warning ceiling (two passes)",
"--dsd-bandwidth adapt|strict  PCM reconstruction passband policy",
"--report PATH           Write a JSON conversion report (or - for stdout)",
"--plan                  Show JSON conversion plan without creating audio",
"--dop                   Package native DSD as 24-bit WAV DoP transport",
"--help-dsd              Show simple DSD conversion examples and advanced controls",
"--effects-file FILENAME  File containing effects and options",
"-G, --guard              Use temporary files to guard against clipping",
"-h, --help               Display version number and usage information",
"-h NAME                  Show info of effect or format NAME",
"--help-effect NAME       Show usage of effect NAME, or NAME=all for all",
"--help-format NAME       Show info on format NAME, or NAME=all for all",
"--i, --info              Behave as soxi(1)",
"--input-buffer BYTES     Override the input buffer size (default: as --buffer)",
"--interactive            Be interactive (on when playing or with --keymap)",
"--keymap X:effect.param(+|-|*|/|=)N",
"                         When key X is pressed, adjust the effect's parameter",
"                         linearly, logarithmically or set it to a value",
  };
  static char const * const linesMagic[] = {
"--magic                  Use `magic' file-type detection"
  };
  static char const * const linesThreads[] = {
"--multi-threaded         Enable parallel effects channels processing"
  };
  static char const * const lines3[] = {
"--norm                   Guard (see --guard) and normalize",
"--play-rate-arg ARG      Default `rate' argument for auto-resample with `play'",
"--plot gnuplot|octave    Generate script to plot response of filter effect",
"-q, --no-show-progress   Run in quiet mode, the opposite of -S",
"--replay-gain track|album|off  Default: off (sox, rec), track (play)",
"-R                       Use default random numbers (same on each run of SoX)",
"-S, --show-progress      Display progress while processing audio data",
"--multi-threaded         Enable parallel effects channels processing",
"--temp DIRECTORY         Specify the directory to use for temporary files",
"-T, --combine multiply   Multiply samples of corresponding channels from all",
"                         input files (instead of concatenating)",
"--version                Display version number of SoX and exit",
"-V[LEVEL]                Increment or set verbosity level (default 2); levels:",
"                           1: failure messages",
"                           2: warnings",
"                           3: details of processing",
"                           4-6: increasing levels of debug messages",
"FORMAT OPTIONS (fopts):",
"Input file format options need only be supplied for files that are headerless.",
"Output files will have the same format as the input file where possible and not",
"overridden by any of various means including providing output format options.",
"",
"-v|--volume FACTOR       Input file volume adjustment factor (real number)",
"--ignore-length          Ignore input file length given in header; read to EOF",
"-t|--type FILETYPE       File type of audio",
"-e|--encoding ENCODING   Set encoding (ENCODING may be one of signed-integer,",
"                         unsigned-integer, floating-point, mu-law, a-law,",
"                         ima-adpcm, ms-adpcm, gsm-full-rate)",
"-b|--bits BITS           Encoded sample size in bits",
"-N|--reverse-nibbles     Encoded nibble-order",
"-X|--reverse-bits        Encoded bit-order",
"--endian little|big|swap Encoded byte-order; swap means opposite to default",
"-L/-B/-x                 Short options for the above",
"-c|--channels CHANNELS   Number of channels of audio data; e.g. 2 = stereo",
"-r|--rate RATE           Sample rate (e.g. 96k, or dsd128 for DSD output)",
"-C|--compression FACTOR  Compression factor for output format",
"--add-comment TEXT       Append output file comment",
"--comment TEXT           Specify comment text for the output file",
"--comment-file FILENAME  File containing comment text for the output file",
#if HAVE_GLOB_H
"--no-glob                Don't `glob' wildcard match the following filename",
#endif
""};

  if (!(sox_globals.verbosity > 2)) {
    display_SoX_version(stdout);
    putchar('\n');
  }

  printf("Usage summary: [gopts] [[fopts] infile]... [fopts]%s [effect [effopt]]...\n\n",
         sox_mode == sox_play? "" : " outfile");
  for (i = 0; i < array_length(lines1); ++i)
    puts(lines1[i]);
  if (info->flags & sox_version_have_popen)
    for (i = 0; i < array_length(linesPopen); ++i)
      puts(linesPopen[i]);
  for (i = 0; i < array_length(lines2); ++i)
    puts(lines2[i]);
  if (info->flags & sox_version_have_magic)
    for (i = 0; i < array_length(linesMagic); ++i)
      puts(linesMagic[i]);
  if (info->flags & sox_version_have_threads)
    for (i = 0; i < array_length(linesThreads); ++i)
      puts(linesThreads[i]);
  for (i = 0; i < array_length(lines3); ++i)
    puts(lines3[i]);
  display_supported_formats();
  display_supported_effects();
  printf("EFFECT OPTIONS: effect dependent; see --help-effect\n");
}

static int usage_effect(char const * name)
{
  size_t i;

  if (strcmp("all", name) && !sox_find_effect(name)) {
    printf("Cannot find an effect called `%s'\n", name);
    display_supported_effects();
    return SOX_EOF;
  }
  else {
    sox_bool first = sox_true;

    for (i = 0; sox_effect_fns[i]; i++) {
      const sox_effect_handler_t *e = sox_effect_fns[i]();
      if (e && e->name &&
          /* Don't list internal effects in "all" output but do so
           * if they explicitly ask for --help-effect input or output */
          ((!strcmp("all", name) && !(e->flags & SOX_EFF_INTERNAL)) ||
           !strcmp(e->name, name))) {
        char const * * linep;
        if (first) first = sox_false;
        else printf("\n");
        printf("%s %s\n", e->name, e->usage? e->usage : "");
        linep = (char const * *) e->extra_usage;
        if (linep)
          while (*linep)
            printf("  %s\n", *linep++);
        if (e->flags & SOX_EFF_INTERNAL)
          printf("  `%s' is libSoX-only\n", e->name);
      }
    }
  }
  return SOX_SUCCESS;
}

static void usage_format1(sox_format_handler_t const * f)
{
  printf("Format: %s\n", f->names[0]);
  printf("Description: %s\n", f->description);
  if (f->names[1]) {
    char const ** names; /* Local copy of the pointers except the first one */
    char const ** namep; /* Loop variable */
    size_t nitems = 0;

    while (f->names[nitems]) nitems++;
    lsx_valloc(names, nitems);
    nitems--; /* We don't want the first canonical name */
    /* nitems + 1 to copy the terminating NULL */
    memcpy(names, f->names + 1, (nitems + 1) * sizeof(*names));

    qsort((void*)names, nitems, sizeof(*names), strcmp_p);
    printf("Also handles:");
    for (namep = names; *namep; ++namep)
      printf(" %s", *namep);
    putchar('\n');
    free((void *)names);  /* lsx_valloc allocates heap storage. */
  }
  if (f->flags & SOX_FILE_CHANS) {
    printf("Channels restricted to:");
    if (f->flags & SOX_FILE_MONO) printf(" mono");
    if (f->flags & SOX_FILE_STEREO) printf(" stereo");
    if (f->flags & SOX_FILE_QUAD) printf(" quad");
    putchar('\n');
  }
  if (f->write_rates) {
    sox_rate_t const * p = f->write_rates;
    printf("Sample rate is restricted to:");
    while (*p)
      printf(" %g", *p++);
    putchar('\n');
  }
  printf("Reads: %s\n", f->read? "yes" : "no");
  if (f->write) {
    if (f->write_formats) {
      sox_encoding_t e;
      unsigned i, s;
#define enc_arg(T) (T)f->write_formats[i++]
      i = 0;
      puts("Writes:");
      /* This looks odd, but the entries in a format's write_formats are, e.g.
       * {ENCODING1, precision1a, precision1b, 0, ENCODING2, precision2, 0, 0}
       * so alternating between sox_encoding_t and unsigned is correct.
       */
      while ((e = enc_arg(sox_encoding_t))) {
        do {
          unsigned prec;
          s = enc_arg(unsigned);
          prec = sox_precision(e, s);
          /* The mp3 format handler sets the precision on startup.
           * Both LAME and Twolame encoders take floating point input
           * (24-bit mantissa + 1-bit sign) but set it to 24.
           */
          if (prec == 0 && (e == SOX_ENCODING_MP1 ||
                            e == SOX_ENCODING_MP2 ||
                            e == SOX_ENCODING_MP3))
            prec = 24;
          if (prec) {
            printf("  ");
            if (s)
              printf("%2u-bit ", s);
            printf("%s (%u-bit precision)\n", sox_encodings_info[e].desc, prec);
          }
        } while (s);
      }
    }
    else puts("Writes: yes");
  }
  else puts("Writes: no");
}

static int usage_format(char const * name)
{
  sox_format_handler_t const * f;
  unsigned i;

  if (strcmp("all", name)) {
    /* Help for just one format */
    if (!(f = sox_find_format(name, sox_false))) {
      printf("Cannot find a format called `%s'\n", name);
      display_supported_formats();
      return SOX_EOF;
    } else {
      usage_format1(f);
    }
  } else {
    /* Help for all formats */
    sox_bool first = sox_true;

    sox_format_init();  /* So it lists dynamic formats; format-specific help
                         * will load the modules if it doesn't find one */
    for (i = 0; sox_format_fns[i].fn; ++i) {
      sox_format_handler_t const * f = sox_format_fns[i].fn();
      if (!(f->flags & SOX_FILE_PHONY)) {
        if (first) first = sox_false;
        else printf("\n");
        usage_format1(f);
      }
    }
  }
  return SOX_SUCCESS;
}

static void read_comment_file(sox_comments_t * comments, char const * const filename)
{
  int c;
  size_t text_length = 100;
  char * text = lsx_malloc(text_length + 1);
  FILE * file = lsx_fopen(filename, "r");

  if (file == NULL) {
    lsx_fail("cannot open comment file `%s'", filename);
    exit(1);
  }
  do {
    size_t i = 0;

    while ((c = getc(file)) != EOF && !strchr("\r\n", c)) {
      if (i == text_length)
        text = lsx_realloc(text, (text_length <<= 1) + 1);
      text[i++] = c;
    }
    if (ferror(file)) {
      lsx_fail("error reading comment file `%s'", filename);
      exit(1);
    }
    if (i) {
      text[i] = '\0';
      sox_append_comment(comments, text);
    }
  } while (c != EOF);

  fclose(file);
  free(text);
}

static char const * const getoptstr =
  "+b:c:de:hk:mnpqr:t:v:xA:BC:DGLMNRSTV::X";

static lsx_option_t const long_options[] = {
  /*
   * The order and position of these must correspond to the numbers
   * in the huge case statement in parse_gopts_and_fopts()
   */
  {"add-comment"     , lsx_option_arg_required, NULL, 0}, /* 0 */
  {"buffer"          , lsx_option_arg_required, NULL, 0},
  {"combine"         , lsx_option_arg_required, NULL, 0},
  {"comment-file"    , lsx_option_arg_required, NULL, 0},
  {"comment"         , lsx_option_arg_required, NULL, 0},
  {"endian"          , lsx_option_arg_required, NULL, 0}, /* 5 */
  {"input-buffer"    , lsx_option_arg_required, NULL, 0},
  {"interactive"     , lsx_option_arg_none    , NULL, 0},
  {"help-effect"     , lsx_option_arg_required, NULL, 0},
  {"help-format"     , lsx_option_arg_required, NULL, 0},
  {"no-glob"         , lsx_option_arg_none    , NULL, 0}, /* 10 */
  {"plot"            , lsx_option_arg_required, NULL, 0},
  {"replay-gain"     , lsx_option_arg_required, NULL, 0},
  {"version"         , lsx_option_arg_none    , NULL, 0},
  {"output"          , lsx_option_arg_required, NULL, 0},
  {"effects-file"    , lsx_option_arg_required, NULL, 0}, /* 15 */
  {"temp"            , lsx_option_arg_required, NULL, 0},
  {"single-threaded" , lsx_option_arg_none    , NULL, 0},
  {"ignore-length"   , lsx_option_arg_none    , NULL, 0},
  {"norm"            , lsx_option_arg_optional, NULL, 0},
  {"magic"           , lsx_option_arg_none    , NULL, 0}, /* 20 */
  {"play-rate-arg"   , lsx_option_arg_required, NULL, 0},
  {"clobber"         , lsx_option_arg_none    , NULL, 0},
  {"no-clobber"      , lsx_option_arg_none    , NULL, 0},
  {"multi-threaded"  , lsx_option_arg_none    , NULL, 0},
  {"dft-min"         , lsx_option_arg_required, NULL, 0}, /* 25 */
  {"dsd-layout"      , lsx_option_arg_required, NULL, 0}, /* 26 */
  {"dsd-layout-loss" , lsx_option_arg_required, NULL, 0}, /* 27 */
  {"dsd-mode"        , lsx_option_arg_required, NULL, 0}, /* 28 */
  {"decode"      , lsx_option_arg_required, NULL, 0}, /* 29 */
  {"encode"      , lsx_option_arg_required, NULL, 0}, /* 30 */
  {"dsd-level"       , lsx_option_arg_required, NULL, 0}, /* 31 */
  {"dsd-clip"        , lsx_option_arg_required, NULL, 0}, /* 32 */
  {"dsd-bandwidth"   , lsx_option_arg_required, NULL, 0}, /* 33 */
  {"report"      , lsx_option_arg_required, NULL, 0}, /* 34 */
  {"plan"        , lsx_option_arg_none    , NULL, 0}, /* 35 */
  {"sdm-guard"       , lsx_option_arg_required, NULL, 0}, /* 36 */
  {"dop"             , lsx_option_arg_none    , NULL, 0}, /* 37 */
  {"help-dsd"        , lsx_option_arg_none    , NULL, 0}, /* 38 */
  /* Preserve once-unambiguous traditional SoX abbreviations. These aliases
   * occupy new indices so all existing indexed switch cases stay stable. */
  {"rep"             , lsx_option_arg_required, NULL, 0}, /* 39: replay-gain */
  {"pla"             , lsx_option_arg_required, NULL, 0}, /* 40: play-rate-arg */
  {"headroom"        , lsx_option_arg_required, NULL, 0}, /* 41 */
  {"auto-headroom"   , lsx_option_arg_none    , NULL, 0}, /* 42 */
  {"precision"       , lsx_option_arg_required, NULL, 0}, /* 43 */
  {"sdm12-workers"   , lsx_option_arg_required, NULL, 0}, /* 44 */
  {"sdm7-workers"    , lsx_option_arg_required, NULL, 0}, /* 45 */

  /*
   * These instead are indexed by their letters, which limits the
   * above section to a maximum of 64 entries.
   */
  {"bits"            , lsx_option_arg_required, NULL, 'b'},
  {"channels"        , lsx_option_arg_required, NULL, 'c'},
  {"compression"     , lsx_option_arg_required, NULL, 'C'},
  {"default-device"  , lsx_option_arg_none    , NULL, 'd'},
  {"de"              , lsx_option_arg_none    , NULL, 'd'},
  {"no-dither"       , lsx_option_arg_none    , NULL, 'D'},
  {"encoding"        , lsx_option_arg_required, NULL, 'e'},
  /* getopts historically accepted these unambiguous prefixes for --encoding.
   * --encode would otherwise make them ambiguous; retain their old meaning
   * without weakening the exact --encode spelling for DSD profiles. */
  {"enc"             , lsx_option_arg_required, NULL, 'e'},
  {"enco"            , lsx_option_arg_required, NULL, 'e'},
  {"encod"           , lsx_option_arg_required, NULL, 'e'},
  {"help"            , lsx_option_arg_none    , NULL, 'h'},
  {"keymap"          , lsx_option_arg_required, NULL, 'k'},
  {"null"            , lsx_option_arg_none    , NULL, 'n'},
  {"no-show-progress", lsx_option_arg_none    , NULL, 'q'},
  {"pipe"            , lsx_option_arg_none    , NULL, 'p'},
  {"rate"            , lsx_option_arg_required, NULL, 'r'},
  {"reverse-bits"    , lsx_option_arg_none    , NULL, 'X'},
  {"reverse-nibbles" , lsx_option_arg_none    , NULL, 'N'},
  {"show-progress"   , lsx_option_arg_none    , NULL, 'S'},
  {"type"            , lsx_option_arg_required, NULL, 't'},
  {"volume"          , lsx_option_arg_required, NULL, 'v'},
  {"guard"           , lsx_option_arg_none    , NULL, 'G'},

  {NULL, 0, NULL, 0}
};

/* Iterate the real getopt table. In particular, --repo matches report,
 * --prec matches precision, and exact --rep remains replay-gain.  Parsing
 * halts at the first effect, just as ordinary file-option parsing does. */
static void dsd_report_discover_options(int argc, char **argv,
    sox_bool *strict64, char **path, sox_bool *plan_only, char **effects)
{
  lsx_getopt_t scan;
  lsx_getopt_init(argc,argv,getoptstr,long_options,0,1,&scan);
  while (scan.ind<argc && !sox_find_effect(argv[scan.ind])) {
    int option;
    while ((option=lsx_getopt(&scan))!=-1) {
      if (option!=0) continue;
      switch (scan.lngind) {
      case 43:
        if (scan.arg) *strict64=!strcmp(scan.arg,"64");
        break;
      case 34:
        if (scan.arg) {
          free(*path);
          *path=lsx_strdup(scan.arg);
        }
        break;
      case 35: *plan_only=sox_true; break;
      case 15:
        free(*effects);
        *effects=scan.arg?lsx_strdup(scan.arg):NULL;
        break;
      }
    }
    if (scan.ind>=argc || sox_find_effect(argv[scan.ind])) break;
    ++scan.ind; /* filename; parse the next file's options too */
  }
}

/* The endpoint identity check is shared by read-only CLI discovery and
 * normal admission.  No effect's getopts/start callback runs here. */
static sox_bool dsd_report_path_alias(const char *report,const char *other)
{
  struct stat a,b;
  if (!other || !strcmp(other,"-")) return sox_false;
  /* '-' names the report's stdout, not a filesystem entry.  Compare other
   * explicit descriptor aliases against that same live output carrier. */
  if (dsd_path_is_stdout(report) && dsd_path_is_stdout(other)) return sox_true;
  return !strcmp(report,other) ||
      (!lsx_stat(report,&a) && !lsx_stat(other,&b) &&
       a.st_dev==b.st_dev && a.st_ino==b.st_ino)
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
      || dsd_report_missing_paths_alias(report,other)
#endif
      ;
}

/* File-valued --comment-file and --effects-file use fopen("-", "r") in
 * their real parsers.  Only audio '-' borrows a standard descriptor. */
static sox_bool dsd_report_file_path_alias(const char *report,const char *other)
{
  struct stat a,b;
  if (!report || !other) return sox_false;
  if (strcmp(other,"-")) return dsd_report_path_alias(report,other);
  if (!strcmp(report,"-"))
    return !fstat(fileno(stdout),&a) && !stat(other,&b) &&
        a.st_dev==b.st_dev && a.st_ino==b.st_ino;
  return !strcmp(report,other) ||
      (!stat(report,&a) && !stat(other,&b) &&
       a.st_dev==b.st_dev && a.st_ino==b.st_ino)
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
      || dsd_report_missing_paths_alias(report,other)
#endif
      ;
}

/* A multiple-output effects chain can create numbered files long after the
 * initial output path is parsed.  Match the actual fndup_with_count grammar,
 * then prove the generated name aliases the proposed report target.  This
 * runs only during CLI admission, never on an audio sample. */
static sox_bool dsd_report_numbered_name(const char *candidate,
    const char *output)
{
  const char *marker=strstr(output,"%n"), *p, *end;
  char *generated;
  unsigned long index=0;
  size_t prefix;
  if (!candidate || !output) return sox_false;
  if (!marker) {
    const char *q=output;
    while ((q=strchr(q,'%'))!=NULL) {
      if (q[1]>='1' && q[1]<='9' && q[2]=='n') {marker=q;break;}
      q++;
    }
  }
  if (marker) prefix=(size_t)(marker-output);
  else {
    const char *dot=strrchr(output,'.');
    prefix=dot?(size_t)(dot-output):strlen(output);
  }
  if (strlen(candidate)<prefix || strncmp(output,candidate,prefix))
    return sox_false;
  p=candidate+prefix;
  if (*p<'0' || *p>'9') return sox_false;
  for (end=p;*end>='0' && *end<='9';end++) {
    unsigned digit=(unsigned)(*end-'0');
    if (index>(ULONG_MAX-digit)/10) return sox_false;
    index=index*10+digit;
  }
  if (!index || index>INT_MAX) return sox_false;
  generated=fndup_with_count(output,index);
  if (!generated) return sox_false;
  {
    sox_bool same=!strcmp(generated,candidate);
    free(generated);
    return same;
  }
}

/* Newfile can number an output under a name distinct from the report path.
 * An existing report hard-link or an output symlink can still alias that
 * numbered file. Scan only the generated-output directory at CLI admission;
 * never enumerate it while processing audio. A report symlink is refused
 * conservatively, including when its target does not exist yet. */
static sox_bool dsd_report_multiple_output_alias(const char *report,
    const char *output)
{
  if (!report || !output || !strcmp(report,"-")) return sox_false;
  if (dsd_report_numbered_name(report,output)) return sox_true;
#if defined(HAVE_UNISTD_H) && defined(HAVE_SYS_STAT_H) && !defined(_WIN32)
  {
    struct stat target,entry,link;
    const char *slash=strrchr(output,'/');
    char *directory=NULL,*entry_name=NULL;
    DIR *dir;
    struct dirent *d;
    sox_bool alias=sox_false;
    size_t prefix=slash?(size_t)(slash-output+1):0;
    if (!lstat(report,&link) && S_ISLNK(link.st_mode))
      return sox_true;
    if (stat(report,&target)) return sox_false;
    directory=lsx_malloc(prefix?prefix+1:2);
    if (prefix) {memcpy(directory,output,prefix);directory[prefix]=0;}
    else strcpy(directory,".");
    dir=opendir(directory);
    if (!dir) {free(directory);return sox_true;}
    while ((d=readdir(dir))) {
      size_t name_len=strlen(d->d_name);
      if (name_len>SIZE_MAX-prefix-1) {alias=sox_true;break;}
      entry_name=lsx_malloc(prefix+name_len+1);
      if (prefix) memcpy(entry_name,output,prefix);
      memcpy(entry_name+prefix,d->d_name,name_len+1);
      if (dsd_report_numbered_name(entry_name,output) &&
          !stat(entry_name,&entry) &&
          target.st_dev==entry.st_dev && target.st_ino==entry.st_ino)
        alias=sox_true;
      free(entry_name);entry_name=NULL;
      if (alias) break;
    }
    closedir(dir);
    free(directory);
    return alias;
  }
#endif
  return sox_false;
}

static sox_bool dsd_report_stdin_alias(const char *report)
{
  struct stat a,b;
  if (dsd_path_is_stdout(report)) return dsd_report_stdin_shares_stdout();
  return !lsx_stat(report,&a) && !fstat(fileno(stdin),&b) &&
      a.st_dev==b.st_dev && a.st_ino==b.st_ino;
}

/* These are the built-in effects that actually open an extra carrier. The
 * remaining effects interpret their operands as values, not filenames. In
 * particular remix '-' is a channel selector, not stdout, while noisered '-'
 * reads stdin. Effect files have the same semantics as CLI effect chains. */
static sox_bool dsd_report_effect_args_conflict(int argc, char **argv,
    int start, const char *report)
{
  int i=start;
  while (i<argc) {
    const char *name=argv[i++], *file=NULL;
    int begin=i,k;
    while (i<argc && !sox_find_effect(argv[i]) &&
           !is_pseudo_effect(argv[i])) ++i;
    if (!strcasecmp(name,"noiseprof")) {
      file=begin<i?argv[begin]:"-";
      if (!strcmp(file,"-") ? dsd_path_is_stdout(report) :
          dsd_report_path_alias(report,file)) return sox_true;
    } else if (!strcasecmp(name,"noisered") || !strcasecmp(name,"fir") ||
               !strcasecmp(name,"firfit")) {
      /* Multiple coefficients/knots for fir/firfit are not file operands. */
      if ((!strcasecmp(name,"noisered") && begin<i) ||
          (strcasecmp(name,"noisered") && i-begin==1)) file=argv[begin];
      else if (begin==i) file="-";
      if (file && (!strcmp(file,"-") ? dsd_report_stdin_alias(report) :
                   dsd_report_path_alias(report,file))) return sox_true;
    } else if (!strcasecmp(name,"spectrogram")) {
      file="spectrogram.png";
      for (k=begin;k<i;k++) {
        if (!strcmp(argv[k],"-o") && k+1<i) file=argv[++k];
        else if (!strncmp(argv[k],"-o",2) && argv[k][2]) file=argv[k]+2;
      }
      if (!strcmp(file,"-") ? dsd_path_is_stdout(report) :
          dsd_report_path_alias(report,file)) return sox_true;
    }
  }
  return sox_false;
}

/* The effects-file reader uses strtoargv() too. Read each line without
 * running effects; this is needed before an unrelated file option can fail.
 * Reading happens once per opted-in command, never on an audio block. */
static sox_bool dsd_report_effects_file_conflict(const char *filename,
    const char *report)
{
  FILE *in;
  char *line;
  size_t capacity=1024;
  sox_bool conflict=sox_false;
  /* Preview only independent, seekable files. /dev/fd/N can share an open
   * description even if it currently refers to a regular file; FIFOs and
   * pipes would lose their bytes before read_user_effects() sees them. */
  if (!strcmp(filename,"/dev/stdin") ||
      !strncmp(filename,"/dev/fd/",8) ||
      !strncmp(filename,"/proc/self/fd/",14)) {
    dsd_report_effects_unverified=sox_true;
    return sox_false;
  }
#if defined(HAVE_SYS_STAT_H) && defined(S_ISREG)
  {
    struct stat st;
    if (!lsx_stat(filename,&st) && !S_ISREG(st.st_mode)) {
      dsd_report_effects_unverified=sox_true;
      return sox_false;
    }
  }
#endif
  in=lsx_fopen(filename,"r");
  if (!in) return sox_false; /* The ordinary parser diagnoses this. */
  line=lsx_malloc(capacity);
  while (!feof(in) && !ferror(in)) {
    size_t used=0;
    int argc;
    char **argv;
    line[0]=0;
    while (fgets(line+used,(int)(capacity-used),in)) {
      size_t got=strlen(line+used);
      used+=got;
      if (used && line[used-1]=='\n') break;
      if (feof(in)) break;
      if (capacity-used<2) {
        capacity*=2;
        line=lsx_realloc(line,capacity);
      }
    }
    if (!used) break;
    argv=strtoargv(line,&argc);
    if (argv) {
      if (dsd_report_effect_args_conflict(argc,argv,0,report)) conflict=sox_true;
      free(argv);
    }
    if (conflict) break;
  }
  free(line);
  fclose(in);
  return conflict;
}

/* Iterate the same file-option grammar as the real parser and compare only
 * carriers actually used by the command. --report's own value is excluded. */
static sox_bool dsd_report_cli_path_conflict(int argc, char **argv,
    const char *report, const char *effects)
{
  lsx_getopt_t scan;
  sox_bool preceding_stdin=sox_false;
  lsx_getopt_init(argc,argv,getoptstr,long_options,0,1,&scan);
  while (scan.ind<argc && !sox_find_effect(argv[scan.ind])) {
    int option;
    while ((option=lsx_getopt(&scan))!=-1) {
      if (option==0 && (scan.lngind==3 ||
          (scan.lngind==15 && scan.arg && effects && !strcmp(scan.arg,effects))) &&
          scan.arg && dsd_report_file_path_alias(report,scan.arg)) return sox_true;
      if (option=='p' || option=='n' || option=='d') {
        if (preceding_stdin && dsd_report_stdin_alias(report)) return sox_true;
        preceding_stdin=option=='p';
      }
    }
    if (scan.ind>=argc || sox_find_effect(argv[scan.ind])) break;
    if (dsd_report_path_alias(report,argv[scan.ind])) return sox_true;
    /* Arbitrary shell commands may open any source pathname.  A file-backed
     * report cannot be proven independent from a pipe-command reader. */
    if (argv[scan.ind][0]=='|' && strcmp(report,"-")) return sox_true;
    /* A previous '-' or -p is now known to be an audio input, rather than
     * an output that merely follows an unused stdin descriptor. */
    if (preceding_stdin && dsd_report_stdin_alias(report)) return sox_true;
    preceding_stdin=!strcmp(argv[scan.ind],"-");
    ++scan.ind;
  }
  /* play supplies an implicit output device, so a terminal '-' or -p is
   * still an input borrowing stdin, even without another filename. */
  if (sox_mode==sox_play && preceding_stdin &&
      dsd_report_stdin_alias(report)) return sox_true;
  return !effects && scan.ind<argc && sox_find_effect(argv[scan.ind]) &&
      dsd_report_effect_args_conflict(argc,argv,scan.ind,report);
}

/* A getopts value error can exit before the main parser identifies ofile.
 * Consult the same option grammar, but not its value validators, to locate
 * stdout aliases without opening format handles or effect instances. */
static sox_bool dsd_report_cli_audio_on_stdout(int argc, char **argv,
    const char *report, const char *effects)
{
  lsx_getopt_t scan;
  sox_bool seen_stdout=sox_false, explicit_stdout_operand=sox_false;
  sox_bool last_is_non_stdout=sox_false;
  sox_bool shared_standard_stream=dsd_report_stdin_shares_stdout();
  lsx_getopt_init(argc,argv,getoptstr,long_options,0,1,&scan);
  while (scan.ind<argc && !sox_find_effect(argv[scan.ind])) {
    int option;
    while ((option=lsx_getopt(&scan))!=-1) {
      if (option==0 && (scan.lngind==3 ||
          (scan.lngind==15 && scan.arg && effects && !strcmp(scan.arg,effects))) &&
          scan.arg && dsd_report_file_path_alias(report,scan.arg)) return sox_true;
      if (option=='p' && shared_standard_stream) return sox_true;
      if (option=='n' || option=='d' || option=='p') {
        /* play supplies its output device: -p reads stdin, not stdout. */
        if (option=='p' && sox_mode!=sox_play) seen_stdout=sox_true;
        last_is_non_stdout=option!='p' || sox_mode==sox_play;
      }
    }
    if (scan.ind>=argc || sox_find_effect(argv[scan.ind])) break;
    if (dsd_path_is_stdout(argv[scan.ind])) {
      if (shared_standard_stream) return sox_true;
      /* A bare '-' in play is an input; explicit stdout aliases still
       * belong to the stdout carrier in either operating mode. */
      if (sox_mode==sox_play && !strcmp(argv[scan.ind],"-"))
        last_is_non_stdout=sox_true;
      else {
        seen_stdout=sox_true;
        if (strcmp(argv[scan.ind],"-")) explicit_stdout_operand=sox_true;
        last_is_non_stdout=sox_false;
      }
    } else last_is_non_stdout=sox_true;
    ++scan.ind;
  }
  if (!effects && scan.ind<argc && sox_find_effect(argv[scan.ind]) &&
      dsd_report_effect_args_conflict(argc,argv,scan.ind,report)) return sox_true;
  return explicit_stdout_operand || (seen_stdout && !last_is_non_stdout);
}

static int opt_index(int val)
{
  int i;
  for (i = 0; long_options[i].name; ++i)
    if (long_options[i].val == val)
      return i;
  return -1;
}

static lsx_enum_item const combine_methods[] = {
  LSX_ENUM_ITEM(sox_,sequence)
  LSX_ENUM_ITEM(sox_,concatenate)
  LSX_ENUM_ITEM(sox_,mix)
  {"mix-power", sox_mix_power},
  LSX_ENUM_ITEM(sox_,merge)
  LSX_ENUM_ITEM(sox_,multiply)
  {0, 0}};

enum {ENDIAN_little, ENDIAN_big, ENDIAN_swap};
static lsx_enum_item const endian_options[] = {
  LSX_ENUM_ITEM(ENDIAN_,little)
  LSX_ENUM_ITEM(ENDIAN_,big)
  LSX_ENUM_ITEM(ENDIAN_,swap)
  {0, 0}};

static lsx_enum_item const plot_methods[] = {
  LSX_ENUM_ITEM(sox_plot_,off)
  LSX_ENUM_ITEM(sox_plot_,octave)
  LSX_ENUM_ITEM(sox_plot_,gnuplot)
  LSX_ENUM_ITEM(sox_plot_,data)
  {0, 0}};

enum {
  encoding_signed_integer, encoding_unsigned_integer, encoding_floating_point,
  encoding_ms_adpcm, encoding_ima_adpcm, encoding_oki_adpcm,
  encoding_gsm_full_rate, encoding_u_law, encoding_a_law};

static lsx_enum_item const encodings[] = {
  {"signed-integer", encoding_signed_integer},
  {"unsigned-integer", encoding_unsigned_integer},
  {"floating-point", encoding_floating_point},
  {"ms-adpcm", encoding_ms_adpcm},
  {"ima-adpcm", encoding_ima_adpcm},
  {"oki-adpcm", encoding_oki_adpcm},
  {"gsm-full-rate", encoding_gsm_full_rate},
  {"u-law", encoding_u_law},
  {"mu-law", encoding_u_law},
  {"a-law", encoding_a_law},
  {0, 0}};

static int enum_option(char const * arg, int option_index, lsx_enum_item const * items)
{
  lsx_enum_item const * p = lsx_find_enum_text(arg, items, 0);
  if (p == NULL) {
    size_t len = 1;
    char * set = lsx_malloc(len);
    *set = 0;
    for (p = items; p->text; ++p) {
      set = lsx_realloc(set, len += 2 + strlen(p->text));
      strcat(set, ", "); strcat(set, p->text);
    }
    lsx_fail("--%s: `%s' is not one of: %s.",
        long_options[option_index].name, arg, set + 2);
    free(set);
    exit(1);
  }
  return p->value;
}

static char parse_gopts_and_fopts(file_t * f)
{
  const sox_version_info_t* info = sox_version_info();
  while (sox_true) {
    int c;
    int i; /* sscanf silently accepts negative numbers for %u :( */
    char dummy;     /* To check for extraneous chars in optarg. */

    if (optstate.ind<optstate.argc && !strcmp(optstate.argv[optstate.ind],"--encode") &&
        optstate.ind+1==optstate.argc) {lsx_dsd_encode_usage();exit(1);}
    switch (c=lsx_getopt(&optstate)) {
    case -1:        /* @ one of: file-name, effect name, end of arg-list. */
      return '\0'; /* i.e. not device. */

    /*
     * These numbers correspond to the positions of the long options
     * in long_options[] above
     */
    case 0:         /* Long options with no short equivalent. */
      switch (optstate.lngind) {
      case 0:
        if (optstate.arg)
          sox_append_comment(&f->oob.comments, optstate.arg);
        break;

      case 1:
#define SOX_BUFMIN 16
#define SOX_BUFMAX (1 << 30)  /* 1 GB */
        if (optstate.arg[0] == '-' || sscanf(optstate.arg, "%i %c", &i, &dummy) != 1) {
          lsx_fail("invalid buffer size `%s'", optstate.arg);
          exit(1);
        }
        if (i > SOX_BUFMAX || i < 0) {
          lsx_fail("buffer size `%s' must be <= %d", optstate.arg, SOX_BUFMAX);
          exit(1);
        }
        if (i <= SOX_BUFMIN) {
          lsx_fail("buffer size `%s' must be > %d", optstate.arg, SOX_BUFMIN);
          exit(1);
        }
        sox_globals.bufsiz = i;
        break;

      case 2:
        combine_method = enum_option(optstate.arg, optstate.lngind, combine_methods);
        break;

      case 3:
        sox_append_comment(&f->oob.comments, "");
        read_comment_file(&f->oob.comments, optstate.arg);
        break;

      case 4:
        sox_append_comment(&f->oob.comments, "");
        if (*optstate.arg)
          sox_append_comment(&f->oob.comments, optstate.arg);
        break;

      case 5:
        if (f->encoding.reverse_bytes != sox_option_default || f->encoding.opposite_endian) {
          lsx_fail("only one endian option per file is allowed");
          exit(1);
        }
        switch (enum_option(optstate.arg, optstate.lngind, endian_options)) {
          case ENDIAN_little: f->encoding.reverse_bytes = MACHINE_IS_BIGENDIAN; break;
          case ENDIAN_big: f->encoding.reverse_bytes = MACHINE_IS_LITTLEENDIAN; break;
          case ENDIAN_swap: f->encoding.opposite_endian = sox_true; break;
        }
        break;

      case 6:
        if (optstate.arg[0] == '-' || sscanf(optstate.arg, "%i %c", &i, &dummy) != 1) {
          lsx_fail("invalid buffer size `%s'", optstate.arg);
          exit(1);
        }
        if (i > SOX_BUFMAX || i < 0) {
          lsx_fail("buffer size `%s' must be <= %d", optstate.arg, SOX_BUFMAX);
          exit(1);
        }
        if (i <= SOX_BUFMIN) {
          lsx_fail("buffer size `%s' must be > %d", optstate.arg, SOX_BUFMIN);
          exit(1);
        }
        sox_globals.input_bufsiz = i;
        break;

      case 7:
#if defined(HAVE_TERMIOS_H) || defined(HAVE_CONIO_H)
        interactive = sox_true; break;
#else
        lsx_fail("interactive mode was not enabled at compile time");
        exit(1);
#endif
      case 8:
        dsd_report_check_information_stdout();
        if (usage_effect(optstate.arg)!=SOX_SUCCESS) exit(1);
        dsd_report_early_success_exit();
        break;
      case 9:
        dsd_report_check_information_stdout();
        if (usage_format(optstate.arg)!=SOX_SUCCESS) exit(1);
        dsd_report_early_success_exit();
        break;
      case 10: f->no_glob = sox_true; break;
      case 11:
        sox_effects_globals.plot = enum_option(optstate.arg, optstate.lngind, plot_methods);
        break;
      case 12: case 39:
        replay_gain_mode = enum_option(optstate.arg, optstate.lngind, rg_modes); break;
      case 13:
        dsd_report_check_information_stdout();
        display_SoX_version(stdout);
        dsd_report_early_success_exit();
        break;
      case 14: break;
      case 15: effects_filename = lsx_strdup(optstate.arg); break;
      case 16: sox_globals.tmp_path = lsx_strdup(optstate.arg); break;
      case 17: sox_globals.use_threads = sox_false; break;
      case 18: f->signal.length = SOX_IGNORE_LENGTH; break;
      case 19: do_guarded_norm = is_guarded = sox_true;
        if (optstate.arg) norm_level = lsx_strdup(optstate.arg);
        break;
      case 20:
        if (info->flags & sox_version_have_magic)
          sox_globals.use_magic = sox_true;
        else
          lsx_warn("this build of SoX does not include `magic'");
        break;
      case 21: case 40: play_rate_arg = lsx_strdup(optstate.arg);
               if (play_rate_arg[0] != '-') {
                   lsx_fail("--play-rate-arg must begin with `-')");
                   exit(1);
               }
               break;
      case 22: no_clobber = sox_false; break;
      case 23: no_clobber = sox_true; break;
      case 24: sox_globals.use_threads = sox_true; break;
      case 25:
        if (sscanf(optstate.arg, "%i %c", &i, &dummy) != 1 || i < 8 || i > 16) {
          lsx_fail("minimum DFT size must be in range 8 to 16");
          exit(1);
        }
        sox_globals.log2_dft_min_size = i;
        break;
      case 26:
        free(dsd_layout_assignment);
        dsd_layout_assignment=lsx_strdup(optstate.arg);
        break;
      case 27:
        if (!strcmp(optstate.arg,"error"))dsd_layout_loss_warn=sox_false;
        else if (!strcmp(optstate.arg,"warn"))dsd_layout_loss_warn=sox_true;
        else {lsx_fail("--dsd-layout-loss must be error or warn");exit(1);}
        break;
      case 43:
        if (!strcmp(optstate.arg,"auto")) precision_requested=LSX_PRECISION_AUTO;
        else if (!strcmp(optstate.arg,"64")) precision_requested=LSX_PRECISION_64;
        else if (!strcmp(optstate.arg,"32")) precision_requested=LSX_PRECISION_32;
        else {lsx_fail("--precision must be auto, 64 or 32");exit(1);}
        precision_explicit=sox_true;
        break;
      case 28:
        if (!strcmp(optstate.arg,"auto"))dsd_policy.mode=LSX_DSD_MODE_AUTO;
        else if (!strcmp(optstate.arg,"native"))dsd_policy.mode=LSX_DSD_MODE_NATIVE;
        else if (!strcmp(optstate.arg,"legacy"))dsd_policy.mode=LSX_DSD_MODE_LEGACY;
        else {lsx_fail("--dsd-mode must be auto, native or legacy");exit(1);}
        dsd_mode_explicit=sox_true;
        break;
      case 29:
        {
          int profile;
          if (!lsx_dsd_profile_parse(optstate.arg,0,&profile,
                &dsd_policy.decode_pinned_native_hz)) {
            lsx_fail("--decode: choose mastering, wideband, or an exact decode.<profile>.dsdNNN ID");
            exit(1);
          }
          dsd_policy.decode=(lsx_dsd_decode)profile;
          dsd_policy.decode_specified=1;
          dsd_new_policy_explicit=sox_true;
        }
        break;
      case 30:
        {
          int profile;
          if (!lsx_dsd_profile_parse(optstate.arg,1,&profile,
                &dsd_policy.encode_pinned_native_hz)) {
            lsx_dsd_encode_usage();
            exit(1);
          }
          dsd_policy.encode=(lsx_dsd_encode)profile;
          dsd_policy.encode_specified=1;
          dsd_new_policy_explicit=sox_true;
        }
        break;
      case 31:
        if (!strcmp(optstate.arg,"preserve"))dsd_policy.level=LSX_DSD_LEVEL_PRESERVE;
        else if (!strcmp(optstate.arg,"sacd"))dsd_policy.level=LSX_DSD_LEVEL_SACD;
        else {lsx_fail("--dsd-level must be preserve or sacd");exit(1);}
        dsd_policy.level_specified=1;
        dsd_new_policy_explicit=sox_true;break;
      case 32:
        if (!strcmp(optstate.arg,"warn"))dsd_policy.clip=LSX_DSD_CLIP_WARN;
        else if (!strcmp(optstate.arg,"error"))dsd_policy.clip=LSX_DSD_CLIP_ERROR;
        else {lsx_fail("--dsd-clip must be warn or error");exit(1);}
        dsd_new_policy_explicit=sox_true;break;
      case 33:
        if (!strcmp(optstate.arg,"adapt"))dsd_policy.bandwidth=LSX_DSD_BANDWIDTH_ADAPT;
        else if (!strcmp(optstate.arg,"strict"))dsd_policy.bandwidth=LSX_DSD_BANDWIDTH_STRICT;
        else {lsx_fail("--dsd-bandwidth must be adapt or strict");exit(1);}
        dsd_new_policy_explicit=sox_true;break;
      case 34:
        free(dsd_report_path);dsd_report_path=lsx_strdup(optstate.arg);
        dsd_new_policy_explicit=sox_true;break;
      case 35:dsd_plan_only=sox_true;break;
      case 37:dsd_dop_requested=sox_true;break;
      case 38:
        dsd_report_check_information_stdout();
        display_dsd_help();
        dsd_report_early_success_exit();
        break;
      case 41: {
        char *end;
        double cut;
        if (dsd_policy.headroom!=LSX_DSD_HEADROOM_NONE) {
          lsx_fail("choose only one --headroom or --auto-headroom");exit(1);
        }
        errno=0;end=NULL;cut=strtod(optstate.arg,&end);
        if (end==optstate.arg || *end || errno || !isfinite(cut) ||
            cut<0 || cut>120) {
          lsx_fail("--headroom requires a nonnegative attenuation in dB (0..120)");exit(1);
        }
        dsd_policy.headroom=LSX_DSD_HEADROOM_FIXED;
        dsd_policy.headroom_db=cut;
        dsd_new_policy_explicit=sox_true;
        break;
      }
      case 42:
        if (dsd_policy.headroom!=LSX_DSD_HEADROOM_NONE) {
          lsx_fail("choose only one --headroom or --auto-headroom");exit(1);
        }
        dsd_policy.headroom=LSX_DSD_HEADROOM_AUTO;
        dsd_new_policy_explicit=sox_true;
        break;
      case 45:
        if (!optstate.arg || strlen(optstate.arg)!=1 || optstate.arg[0]<'0' || optstate.arg[0]>'3') {
          lsx_fail("--sdm7-workers must be 0, 1, 2 or 3");exit(1);
        }
        dsd_policy.sdm7_workers=(unsigned)(optstate.arg[0]-'0');
        dsd_policy.sdm7_workers_specified=1;
        dsd_new_policy_explicit=sox_true;
        break;
      case 44:
        if (!optstate.arg || strlen(optstate.arg)!=1 || optstate.arg[0]<'0' || optstate.arg[0]>'3') {
          lsx_fail("--sdm12-workers must be 0, 1, 2 or 3");exit(1);
        }
        dsd_policy.sdm12_workers=(unsigned)(optstate.arg[0]-'0');
        dsd_policy.sdm12_workers_specified=1;
        dsd_new_policy_explicit=sox_true;
        break;
      case 36:
        if (!strcmp(optstate.arg,"on"))
          lsx_sdm_set_guard_policy(SDM_GUARD_ON);
        else if (!strcmp(optstate.arg,"off"))
          lsx_sdm_set_guard_policy(SDM_GUARD_OFF);
        else {lsx_fail("--sdm-guard must be on or off");exit(1);}
        break;
      default:
        lsx_fail("internal error processing long option");
        exit(1);
      }
      break;

    case 'G': is_guarded = sox_true; break;
    case 'm': combine_method = sox_mix; break;
    case 'M': combine_method = sox_merge; break;
    case 'T': combine_method = sox_multiply; break;

    case 'R':                   /* Useful for regression testing. */
      sox_globals.repeatable = sox_true;
      break;

    case 'd': case 'n': case 'p':
      return c;

    case 'h':
      if (optstate.argc < 3) {
        /* Plain -h or --help */
        dsd_report_check_information_stdout();
        usage(); dsd_report_early_success_exit();
      }
      if (optstate.ind < optstate.argc)
        dsd_report_check_information_stdout();
      for ( ; optstate.ind < optstate.argc; optstate.ind++) {
        /* --help-effect and --help-format */
        char *arg = optstate.argv[optstate.ind];
        sox_effect_handler_t const *handler;
        /* To separate multiple entries with a blank line */
        static sox_bool have_printed = sox_false;

        if (!strcmp(arg, "all")) {
          lsx_fail("Use --help-format all or --help-effect all");
          exit(1);
        }
        if ((handler = sox_find_effect(arg)) != NULL) {
          if (have_printed) putchar('\n');
          (void) usage_effect(arg);
          have_printed = sox_true;
          continue;
        }
        if (sox_find_format(arg, sox_false) != NULL) {
          if (have_printed) putchar('\n');
          (void) usage_format(arg);
          have_printed = sox_true;
          continue;
        }
        lsx_fail("Cannot find a format or effect called `%s'", arg);
        display_supported_formats();
        display_supported_effects();
        exit(1);
      }
      dsd_report_early_success_exit();
      break;

    case '?':
      lsx_fail("invalid option `%s'", optstate.argv[optstate.ind]);
      exit(1);

    case 't':
      f->filetype = optstate.arg;
      if (f->filetype[0] == '.')
        f->filetype++;
      break;

    case 'r': {
      uint32_t native_hz;
      char k = 0;
      if (lsx_dsd_rate_name_parse(optstate.arg,&native_hz)) {
        f->signal.rate=native_hz;
        f->named_dsd_rate=sox_true;
        break;
      }
      {
        size_t n = sscanf(optstate.arg, "%lf %c %c", &f->signal.rate, &k, &dummy);
        if (n < 1 || f->signal.rate <= 0 || (n > 1 && k != 'k') || n > 2) {
          lsx_fail("rate `%s' is invalid; use a positive number (96k) or dsd64/128/256/512/1024",optstate.arg);
          exit(1);
        }
      }
      f->signal.rate *= k == 'k'? 1000. : 1.;
      f->named_dsd_rate=sox_false;
      break;
    }

    case 'v':
      if (sscanf(optstate.arg, "%lf %c", &f->volume, &dummy) != 1) {
        lsx_fail("volume value `%s' is not a number", optstate.arg);
        exit(1);
      }
      uservolume = sox_true;
      if (f->volume < 0.0)
        lsx_report("volume adjustment is negative; "
                  "this will result in a phase change");
      break;

    case 'A':
      if (sscanf(optstate.arg, "%f %c", &sox_globals.A4, &dummy) != 1 ||
          /* !isfinite(sox_globals.A4) || */ sox_globals.A4 <= 0) {
        lsx_fail("concert pitch `%s' is not a positive number", optstate.arg);
        exit(1);
      }
      break;

    case 'c':
      if (sscanf(optstate.arg, "%d %c", &i, &dummy) != 1 || i <= 0) {
        lsx_fail("channels value `%s' is not a positive integer", optstate.arg);
        exit(1);
      }
      f->signal.channels = i;
      break;

    case 'C':
      if (sscanf(optstate.arg, "%lf %c", &f->encoding.compression, &dummy) != 1) {
        lsx_fail("compression value `%s' is not a number", optstate.arg);
        exit(1);
      }
      break;

    case 'b':
      if (sscanf(optstate.arg, "%d %c", &i, &dummy) != 1 || i <= 0) {
        lsx_fail("bits value `%s' is not a positive integer", optstate.arg);
        exit(1);
      }
      f->encoding.bits_per_sample = i;
      break;

    case 'e': switch (enum_option(optstate.arg, opt_index('e'), encodings)) {
      case encoding_signed_integer:   f->encoding.encoding = SOX_ENCODING_SIGN2;     break;
      case encoding_unsigned_integer: f->encoding.encoding = SOX_ENCODING_UNSIGNED;  break;
      case encoding_floating_point:   f->encoding.encoding = SOX_ENCODING_FLOAT;     break;
      case encoding_ms_adpcm:         f->encoding.encoding = SOX_ENCODING_MS_ADPCM;  break;
      case encoding_ima_adpcm:        f->encoding.encoding = SOX_ENCODING_IMA_ADPCM; break;
      case encoding_oki_adpcm:        f->encoding.encoding = SOX_ENCODING_OKI_ADPCM; break;
      case encoding_gsm_full_rate:           f->encoding.encoding = SOX_ENCODING_GSM;       break;
      case encoding_u_law: f->encoding.encoding = SOX_ENCODING_ULAW;
        if (f->encoding.bits_per_sample == 0)
          f->encoding.bits_per_sample = 8;
        break;
      case encoding_a_law: f->encoding.encoding = SOX_ENCODING_ALAW;
        if (f->encoding.bits_per_sample == 0)
          f->encoding.bits_per_sample = 8;
        break;
      }
      break;

    case 'L': case 'B': case 'x':
      if (f->encoding.reverse_bytes != sox_option_default || f->encoding.opposite_endian) {
        lsx_fail("only one endian option per file is allowed");
        exit(1);
      }
      switch (c) {
        case 'L': f->encoding.reverse_bytes   = MACHINE_IS_BIGENDIAN;    break;
        case 'B': f->encoding.reverse_bytes   = MACHINE_IS_LITTLEENDIAN; break;
        case 'x': f->encoding.opposite_endian = sox_true;            break;
      }
      break;
    case 'X': f->encoding.reverse_bits    = sox_option_yes;      break;
    case 'N': f->encoding.reverse_nibbles = sox_option_yes;      break;

    case 'S': show_progress = sox_option_yes; break;
    case 'q': show_progress = sox_option_no;  break;
    case 'D': no_dither = sox_true; break;

    case 'V':
      if (optstate.arg == NULL)
        ++sox_globals.verbosity;
      else {
        if (sscanf(optstate.arg, "%d %c", &i, &dummy) != 1 || i < 0) {
          sox_globals.verbosity = 2;
          lsx_fail("verbosity value `%s' is not a non-negative integer", optstate.arg);
          exit(1);
        }
        sox_globals.verbosity = (unsigned)i;
      }
      break;
    case 'k':
      /* --keymap D:dolbyb.gain+2 --keymap d:dolbyb.gain-2 */
      {
        char key[2], *effect, *field;
        char op[2];  /* "+", "-", "*", "/" or "=" */
        double step;
        char dummy; /* Trailing garbage */
        int n;

        n = sscanf(optstate.arg, "%c:%16m[a-z0-9].%16m[_a-z0-9]%1[+*/=-]%lg%c",
                   key, &effect, &field, op, &step, &dummy);
        if (n != 5) {
          lsx_fail("can't parse `%s' as key:effect.field[+-*/=]value; n=%d",
                   optstate.arg, n);
          exit(1);
        }
        key[1] = '\0';

        sox_keymap_add(lsx_strdup(key), effect, field, op[0], step);

        interactive = sox_true;
      }
      break;
    }
  }
}

static char const * device_name(char const * const type)
{
  char * name = NULL, * from_env = getenv("AUDIODEV");

  if (!type)
    return NULL;

  if (0
      || !strcmp(type, "sunau")
      || !strcmp(type, "oss" )
      || !strcmp(type, "ossdsp")
      || !strcmp(type, "alsa")
      || !strcmp(type, "ao")
      || !strcmp(type, "sndio")
      || !strcmp(type, "coreaudio")
      || !strcmp(type, "pulseaudio")
      || !strcmp(type, "waveaudio")
      )
    name = "default";

  return name? from_env? from_env : name : NULL;
}

#ifndef _WIN32
static char const * try_device(char const * name)
{
  sox_format_handler_t const * handler = sox_find_format(name, sox_false);
  if (handler) {
    sox_format_t format, * ft = &format;
    lsx_debug("Looking for a default device: trying format `%s'", name);
    memset(ft, 0, sizeof(*ft));
    ft->filename = (char *)device_name(name);
    ft->priv = lsx_calloc(1, handler->priv_size);
    if (handler->startwrite(ft) == SOX_SUCCESS) {
      handler->stopwrite(ft);
      free(ft->priv);
      return name;
    }
    free(ft->priv);
  }
  return NULL;
}
#endif

static char const * set_default_device(file_t * f)
{
  /* Default audio driver type in order of preference: */
  if (!f->filetype) f->filetype = getenv("AUDIODRIVER");
/* On Windows the only available audio driver is waveaudio
 * but it is not autodetected so force it */
#ifdef _WIN32
  f->filetype = "waveaudio";
#else
  if (!f->filetype) f->filetype = try_device("coreaudio");
  if (!f->filetype) f->filetype = try_device("alsa");
  if (!f->filetype) f->filetype = try_device("pulseaudio");
  if (!f->filetype) f->filetype = try_device("waveaudio");
  if (!f->filetype) f->filetype = try_device("sndio");
  if (!f->filetype) f->filetype = try_device("oss");
  if (!f->filetype) f->filetype = try_device("sunau");
  if (!f->filetype && file_count) /*!rec*/
    f->filetype = try_device("ao");
#endif

  if (!f->filetype) {
    lsx_fail("sorry, there is no default audio device configured");
    exit(1);
  }
  return device_name(f->filetype);
}

static int add_file(file_t const * const opts, char const * const filename)
{
  file_t * f = lsx_malloc(sizeof(*f));

  *f = *opts;
  if (!filename) {
    lsx_fail("missing filename");
    exit(1);
  }
  f->filename = lsx_strdup(filename);
  lsx_revalloc(files, file_count + 1);
  files[file_count++] = f;
  return 0;
}

#if HAVE_GLOB_H
#ifndef GLOB_BRACE
#define GLOB_BRACE 0
#endif
#ifndef GLOB_TILDE
#define GLOB_TILDE 0
#endif
static int add_glob_file(file_t const * const opts, char const * const filename)
{
  glob_t globbuf;
  size_t i;

  if (opts->no_glob)
    return add_file(opts, filename);

  if (glob(filename, GLOB_BRACE | GLOB_TILDE | GLOB_NOCHECK, NULL, &globbuf)) {
    lsx_fail("glob: %s", strerror(errno));
    exit(1);
  }
  for (i = 0; i < globbuf.gl_pathc; ++i)
    add_file(opts, globbuf.gl_pathv[i]);
  globfree(&globbuf);
  return 0;
}
#else
  #define add_glob_file add_file
#endif

static void init_file(file_t * f)
{
  memset(f, 0, sizeof(*f));
  sox_init_encodinginfo(&f->encoding);
  f->volume = HUGE_VAL;
  f->replay_gain = HUGE_VAL;
}

static void parse_options_and_filenames(int argc, char **argv)
{
  char const * env_opts = getenv(SOX_OPTS);
  file_t opts, opts_none;
  init_file(&opts), init_file(&opts_none);

  if (sox_mode == sox_rec)
    add_file(&opts, set_default_device(&opts)), init_file(&opts);

  if (env_opts && *env_opts) {
    char * * argv2, * str = lsx_malloc(strlen(argv[0]) + strlen(env_opts) + 2);
    int argc2;
    strcpy(str, argv[0]);
    strcat(str, " ");
    strcat(str, env_opts);
    argv2 = strtoargv(str, &argc2);
    lsx_getopt_init(argc2, argv2, getoptstr, long_options, lsx_getopt_flag_opterr, 1, &optstate);
    if (parse_gopts_and_fopts(&opts)) {
      lsx_fail("invalid option for "SOX_OPTS);
      exit(1);
    }
    free(str);
    free(argv2);
  }

  lsx_getopt_init(argc, argv, getoptstr, long_options, lsx_getopt_flag_opterr, 1, &optstate);
  for (; optstate.ind < argc && !sox_find_effect(argv[optstate.ind]); init_file(&opts)) {
    char c = parse_gopts_and_fopts(&opts);
    if (c == 'n') { /* is null file? */
      if (opts.filetype != NULL && strcmp(opts.filetype, "null") != 0)
        lsx_warn("ignoring `-t %s'.", opts.filetype);
      opts.filetype = "null";
      add_file(&opts, "");
    }
    else if (c == 'd') /* is default device? */
      add_file(&opts, set_default_device(&opts));
    else if (c == 'p') { /* is sox pipe? */
      if (opts.filetype != NULL && strcmp(opts.filetype, "sox") != 0)
        lsx_warn("ignoring `-t %s'.", opts.filetype);
      opts.filetype = "sox";
      add_file(&opts, "-");
    }
    else if (optstate.ind >= argc || sox_find_effect(argv[optstate.ind]))
      break;
    else if (!sox_is_playlist(argv[optstate.ind]))
      add_glob_file(&opts, argv[optstate.ind++]);
    else if (sox_parse_playlist((sox_playlist_callback_t)add_file, &opts, argv[optstate.ind++]) != SOX_SUCCESS)
      exit(1);
  }
  if (env_opts && *env_opts) {
    lsx_report("using "SOX_OPTS"=%s", env_opts);
    reported_sox_opts = sox_true;
  }
  if (sox_mode == sox_play)
    add_file(&opts, set_default_device(&opts));
  else if (memcmp(&opts, &opts_none, sizeof(opts))) /* fopts but no file */
    add_file(&opts, device_name(opts.filetype));
}

static double soxi_total;
static size_t soxi_file_count;

typedef enum {Full, Type, Rate, Channels, Samples, Duration, Duration_secs,
    Bits, Bitrate, Precision, Encoding, Annotation} soxi_t;

static int soxi1(soxi_t const * type, char const * filename)
{
  sox_format_t * ft = sox_open_read(filename, NULL, NULL, NULL);
  double secs;
  uint64_t ws;
  char const * text = NULL;

  if (!ft)
    return 1;
  ws = ft->signal.length / max(ft->signal.channels, 1);
  secs = (double)ws / max(ft->signal.rate, 1);
  ++soxi_file_count;
  if (soxi_total >= 0 && !ws)
    soxi_total = -2;
  if (soxi_total >= 0) soxi_total += *type == Samples? ws : secs;

  switch (*type) {
    case Type: printf("%s\n", ft->filetype); break;
    case Rate: printf("%g\n", ft->signal.rate); break;
    case Channels: printf("%u\n", ft->signal.channels); break;
    case Samples: if (soxi_total ==-1) printf("%" PRIu64 "\n", ws); break;
    case Duration: if (soxi_total ==-1) printf("%s\n", str_time(secs)); break;
    case Duration_secs: if (soxi_total ==-1) printf("%f\n", secs); break;
    case Bits: printf("%u\n", ft->encoding.bits_per_sample); break;
    case Bitrate: size_and_bitrate(ft, &text); puts(text? text : "0"); break;
    case Precision: printf("%u\n", ft->signal.precision); break;
    case Encoding: printf("%s\n", sox_encodings_info[ft->encoding.encoding].desc); break;
    case Annotation: if (ft->oob.comments) {
      sox_comments_t p = ft->oob.comments;
      do printf("%s\n", *p); while (*++p);
    }
    break;
    case Full: display_file_info(ft, NULL, sox_false); break;
  }
  return !!sox_close(ft);
}

static void soxi_usage(int return_code)
{
  display_SoX_version(stdout);
  printf(
    "\n"
    "Usage: soxi [-V[level]] [-T] [-t|-r|-c|-s|-d|-D|-b|-B|-p|-e|-a] infile1 ...\n"
    "\n"
    "-V[n]\tIncrement or set verbosity level (default is 2)\n"
    "-T\tWith -s, -d or -D, display the total across all given files\n"
    "\n"
    "-t\tShow detected file-type\n"
    "-r\tShow sample-rate\n"
    "-c\tShow number of channels\n"
    ); printf(
    "-s\tShow number of samples (0 if unavailable)\n"
    "-d\tShow duration in hours, minutes and seconds (0 if unavailable)\n"
    "-D\tShow duration in seconds (0 if unavailable)\n"
    "-b\tShow number of bits per sample (0 if not applicable)\n"
    "-B\tShow the bitrate averaged over the whole file (0 if unavailable)\n"
    "-p\tShow estimated sample precision in bits\n"
    "-e\tShow the name of the audio encoding\n"
    "-a\tShow file comments (annotations) if available\n"
    "\n"
    "With no options, as much information as is available is shown for\n"
    "each given file.\n"
    );
  exit(return_code);
}

static int soxi(int argc, char * const * argv)
{
  static char const opts[] = "trcsdDbBpea?TV::";
  soxi_t type = Full;
  int opt, num_errors = 0;
  sox_bool do_total = sox_false;

  if (argc < 2)
    soxi_usage(0);
  lsx_getopt_init(argc, argv, opts, NULL, lsx_getopt_flag_opterr, 1, &optstate);
  while ((opt = lsx_getopt(&optstate)) > 0) /* act only on last option */
    if (opt == 'V') {
      int i; /* sscanf silently accepts negative numbers for %u :( */
      char dummy;     /* To check for extraneous chars in optstate.arg. */
      if (optstate.arg == NULL)
        ++sox_globals.verbosity;
      else {
        if (sscanf(optstate.arg, "%d %c", &i, &dummy) != 1 || i < 0) {
          sox_globals.verbosity = 2;
          lsx_fail("verbosity value `%s' is not a non-negative integer", optstate.arg);
          exit(1);
        }
        sox_globals.verbosity = (unsigned)i;
      }
    }
    else if (opt == 'T')
      do_total = sox_true;
    else if ((type = 1 + (strchr(opts, opt) - opts)) > Annotation)
      soxi_usage(1);

  if (type == Full)
    do_total = sox_true;
  else if (do_total && (type < Samples || type > Duration_secs)) {
    fprintf(stderr, "soxi: ignoring -T; n/a with other given option");
    do_total = sox_false;
  }
  soxi_total = -!do_total;
  for (; optstate.ind < argc; ++optstate.ind) {
    if (sox_is_playlist(argv[optstate.ind]))
      num_errors += (sox_parse_playlist((sox_playlist_callback_t)soxi1, &type, argv[optstate.ind]) != SOX_SUCCESS);
    else num_errors += soxi1(&type, argv[optstate.ind]);
  }
  if (type == Full) {
    if (soxi_file_count > 1 && soxi_total > 0)
      printf("Total Duration of %u files: %s\n", (unsigned)soxi_file_count, str_time(soxi_total));
  }
  else if (do_total) {
    if (soxi_total < 0)
      puts("0");
    else if (type == Duration)
      printf("%s\n", str_time(soxi_total));
    else printf("%f\n", soxi_total);
  }
  return num_errors;
}

static void set_replay_gain(sox_comments_t comments, file_t * f)
{
  rg_mode rg = replay_gain_mode;
  int try = 2; /* Will try to find the other GAIN if preferred one not found */
  size_t i, n = sox_num_comments(comments);

  if (rg != RG_off) while (try--) {
    char const * target =
      rg == RG_track? "REPLAYGAIN_TRACK_GAIN=" : "REPLAYGAIN_ALBUM_GAIN=";
    for (i = 0; i < n; ++i) {
      if (strncasecmp(comments[i], target, strlen(target)) == 0) {
        f->replay_gain = atof(comments[i] + strlen(target));
        f->replay_gain_mode = rg;
        return;
      }
    }
    rg ^= RG_track ^ RG_album;
  }
}

static void output_message(unsigned level, const char *filename, const char *fmt, va_list ap)
{
  char const * const str[] = {"FAIL", "WARN", "INFO", "DBUG"};
  if (sox_globals.verbosity >= level) {
    char base_name[128];
    sox_basename(base_name, sizeof(base_name), filename);
    if (show_progress == sox_option_yes) fprintf(stderr, "\n");
    fprintf(stderr, "%s %s %s: ", sox_globals.myname, str[min(level - 1, 3)], base_name);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
  }
}

static sox_bool cmp_comment_text(char const * c1, char const * c2)
{
  return c1 && c2 && !strcasecmp(c1, c2);
}

#ifdef _WIN32
static int sox_main(int argc, char **argv)
#else
int main(int argc, char **argv)
#endif
{
  size_t i;
  char mybase[8];
  int provisional_input_budget=0;

  sox_globals.myname = argv[0];
  {
    /* Reduce argv[0] to bare program name for error reports.
     * On Windows, remove .exe too.
     */
#ifdef _WIN32
    char *slash = strrchr(sox_globals.myname, '\\');
    char *dot   = slash ? strrchr(slash, '.') : NULL;
    if (dot) *dot = '\0';
#else
    char *slash = strrchr(sox_globals.myname, '/');
#endif
    if (slash) sox_globals.myname = slash + 1;
  }

  if (argc < 2) { usage(); exit(1); }

  gettimeofday(&load_timeofday, NULL);
  sox_globals.output_message_handler = output_message;

  if (0 != sox_basename(mybase, sizeof(mybase), sox_globals.myname))
  {
    if (0 == lsx_strncasecmp(mybase, "play", 4))
      sox_mode = sox_play;
    else if (0 == lsx_strncasecmp(mybase, "rec", 3))
      sox_mode = sox_rec;
    else if (0 == lsx_strncasecmp(mybase, "soxi", 4))
      sox_mode = sox_soxi;
  }

  if (!sox_mode && argc > 1 &&
      (!strcmp(argv[1], "--i") || !strcmp(argv[1], "--info")))
    --argc, ++argv, sox_mode = sox_soxi;

  if (sox_init() != SOX_SUCCESS)
    exit(1);

  stdin_is_a_tty = isatty(fileno(stdin));
  errno = 0; /* Both isatty & fileno may set errno. */

  atexit(atexit_cleanup);

  if (sox_mode == sox_soxi)
    exit(soxi(argc, argv));

  dsd_report_prepare_cli_errors(argc, argv);
  parse_options_and_filenames(argc, argv);

#if _OPENMP && HAVE_GETENV && HAVE_SETENV && HAVE_EXECVP
  /* Circumvent nasty defect in OpenMP whereby multiple invocations of SoX
   * in parallel become a hundred times slower. Do a lot of careful checking
   * because if OMP_WAITPOLICY isn't set, we'll go into an infinite loop.
   */
  if (sox_globals.use_threads && !getenv("OMP_WAIT_POLICY")) {
    if (setenv("OMP_WAIT_POLICY", "PASSIVE", 0) == 0 &&
        getenv("OMP_WAIT_POLICY") != NULL) {
      argv[argc] = NULL;  /* Make sure it's NULL-terminated */
      lsx_report("execing myself to set OMP_WAIT_POLICY");
      execvp(argv[0], argv);
      lsx_warn("can't exec myself to set OMP_WAIT_POLICY");
    }
  }
#endif

  if (sox_globals.verbosity > 2)
    display_SoX_version(stderr);

  input_count = file_count ? file_count - 1 : 0;

  if (file_count) {
    sox_format_handler_t const * handler =
      sox_write_handler(ofile->filename, ofile->filetype, NULL);
    is_player = handler &&
      (handler->flags & SOX_FILE_DEVICE) && !(handler->flags & SOX_FILE_PHONY);
  }

  if (combine_method == sox_default)
    combine_method = is_player? sox_sequence : sox_concatenate;

  /* Allow e.g. known length processing in this case */
  if (combine_method == sox_sequence && input_count == 1)
    combine_method = sox_concatenate;

  /* Make sure we got at least the required # of input filenames */
  if (input_count < 1) {
    lsx_fail("no input filenames specified. For help say `%s -h'", sox_globals.myname);
    exit(1);
  }

  if (!dsd_plan_only) {
    for (i=0;i<file_count;++i) {
      const char *type=files[i]->filetype;
      if (!type) type=lsx_find_file_extension(files[i]->filename);
      if (type && (!strcasecmp(type,"dsf") || !strcasecmp(type,"dff") ||
          !strcasecmp(type,"wsd"))) {
        lsx_dsd_memory_begin();
        break;
      }
    }
  }

  /* An untyped input can contain DSD regardless of its suffix, including
   * stdin. Use the same requested-byte admission budget before the first
   * input is acquired; if detection proves this is a PCM-only job, retire
   * the provisional budget before graph/effect/output processing. */
  if (!dsd_plan_only && !lsx_dsd_memory_active())
    for (i=0;i<input_count;++i)
      if (!files[i]->filetype) {
        lsx_dsd_memory_begin();
        provisional_input_budget=1;
        break;
      }

  /* File-option failures are reported before input acquisition. The report
   * destination and parsed filenames are available after the input guard. */
  if (precision_requested==LSX_PRECISION_64 && dsd_report_path && !dsd_plan_only)
    dsd_report_preflight_destination();

  /* Readable DSD names are output selection, not input clock overrides. */
  for (i=0;i<input_count;i++)
    if (files[i]->named_dsd_rate) {
      lsx_fail("-r dsdNNN selects an output DSD rate; place it before the DSD output filename");
      exit(1);
    }
  if (ofile->named_dsd_rate) {
    sox_format_handler_t const *out=sox_write_handler(ofile->filename,ofile->filetype,NULL);
    if (!out || (strcmp(out->names[0],"dsf") && strcmp(out->names[0],"dff"))) {
      lsx_fail("-r dsdNNN requires a DSF (.dsf) or DSDIFF (.dff) output, not PCM");
      exit(1);
    }
  }
  /* Check for misplaced input/output-specific options */
  for (i = 0; i < input_count; ++i) {
    if (files[i]->encoding.compression != HUGE_VAL) {
      lsx_fail("a compression factor can be given only for an output file");
      exit(1);
    }
    if (files[i]->oob.comments != NULL) {
      lsx_fail("comments can be given only for an output file");
      exit(1);
    }
  }
  if (ofile->volume != HUGE_VAL) {
    lsx_fail("-v can only be given for an input file; use `gain' or `vol'");
    exit(1);
  }
  if (ofile->signal.length != SOX_UNSPEC) {
    lsx_fail("--ignore-length can only be given for an input file");
    exit(1);
  }

  for (i = 0; i < input_count; i++) {
    size_t j;
    file_t * f;

    /* Open in reverse order when recording (see below) */
    j = (sox_mode == sox_rec) ? input_count - 1 - i : i;
    f = files[j];

    /* When mixing audio, default to input side volume adjustments that will
     * make sure no clipping will occur.  Users probably won't be happy with
     * this, and will override it, possibly causing clipping to occur. */
    if (combine_method == sox_mix && !uservolume)
      f->volume = 1.0 / input_count;
    else if (combine_method == sox_mix_power && !uservolume)
      f->volume = 1.0 / sqrt((double)input_count);

    if (sox_mode == sox_rec && !j) {       /* Set the recording parameters: */
      if (input_count > 1) {               /* from the (just openned) next */
        f->signal = files[1]->ft->signal;  /* input file, or from the output */
        f->encoding = files[1]->ft->encoding;
      } else {
        f->signal = files[1]->signal;      /* file (which is not open yet). */
        f->encoding = files[1]->encoding;
      }
    }
    /* Phase 05A may need native RF64 table semantics before its precision
     * preflight; only explicit64 and positively recognized WAV inputs use
     * the private reader. Ordinary commands retain sox_open_read exactly. */
    if (precision_requested==LSX_PRECISION_64 && f->filename &&
        strcmp(f->filename,"-") &&
        ((!f->filetype &&
          ((strrchr(f->filename,'.') &&
            (!strcasecmp(strrchr(f->filename,'.'),".wav") ||
             !strcasecmp(strrchr(f->filename,'.'),".wave") ||
             !strcasecmp(strrchr(f->filename,'.'),".rf64"))))) ||
         (f->filetype && !strcmp(f->filetype,"wav"))) &&
        !f->encoding.encoding && !f->encoding.bits_per_sample)
      files[j]->ft=lsx_pcm_f64_wav_open_read(f->filename,&f->signal);
    else
      files[j]->ft = sox_open_read(f->filename, &f->signal, &f->encoding, f->filetype);
    if (!dsd_plan_only && files[j]->ft &&
        files[j]->ft->encoding.encoding==SOX_ENCODING_DSD) {
      lsx_dsd_memory_begin();
      provisional_input_budget=0;
    }
    if (!files[j]->ft)
      /* sox_open_read() will call lsx_warn for most errors.
       * Rely on that printing something. */
      exit(2);
    if (show_progress == sox_option_default &&
        (files[j]->ft->handler.flags & SOX_FILE_DEVICE) != 0 &&
        (files[j]->ft->handler.flags & SOX_FILE_PHONY) == 0)
      show_progress = sox_option_yes;
  }

  if (provisional_input_budget)
    lsx_dsd_memory_end_detection();

  if (replay_gain_mode == RG_default)
    replay_gain_mode = is_player?
      input_count > 1 &&               /* Simple heuristic to determine if */
      cmp_comment_text(                /* replay-gain should be in album mode */
          sox_find_comment(files[0]->ft->oob.comments, "artist"),
          sox_find_comment(files[1]->ft->oob.comments, "artist")) &&
      cmp_comment_text(
          sox_find_comment(files[0]->ft->oob.comments, "album"),
          sox_find_comment(files[1]->ft->oob.comments, "album"))?
      RG_album : RG_track : RG_off;

  for (i = 0; i < input_count; i++)
    set_replay_gain(files[i]->ft->oob.comments, files[i]);

#ifndef _WIN32
  setsig(SIGPIPE, SIG_IGN);
#endif

  /* Loop through the rest of the arguments looking for effects */
  add_eff_chain();
  parse_effects(argc, argv);
  eff_chain_count++;
  /* Note: Purposely not calling add_eff_chain() to save some
   * memory although it would be more consistent to do so.
   */

  /* Not the best way for users to do this; now deprecated in favour of soxi. */
  if (!show_progress && !nuser_effects[current_eff_chain] &&
      ofile->filetype && !strcmp(ofile->filetype, "null")) {
    for (i = 0; i < input_count; i++)
      report_file_info(files[i]);
    dsd_report_early_success_exit();
  }

  if (!sox_globals.repeatable) {/* Re-seed PRNG? */
    struct timeval now;
    gettimeofday(&now, NULL);
    sox_globals.ranqd1 = (int32_t)(now.tv_sec - now.tv_usec);
  }

  /* Save things that sox_sequence needs to be reinitialized for each segued
   * block of input files.*/
  ofile_signal_options = ofile->signal;
  ofile_encoding_options = ofile->encoding;

  /* If user specified an effects filename then use that file
   * to load user effects.  Free any previously specified options
   * from the command line.
   */
  if (effects_filename)
  {
    read_user_effects(effects_filename);
  }
  append_requested_dop();

  {
    int status;
    int finalization_failed = 0;
    /* Inspect fatal flow status before the final-input EOF condition: the
     * last output block can fail after the input counter has advanced. */
    while ((status=process()) != SOX_EOF && !user_abort)
    {
      if (status == LSX_EFF_FATAL) {finalization_failed = 1;break;}
      if (current_input >= input_count) break;
      if (advance_eff_chain() == SOX_EOF)
        break;

      if (!save_output_eff)
      {
        if (close_output_checked() != SOX_SUCCESS) {
          finalization_failed = 1;
          break;
        }
      }
    }
    if (user_abort) finalization_failed = 1;
    if (effects_chain) sox_delete_effects_chain(effects_chain);
    effects_chain = NULL;
    dsd_graph_source_report();
    if (finalization_failed) {
      delete_eff_chains();
      cleanup(); /* On failure, cleanup removes a partial regular output. */
      return 2;
    }
  }
  delete_eff_chains();

  for (i = 0; i < file_count; ++i)
    if (files[i]->ft->clips != 0)
      lsx_warn(i < input_count?"`%s' input clipped %" PRIu64 " samples" :
                              "`%s' output clipped %" PRIu64 " samples; decrease volume?",
          (files[i]->ft->handler.flags & SOX_FILE_DEVICE)?
                       files[i]->ft->handler.names[0] : files[i]->ft->filename,
          (uint64_t)(files[i]->ft->clips));

  if (mixing_clips > 0)
    lsx_warn("mix-combining clipped %" PRIu64 " samples; decrease volume?", mixing_clips);

  for (i = 0; i < file_count; i++)
    if (files[i]->volume_clips > 0)
      lsx_warn("`%s' balancing clipped %" PRIu64 " samples; decrease volume?",
          files[i]->filename, files[i]->volume_clips);

  /* A subprocess can emit a syntactically complete audio file and still
   * fail (HTTP error, truncated response, decoder failure). Reap and check
   * all external readers BEFORE closing the output, issuing "complete" DSD
   * evidence, or setting success. Keep the reader metadata alive for the
   * DSD report; ordinary cleanup owns the final format-object free. */
  {
    int input_failed = 0;
    for (i = 0; i < input_count; ++i)
      if (files[i]->ft && (lsx_dff_dst_failed(files[i]->ft) ||
          lsx_finalize_child_read(files[i]->ft) != SOX_SUCCESS))
        input_failed = 1;
    if (input_failed) {
      cleanup(); /* The still-open regular output is removed on failure. */
      return 2;
    }
  }

  /* The output file must be closed *after* collecting its clip statistics,
   * but before announcing completion.  A failed close is a failed command. */
  if (ofile->ft && close_output_checked() != SOX_SUCCESS) {
    cleanup();
    return 2;
  }

  /* Final status is published only after the output writer closes cleanly.
   * A reporting failure is a command failure, not a completed conversion. */
  if (dsd_report_publish("complete")!=SOX_SUCCESS) {
    /* The failed publication has closed its stream. Do not retry through
     * cleanup: reopening a FIFO with no reader would block indefinitely. */
    dsd_report_active=sox_false;
    cleanup();
    return 2;
  }
  if (show_progress) {
    if (user_abort)
      fprintf(stderr, "Aborted.\n");
    else if (user_skip && sox_mode != sox_rec)
      fprintf(stderr, "Skipped.\n");
    else
      fprintf(stderr, "Done.\n");
  }

  success = 1; /* Signal success to cleanup so the output file isn't removed. */

  cleanup();

  return 0;
}

#ifdef _WIN32

# ifndef _MSC_VER

#  include <windows.h>

# else

/* Do not include windows.h because of double definition of
 * __timeb64; replace this by local definitions */

#define CP_UTF8 65001
typedef int             BOOL;
typedef const wchar_t*  LPCWSTR;
typedef wchar_t*        LPWSTR;
typedef unsigned int    UINT;

LPWSTR* __stdcall CommandLineToArgvW (LPCWSTR, int*);
LPWSTR  __stdcall GetCommandLineW();
UINT    __stdcall GetConsoleOutputCP (void);
BOOL    __stdcall SetConsoleOutputCP (UINT);
char*             win32_utf16_to_utf8 (const wchar_t*);

# endif

static UINT g_old_output_cp = ((UINT)-1);

static void lsx_init_console(void)
{
  g_old_output_cp = GetConsoleOutputCP();
  SetConsoleOutputCP(CP_UTF8);
}

static void lsx_uninit_console(void)
{
  if(g_old_output_cp != ((UINT)-1)) {
    SetConsoleOutputCP(g_old_output_cp);
  }
}

static void lsx_init_commandline_arguments(int *argc, char ***argv)
{
  int i, nArgs;
  LPWSTR *szArglist;

  szArglist = CommandLineToArgvW(GetCommandLineW(), &nArgs);

  if(NULL == szArglist) {
    fprintf(stderr, "\nFATAL: CommandLineToArgvW failed\n\n");
    exit(-1);
  }

  lsx_valloc(*argv, nArgs);
  *argc = nArgs;

  for(i = 0; i < nArgs; i++)
    (*argv)[i] = win32_utf16_to_utf8(szArglist[i]);

  LocalFree(szArglist);
}

static void lsx_free_commandline_arguments(int *argc, char ***argv)
{
  int i = 0;

  if(*argv != NULL) {
    for(i = 0; i < *argc; i++) {
      if((*argv)[i] != NULL) {
        free((*argv)[i]);
        (*argv)[i] = NULL;
      }
    }
    free(*argv);
    *argv = NULL;
  }
}

int main(void)
{
  int sox_argc;
  char **sox_argv;
  int exit_code;

  lsx_init_console();
  lsx_init_commandline_arguments(&sox_argc, &sox_argv);

  exit_code = sox_main(sox_argc, sox_argv);

  lsx_uninit_console();
  lsx_free_commandline_arguments(&sox_argc, &sox_argv);

  return exit_code;
}

#endif /* _WIN32 */
