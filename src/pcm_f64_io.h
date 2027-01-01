/* Internal binary64 WAV entry points.  Not installed; no public format ABI. */
#ifndef LSX_PCM_F64_IO_H
#define LSX_PCM_F64_IO_H
#include "pcm_f64.h"
#include "sox_ng.h"
#include "sox_dsd.h"
sox_format_handler_t const *lsx_wav_format_fn(void);
/* Metadata-only output negotiation: the actual legacy handler's selection,
 * without opening a destination or invoking the writer. */
bool lsx_pcm_f64_resolve_output(const sox_format_handler_t *handler,
    const char *filename, sox_signalinfo_t *signal,
    sox_encodinginfo_t *encoding);
/* Private, read-side WAV parse mode. Never propagated to a public format handler. */
#define LSX_WAV_NATIVE_RF64_TABLE 0x80000000u
/* Native-only open: permits ds64 sizes for ancillary sentinel-sized chunks.
 * Ordinary sox_open_read() retains its historical RF64 parsing contract. */
sox_format_t *lsx_pcm_f64_wav_open_read(const char *path,
    const sox_signalinfo_t *signal);

typedef struct {
  pcm_f64_format stream;
  sox_encoding_t encoding;
  unsigned container_bits;
  unsigned valid_bits;
  uint32_t speaker_mask;
  bool has_speaker_mask;
  bool big_endian;
  bool extensible;
  uint64_t data_bytes;
} lsx_pcm_f64_wav_facts;

/* Queries the actual WAV handler state, never the filename extension or a
 * user-supplied encoding override. A successful query does not consume data. */
/* Static capability only. Never claims descriptor seekability or commits a
 * header; accepts the selected built-in handler rather than a filename. */
bool lsx_pcm_f64_wav_static_write_capable(const sox_format_handler_t *handler,
    uint32_t rate, unsigned channels, sox_encoding_t encoding, unsigned bits);

pcm_f64_status lsx_pcm_f64_wav_query(const sox_format_t *ft,
    lsx_pcm_f64_wav_facts *facts);
/* Read-only, metadata/FD-only query. The writer uses the same extent and
 * regular-file rules before its retained-descriptor commit. NULL is ready. */
const char *lsx_pcm_f64_source_precommit_issue(const sox_format_t *ft);
pcm_f64_progress lsx_pcm_f64_wav_read(sox_format_t *ft, pcm_f64_output out);
pcm_f64_progress lsx_pcm_f64_wav_write(sox_format_t *ft, pcm_f64_input in);

/* Output through the ordinary SoX writers. An integer or companded PCM writer
 * takes each sample rounded once, to its own precision (ties away from zero,
 * clipped and counted in ft->clips). A floating-point writer takes the words
 * themselves, or the nearest binary32. */
/* The number of bits that a writer of this encoding keeps of an integer
 * sample; 0 if it does not round one (floating point). */
unsigned lsx_pcm_writer_bits(sox_encoding_t encoding, unsigned bits);
/* NULL if binary64 samples can be written, or the reason, before any open. */
const char *lsx_pcm_f64_writer_issue(const sox_format_handler_t *handler,
    sox_encoding_t encoding, unsigned bits);
/* Any output that passed lsx_pcm_f64_writer_issue, opened with sox_open_write,
 * or the WAV writer of lsx_pcm_f64_wav_open_write. */
pcm_f64_progress lsx_pcm_f64_write(sox_format_t *ft, pcm_f64_input in);
size_t lsx_rawwrite_f64(sox_format_t *ft, const double *buf, size_t samples);
size_t lsx_sndfile_write_f64(sox_format_t *ft, const double *buf, size_t samples);
size_t lsx_wavpack_write_f64(sox_format_t *ft, const double *buf, size_t samples);

/* Phase 02B: built-in FLAC decoder integer ingress.  These are private
 * adapters, not a new FLAC format/parser or public sample representation.
 * Dynamic FLAC plugins are deliberately ineligible, even when they can be
 * opened by the legacy libSoX format registry. */
typedef struct {
  pcm_f64_format stream;
  unsigned bits_per_sample;     /* actual FLAC STREAMINFO width */
} lsx_pcm_f64_flac_facts;

pcm_f64_status lsx_pcm_f64_flac_query(const sox_format_t *ft,
    lsx_pcm_f64_flac_facts *facts);
pcm_f64_progress lsx_pcm_f64_flac_read(sox_format_t *ft, pcm_f64_output out);

/* FLAC handler-private, defined only when its built-in identity is linked.
 * The adapter guards both calls with formats.h's built-in FLAC condition. */
pcm_f64_status lsx_flac_native_facts(const sox_format_t *ft,
    lsx_pcm_f64_flac_facts *facts);
pcm_f64_status lsx_flac_native_decoder_state(const sox_format_t *ft,
    bool *at_eof);
/* Verify physical EOF, exact declared extent and any supplied MD5 once. */
pcm_f64_status lsx_flac_native_finish(sox_format_t *ft);
/* Reader-owned, bounded scratch. Built-in only; may grow once per capacity.
 * The returned buffer remains valid until the next growth or close. */
sox_sample_t *lsx_flac_native_scratch(sox_format_t *ft, size_t samples);

/* Exact known-length, small RIFF/RIFX output ONLY. The writer is not exposed
 * to the CLI until the phase-specific qualification and native coordinator.
 * source and raw_source (if supplied) are checked against the actual
 * acquired output descriptor before any truncation.  report_path is also
 * checked for aliasing. Layout ownership remains with the WAV handler. */
sox_format_t *lsx_pcm_f64_wav_open_write(const char *path,
    const pcm_f64_format *format, sox_encoding_t encoding, unsigned bits,
    bool big_endian, const char *filetype, const sox_dsd_layout_t *layout,
    const sox_format_t *source, FILE *raw_source, const char *report_path,
    sox_bool (*overwrite_permitted)(const char *filename));

/* Phase 06A: native DSF/DFF open on the SAME nontruncating inspected
 * descriptor. The returned standard SoX writer owns the descriptor and its
 * existing bit packing. Unlike legacy open_write, an ineligible destination
 * never sees fopen(w+b). Requires POSIX regular-file seekability. */
sox_format_t *lsx_pcm_f64_dsd_open_write(const char *path,
    const sox_signalinfo_t *signal, const sox_encodinginfo_t *encoding,
    const char *filetype, const sox_dsd_layout_t *layout,
    const sox_format_t *source, const char *report_path,
    sox_bool (*overwrite_permitted)(const char *filename),
    sox_bool (*cancel_requested)(void));

/* WAV handler-private calls. Used only by the same-identity dispatch above
 * and the format-layer, descriptor-preserving native open implementation. */
pcm_f64_status lsx_wav_native_facts(const sox_format_t *,
    lsx_pcm_f64_wav_facts *);
pcm_f64_progress lsx_wav_native_read(sox_format_t *, pcm_f64_output);
pcm_f64_progress lsx_wav_native_write(sox_format_t *, pcm_f64_input);
/* Private zero-run sparse emission for bounded 4 GiB qualification on
 * seekable outputs. This is not part of libSoX's public ABI or CLI. */
pcm_f64_status lsx_wav_native_sparse_zero_frames(sox_format_t *, uint64_t);

bool lsx_wav_native_is_writer(const sox_format_t *);
pcm_f64_status lsx_wav_native_admit_scratch(sox_format_t *,unsigned);
void lsx_wav_native_discard_scratch(sox_format_t *);
int lsx_wav_native_reserve_header(sox_format_t *,uint64_t);
pcm_f64_status lsx_wav_native_prepare_write(sox_format_t *, uint64_t, bool length_known, bool keep_mask, uint32_t);

/* A floating-point request (any size or 32-bit) to a handler whose float
 * encoding has its own name (WavPack) becomes that encoding. */
void lsx_encoding_map_float(const sox_format_handler_t *handler,
    sox_encodinginfo_t *encoding);
/* NULL, or why this handler must refuse the request before any open instead
 * of writing the nearest encoding that it has. */
const char *lsx_encoding_issue(const sox_format_handler_t *handler,
    const sox_encodinginfo_t *encoding);

#endif
