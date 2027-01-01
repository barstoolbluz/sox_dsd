/* libSoX microsoft's WAVE sound format handler
 *
 * Copyright (C) 1998-2006 Chris Bagwell (cbagwell@sprynet.com)
 * Copyright (C) 1997 Graeme W. Gill
 * Copyright (C) 1992 Rick Richardson
 * Copyright (C) 1991 Lance Norskog And Sundry Contributors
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

 /*
  * Info for format tags can be found at:
  *   http://www-mmsp.ece.mcgill.ca/Documents/AudioFormats/WAVE/WAVE.html
  */

#include "sox_i.h"
#include "pcm_f64_io.h"
#include <float.h>
#include <fenv.h>


#include "ima_rw.h"
#include "adpcm.h"
#ifdef EXTERNAL_GSM

#ifdef HAVE_GSM_GSM_H
#include <gsm/gsm.h>
#else
#include <gsm.h>
#endif

#else
#include "../libgsm/gsm.h"
#endif

/* Magic length written when its not possible to write valid lengths.
 * This can be either because of non-seekable output or because
 * the length can not be represented by the 32-bits used in WAV files.
 * When magic length is detected on inputs, disable any length
 * logic.
 */
#include "wav-size.h"
#include "dsd_layout_i.h"
#define MS_UNSPEC LSX_WAV_MS_UNSPEC

#include "wav-formats.h"

/* To allow padding to samplesPerBlock. Works, but currently never true. */
static const size_t pad_nsamps = sox_false;

/* Private data for .wav file */
typedef struct {
    lsx_dsd_layout_state_t metadata;
    uint32_t originalSpeakerMask;
    sox_bool hadSpeakerMask;
    /* samples/channel reading: starts at total count and decremented  */
    /* writing: starts at 0 and counts samples written */
    uint64_t  numSamples;
    uint64_t  originalSamples; /* Read-side total, not decremented by reads. */
    size_t    dataLength;           /* Needed for ADPCM writing */
    unsigned short formatTag;       /* What type of encoding file is in use */
    unsigned short samplesPerBlock;
    unsigned short blockAlign;
    size_t dataStart;               /* Needed for seeking */
    char           * comment;
    int ignoreSize;                 /* ignoreSize allows us to process 32-bit
                                     * WAV files that are greater then 2Gb
                                     * and can't be represented by
                                     * the 32-bit size field. */

    /* The following are used by *ADPCM wav files */
    unsigned short nCoefs;          /* ADPCM: number of coef sets */
    short         *lsx_ms_adpcm_i_coefs;  /* ADPCM: coef sets */
    void          *ms_adpcm_data;   /* Private data of adpcm decoder */
    unsigned char *packet;          /* Temporary buffer for packets */
    short         *samples;         /* Interleaved samples buffer */
    short         *samplePtr;       /* Pointer to current sample  */
    short         *sampleTop;       /* End of samples-buffer */
    unsigned short blockSamplesRemaining;  /* Samples remaining per channel */
    int            state[16];       /* Step-size info for *ADPCM writes */

    /* The following are used by GSM 6.10 wav files */
    gsm            gsmhandle;
    gsm_signal     *gsmsample;
    int            gsmindex;
    size_t         gsmbytecount;    /* Count of bytes written to data block */
    sox_bool       isRF64;          /* True if file being read is a RF64 */
    uint64_t       ds64_dataSize;   /* Size of data chunk from ds64 header */
    uint64_t       native_rf64_riff_size, native_rf64_frames;
    bool native_rf64_valid, native_rf64_bad, native_data_was_sentinel;
    bool native_rf64_checked;
    off_t native_ds64_body_offset;
    uint64_t native_ds64_body_length;
    uint32_t native_rf64_riff32;
    unsigned char *native_ds64_table_used; /* consumed native ds64 entries */
    bool native_fact_present, native_fact_bad;
    uint32_t native_fact_frames;

    /* Parse-time facts from the actual WAV header, never user overrides. */
    uint16_t native_header_tag;
    uint16_t native_channels, native_bits, native_valid_bits;
    uint16_t native_block_align;
    uint32_t native_rate, native_byte_rate;
    uint32_t native_mask;
    uint8_t native_guid[16];
    uint64_t native_data_size;
    bool native_big, native_ext, native_bad_fmt_extent;

    /* One lifetime and one accounting owner: this WAV handler.  The legacy
     * sample I/O and native frame I/O must never share an active cursor. */
    unsigned native_access; /* 0 none; 1 legacy; 2 native */
    bool native_writer, native_failed, native_length_known;
    uint64_t native_frames_expected, native_frames_done;
    uint32_t native_header_bytes; /* checked exact data offset */
    bool native_writer_mask_present;
    uint32_t native_writer_mask;
    unsigned char *native_scratch; /* bounded, allocated at first native I/O */
    size_t native_scratch_capacity;

    /* WAV write-side diagnostics.  A seekable output can write the header
     * twice, so keep warning state in the format instance rather than
     * emitting duplicate advisories from wavwritehdr(). */
    lsx_wav_warning_state_t sizeWarnings;
    uint64_t native_memory_file_bytes;
} priv_t;

static char *wav_format_str(unsigned wFormatTag);

static int wavwritehdr(sox_format_t *, int);

/* The legacy graph can also consume DSD. Its uncompressed WAV writer
 * shares the live file ledger, but ordinary non-DSD WAV stays sparse. */
static int graph_wav_admitted(const sox_format_t *ft, const priv_t *wav)
{
    return !wav->native_writer && lsx_dsd_memory_active() &&
        (wav->formatTag==WAVE_FORMAT_PCM ||
         wav->formatTag==WAVE_FORMAT_IEEE_FLOAT) &&
        ft->encoding.bits_per_sample && !(ft->encoding.bits_per_sample & 7);
}

static int graph_wav_reserve(sox_format_t *ft, priv_t *wav, uint64_t bytes)
{
    if (!graph_wav_admitted(ft,wav)) return 0;
    if (lsx_dsd_output_reserve(ft,bytes,&wav->native_memory_file_bytes)) {
        wav->native_failed=true;
        return -1;
    }
    return 0;
}


static const char write_error_msg[] = "write error";
#define write_error() { \
    lsx_fail_errno(ft, SOX_EOF, write_error_msg); \
    return SOX_EOF; \
}

static void wav_emit_size_warnings(unsigned actions)
{
    if (actions & LSX_WAV_WARN_SAMPLE_COUNT)
        lsx_warn("sample count exceeds WAV fact chunk's 32-bit field: "
            "writing unspecified sample count");
    if (actions & LSX_WAV_WARN_DATA_LENGTH)
        lsx_warn("RIFF or data length exceeds WAV's 32-bit size fields: "
            "writing unspecified data length");
}


/****************************************************************************/
/* IMA ADPCM Support Functions Section                                      */
/****************************************************************************/

/*
 *
 * ImaAdpcmReadBlock - Grab and decode complete block of samples
 *
 */
static unsigned short  ImaAdpcmReadBlock(sox_format_t * ft)
{
    priv_t *       wav = (priv_t *) ft->priv;
    size_t bytesRead;
    int samplesThisBlock;

    /* Pull in the packet and check the header */
    bytesRead = lsx_readbuf(ft, wav->packet, (size_t)wav->blockAlign);
    samplesThisBlock = wav->samplesPerBlock;
    if (bytesRead < wav->blockAlign)
    {
        /* If it looks like a valid header is around then try and */
        /* work with partial blocks.  Specs say it should be null */
        /* padded but I guess this is better than trailing quiet. */
        samplesThisBlock = lsx_ima_samples_in((size_t)0, (size_t)ft->signal.channels, bytesRead, (size_t) 0);
        if (samplesThisBlock == 0 || samplesThisBlock > wav->samplesPerBlock)
        {
            lsx_warn("premature EOF on input file");
            return 0;
        }
    }

    wav->samplePtr = wav->samples;

    /* For a full block, the following should be true: */
    /* wav->samplesPerBlock = blockAlign - 8byte header + 1 sample in header */
    lsx_ima_block_expand_i(ft->signal.channels, wav->packet, wav->samples, samplesThisBlock);
    return samplesThisBlock;

}

/****************************************************************************/
/* MS ADPCM Support Functions Section                                       */
/****************************************************************************/

/*
 *
 * AdpcmReadBlock - Grab and decode complete block of samples
 *
 */
static unsigned short  AdpcmReadBlock(sox_format_t * ft)
{
    priv_t *       wav = (priv_t *) ft->priv;
    size_t bytesRead;
    int samplesThisBlock;
    const char *errmsg;

    /* Pull in the packet and check the header */
    bytesRead = lsx_readbuf(ft, wav->packet, (size_t) wav->blockAlign);
    samplesThisBlock = wav->samplesPerBlock;
    if (bytesRead < wav->blockAlign)
    {
        /* If it looks like a valid header is around then try and */
        /* work with partial blocks.  Specs say it should be null */
        /* padded but I guess this is better than trailing quiet. */
        samplesThisBlock = lsx_ms_adpcm_samples_in((size_t)0, (size_t)ft->signal.channels, bytesRead, (size_t)0);
        if (samplesThisBlock == 0 || samplesThisBlock > wav->samplesPerBlock)
        {
            lsx_warn("premature EOF on input file");
            return 0;
        }
    }

    errmsg = lsx_ms_adpcm_block_expand_i(wav->ms_adpcm_data, ft->signal.channels, wav->nCoefs, wav->lsx_ms_adpcm_i_coefs, wav->packet, wav->samples, samplesThisBlock);

    if (errmsg)
        lsx_warn("%s", errmsg);

    return samplesThisBlock;
}

/****************************************************************************/
/* Common ADPCM Write Function                                              */
/****************************************************************************/

static int xxxAdpcmWriteBlock(sox_format_t * ft)
{
    priv_t * wav = (priv_t *) ft->priv;
    size_t chans, ct;
    short *p;

    chans = ft->signal.channels;
    p = wav->samplePtr;
    ct = p - wav->samples;
    if (ct>=chans) {
        /* zero-fill samples if needed to complete block */
        for (p = wav->samplePtr; p < wav->sampleTop; p++) *p=0;
        /* compress the samples to wav->packet */
        if (wav->formatTag == WAVE_FORMAT_ADPCM) {
            lsx_ms_adpcm_block_mash_i((unsigned) chans, wav->samples, wav->samplesPerBlock, wav->state, wav->packet, wav->blockAlign);
        }else{ /* WAVE_FORMAT_IMA_ADPCM */
            lsx_ima_block_mash_i((unsigned) chans, wav->samples, wav->samplesPerBlock, wav->state, wav->packet, 9);
        }
        /* write the compressed packet */
        if (lsx_writebuf(ft, wav->packet, (size_t) wav->blockAlign) != wav->blockAlign)
            write_error();
        /* update lengths and samplePtr */
        wav->dataLength += wav->blockAlign;
        if (pad_nsamps)
          wav->numSamples += wav->samplesPerBlock;
        else
          wav->numSamples += ct/chans;
        wav->samplePtr = wav->samples;
    }
    return (SOX_SUCCESS);
}

/****************************************************************************/
/* WAV GSM6.10 support functions                                            */
/****************************************************************************/
/* create the gsm object, malloc buffer for 160*2 samples */
static int wavgsminit(sox_format_t * ft)
{
    int valueP=1;
    priv_t *       wav = (priv_t *) ft->priv;
    wav->gsmbytecount=0;
    wav->gsmhandle=gsm_create();
    if (!wav->gsmhandle)
    {
        lsx_fail_errno(ft,SOX_EOF,"cannot create GSM object");
        return (SOX_EOF);
    }

    if(gsm_option(wav->gsmhandle,GSM_OPT_WAV49,&valueP) == -1){
        lsx_fail_errno(ft,SOX_EOF,"error setting gsm_option for WAV49 format. Recompile gsm library with -DWAV49 option and relink sox");
        return (SOX_EOF);
    }

    lsx_valloc(wav->gsmsample, 160*2);
    wav->gsmindex=0;
    return (SOX_SUCCESS);
}

/*destroy the gsm object and free the buffer */
static void wavgsmdestroy(sox_format_t * ft)
{
    priv_t *       wav = (priv_t *) ft->priv;
    gsm_destroy(wav->gsmhandle);
    free(wav->gsmsample);
}

static size_t wavgsmread(sox_format_t * ft, sox_sample_t *buf, size_t len)
{
    priv_t *       wav = (priv_t *) ft->priv;
    size_t done=0;
    int bytes;
    gsm_byte    frame[65];

    ft->sox_errno = SOX_SUCCESS;

  /* copy out any samples left from the last call */
    while(wav->gsmindex && (wav->gsmindex<160*2) && (done < len))
        buf[done++]=SOX_SIGNED_16BIT_TO_SAMPLE(wav->gsmsample[wav->gsmindex++],);

  /* read and decode loop, possibly leaving some samples in wav->gsmsample */
    while (done < len) {
        wav->gsmindex=0;
        bytes = lsx_readbuf(ft, frame, (size_t)65);
        if (bytes <=0)
            return done;
        if (bytes<65) {
            lsx_warn("invalid GSM frame size: %d bytes",bytes);
            return done;
        }
        /* decode the long 33 byte half */
        if(gsm_decode(wav->gsmhandle,frame, wav->gsmsample)<0)
        {
            lsx_fail_errno(ft,SOX_EOF,"error during gsm decode");
            return 0;
        }
        /* decode the short 32 byte half */
        if(gsm_decode(wav->gsmhandle,frame+33, wav->gsmsample+160)<0)
        {
            lsx_fail_errno(ft,SOX_EOF,"error during gsm decode");
            return 0;
        }

        while ((wav->gsmindex <160*2) && (done < len)){
            buf[done++]=SOX_SIGNED_16BIT_TO_SAMPLE(wav->gsmsample[(wav->gsmindex)++],);
        }
    }

    return done;
}

static int wavgsmflush(sox_format_t * ft)
{
    gsm_byte    frame[65];
    priv_t *       wav = (priv_t *) ft->priv;

    /* zero fill as needed */
    while(wav->gsmindex<160*2)
        wav->gsmsample[wav->gsmindex++]=0;

    /*encode the even half short (32 byte) frame */
    gsm_encode(wav->gsmhandle, wav->gsmsample, frame);
    /*encode the odd half long (33 byte) frame */
    gsm_encode(wav->gsmhandle, wav->gsmsample+160, frame+32);
    if (lsx_writebuf(ft, frame, (size_t) 65) != 65)
        write_error();
    wav->gsmbytecount += 65;

    wav->gsmindex = 0;
    return (SOX_SUCCESS);
}

static size_t wavgsmwrite(sox_format_t * ft, const sox_sample_t *buf, size_t len)
{
    priv_t * wav = (priv_t *) ft->priv;
    size_t done = 0;
    int rc;

    ft->sox_errno = SOX_SUCCESS;

    while (done < len) {
        SOX_SAMPLE_LOCALS;
        while ((wav->gsmindex < 160*2) && (done < len))
            wav->gsmsample[(wav->gsmindex)++] =
                SOX_SAMPLE_TO_SIGNED_16BIT(buf[done++], ft->clips);

        if (wav->gsmindex < 160*2)
            break;

        rc = wavgsmflush(ft);
        if (rc)
            return 0;
    }
    return done;

}

static int wavgsmstopwrite(sox_format_t * ft)
{
    priv_t *       wav = (priv_t *) ft->priv;

    ft->sox_errno = SOX_SUCCESS;

    if (wav->gsmindex)
        if (wavgsmflush(ft))
            write_error();

    /* Add a pad byte if amount of written bytes is not even. */
    if (wav->gsmbytecount && wav->gsmbytecount % 2){
        if(lsx_writeb(ft, 0))
            write_error();
	wav->gsmbytecount += 1;
    }

    wavgsmdestroy(ft);

    return SOX_SUCCESS;
}

/****************************************************************************/
/* General Sox WAV file code                                                */
/****************************************************************************/

static int sndfile_workaround(uint64_t *len, sox_format_t *ft) {
    char magic[5];
    off_t here;

    here = lsx_tell(ft);

    lsx_debug("Attempting work around for bad ds64 length bug");

    /* Seek to last four bytes of chunk, assuming size is correct. */
    if (lsx_seeki(ft, (off_t)(*len)-4, SEEK_CUR) != SOX_SUCCESS)
    {
        lsx_fail_errno(ft, SOX_EHDR, "WAV chunk appears to have invalid size %" PRIu64 ".", *len);
        return SOX_EOF;
    }

    /* Get the last four bytes to see if it is an "fmt " chunk */
    if (lsx_reads(ft, magic, (size_t)4) == SOX_EOF)
    {
        lsx_fail_errno(ft,SOX_EHDR, "WAV chunk appears to have invalid size %" PRIu64 ".", *len);
        return SOX_EOF;
    }

    /* Seek back to where we were, which won't work if you're piping */
    if (lsx_seeki(ft, here, SEEK_SET)!=SOX_SUCCESS)
    {
        lsx_fail_errno(ft,SOX_EHDR, "cannot seek backwards to work around possible broken header");
        return SOX_EOF;
    }
    if (memcmp(magic, "fmt ", (size_t)4)==0)
    {
        /* If the last four bytes were "fmt ", len is almost certainly four bytes too big. */
        lsx_debug("File had libsndfile bug, working around tell=%" PRId64, (uint64_t)lsx_tell(ft));
        *len -= 4;
    }
    return SOX_SUCCESS;
}

static int native_rf64_ancillary_size(sox_format_t *, const char *, uint64_t *);

static int findChunk(sox_format_t * ft, const char *Label, uint64_t *len)
{
    char magic[5];
    priv_t *wav = (priv_t *) ft->priv;
    uint32_t len_tmp;

    lsx_debug("Searching for %2x %2x %2x %2x", Label[0], Label[1], Label[2], Label[3]);
    for (;;)
    {
        if (lsx_reads(ft, magic, (size_t)4) == SOX_EOF)
        {
            lsx_fail_errno(ft, SOX_EHDR, "file is missing the %s chunk",
                          Label);
            return SOX_EOF;
        }
        lsx_debug("WAV Chunk %s", magic);
        if (lsx_readdw(ft, &len_tmp) == SOX_EOF)
        {
            lsx_fail_errno(ft, SOX_EHDR, "%s chunk is too short",
                          magic);
            return SOX_EOF;
        }

        if (memcmp(magic, "data", (size_t)4)==0 && wav->isRF64)
            wav->native_data_was_sentinel=(len_tmp==UINT32_MAX);
        if (len_tmp == 0xffffffff && wav->isRF64==sox_true)
        {
            /* Chunk length should come from ds64 header */
            if (memcmp(magic, "data", (size_t)4)==0)
            {
                *len = wav->ds64_dataSize;
            }
            else if (!(ft->handler.flags & LSX_WAV_NATIVE_RF64_TABLE) ||
                     native_rf64_ancillary_size(ft, magic, len) != SOX_SUCCESS)
            {
                lsx_fail_errno(ft, SOX_EHDR,
                    "cannot read RF64 ancillary chunk size from ds64 table");
                return SOX_EOF;
            }
        }
        else {
            *len = len_tmp;
        }

        /* Work around for a bug in libsndfile
         * https://github.com/erikd/libsndfile/commit/7fa1c57c37844a9d44642ea35e6638238b8af19e#src/rf64.c
           The ds64 chunk should be 0x1c bytes, not 0x20.
         */
        if ((*len) == 0x20 && memcmp(Label, "ds64", (size_t)4)==0)
        {
            int fail;
            if ((fail = sndfile_workaround(len, ft)) != SOX_SUCCESS) {
                return fail;
            }
        }

        if (wav->isRF64 && memcmp(magic,"fact",4)==0) {
            if (wav->native_fact_present || *len != 4) wav->native_fact_bad=true;
            wav->native_fact_present=true;
            if (*len == 4 && ft->seekable) {
                if (lsx_readdw(ft,&wav->native_fact_frames) ||
                    lsx_seeki(ft,(off_t)-4,SEEK_CUR))
                    wav->native_fact_bad=true;
            } else wav->native_fact_bad=true;
        }
        if (memcmp(Label, magic, (size_t)4) == 0)
            break; /* Found the given chunk */

        /* Chunks are required to be word aligned. */
        if ((*len) % 2) (*len)++;

        /* skip to next chunk */
        if (!*len || lsx_seeki(ft, (off_t)(*len), SEEK_CUR) != SOX_SUCCESS)
        {
            lsx_fail_errno(ft,SOX_EHDR,
                          "chunk appears to have invalid size %" PRIu64 ".", *len);
            return SOX_EOF;
        }
    }
    return SOX_SUCCESS;
}


static int wavfail(sox_format_t * ft)
{
  static struct subtype_name {
    uint16_t subtype;
    char const *name;
  } subtype_names[] = {
    /* References:
     * https://datatracker.ietf.org/doc/html/rfc2361#appendix-A
     * https://py-waveinfo.readthedocs.io/en/stable/ref_enums
     * https://www.recordingblogs.com/wiki/format-chunk-of-a-wave-file
     * https://codec.kyiv.ua/audio.html
     */
    { WAVE_FORMAT_VSELP,             "Compaq VSELP" },
    { WAVE_FORMAT_IBM_CVSD,          "IBM CVSD" },
    { WAVE_FORMAT_DTS,               "Microsoft DTS" },
    { WAVE_FORMAT_DRM,               "DRM" },
    { WAVE_FORMAT_WMAVOICE9,         "WMA 9 Speech" },
    { WAVE_FORMAT_WMAVOICE10,        "WMA 10 Speech" },
    { WAVE_FORMAT_OKI_ADPCM,         "OKI-ADPCM" },
    { WAVE_FORMAT_MEDIASPACE_ADPCM,  "Videologic Mediaspace ADPCM" },
    { WAVE_FORMAT_SIERRA_ADPCM,      "Sierra ADPCM" },
    { WAVE_FORMAT_G723_ADPCM,        "Antex G.723 ADPCM" },
    { WAVE_FORMAT_DIGISTD,           "DSP Solutions DIGISTD" },
    { WAVE_FORMAT_DIGIFIX,           "DSP Solutions DIGIFIX" },
    { WAVE_FORMAT_DIALOGIC_OKI_ADPCM,"Dialogic OKI ADPCM" },
    { WAVE_FORMAT_MEDIAVISION_ADPCM, "Media Vision ADPCM" },
    { WAVE_FORMAT_CU_CODEC,          "HP CU" },
    { WAVE_FORMAT_HP_DYN_VOICE,      "HP Dynamic Voice" },
    { WAVE_FORMAT_YAMAHA_ADPCM,      "Yamaha ADPCM" },
    { WAVE_FORMAT_SONARC,            "SONARC Speech Compression" },
    { WAVE_FORMAT_DSPGROUP_TRUESPEECH,"DSP Group True Speech" },
    { WAVE_FORMAT_ECHOSC1,           "Echo Speech" },
    { WAVE_FORMAT_AUDIOFILE_AF36,    "Virtual Music Audiofile AF36" },
    { WAVE_FORMAT_APTX,              "Audio Processing Tech." },
    { WAVE_FORMAT_AUDIOFILE_AF10,    "Virtual Music Audiofile AF10" },
    { WAVE_FORMAT_PROSODY_1612,      "Aculab Prosody 1612" },
    { WAVE_FORMAT_LRC, "Merging Tech. LRC" },
    { WAVE_FORMAT_DOLBY_AC2,         "Dolby AC2" },
    { WAVE_FORMAT_MSNAUDIO,          "MSN Audio" },
    { WAVE_FORMAT_ANTEX_ADPCME,      "Antex ADPCME" },
    { WAVE_FORMAT_CONTROL_RES_VQLPC, "Control Resources VQLPC" },
    { WAVE_FORMAT_DIGIREAL,          "DSP Solutions DIGIREAL" },
    { WAVE_FORMAT_DIGIADPCM,         "DSP Solutions DIGIADPCM" },
    { WAVE_FORMAT_CONTROL_RES_CR10,  "Control Resources CR10" },
    { WAVE_FORMAT_NMS_VBXADPCM,      "Natural MiscroSystems VBX ADPCM" },
    { WAVE_FORMAT_CS_IMAADPCM,       "Crystal Semiconductors IMA ADPCM" },
    { WAVE_FORMAT_ECHOSC3,           "Echo Speech SC3" },
    { WAVE_FORMAT_ROCKWELL_ADPCM,    "Rockwell ADPCM" },
    { WAVE_FORMAT_ROCKWELL_DIGITALK, "Rockwell DIGITALK" },
    { WAVE_FORMAT_XEBEC,             "Xebec Multimedia" },
    { WAVE_FORMAT_G721_ADPCM,        "Antex G.721 ADPCM" },
    { WAVE_FORMAT_G728_CELP,         "Antex G.728 CELP" },
    { WAVE_FORMAT_MSG723,            "Microsoft G.723" },
    { WAVE_FORMAT_INTEL_G723_1,      "IBM AVC ADPCM" },
    { WAVE_FORMAT_INTEL_G729,        "Intel G.729" },
    { WAVE_FORMAT_SHARP_G726,        "Sharp G.726" },
    { WAVE_FORMAT_MPEG,              "Microsoft MPEG" },
    { WAVE_FORMAT_RT23,              "RT32 or PAC" },
    { WAVE_FORMAT_RT24,              "InSoft RT24" },
    { WAVE_FORMAT_PAC,               "InSoft PAC" },
    { WAVE_FORMAT_MPEGLAYER3,        "MP3" },
    { WAVE_FORMAT_LUCENT_G723,       "Lucent G.723" },
    { WAVE_FORMAT_CIRRUS,            "Cirrus Logic" },
    { WAVE_FORMAT_ESPCM,             "ESS Tech. PCM" },
    { WAVE_FORMAT_VOXWARE,           "Voxware Inc." },
    { WAVE_FORMAT_CANOPUS_ATRAC,     "Canopus ATRAC" },
    { WAVE_FORMAT_G726_ADPCM,        "APICOM G.726 ADPCM" },
    { WAVE_FORMAT_G722_ADPCM,        "APICOM G.722 ADPCM" },
    { WAVE_FORMAT_DSAT,              "Microsoft DSAT" },
    { WAVE_FORMAT_DSAT_DISPLAY,      "Microsoft DSAT-DISPLAY" },
    { WAVE_FORMAT_VOXWARE_BYTE_ALIGNED, "Voxware Byte Aligned" },
    { WAVE_FORMAT_VOXWARE_AC8,       "Voxware AC8" },
    { WAVE_FORMAT_VOXWARE_AC10,      "Voxware AC10" },
    { WAVE_FORMAT_VOXWARE_AC16,      "Voxware AC16" },
    { WAVE_FORMAT_VOXWARE_AC20,      "Voxware AC20" },
    { WAVE_FORMAT_VOXWARE_RT24,      "Voxware RT24 MetaVoice" },
    { WAVE_FORMAT_VOXWARE_RT29,      "Voxware RT29 MetaSound" },
    { WAVE_FORMAT_VOXWARE_RT29HW,    "Voxware RT29HW" },
    { WAVE_FORMAT_VOXWARE_VR12,      "Voxware VR12" },
    { WAVE_FORMAT_VOXWARE_VR18,      "Voxware VR18" },
    { WAVE_FORMAT_VOXWARE_TQ40,      "Voxware TQ40" },
    { WAVE_FORMAT_VOXWARE_SC3,       "Voxware SC3" },
    { WAVE_FORMAT_VOXWARE_SC3_1,     "Voxware SC3.1" },
    { WAVE_FORMAT_SOFTSOUND,         "Soundsoft" },
    { WAVE_FORMAT_VOXWARE_TQ60,      "Voxware TQ60" },
    { WAVE_FORMAT_MSRT24,            "Microsoft MSRT24" },
    { WAVE_FORMAT_G729A,             "AT&T G.729a" },
    { WAVE_FORMAT_MVI_MVI2,          "Motion Pixels MVI-MVI2" },
    { WAVE_FORMAT_DF_G726,           "DataFusion G.726" },
    { WAVE_FORMAT_DF_GSM610,         "DataFusion GSM610" },
    { WAVE_FORMAT_ISIAUDIO,          "Iterated Systems Audio" },
    { WAVE_FORMAT_ONLIVE,            "OnLive" },
    { WAVE_FORMAT_MULTITUDE_FT_SX20, "Multitude FT SX20" },
    { WAVE_FORMAT_INFOCOM_ITS_G721_ADPCM, "Infocom ITS A/SG.721 ADPCM" },
    { WAVE_FORMAT_CONVEDIA_G729,     "Convedia G.729" },
    { WAVE_FORMAT_CONGRUENCY,        "Congruency Inc." },
    { WAVE_FORMAT_SBC24,             "Siemens SBC24" },
    { WAVE_FORMAT_DOLBY_AC3_SPDIF,   "Sonic Foundry Dolby AC3 S/PDIF" },
    { WAVE_FORMAT_MEDIASONIC_G723,   "Mediasonic G.723" },
    { WAVE_FORMAT_PROSODY_8KBPS,     "Aculab Prosody 8kbps" },
    { WAVE_FORMAT_ZYXEL_ADPCM,       "ZyXEL ADPCM" },
    { WAVE_FORMAT_PHILIPS_LPCBB,     "Philips LPCBB" },
    { WAVE_FORMAT_PACKED,            "Studer Professional Audio Packed" },
    { WAVE_FORMAT_MALDEN_PHONYTALK,  "Malden PhonyTalk" },
    { WAVE_FORMAT_RACAL_RECORDER_GSM,"Racal Recorder GSM" },
    { WAVE_FORMAT_RACAL_RECORDER_G720_A, "Racal Recorder G.720a" },
    { WAVE_FORMAT_RACAL_RECORDER_G723_1, "Racal Recorder G.723.1" },
    { WAVE_FORMAT_RACAL_RECORDER_TETRA_ACELP, "Racal Recorder Tetra ACELP" },
    { WAVE_FORMAT_NEC_AAC,           "NEC AAC" },
    { WAVE_FORMAT_RAW_AAC1,          "Raw AAC1" },
    { WAVE_FORMAT_RHETOREX_ADPCM,    "Rhetorex ADPCM" },
    { WAVE_FORMAT_IRAT,              "BeCubed Software IRAT" },
    { WAVE_FORMAT_VIVO_G723,         "Vivo G.723" },
    { WAVE_FORMAT_VIVO_SIREN,        "Vivo Siren" },
    { WAVE_FORMAT_PHILIPS_CELP,      "Philips Speech Processing CELP" },
    { WAVE_FORMAT_PHILIPS_GRUNDIG,   "Philips Speech Processing GRUNDIG" },
    { WAVE_FORMAT_DIGITAL_G723,      "Digital G.723" },
    { WAVE_FORMAT_SANYO_LD_ADPCM,    "Sanyo LD ADPCM" },
    { WAVE_FORMAT_SIPROLAB_ACEPLNET, "Sipro Lab ACEPLNET" },
    { WAVE_FORMAT_SIPROLAB_ACELP4800,"Sipro Lab ACELP4800" },
    { WAVE_FORMAT_SIPROLAB_ACELP8V3, "Sipro Lab ACELP8V3" },
    { WAVE_FORMAT_SIPROLAB_G729,     "Sipro Lab G.729" },
    { WAVE_FORMAT_SIPROLAB_G729A,    "Sipro Lab G.729a" },
    { WAVE_FORMAT_SIPROLAB_KELVIN,   "Sipro Lab KELVIN" },
    { WAVE_FORMAT_VOICEAGE_AMR,      "VoiceAge AMR" },
    { WAVE_FORMAT_G726ADPCM,         "Dictaphone G.726 ADPCM" },
    { WAVE_FORMAT_DICTAPHONE_CELP68, "Dictaphone CELP68" },
    { WAVE_FORMAT_DICTAPHONE_CELP54, "Dictaphone CELP54" },
    { WAVE_FORMAT_QUALCOMM_PUREVOICE,"Qualcomm Purevoice" },
    { WAVE_FORMAT_QUALCOMM_HALFRATE, "Qualcomm Halfrate" },
    { WAVE_FORMAT_TUBGSM,            "Ring Zero Systems TUBGSM" },
    { WAVE_FORMAT_MSAUDIO1,          "Microsoft Audio 1" },
    { WAVE_FORMAT_WMAUDIO2,          "Windows Media Audio V2" },
    { WAVE_FORMAT_WMAUDIO3,          "Windows Media Audio Professional V9" },
    { WAVE_FORMAT_WMAUDIO_LOSSLESS,  "Windows Media Audio Lossless V9" },
    { WAVE_FORMAT_WMASPDIF,          "WMA Pro over S(PDIF" },
    { WAVE_FORMAT_UNISYS_NAP_ADPCM,  "Unisys NAP ADPCM" },
    { WAVE_FORMAT_UNISYS_NAP_ULAW,   "Unisys NAP ULAW" },
    { WAVE_FORMAT_UNISYS_NAP_ALAW,   "Unisys NAP ALAW" },
    { WAVE_FORMAT_UNISYS_NAP_16K,    "Unisys NAP 16K" },
    { WAVE_FORMAT_SYCOM_ACM_SYC008,  "Sycom ACM SYC008" },
    { WAVE_FORMAT_SYCOM_ACM_SYC701_G726L, "Sycom ACM SYC701 G.726L" },
    { WAVE_FORMAT_SYCOM_ACM_SYC701_CELP54, "Sycom ACM CELP54" },
    { WAVE_FORMAT_SYCOM_ACM_SYC701_CELP68, "Sycom ACM CELP68" },
    { WAVE_FORMAT_KNOWLEDGE_ADVENTURE_ADPCM, "Knowledge Adventure ADPCM" },
    { WAVE_FORMAT_FRAUNHOFER_IIS_MPEG2_AAC, "Fraunhofer IIS MPEG2 AAC" },
    { WAVE_FORMAT_DTS_DS,            "Digital Theatre Systems DS" },
    { WAVE_FORMAT_CREATIVE_ADPCM,    "Creative Labs ADPCM" },
    { WAVE_FORMAT_CREATIVE_FASTSPEECH8, "Creative Labs FastSpeech 8" },
    { WAVE_FORMAT_CREATIVE_FASTSPEECH10, "Creative Labs FastSpeech 10" },
    { WAVE_FORMAT_UHER_ADPCM,        "Uher ADPCM" },
    { WAVE_FORMAT_ULEAD_DV_AUDIO,    "Ulead DV ACM" },
    { WAVE_FORMAT_ULEAD_DV_AUDIO_1,  "Ulead DV ACM" },
    { WAVE_FORMAT_QUARTERDECK,       "Quarterdeck" },
    { WAVE_FORMAT_ILINK_VC,          "I-Link VC" },
    { WAVE_FORMAT_RAW_SPORT,         "Aureal Semiconductor Raw Sport" },
    { WAVE_FORMAT_ESST_AC3,          "ESST AC3" },
    { WAVE_FORMAT_GENERIC_PASSTHRU,  "Generic Passthru" },
    { WAVE_FORMAT_IPI_HSX,           "Interactive Products HSX" },
    { WAVE_FORMAT_IPI_RPELP,         "Interactive Products RPELP" },
    { WAVE_FORMAT_CS2,               "Consistent CS2" },
    { WAVE_FORMAT_SONY_SCX,          "Sony SCX" },
    { WAVE_FORMAT_SONY_SCY,          "Sony SCY" },
    { WAVE_FORMAT_SONY_ATRAC3,       "Sony ATRAC3" },
    { WAVE_FORMAT_SONY_SPC,          "Sony SPC" },
    { WAVE_FORMAT_TELUM_AUDIO,       "Telum Audio" },
    { WAVE_FORMAT_TELUM_IA_AUDIO,    "Telum IA Audio" },
    { WAVE_FORMAT_NORCOM_VOICE_SYSTEMS_ADPCM, "Norcom Voice Systems ADPCM" },
    { WAVE_FORMAT_FM_TOWNS_SND,      "Fujitsu FM Towns SND" },
    { WAVE_FORMAT_MICRONAS,          "Micronas Semiconductors Development" },
    { WAVE_FORMAT_MICRONAS_CELP833,  "Micronas Semiconductors CELP833" },
    { WAVE_FORMAT_BTV_DIGITAL,       "Brooktree Digital" },
    { WAVE_FORMAT_INTEL_MUSIC_CODER, "Intel Music Coder" },
    { WAVE_FORMAT_INDEO_AUDIO,       "Ligos Indeo Audio" },
    { WAVE_FORMAT_QDESIGN_MUSIC,     "QDesign Music" },
    { WAVE_FORMAT_ON2_VP7_AUDIO,     "On2 VP7" },
    { WAVE_FORMAT_ON2_VP6_AUDIO,     "On2 VP6" },
    { WAVE_FORMAT_VME_VMPCM,         "AT&T VME VMPCM" },
    { WAVE_FORMAT_TPC,               "AT&T TPC" },
    { WAVE_FORMAT_YMPEG,             "YMPEG" },
    { WAVE_FORMAT_LIGHTWAVE_LOSSLESS,"ClearJump LightWave Lossless" },
    { WAVE_FORMAT_OLIGSM,            "Olivetti GSM" },
    { WAVE_FORMAT_OLIADPCM,          "Olivetti ADPCM" },
    { WAVE_FORMAT_OLICELP,           "Olivetti CELP" },
    { WAVE_FORMAT_OLISBC,            "Olivetti SBC" },
    { WAVE_FORMAT_OLIOPR,            "Olivetti OPR" },
    { WAVE_FORMAT_LH_CODEC,          "Lernout & Hauspie" },
    { WAVE_FORMAT_LH_CODEC_CELP,     "Lernout & Hauspie CELP" },
    { WAVE_FORMAT_LH_CODEC_SBC8,     "Lernout & Hauspie SBC8" },
    { WAVE_FORMAT_LH_CODEC_SBC12,    "Lernout & Hauspie SBC12" },
    { WAVE_FORMAT_LH_CODEC_SBC16,    "Lernout & Hauspie SBC16" },
    { WAVE_FORMAT_NORRIS,            "Norris Comm. Inc." },
    { WAVE_FORMAT_ISIAUDIO_2,        "Iterated Systems Audio 2" },
    { WAVE_FORMAT_SOUNDSPACE_MUSICOMPRESS, "AT&T Soundspace Music Compression" },
    { WAVE_FORMAT_MPEG_ADTS_AAC,     "MPEG ADTS AAC" },
    { WAVE_FORMAT_MPEG_RAW_AAC,      "MPEG Raw AAC" },
    { WAVE_FORMAT_MPEG_LOAS,         "MPEG LOAS" },
    { WAVE_FORMAT_NOKIA_MPEG_ADTS_AAC, "Nokia MPEG ADTS AAC" },
    { WAVE_FORMAT_NOKIA_MPEG_RAW_AAC,"Nokia MPEG RAW AAC" },
    { WAVE_FORMAT_VODAFONE_MPEG_ADTS_AAC, "Vodafone MPEG ADTS_AAC" },
    { WAVE_FORMAT_VODAFONE_MPEG_RAW_AAC, "Vodafone MPEG RAW AAC" },
    { WAVE_FORMAT_MPEG_HEAAC,        "MPEG HEAAC" },
    { WAVE_FORMAT_VOXWARE_RT24_SPEECH, "Voxware ToolVox RT24 Speech codec" },
    { WAVE_FORMAT_LUCENT_AX24000P,   "Lucent AX24000P" },
    { WAVE_FORMAT_SONICFOUNDRY_LOSSLESS, "Sonic Foundry LOSSLESS" },
    { WAVE_FORMAT_INNINGS_TELECOM_ADPCM, "Innings Telecom ADPCM" },
    { WAVE_FORMAT_LUCENT_SX8300P,    "Lucent SX8300P speech codec" },
    { WAVE_FORMAT_LUCENT_SX5363S,    "Lucent SX5363S G.723 compliant codec" },
    { WAVE_FORMAT_CUSEEME,           "CU-SeeMe Digitalk" },
    { WAVE_FORMAT_NTCSOFT_ALF2CM_ACM,"NTC Soft ALF2CM ACM" },
    { WAVE_FORMAT_DVM,               "FAST Multimedia DVM" },
    { WAVE_FORMAT_DTS2,              "Dolby Digital Theatre System" },
    { WAVE_FORMAT_RA_14,             "RealAudio 1/2 14.4" },
    { WAVE_FORMAT_RA_28,             "RealAudio 1/2 28.8" },
    { WAVE_FORMAT_RA_G2,             "RealAudio 2/8 Cook (low bitrate)" },
    { WAVE_FORMAT_RA_DNET,           "RealAudio 3/4/5 DNET" },
    { WAVE_FORMAT_RA_RAAC,           "RealAudio 10 AAC (RAAC)" },
    { WAVE_FORMAT_RA_RACP,           "RealAudio 10 AAC+ (RACP)" },
    { WAVE_FORMAT_FFMPEG_SONIC,      "FFmpeg Sonic" },
    { WAVE_FORMAT_MAKEAVIS,          "AviSynth" },
    { WAVE_FORMAT_DIVIO_MPEG4_AAC,   "Divio MPEG-4 AAC" },
    { WAVE_FORMAT_NOKIA_ADAPTIVE_MULTIRATE, "Nokia adaptive multirate" },
    { WAVE_FORMAT_DIVIO_G726,        "Divio G.726" },
    { WAVE_FORMAT_LEAD_SPEECH,       "LEAD Speech" },
    { WAVE_FORMAT_FFMPEG_ADPCM,      "FFmpeg ADPCM" },
    { WAVE_FORMAT_LEAD_VORBIS,       "LEAD Vorbis" },
    { WAVE_FORMAT_WAVPACK_AUDIO,     "WavPack" },
    { WAVE_FORMAT_OGG_VORBIS_MODE_1, "Ogg Vorbis" },
    { WAVE_FORMAT_OGG_VORBIS_MODE_2, "Ogg Vorbis" },
    { WAVE_FORMAT_OGG_VORBIS_MODE_3, "Ogg Vorbis" },
    { WAVE_FORMAT_OGG_VORBIS_MODE_1_PLUS, "Ogg Vorbis" },
    { WAVE_FORMAT_OGG_VORBIS_MODE_2_PLUS, "Ogg Vorbis" },
    { WAVE_FORMAT_OGG_VORBIS_MODE_3_PLUS, "Ogg Vorbis" },
    { WAVE_FORMAT_ALAC,              "ALAC" },
    { WAVE_FORMAT_3COM_NBX,          "3Com NBX" },
    { WAVE_FORMAT_OPUS,              "Opus" },
    { WAVE_FORMAT_FAAD_AAC,          "FAAD AAC" },
    { WAVE_FORMAT_AMR_NB,            "AMR (narrow band)" },
    { WAVE_FORMAT_AMR_WB,            "AMR (wide band)" },
    { WAVE_FORMAT_AMR_WP,            "AMR (adaptive multi-rate)" },
    { WAVE_FORMAT_GSM_AMR_CBR,       "GSM-AMR CBR" },
    { WAVE_FORMAT_GSM_AMR_VBR_SID,   "GSM-AMR VBR with SID)" },
    { WAVE_FORMAT_COMVERSE_INFOSYS_G723_1, "Comverse Infosys G.723.1" },
    { WAVE_FORMAT_COMVERSE_INFOSYS_AVQSBC, "Comverse Infosys AVQSBC" },
    { WAVE_FORMAT_COMVERSE_INFOSYS_SBC, "Comverse Infosys OLDSBC" },
    { WAVE_FORMAT_SYMBOL_G729_A,     "Symbol Technologies G.729a" },
    { WAVE_FORMAT_VOICEAGE_AMR_WB,   "Voiceage AMR WB" },
    { WAVE_FORMAT_INGENIENT_G726,    "Ingenient Technologies G.726" },
    { WAVE_FORMAT_MPEG4_AAC,         "ISO/MPEG4 AAC" },
    { WAVE_FORMAT_ENCORE_G726,       "Encore Software G.726" },
    { WAVE_FORMAT_ZOLL_ASAO,         "Zoll ASAO" },
    { WAVE_FORMAT_SPEEX_VOICE,       "Xiph Speex" },
    { WAVE_FORMAT_VIANIX_MASC,       "Vianix MASC" },
    { WAVE_FORMAT_WM9_SPECTRUM_ANALYZER, "WM9 Spectrum Analyzer" },
    { WAVE_FORMAT_WMF_SPECTRUM_ANAYZER, "WMF Spectrum Anayzer" },
    { WAVE_FORMAT_GSM_610,           "GSM610" },
    { WAVE_FORMAT_GSM_620,           "GSM620" },
    { WAVE_FORMAT_GSM_660,           "GSM660" },
    { WAVE_FORMAT_GSM_690,           "GSM690" },
    { WAVE_FORMAT_GSM_ADAPTIVE_MULTIRATE_WB, "GSM Adaptive Multirate WB" },
    { WAVE_FORMAT_POLYCOM_G722,      "Polycom G.722" },
    { WAVE_FORMAT_POLYCOM_G728,      "Polycom G.728" },
    { WAVE_FORMAT_POLYCOM_G729_A,    "Polycom G.729a" },
    { WAVE_FORMAT_POLYCOM_SIREN,     "Polycom Siren" },
    { WAVE_FORMAT_GLOBAL_IP_ILBC,    "Global IP ILBC" },
    { WAVE_FORMAT_RADIOTIME_TIME_SHIFT_RADIO, "Radiotime time shift radio" },
    { WAVE_FORMAT_NICE_ACA,          "NICE ACA" },
    { WAVE_FORMAT_NICE_ADPCM,        "NICE ADPCM" },
    { WAVE_FORMAT_VOCORD_G721,       "Vocord G.721" },
    { WAVE_FORMAT_VOCORD_G726,       "Vocord G.726" },
    { WAVE_FORMAT_VOCORD_G722_1,     "Vocord G.722.1" },
    { WAVE_FORMAT_VOCORD_G728,       "Vocord G.728" },
    { WAVE_FORMAT_VOCORD_G729,       "Vocord G.729" },
    { WAVE_FORMAT_VOCORD_G729_A,     "Vocord G.729a" },
    { WAVE_FORMAT_VOCORD_G723_1,     "VOCORD G.723.1" },
    { WAVE_FORMAT_VOCORD_LBC,        "VOCORD LBC" },
    { WAVE_FORMAT_NICE_G728,         "NICE_G.728" },
    { WAVE_FORMAT_FRACE_TELECOM_G729,"France Telecom G.729a" },
    { WAVE_FORMAT_CODIAN,            "Codian" },
    { WAVE_FORMAT_DOLBY_AC4,         "Dolby AC4" },
    { WAVE_FORMAT_DFAC,              "DebugMode FrameServer ACM" },
    { WAVE_FORMAT_FLAC,              "FLAC" },
    { 0, NULL }
  };
  struct subtype_name *snp;
  unsigned short subtype = ((priv_t *)ft->priv)->formatTag;
  char const *name = "Unknown";

  for (snp=subtype_names; snp->subtype != 0; snp++) {
    if (snp->subtype == subtype) {
      name = snp->name;
      break;
    }
  }

  lsx_fail_errno(ft, SOX_EHDR, "file encoding 0x%04x (%s) is not supported", subtype, name);
  return SOX_EOF;
}

static const char read_error_msg[] = "file is truncated";
#define read_error() { \
    lsx_fail_errno(ft, SOX_EOF, read_error_msg); \
    return SOX_EOF; \
}

/*
 * Do anything required before you start reading samples.
 * Read file header.
 *      Find out sampling rate,
 *      size and encoding of samples,
 *      mono/stereo/quad.
 */
static int startread_wav_impl(sox_format_t * ft)
{
    priv_t *       wav = (priv_t *) ft->priv;
    char        magic[5];
    uint64_t    len;

    /* wave file characteristics */
    uint64_t      qwRiffLength;
    uint32_t      dwRiffLength_tmp;
    unsigned short wChannels;       /* number of channels */
    uint32_t      dwSamplesPerSecond; /* samples per second per channel */
    uint32_t      dwAvgBytesPerSec;/* estimate of bytes per second needed */
    uint16_t wBitsPerSample = 0;  /* bits per sample */
    uint32_t wFmtSize;
    uint16_t wExtSize = 0;    /* extended field for non-PCM */

    uint64_t      qwDataLength;    /* length of sound data in bytes */
    size_t    bytesPerBlock = 0;
    int    bytespersample;          /* bytes per sample (per channel */
    char text[256];
    uint32_t      dwLoopPos;

    ft->sox_errno = SOX_SUCCESS;
    wav->ignoreSize = ft->signal.length == SOX_IGNORE_LENGTH;

    if (lsx_reads(ft, magic, (size_t)4) == SOX_EOF)
	read_error();
    if ((strncmp("RIFF", magic, (size_t)4) != 0 &&
         strncmp("RIFX", magic, (size_t)4) != 0 &&
	 strncmp("RF64", magic, (size_t)4)!=0 ))
    {
        lsx_fail_errno(ft,SOX_EHDR,"RIFF header not found");
        return SOX_EOF;
    }

    /* RIFX is a Big-endian RIFF */
    if (strncmp("RIFX", magic, (size_t)4) == 0)
    {
        lsx_debug("Found RIFX header");
        wav->native_big = true;
        ft->encoding.reverse_bytes = MACHINE_IS_LITTLEENDIAN;
    }
    else ft->encoding.reverse_bytes = MACHINE_IS_BIGENDIAN;

    if (strncmp("RF64", magic, (size_t)4) == 0)
    {
        wav->isRF64 = sox_true;
    }
    else
    {
        wav->isRF64 = sox_false;
    }

    if (lsx_readdw(ft, &dwRiffLength_tmp)) {
        lsx_fail_errno(ft,SOX_EHDR,"header not found");
        return SOX_EOF;
    }

    qwRiffLength = dwRiffLength_tmp;

    if (lsx_reads(ft, magic, (size_t)4) == SOX_EOF || strncmp("WAVE", magic, (size_t)4))
    {
        lsx_fail_errno(ft,SOX_EHDR,"header not found");
        return SOX_EOF;
    }

    /* Keep the ordinary RF64 reader's historical short/missing ds64
     * behavior. The native-only query validates the complete 28-byte ds64
     * payload independently, without imposing its admission rules here. */
    if (wav->isRF64 && findChunk(ft, "ds64", &len) != SOX_EOF) {
        wav->native_ds64_body_offset = lsx_tell(ft);
        wav->native_ds64_body_length = len;
        wav->native_rf64_riff32 = dwRiffLength_tmp;
        lsx_debug("Found ds64 header");
        if (dwRiffLength_tmp == UINT32_MAX) {
            if (lsx_readqw(ft, &qwRiffLength)) read_error();
        } else {
            if (lsx_skipbytes(ft, (size_t)8)) read_error();
        }
        if (lsx_readqw(ft, &wav->ds64_dataSize) ||
            lsx_skipbytes(ft, (size_t)len-16)) read_error();
    }

    /* Now look for the format chunk */
    if (findChunk(ft, "fmt ", &len) == SOX_EOF)
    {
        lsx_fail_errno(ft,SOX_EHDR,"fmt chunk not found");
        return SOX_EOF;
    }
    wFmtSize = len;

    if (wFmtSize < 16)
    {
        lsx_fail_errno(ft,SOX_EHDR,"fmt chunk is too short");
        return SOX_EOF;
    }

    if (lsx_readw(ft, &(wav->formatTag)) ||
        lsx_readw(ft, &wChannels) ||
        lsx_readdw(ft, &dwSamplesPerSecond) ||
        lsx_readdw(ft, &dwAvgBytesPerSec) || /* Average bytes/second */
        lsx_readw(ft, &(wav->blockAlign)) || /* Block align */
        lsx_readw(ft, &wBitsPerSample))      /* bits per sample per channel */
        read_error();
    len -= 16;
    wav->native_header_tag = wav->formatTag;
    wav->native_channels = wChannels;
    wav->native_rate = dwSamplesPerSecond;
    wav->native_byte_rate = dwAvgBytesPerSec;
    wav->native_block_align = wav->blockAlign;
    wav->native_bits = wBitsPerSample;
    wav->native_valid_bits = wBitsPerSample;

    if (wav->formatTag == WAVE_FORMAT_EXTENSIBLE)
    {
      uint16_t extensionSize;
      uint16_t numberOfValidBits;
      uint32_t speakerPositionMask;
      uint16_t subFormatTag;
      uint8_t dummyByte;
      int i;

      if (wFmtSize < 18)
      {
        lsx_fail_errno(ft,SOX_EHDR,"fmt chunk is too short");
        return SOX_EOF;
      }
      if (lsx_readw(ft, &extensionSize))
        read_error();
      len -= 2;
      /* Keep legacy parsing and its historical diagnostics unchanged.
       * Its permissive EXTENSIBLE handling may consume bytes beyond the
       * declared fmt extent; native access must independently refuse those
       * ambiguous headers instead of changing what the CLI accepts. */
      wav->native_bad_fmt_extent = len < 22 || extensionSize > len;
      if (extensionSize < 22)
      {
        lsx_fail_errno(ft,SOX_EHDR,"fmt chunk is too short");
        return SOX_EOF;
      }
      if (lsx_readw(ft, &numberOfValidBits) ||
          lsx_readdw(ft, &speakerPositionMask) ||
          lsx_readw(ft, &subFormatTag))
        read_error();
      wav->native_ext = true;
      wav->native_valid_bits = numberOfValidBits;
      wav->native_mask = speakerPositionMask;
      wav->native_guid[0] = (uint8_t)subFormatTag;
      wav->native_guid[1] = (uint8_t)(subFormatTag >> 8);
      for (i = 0; i < 14; ++i) {
        if (lsx_readb(ft, &dummyByte)) read_error();
        wav->native_guid[i + 2] = dummyByte;
      }
      len -= 22;
      wav->originalSpeakerMask = speakerPositionMask;
      wav->hadSpeakerMask = sox_true;
      if (numberOfValidBits > wBitsPerSample)
      {
        lsx_fail_errno(ft,SOX_EHDR,"number of valid bits exceeds the number of bits per sample");
        return SOX_EOF;
      }
      wav->formatTag = subFormatTag;
      lsx_report("EXTENSIBLE");
    }

    switch (wav->formatTag)
    {
    case WAVE_FORMAT_UNKNOWN:
        lsx_fail_errno(ft,SOX_EHDR,"file is in unsupported Microsoft Official Unknown format");
        return SOX_EOF;

    case WAVE_FORMAT_PCM:
        /* Default (-1) depends on sample size.  Set that later on. */
        if (ft->encoding.encoding != SOX_ENCODING_UNKNOWN && ft->encoding.encoding != SOX_ENCODING_UNSIGNED &&
            ft->encoding.encoding != SOX_ENCODING_SIGN2)
            lsx_report("user options are overriding the encoding in the file header");
        break;

    case WAVE_FORMAT_ADPCM:
        if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN || ft->encoding.encoding == SOX_ENCODING_MS_ADPCM)
            ft->encoding.encoding = SOX_ENCODING_MS_ADPCM;
        else
            lsx_report("user options are overriding the encoding in the file header");
        break;

    case WAVE_FORMAT_IEEE_FLOAT:
        if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN || ft->encoding.encoding == SOX_ENCODING_FLOAT)
            ft->encoding.encoding = SOX_ENCODING_FLOAT;
        else
            lsx_report("user options are overriding the encoding in the file header");
        break;

    case WAVE_FORMAT_ALAW:
        if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN || ft->encoding.encoding == SOX_ENCODING_ALAW)
            ft->encoding.encoding = SOX_ENCODING_ALAW;
        else
            lsx_report("user options are overriding the encoding in the file header");
        break;

    case WAVE_FORMAT_MULAW:
        if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN || ft->encoding.encoding == SOX_ENCODING_ULAW)
            ft->encoding.encoding = SOX_ENCODING_ULAW;
        else
            lsx_report("user options are overriding the encoding in the file header");
        break;

    case WAVE_FORMAT_IMA_ADPCM:
        if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN || ft->encoding.encoding == SOX_ENCODING_IMA_ADPCM)
            ft->encoding.encoding = SOX_ENCODING_IMA_ADPCM;
        else
            lsx_report("user options are overriding the encoding in the file header");
        break;

    case WAVE_FORMAT_GSM610:
        if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN || ft->encoding.encoding == SOX_ENCODING_GSM )
            ft->encoding.encoding = SOX_ENCODING_GSM;
        else
            lsx_report("user options are overriding the encoding in the file header");
        break;

    default:
        return wavfail(ft);
    }

    /* User options take precedence */
    if (ft->signal.channels == 0 || ft->signal.channels == wChannels)
        ft->signal.channels = wChannels;
    else
        lsx_report("user options are overriding the number of channels in the file header");

    if (ft->signal.channels == 0) {
        lsx_fail_errno(ft, SOX_EHDR, "channel count is zero");
        return SOX_EOF;
    }
    if (!wav->metadata.layout)
        wav->metadata.layout = lsx_dsd_layout_from_wav(ft->signal.channels,
            wav->hadSpeakerMask ? wav->originalSpeakerMask : 0);
    if (!wav->metadata.layout) return SOX_ENOMEM;

    if (ft->signal.rate == 0 || ft->signal.rate == dwSamplesPerSecond)
        ft->signal.rate = dwSamplesPerSecond;
    else
        lsx_report("user options are overriding the rate in the file header");


    wav->lsx_ms_adpcm_i_coefs = NULL;
    wav->packet = NULL;
    wav->samples = NULL;

    /* non-PCM formats except alaw and mulaw formats have extended fmt chunk.
     * Check for those cases.
     */
    if (wav->formatTag != WAVE_FORMAT_PCM &&
        wav->formatTag != WAVE_FORMAT_ALAW &&
        wav->formatTag != WAVE_FORMAT_MULAW) {
        if (len >= 2) {
            if (lsx_readw(ft, &wExtSize))
                read_error();
            len -= 2;
        } else {
            lsx_warn("wave header missing extended part of fmt chunk");
        }
    }

    if (wExtSize > len)
    {
        lsx_fail_errno(ft,SOX_EOF,"header error: wExtSize inconsistent with wFmtLen");
        return SOX_EOF;
    }

    switch (wav->formatTag)
    {
    case WAVE_FORMAT_ADPCM:
        if (wExtSize < 4)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: expects wExtSize >= %d",
                        wav_format_str(wav->formatTag), 4);
            return SOX_EOF;
        }

        if (wBitsPerSample != 4)
        {
            lsx_fail_errno(ft,SOX_EOF,"can only handle 4-bit MS ADPCM");
            return SOX_EOF;
        }

        if (lsx_readw(ft, &(wav->samplesPerBlock)))
            read_error();
        bytesPerBlock = lsx_ms_adpcm_bytes_per_block((size_t) ft->signal.channels, (size_t) wav->samplesPerBlock);
        if (bytesPerBlock != wav->blockAlign)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: samplesPerBlock(%d) incompatible with blockAlign(%d)",
                wav_format_str(wav->formatTag), wav->samplesPerBlock, wav->blockAlign);
            return SOX_EOF;
        }

        if (lsx_readw(ft, &(wav->nCoefs)))
            read_error();
        if (wav->nCoefs < 7 || wav->nCoefs > 0x100) {
            lsx_fail_errno(ft,SOX_EOF,"ADPCM file nCoefs (%.4hx) makes no sense", wav->nCoefs);
            return SOX_EOF;
        }
        wav->packet = lsx_malloc((size_t)wav->blockAlign);

        len -= 4;

        if (wExtSize < 4 + 4*wav->nCoefs)
        {
            lsx_fail_errno(ft,SOX_EOF,"header error: wExtSize(%d) too small for nCoefs(%d)", wExtSize, wav->nCoefs);
            return SOX_EOF;
        }

        lsx_valloc(wav->samples, wChannels * wav->samplesPerBlock);

        /* nCoefs, lsx_ms_adpcm_i_coefs used by adpcm.c */
        lsx_valloc(wav->lsx_ms_adpcm_i_coefs, wav->nCoefs * 2);
        wav->ms_adpcm_data = lsx_ms_adpcm_alloc(wChannels);
        {
            int i, errct=0;
            for (i=0; len>=2 && i < 2*wav->nCoefs; i++) {
                if (lsx_readsw(ft, &(wav->lsx_ms_adpcm_i_coefs[i])))
                    read_error();
                len -= 2;
                if (i<14) errct += (wav->lsx_ms_adpcm_i_coefs[i] != lsx_ms_adpcm_i_coef[i/2][i%2]);
                /* lsx_debug("lsx_ms_adpcm_i_coefs[%2d] %4d",i,wav->lsx_ms_adpcm_i_coefs[i]); */
            }
            if (errct) lsx_warn("base lsx_ms_adpcm_i_coefs differ in %d/14 positions",errct);
        }

        bytespersample = 2;  /* AFTER de-compression */
        break;

    case WAVE_FORMAT_IMA_ADPCM:
        if (wExtSize < 2)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: expects wExtSize >= %d",
                    wav_format_str(wav->formatTag), 2);
            return SOX_EOF;
        }

        if (wBitsPerSample != 4)
        {
            lsx_fail_errno(ft,SOX_EOF,"can only handle 4-bit IMA ADPCM");
            return SOX_EOF;
        }

        if (lsx_readw(ft, &(wav->samplesPerBlock)))
            read_error();
        bytesPerBlock = lsx_ima_bytes_per_block((size_t) ft->signal.channels, (size_t) wav->samplesPerBlock);
        if (bytesPerBlock != wav->blockAlign || wav->samplesPerBlock%8 != 1)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: samplesPerBlock(%d) incompatible with blockAlign(%d)",
                wav_format_str(wav->formatTag), wav->samplesPerBlock, wav->blockAlign);
            return SOX_EOF;
        }

        wav->packet = lsx_malloc((size_t)wav->blockAlign);
        len -= 2;

        lsx_valloc(wav->samples, wChannels * wav->samplesPerBlock);

        bytespersample = 2;  /* AFTER de-compression */
        break;

    /* GSM formats have extended fmt chunk.  Check for those cases. */
    case WAVE_FORMAT_GSM610:
        if (wExtSize < 2)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: expects wExtSize >= %d",
                    wav_format_str(wav->formatTag), 2);
            return SOX_EOF;
        }
        if (lsx_readw(ft, &wav->samplesPerBlock))
            read_error();
        bytesPerBlock = 65;
        if (wav->blockAlign != 65)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: expects blockAlign(%d) = %d",
                    wav_format_str(wav->formatTag), wav->blockAlign, 65);
            return SOX_EOF;
        }
        if (wav->samplesPerBlock != 320)
        {
            lsx_fail_errno(ft,SOX_EOF,"format[%s]: expects samplesPerBlock(%d) = %d",
                    wav_format_str(wav->formatTag), wav->samplesPerBlock, 320);
            return SOX_EOF;
        }
        bytespersample = 2;  /* AFTER de-compression */
        len -= 2;
        break;

    default:
      bytespersample = (wBitsPerSample + 7)/8;

    }

    /* User options take precedence */
    if (!ft->encoding.bits_per_sample || ft->encoding.bits_per_sample == wBitsPerSample)
      ft->encoding.bits_per_sample = wBitsPerSample;
    else
      lsx_warn("user options overriding size in header");

    /* Now we have enough information to set default encodings. */
    switch (bytespersample)
    {
    case 1:
      if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN)
        ft->encoding.encoding = SOX_ENCODING_UNSIGNED;
      break;

    case 2: case 3: case 4:
      if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN)
        ft->encoding.encoding = SOX_ENCODING_SIGN2;
      break;

    case 8:
      if (ft->encoding.encoding == SOX_ENCODING_UNKNOWN)
        ft->encoding.encoding = SOX_ENCODING_FLOAT;
      break;

    default:
      lsx_fail_errno(ft,SOX_EFMT,"don't understand size");
      return SOX_EOF;
    }

    /* Skip anything left over from fmt chunk */
    if (lsx_seeki(ft, (off_t)len, SEEK_CUR))
        read_error();

    /* for non-PCM formats, there's a 'fact' chunk before
     * the upcoming 'data' chunk */

    /* Now look for the wave data chunk */
    if (findChunk(ft, "data", &len) == SOX_EOF)
    {
        lsx_fail_errno(ft, SOX_EOF, "could not find data chunk");
        return SOX_EOF;
    }

    /* ds64 size will have been applied in findChunk */
    qwDataLength = len;
    wav->native_data_size = qwDataLength;
    /* The sole intentional legacy RF64 read exception: when the RF64 data
     * chunk carries its 0xffffffff size marker, the ds64 value is exact,
     * including values that are legacy RIFF read-to-EOF sentinels. A data
     * chunk's OWN 32-bit length keeps its historical unspecified semantics. */
    if (!(wav->isRF64 && wav->native_data_was_sentinel &&
          (qwDataLength == 0x7FFFFFFF || qwDataLength == 0xFFFFFFFF ||
           qwDataLength == MS_UNSPEC)) &&
        (qwDataLength == 0x7FFFFFFF ||  /* LAME */
         qwDataLength == 0xFFFFFFFF ||  /* FFMPEG and madplay */
         qwDataLength == MS_UNSPEC)) {  /* SoX only, apparently */
      wav->ignoreSize = 1;
      /* This is to be expected when reading from a pipe */
      if (ft->seekable)
        lsx_warn("data length is unspecified; taking it from the file length");
    }


    /* Data starts here */
    wav->dataStart = lsx_tell(ft);
    ft->data_start = wav->dataStart;

    switch (wav->formatTag)
    {

    case WAVE_FORMAT_ADPCM:
        wav->numSamples =
            lsx_ms_adpcm_samples_in((size_t)qwDataLength, (size_t)ft->signal.channels,
                           (size_t)wav->blockAlign, (size_t)wav->samplesPerBlock);
        lsx_debug_more("datalen %" PRIu64 ", numSamples %lu",qwDataLength, (unsigned long)wav->numSamples);
        wav->blockSamplesRemaining = 0;        /* Samples left in buffer */
        ft->signal.length = wav->numSamples*ft->signal.channels;
        break;

    case WAVE_FORMAT_IMA_ADPCM:
        /* Compute easiest part of number of samples.  For every block, there
           are samplesPerBlock samples to read. */
        wav->numSamples =
            lsx_ima_samples_in((size_t)qwDataLength, (size_t)ft->signal.channels,
                         (size_t)wav->blockAlign, (size_t)wav->samplesPerBlock);
        lsx_debug_more("datalen %" PRIu64 ", numSamples %lu",qwDataLength, (unsigned long)wav->numSamples);
        wav->blockSamplesRemaining = 0;        /* Samples left in buffer */
        lsx_ima_init_table();
        ft->signal.length = wav->numSamples*ft->signal.channels;
        break;

    case WAVE_FORMAT_GSM610:
        wav->numSamples = ((qwDataLength / wav->blockAlign) * wav->samplesPerBlock);
        wavgsminit(ft);
        ft->signal.length = wav->numSamples*ft->signal.channels;
        break;

    default:
        if (ft->encoding.bits_per_sample == 0)
        {
            lsx_fail_errno(ft, SOX_EHDR, "bits per sample is zero");
            return SOX_EOF;
        }
        wav->numSamples = div_bits(qwDataLength, ft->encoding.bits_per_sample) / ft->signal.channels;
        ft->signal.length = wav->numSamples * ft->signal.channels;
    }
     
    /* Retain the original frame count separately from the private remaining
     * counter so rewind is independent of prior reads. */
    wav->originalSamples = wav->numSamples;
    /* When ignoring size, reset length so that output files do
     * not mistakenly depend on it.
     */
    if (wav->ignoreSize)
      ft->signal.length = SOX_UNSPEC;

    lsx_debug("Reading Wave file: %s format, %d channel%s, %d samp/sec",
           wav_format_str(wav->formatTag), ft->signal.channels,
           wChannels == 1 ? "" : "s", dwSamplesPerSecond);
    lsx_debug("        %d byte/sec, %d block align, %d bits/samp, %" PRIu64 " data bytes",
           dwAvgBytesPerSec, wav->blockAlign, wBitsPerSample, qwDataLength);

    /* Can also report extended fmt information */
    switch (wav->formatTag)
    {
        case WAVE_FORMAT_ADPCM:
            lsx_debug("        %d Extsize, %d Samps/block, %lu bytes/block %d Num Coefs, %lu Samps/chan",
                      wExtSize,wav->samplesPerBlock,
                      (unsigned long)bytesPerBlock,wav->nCoefs,
                      (unsigned long)wav->numSamples);
            break;

        case WAVE_FORMAT_IMA_ADPCM:
            lsx_debug("        %d Extsize, %d Samps/block, %lu bytes/block %lu Samps/chan",
                      wExtSize, wav->samplesPerBlock, 
                      (unsigned long)bytesPerBlock,
                      (unsigned long)wav->numSamples);
            break;

        case WAVE_FORMAT_GSM610:
            lsx_debug("GSM .wav: %d Extsize, %d Samps/block, %lu Samples/chan",
                      wExtSize, wav->samplesPerBlock, 
                      (unsigned long)wav->numSamples);
            break;

        default:
            lsx_debug("        %lu Samps/chans", 
                      (unsigned long)wav->numSamples);
    }

    /* Horrible way to find Cool Edit marker points. Taken from Quake source*/
    ft->oob.loops[0].start = SOX_IGNORE_LENGTH;
    if(ft->seekable){
        /*Got this from the quake source.  I think it 32bit aligns the chunks
         * doubt any machine writing Cool Edit Chunks writes them at an odd
         * offset */
        len = (len + 1) & ~1u;
        if (lsx_seeki(ft, (off_t)len, SEEK_CUR) == SOX_SUCCESS &&
            findChunk(ft, "LIST", &len) != SOX_EOF)
        {
            wav->comment = lsx_malloc((size_t)256);
            /* Initialize comment to a NULL string */
            wav->comment[0] = 0;
            while(!lsx_eof(ft))
            {
                if (lsx_reads(ft,magic,(size_t)4) == SOX_EOF)
                    break;

                /* First look for type fields for LIST Chunk and
                 * skip those if found.  Since a LIST is a list
                 * of Chunks, treat the remaining data as Chunks
                 * again.
                 */
                if (strncmp(magic, "INFO", (size_t)4) == 0)
                {
                    /*Skip*/
                    lsx_debug("Type INFO");
                }
                else if (strncmp(magic, "adtl", (size_t)4) == 0)
                {
                    /* Skip */
                    lsx_debug("Type adtl");
                }
                else
                {
                    uint32_t len_tmp;
                    if (lsx_readdw(ft,&len_tmp) == SOX_EOF)
                        read_error();
                    len = len_tmp;
                    if (strncmp(magic,"ICRD",(size_t)4) == 0)
                    {
                        lsx_debug("Chunk ICRD");
                        if (len > 254)
                        {
                            lsx_warn("possible buffer overflow hack attack (ICRD)!");
                            break;
                        }
                        /* Ignore a final ICRD chunk whose length is longer
                         * than the rest of the file
                         */
                        if (lsx_reads(ft,text, (size_t)len))
                        {
                            lsx_warn("truncated ICRD chunk at end of file");
                            break;
			}
                        if (strlen(wav->comment) + strlen(text) < 254)
                        {
                            if (wav->comment[0] != 0)
                                strcat(wav->comment,"\n");

                            strcat(wav->comment,text);
                        }
                        if (strlen(text) < len)
                           if (lsx_seeki(ft, (off_t)(len - strlen(text)), SEEK_CUR))
			    read_error();
                    }
                    else if (strncmp(magic,"ISFT",(size_t)4) == 0)
                    {
                        lsx_debug("Chunk ISFT");
                        if (len > 254)
                        {
                            lsx_warn("possible buffer overflow hack attack (ISFT)!");
                            break;
                        }
                        /* WAV files exist that end with an ISFT chunk
                         * whose length is longer than the rest of the file
                         */
                        if (lsx_reads(ft,text, (size_t)len))
                        {
                            lsx_warn("truncated ISFT chunk at end of file");
                            break;
			}
                        if (strlen(wav->comment) + strlen(text) < 254)
                        {
                            if (wav->comment[0] != 0)
                                strcat(wav->comment,"\n");

                            strcat(wav->comment,text);
                        }
                        if (strlen(text) < len)
                            if (lsx_seeki(ft, (off_t)(len - strlen(text)), SEEK_CUR))
			        read_error();
                    }
                    else if (strncmp(magic,"cue ",(size_t)4) == 0)
                    {
                        lsx_debug("Chunk cue ");
                        if (lsx_seeki(ft,(off_t)(len-4),SEEK_CUR) ||
                            lsx_readdw(ft,&dwLoopPos))
			    read_error();
                        ft->oob.loops[0].start = dwLoopPos;
                    }
                    else if (strncmp(magic,"ltxt",(size_t)4) == 0)
                    {
                        lsx_debug("Chunk ltxt");
                        if (lsx_readdw(ft,&dwLoopPos))
			    read_error();
                        ft->oob.loops[0].length = dwLoopPos - ft->oob.loops[0].start;
                        if (len > 4)
                            if (lsx_seeki(ft, (off_t)(len - 4), SEEK_CUR))
			        read_error();
                    }
                    else
                    {
                        lsx_debug("Attempting to seek beyond unsupported chunk `%c%c%c%c' of length %" PRIu64 " bytes", magic[0], magic[1], magic[2], magic[3], len);
                        len = (len + 1) & ~1u;
                        if (lsx_seeki(ft, (off_t)len, SEEK_CUR))
			    read_error();
                    }
                }
            }
        }
        lsx_clearerr(ft);
        if (lsx_seeki(ft,(off_t)wav->dataStart,SEEK_SET))
	    read_error();
    }
    return lsx_rawstartread(ft);
}


/*
 * Read up to len samples from file.
 * Convert to signed longs.
 * Place in buf[].
 * Return number of samples read.
 */

static size_t read_samples_wav(sox_format_t * ft, sox_sample_t *buf, size_t len)
{
        priv_t *   wav = (priv_t *) ft->priv;
        size_t done;
        if (wav->native_access == 2 || wav->native_failed) {
            lsx_fail_errno(ft, SOX_EFMT, "mixed legacy/native WAV reader access");
            return 0;
        }
        if (len) wav->native_access = 1;

        ft->sox_errno = SOX_SUCCESS;

        /* If file is in ADPCM encoding then read in multiple blocks else */
        /* read as much as possible and return quickly. */
        switch (ft->encoding.encoding)
        {
        case SOX_ENCODING_IMA_ADPCM:
        case SOX_ENCODING_MS_ADPCM:

            if (!wav->ignoreSize && len > (wav->numSamples*ft->signal.channels))
                len = (wav->numSamples*ft->signal.channels);

            done = 0;
            while (done < len) { /* Still want data? */
                /* See if need to read more from disk */
                if (wav->blockSamplesRemaining == 0) {
                    if (wav->formatTag == WAVE_FORMAT_IMA_ADPCM)
                        wav->blockSamplesRemaining = ImaAdpcmReadBlock(ft);
                    else
                        wav->blockSamplesRemaining = AdpcmReadBlock(ft);
                    if (wav->blockSamplesRemaining == 0)
                    {
                        /* Don't try to read any more samples */
                        wav->numSamples = 0;
                        return done;
                    }
                    wav->samplePtr = wav->samples;
                }

                /* Copy interleaved data into buf, converting to sox_sample_t */
                {
                    short *p, *top;
                    size_t ct;
                    ct = len-done;
                    if (ct > (wav->blockSamplesRemaining*ft->signal.channels))
                        ct = (wav->blockSamplesRemaining*ft->signal.channels);

                    done += ct;
                    wav->blockSamplesRemaining -= (ct/ft->signal.channels);
                    p = wav->samplePtr;
                    top = p+ct;
                    /* Output is already signed */
                    while (p<top)
                        *buf++ = SOX_SIGNED_16BIT_TO_SAMPLE((*p++),);

                    wav->samplePtr = p;
                }
            }
            /* "done" for ADPCM equals total data processed and not
             * total samples procesed.  The only way to take care of that
             * is to return here and not fall thru.
             */
            wav->numSamples -= (done / ft->signal.channels);
            return done;
            break;

        case SOX_ENCODING_GSM:
            if (!wav->ignoreSize && len > wav->numSamples*ft->signal.channels)
                len = (wav->numSamples*ft->signal.channels);

            done = wavgsmread(ft, buf, len);
            if (done == 0 && wav->numSamples != 0 && !wav->ignoreSize)
                lsx_warn("premature EOF on input file");
        break;

        default: /* assume PCM or float encoding */
            if (!wav->ignoreSize && len > wav->numSamples*ft->signal.channels)
                len = (wav->numSamples*ft->signal.channels);

            done = lsx_rawread(ft, buf, len);
            /* If software thinks there are more samples but I/O */
            /* says otherwise, let the user know about this.     */
            if (done == 0 && wav->numSamples != 0 && !wav->ignoreSize)
                lsx_warn("premature EOF on input file");
        }

        /* Only return buffers that contain a totally playable
         * amount of audio.
         */
        done -= done % ft->signal.channels;
        if (done/ft->signal.channels > wav->numSamples)
            wav->numSamples = 0;
        else
            wav->numSamples -= (done/ft->signal.channels);
        return done;
}

/* Failed native header admission still owns any ds64 lookup state. */
static int startread_wav(sox_format_t *ft)
{
    int result = startread_wav_impl(ft);
    if (result != SOX_SUCCESS) {
        priv_t *wav = (priv_t *)ft->priv;
        lsx_dsd_free(wav->native_ds64_table_used);
        wav->native_ds64_table_used = NULL;
    }
    return result;
}

/*
 * Do anything required when you stop reading samples.
 * Don't close input file!
 */
static int stopread_wav(sox_format_t * ft)
{
    priv_t *       wav = (priv_t *) ft->priv;

    ft->sox_errno = SOX_SUCCESS;

    free(wav->packet);
    free(wav->samples);
    free(wav->lsx_ms_adpcm_i_coefs);
    free(wav->ms_adpcm_data);
    free(wav->comment);
    lsx_dsd_free(wav->native_scratch);
    lsx_dsd_free(wav->native_ds64_table_used);
    wav->native_ds64_table_used = NULL;
    wav->native_scratch = NULL;
    wav->comment = NULL;

    switch (ft->encoding.encoding)
    {
    case SOX_ENCODING_GSM:
        wavgsmdestroy(ft);
        break;
    case SOX_ENCODING_IMA_ADPCM:
    case SOX_ENCODING_MS_ADPCM:
        break;
    default:
        break;
    }
    return SOX_SUCCESS;
}

static int startwrite_wav(sox_format_t * ft)
{
    priv_t * wav = (priv_t *) ft->priv;
    int rc;

    ft->sox_errno = SOX_SUCCESS;

    if (ft->encoding.encoding != SOX_ENCODING_MS_ADPCM &&
        ft->encoding.encoding != SOX_ENCODING_IMA_ADPCM &&
        ft->encoding.encoding != SOX_ENCODING_GSM)
    {
        rc = lsx_rawstartwrite(ft);
        if (rc)
            return rc;
    }

    wav->numSamples = 0;
    wav->dataLength = 0;
    lsx_wav_warning_state_init(&wav->sizeWarnings);
    if (!wav->native_writer && !ft->signal.length && !ft->seekable)
        lsx_warn("length in output header will be wrong since can't seek to fix it");

    /* Native headers must overwrite every reserved byte when rewritten.
     * lsx_writebuf deliberately seeks across all-zero runs on seekable
     * streams, which is correct for payloads but WRONG for a header rewrite
     * over previously nonzero ds64/fact bytes.  Reuse the same established
     * WAV serializer with sparse seeking disabled only for this header. */
    {
      sox_bool seekable = ft->seekable;
      if (wav->native_writer) ft->seekable = sox_false;
      rc = wavwritehdr(ft, 0);
      ft->seekable = seekable;
    }
    if (rc != 0)
        return rc;

    wav->packet = NULL;
    wav->samples = NULL;
    wav->lsx_ms_adpcm_i_coefs = NULL;
    switch (wav->formatTag)
    {
        size_t ch, sbsize;

        case WAVE_FORMAT_IMA_ADPCM:
            lsx_ima_init_table();
        /* intentional case fallthru! */
	    goto wave_format_adpcm;
        case WAVE_FORMAT_ADPCM:
wave_format_adpcm:
            /* #channels already range-checked for overflow in wavwritehdr() */
            for (ch=0; ch<ft->signal.channels; ch++)
                wav->state[ch] = 0;
            sbsize = ft->signal.channels * wav->samplesPerBlock;
            wav->packet = lsx_malloc((size_t)wav->blockAlign);
            lsx_valloc(wav->samples, sbsize);
            wav->sampleTop = wav->samples + sbsize;
            wav->samplePtr = wav->samples;
            break;

        case WAVE_FORMAT_GSM610:
            return wavgsminit(ft);

        default:
            break;
    }
    return SOX_SUCCESS;
}

/* wavwritehdr:  write .wav headers as follows:

bytes      variable      description
0  - 3     'RIFF'/'RIFX' Little/Big-endian
4  - 7     wRiffLength   length of file minus the 8 byte riff header
8  - 11    'WAVE'
12 - 15    'fmt '
16 - 19    wFmtSize       length of format chunk minus 8 byte header
20 - 21    wFormatTag     identifies PCM, ULAW etc
22 - 23    wChannels
24 - 27    dwSamplesPerSecond  samples per second per channel
28 - 31    dwAvgBytesPerSec    non-trivial for compressed formats
32 - 33    wBlockAlign         basic block size
34 - 35    wBitsPerSample      non-trivial for compressed formats

PCM formats then go straight to the data chunk:
36 - 39    'data'
40 - 43     dwDataLength   length of data chunk minus 8 byte header
44 - (dwDataLength + 43)   the data
(+ a padding byte if dwDataLength is odd)

non-PCM formats must write an extended format chunk and a fact chunk:

ULAW, ALAW formats:
36 - 37    wExtSize = 0  the length of the format extension
38 - 41    'fact'
42 - 45    dwFactSize = 4  length of the fact chunk minus 8 byte header
46 - 49    dwSamplesWritten   actual number of samples written out
50 - 53    'data'
54 - 57     dwDataLength  length of data chunk minus 8 byte header
58 - (dwDataLength + 57)  the data
(+ a padding byte if dwDataLength is odd)


GSM6.10  format:
36 - 37    wExtSize = 2 the length in bytes of the format-dependent extension
38 - 39    320           number of samples per  block
40 - 43    'fact'
44 - 47    dwFactSize = 4  length of the fact chunk minus 8 byte header
48 - 51    dwSamplesWritten   actual number of samples written out
52 - 55    'data'
56 - 59     dwDataLength  length of data chunk minus 8 byte header
60 - (dwDataLength + 59)  the data (including a padding byte, if necessary,
                            so dwDataLength is always even)


note that header contains (up to) 3 separate ways of describing the
length of the file, all derived here from the number of (input)
samples wav->numSamples in a way that is non-trivial for the blocked
and padded compressed formats:

wRiffLength -      (riff header) the length of the file, minus 8
dwSamplesWritten - (fact header) the number of samples written (after padding
                   to a complete block eg for GSM)
dwDataLength     - (data chunk header) the number of (valid) data bytes written

*/

static int wavwritehdr(sox_format_t * ft, int second_header)
{
    priv_t *       wav = (priv_t *) ft->priv;

    /* variables written to wav file header */
    /* RIFF header */
    uint32_t wRiffLength ;  /* length of file after 8 byte riff header */
    /* fmt chunk */
    uint16_t wFmtSize = 16;       /* size field of the fmt chunk */
    uint16_t wFormatTag = 0;      /* data format */
    uint16_t wChannels;           /* number of channels */
    uint32_t dwSamplesPerSecond;  /* samples per second per channel*/
    uint32_t dwAvgBytesPerSec=0;  /* estimate of bytes per second needed */
    uint16_t wBlockAlign=0;       /* byte alignment of a basic sample block */
    uint16_t wBitsPerSample=0;    /* bits per sample */
    /* fmt chunk extension (not PCM) */
    uint16_t wExtSize=0;          /* extra bytes in the format extension */
    uint16_t wSamplesPerBlock;    /* samples per channel per block */
    /* wSamplesPerBlock and other things may go into format extension */

    /* fact chunk (not PCM) */
    uint32_t dwFactSize=4;        /* length of the fact chunk */
    uint64_t dwSamplesWritten=0;  /* windows doesnt seem to use this*/

    /* data chunk */
    uint64_t  dwDataLength; /* length of sound data in bytes */
    /* end of variables written to header */

    /* internal variables, intermediate values etc */
    int bytespersample; /* (uncompressed) bytes per sample (per channel) */
    uint64_t blocksWritten = 0;
    lsx_wav_header_sizes_t headerSizes;
    unsigned warningActions;
    sox_bool isExtensible = sox_false;    /* WAVE_FORMAT_EXTENSIBLE? */
    sox_bool writesFact;

    if (ft->signal.channels > UINT16_MAX) {
        lsx_fail_errno(ft, SOX_EOF, "too many channels (%u)",
                       ft->signal.channels);
        return SOX_EOF;
    }

    dwSamplesPerSecond = ft->signal.rate;
    wChannels = ft->signal.channels;
    wBitsPerSample = ft->encoding.bits_per_sample;
    wSamplesPerBlock = 1;
    if (wav->native_writer &&
        (!isfinite(ft->signal.rate) || ft->signal.rate < 1 ||
         ft->signal.rate > UINT32_MAX ||
         ft->signal.rate != (double)(uint32_t)ft->signal.rate ||
         !wChannels || wChannels > 64 ||
         (uint64_t)wChannels * (wBitsPerSample/8) > UINT16_MAX)) {
        lsx_fail_errno(ft, SOX_EFMT, "native WAV format fields overflow");
        return SOX_EOF;
    }       /* common default for PCM data */

    switch (ft->encoding.encoding)
    {
        case SOX_ENCODING_UNSIGNED:
        case SOX_ENCODING_SIGN2:
            wFormatTag = WAVE_FORMAT_PCM;
            bytespersample = (wBitsPerSample + 7)/8;
            wBlockAlign = wChannels * bytespersample;
            break;
        case SOX_ENCODING_FLOAT:
            wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            bytespersample = (wBitsPerSample + 7)/8;
            wBlockAlign = wChannels * bytespersample;
            break;
        case SOX_ENCODING_ALAW:
            wFormatTag = WAVE_FORMAT_ALAW;
            wBlockAlign = wChannels;
            break;
        case SOX_ENCODING_ULAW:
            wFormatTag = WAVE_FORMAT_MULAW;
            wBlockAlign = wChannels;
            break;
        case SOX_ENCODING_IMA_ADPCM:
            if (wChannels>16)
            {
                lsx_fail_errno(ft,SOX_EOF,"channels(%d) must be <= 16",wChannels);
                return SOX_EOF;
            }
            wFormatTag = WAVE_FORMAT_IMA_ADPCM;
            wBlockAlign = wChannels * 256; /* reasonable default */
            wBitsPerSample = 4;
            wExtSize = 2;
            wSamplesPerBlock = lsx_ima_samples_in((size_t) 0, (size_t) wChannels, (size_t) wBlockAlign, (size_t) 0);
            break;
        case SOX_ENCODING_MS_ADPCM:
            if (wChannels>16)
            {
                lsx_fail_errno(ft,SOX_EOF,"channels(%d) must be <= 16",wChannels);
                return SOX_EOF;
            }
            wFormatTag = WAVE_FORMAT_ADPCM;
            wBlockAlign = ft->signal.rate / 11008;
            wBlockAlign = max(wBlockAlign, 1) * wChannels * 256;
            wBitsPerSample = 4;
            wExtSize = 4+4*7;      /* Ext fmt data length */
            wSamplesPerBlock = lsx_ms_adpcm_samples_in((size_t) 0, (size_t) wChannels, (size_t) wBlockAlign, (size_t) 0);
            break;
        case SOX_ENCODING_GSM:
            if (wChannels!=1)
            {
                lsx_report("overriding GSM audio from %d channel to 1",wChannels);
                if (!second_header)
                  ft->signal.length /= max(1, ft->signal.channels);
                wChannels = ft->signal.channels = 1;
            }
            wFormatTag = WAVE_FORMAT_GSM610;
            /* dwAvgBytesPerSec = 1625*(dwSamplesPerSecond/8000.)+0.5; */
            wBlockAlign=65;
            wBitsPerSample=0;  /* not representable as int   */
            wExtSize=2;        /* length of format extension */
            wSamplesPerBlock = 320;
            break;
        default:
                break;
    }
    wav->formatTag = wFormatTag;
    wav->blockAlign = wBlockAlign;
    wav->samplesPerBlock = wSamplesPerBlock;

    /* Native and legacy writers share this fmt/fact/layout serializer.
     * The native path alone uses exact frame counts; ordinary RIFF's
     * historical sentinel behavior below remains byte-for-byte unchanged. */
    if (wav->native_writer) {
        dwSamplesWritten = second_header || !wav->native_length_known ?
            wav->native_frames_done : wav->native_frames_expected;
        blocksWritten = dwSamplesWritten;
        dwDataLength = 0; /* filled by checked native planner below */
    } else if (!second_header && !ft->signal.length) {
        /* adjust for blockAlign */
        blocksWritten = MS_UNSPEC/wBlockAlign;
        dwDataLength = blocksWritten * wBlockAlign;
        dwSamplesWritten = blocksWritten * wSamplesPerBlock;
    } else {    /* fixup with real length */
        dwSamplesWritten = 
            second_header? wav->numSamples : ft->signal.length / wChannels;
        blocksWritten = (dwSamplesWritten+wSamplesPerBlock-1)/wSamplesPerBlock;
        dwDataLength = blocksWritten * wBlockAlign;
    }

    if (wFormatTag == WAVE_FORMAT_GSM610)
        if (dwDataLength & 1) dwDataLength++; /* round up to even */

    if (((wFormatTag == WAVE_FORMAT_PCM &&
          (wBitsPerSample > 16 || wChannels > 2)) ||
         ((wav->metadata.layout ||
           (wav->native_writer && wav->native_writer_mask_present)) &&
          (wFormatTag == WAVE_FORMAT_PCM || wFormatTag == WAVE_FORMAT_IEEE_FLOAT)))
        && strcmp(ft->filetype, "wavpcm")) {
      isExtensible = sox_true;
      wFmtSize += 2 + 22;
    }
    else if (wFormatTag != WAVE_FORMAT_PCM)
        wFmtSize += 2+wExtSize; /* plus ExtData */

    writesFact = isExtensible || wFormatTag != WAVE_FORMAT_PCM;

    /* Native frames, bytes and the whole-file extent stay 64-bit until
     * serialization.  The ds64 chunk contains the unmodified exact values. */
    {
      lsx_wav_native_sizes_t native;
      bool rf64 = false;
      if (wav->native_writer) {
        bool big = ft->encoding.reverse_bytes == MACHINE_IS_LITTLEENDIAN;
        if (!lsx_wav_native_sizes(dwSamplesWritten,wBlockAlign,wFmtSize,
                writesFact,big,&native) ||
            (ft->seekable && native.file_bytes >
              (sizeof(off_t)>=8 ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX))) {
          lsx_fail_errno(ft, SOX_EFMT, "native WAV size is not representable");
          return SOX_EOF;
        }
        wav->native_header_bytes = native.header_bytes;
        dwDataLength = native.data_bytes;
        rf64 = native.rf64;
        wRiffLength = rf64 ? UINT32_MAX : (uint32_t)native.riff_bytes;
        /* Save exact 64-bit values to emit after WAVE below. */
        if (ft->encoding.reverse_bytes != MACHINE_IS_LITTLEENDIAN) {
          wav->isRF64 = rf64;
          wav->ds64_dataSize = native.data_bytes;
        }
      } else {
        /* Historical oversized RIFF sentinel planner, ordinary path only. */
        headerSizes = lsx_wav_header_sizes(dwDataLength, dwSamplesWritten,
            wFmtSize, dwFactSize, writesFact);
        warningActions = lsx_wav_header_warning_actions(&wav->sizeWarnings,
            &headerSizes, second_header, ft->seekable);
        wav_emit_size_warnings(warningActions);
        wRiffLength = headerSizes.riff_length;
        dwDataLength = headerSizes.data_length;
        dwSamplesWritten = headerSizes.sample_count;
      }
    }

    /* dwAvgBytesPerSec <-- this is BEFORE compression, isn't it? guess not. */
    /* Round before dividing so that txw's 33333.3 doesn't become
     * 33333 with 66667 byte rate.
     */
    dwAvgBytesPerSec = wav->native_writer ?
        (uint32_t)((uint64_t)wBlockAlign * dwSamplesPerSecond) :
        (wBlockAlign*lrint(ft->signal.rate)) / wSamplesPerBlock;

    /* 12-byte RIFF/WAVE, fmt header/body, optional fact header/body,
     * and the data header. The seek-back header uses the same extent. */
    if (!second_header &&
        graph_wav_reserve(ft,wav,28u+wFmtSize+(writesFact?8u+dwFactSize:0u)))
      return SOX_EOF;

    /* figured out header info, so write it */

    /* If user specified opposite swap than we think, assume they are
     * asking to write a RIFX file.
     */
    if (ft->encoding.reverse_bytes == MACHINE_IS_LITTLEENDIAN)
    {
        if (!second_header)
            lsx_report("requested to swap bytes so writing RIFX header");
        if (lsx_writes(ft, "RIFX"))
	    write_error();
    }
    else
        if (lsx_writes(ft, wav->native_writer && wav->isRF64 ? "RF64" : "RIFF"))
	    write_error();

    if (lsx_writedw(ft, wRiffLength) ||
        lsx_writes(ft, "WAVE"))
        write_error();

    if (wav->native_writer &&
        ft->encoding.reverse_bytes != MACHINE_IS_LITTLEENDIAN) {
        /* EBU Tech 3306: first chunk after WAVE, 28-byte body; the
         * 64-bit frame count is per channel.  RIFF retains this exact
         * reservation as a JUNK chunk, never moving audio payload. */
        lsx_wav_native_sizes_t ns;
        if (!lsx_wav_native_sizes(dwSamplesWritten,wBlockAlign,wFmtSize,
                writesFact,false,&ns)) write_error();
        if (lsx_writes(ft, ns.rf64 ? "ds64" : "JUNK") ||
            lsx_writedw(ft, 28)) write_error();
        if (ns.rf64) {
            if (lsx_writeqw(ft, ns.riff_bytes) ||
                lsx_writeqw(ft, ns.data_bytes) ||
                lsx_writeqw(ft, ns.frames) ||
                lsx_writedw(ft, 0)) write_error();
        } else {
            /* Must write, not sparse-seek: old bytes may be nonzero. */
            static const unsigned char zeros[28] = {0};
            if (lsx_writebuf(ft,zeros,sizeof(zeros))!=sizeof(zeros)) write_error();
        }
    }

    if (lsx_writes(ft, "fmt ") ||
        lsx_writedw(ft, wFmtSize) ||
        lsx_writew(ft, isExtensible ? WAVE_FORMAT_EXTENSIBLE : wFormatTag) ||
        lsx_writew(ft, wChannels) ||
        lsx_writedw(ft, dwSamplesPerSecond) ||
        lsx_writedw(ft, dwAvgBytesPerSec) ||
        lsx_writew(ft, wBlockAlign) ||
        lsx_writew(ft, wBitsPerSample)) /* end info common to all fmts */
	    write_error();

    if (isExtensible) {
      uint32_t dwChannelMask=0;  /* unassigned speaker mapping by default */
      static unsigned char const guids[][14] = {
        {'\x00','\x00','\x00','\x00','\x10','\x00','\x80','\x00','\x00','\xAA','\x00','\x38','\x9B','\x71'},  /* wav */
        {'\x00','\x00','\x21','\x07','\xd3','\x11','\x86','\x44','\xc8','\xc1','\xca','\x00','\x00','\x00'}}; /* amb */

      /* if not amb, assume most likely channel masks from number of channels; not
       * ideal solution, but will make files playable in many/most situations
       */
      if (wav->native_writer && wav->native_writer_mask_present)
        dwChannelMask = wav->native_writer_mask;
      else if (wav->metadata.layout) {
        if (sox_dsd_layout_wav_mask(wav->metadata.layout,
              &dwChannelMask, NULL, 0) != SOX_DSD_OK)
          dwChannelMask = 0; /* Unknown identity is not an angle guess. */
      }
      else if (!wav->native_writer && strcmp(ft->filetype, "amb")) {
        if      (wChannels == 1) dwChannelMask = 0x4;     /* 1 channel (mono) = FC */
        else if (wChannels == 2) dwChannelMask = 0x3;     /* 2 channels (stereo) = FL, FR */
        else if (wChannels == 4) dwChannelMask = 0x33;    /* 4 channels (quad) = FL, FR, BL, BR */
        else if (wChannels == 6) dwChannelMask = 0x3F;    /* 6 channels (5.1) = FL, FR, FC, LF, BL, BR */
        else if (wChannels == 8) dwChannelMask = 0x63F;   /* 8 channels (7.1) = FL, FR, FC, LF, BL, BR, SL, SR */
      }
 
      if (lsx_writew(ft, 22) ||
          lsx_writew(ft, wBitsPerSample) || /* No padding in container */
          lsx_writedw(ft, dwChannelMask) || /* Speaker mapping is something reasonable */
          lsx_writew(ft, wFormatTag) ||
          lsx_writebuf(ft, guids[!strcmp(ft->filetype, "amb")], (size_t)14) != 14)
	      write_error();
    }
    else
    /* if not PCM, we need to write out wExtSize even if wExtSize=0 */
    if (wFormatTag != WAVE_FORMAT_PCM)
        if (lsx_writew(ft,wExtSize))
	    write_error();

    switch (wFormatTag)
    {
        int i;
        case WAVE_FORMAT_IMA_ADPCM:
        if (lsx_writew(ft, wSamplesPerBlock))
	    write_error();
        break;
        case WAVE_FORMAT_ADPCM:
        if (lsx_writew(ft, wSamplesPerBlock) ||
            lsx_writew(ft, 7)) /* nCoefs */
	        write_error();
        for (i=0; i<7; i++) {
            if (lsx_writew(ft, (uint16_t)(lsx_ms_adpcm_i_coef[i][0])) ||
                lsx_writew(ft, (uint16_t)(lsx_ms_adpcm_i_coef[i][1])))
	            write_error();
        }
        break;
        case WAVE_FORMAT_GSM610:
        if (lsx_writew(ft, wSamplesPerBlock))
	    write_error();
        break;
        default:
        break;
    }

    /* Oversized RIFF/data/fact sizes are clamped above, before the serialized
     * 32-bit fields are written, for both first and seek-back headers. */

    /* if not PCM, write the 'fact' chunk */
    if (writesFact){
        if (lsx_writes(ft, "fact") ||
            lsx_writedw(ft,dwFactSize) ||
            lsx_writedw(ft, wav->native_writer && wav->isRF64 ?
                UINT32_MAX : (uint32_t)dwSamplesWritten))
	        write_error();
    }

    if (lsx_writes(ft, "data") ||
        lsx_writedw(ft, wav->native_writer && wav->isRF64 ?
            UINT32_MAX : (uint32_t)dwDataLength))     /* data chunk size */
	    write_error();

    if (!second_header) {
        lsx_debug("Writing Wave file: %s format, %d channel%s, %d samp/sec",
                wav_format_str(wFormatTag), wChannels,
                wChannels == 1 ? "" : "s", dwSamplesPerSecond);
        lsx_debug("        %d byte/sec, %d block align, %d bits/samp",
                dwAvgBytesPerSec, wBlockAlign, wBitsPerSample);
    } else {
        lsx_debug("Finished writing Wave file, %u data bytes %lu samples",
                (uint32_t)dwDataLength, (unsigned long)wav->numSamples);
        if (wFormatTag == WAVE_FORMAT_GSM610){
            lsx_debug("GSM6.10 format: %u blocks %u padded samples %u padded data bytes",
                    (uint32_t)blocksWritten, (uint32_t)dwSamplesWritten, (uint32_t)dwDataLength);
            if (wav->gsmbytecount != dwDataLength)
                lsx_warn("help ! internal inconsistency - data_written %u gsmbytecount %lu",
                        (uint32_t)dwDataLength, (unsigned long)wav->gsmbytecount);

        }
    }
    return SOX_SUCCESS;
}

static size_t write_samples_wav(sox_format_t * ft, const sox_sample_t *buf, size_t len)
{
        priv_t *   wav = (priv_t *) ft->priv;
        ptrdiff_t total_len = len;
        if (wav->native_failed) return 0;
        if (wav->native_access == 2) {
            lsx_fail_errno(ft, SOX_EFMT, "mixed legacy/native WAV writer access");
            return 0;
        }
        if (len) wav->native_access = 1;

        ft->sox_errno = SOX_SUCCESS;

        switch (wav->formatTag)
        {
        case WAVE_FORMAT_IMA_ADPCM:
        case WAVE_FORMAT_ADPCM:
            while (len>0) {
                short *p = wav->samplePtr;
                short *top = wav->sampleTop;

                if (top>p+len) top = p+len;
                len -= top-p; /* update residual len */
                while (p < top)
                   *p++ = (*buf++) >> 16;

                wav->samplePtr = p;
                if (p == wav->sampleTop)
                    xxxAdpcmWriteBlock(ft);

            }
            return total_len - len;
            break;

        case WAVE_FORMAT_GSM610:
            len = wavgsmwrite(ft, buf, len);
            wav->numSamples += (len/ft->signal.channels);
            return len;
            break;

        default:
            if (graph_wav_admitted(ft,wav)) {
                unsigned bytes=ft->encoding.bits_per_sample/8;
                if (len>UINT64_MAX/bytes) {
                    lsx_fail_errno(ft,SOX_EFMT,"graph WAV output block size overflow");
                    wav->native_failed=true;return 0;
                }
                if (graph_wav_reserve(ft,wav,(uint64_t)len*bytes)) return 0;
            }
            len = lsx_rawwrite(ft, buf, len);
            if (len!=(size_t)total_len && graph_wav_admitted(ft,wav))
                wav->native_failed=true;
            wav->numSamples += (len/ft->signal.channels);
            return len;
        }
}

static int stopwrite_wav(sox_format_t * ft)
{
        priv_t *   wav = (priv_t *) ft->priv;
        int pad_result = SOX_SUCCESS;

        if (wav->native_writer) {
            int result = SOX_SUCCESS;
            bool do_rewrite=ft->seekable;
            lsx_wav_native_sizes_t ns;
            uint16_t fmt_size = (uint16_t)((wav->native_writer_mask_present ||
                wav->metadata.layout ||
                ((ft->encoding.encoding == SOX_ENCODING_UNSIGNED ||
                  ft->encoding.encoding == SOX_ENCODING_SIGN2) &&
                  (ft->encoding.bits_per_sample>16 || ft->signal.channels>2))) &&
                strcmp(ft->filetype,"wavpcm") ?
                40 : ft->encoding.encoding == SOX_ENCODING_FLOAT ? 18 : 16);
            bool fact = fmt_size==40 || ft->encoding.encoding==SOX_ENCODING_FLOAT;
            bool big=ft->encoding.reverse_bytes==MACHINE_IS_LITTLEENDIAN;
            /* Check both accounting owners; one is in complete frames, the
             * other is total interleaved samples published to the caller. */
            if (wav->native_failed || wav->numSamples!=wav->native_frames_done ||
                ft->olength != wav->native_frames_done*ft->signal.channels ||
                (wav->native_length_known &&
                 wav->native_frames_done != wav->native_frames_expected) ||
                !lsx_wav_native_sizes(wav->native_frames_done,wav->blockAlign,
                    fmt_size,fact,big,&ns) ||
                ns.header_bytes!=wav->native_header_bytes ||
                (do_rewrite && ns.file_bytes >
                  (sizeof(off_t)>=8 ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX))) {
              lsx_fail_errno(ft, SOX_EOF, "native WAV final frame/extent mismatch");
              result=SOX_EOF;
            }
            if (result==SOX_SUCCESS && (ns.data_bytes & 1) &&
                ((lsx_dsd_memory_active() && lsx_dsd_output_reserve(ft,1,&wav->native_memory_file_bytes)) ||
                 lsx_padbytes(ft,1)!=SOX_SUCCESS))
              result=SOX_EOF;
            if (result==SOX_SUCCESS && do_rewrite) {
              off_t end=-1;
              bool old_seek=ft->seekable;
              /* A seek over an all-zero trailing block does not grow the
               * underlying file until its last byte is explicitly written.
               * Do it here with checked I/O, before seeking back to header. */
              if (wav->native_frames_done && ft->last_byte_was_zero) {
                if (fseeko(ft->fp,-1,SEEK_CUR) || putc(0,ft->fp)==EOF)
                  result=SOX_EOF;
                ft->last_byte_was_zero=sox_false;
              }
              if (result==SOX_SUCCESS && fflush(ft->fp)) result=SOX_EOF;
              if (result==SOX_SUCCESS &&
                  ((end=ftello(ft->fp))<0 || (uint64_t)end!=ns.file_bytes ||
                   fseeko(ft->fp,0,SEEK_SET))) result=SOX_EOF;
              if (result==SOX_SUCCESS) {
                /* All header values, including zero, must overwrite the
                 * previous reservation. Never sparse-seek across them. */
                ft->seekable=sox_false;
                result=wavwritehdr(ft,1);
                ft->seekable=old_seek;
                if (fseeko(ft->fp,end,SEEK_SET)) result=SOX_EOF;
                if (fflush(ft->fp)) result=SOX_EOF;
              }
              if (result!=SOX_SUCCESS)
                lsx_fail_errno(ft, SOX_EOF,"native WAV header/finalization failure");
            }
            lsx_dsd_free(wav->native_scratch);
            wav->native_scratch=NULL;
            return result;
        }
        if (wav->native_failed && graph_wav_admitted(ft,wav)) {
            /* A refused payload must not be followed by padding or a
             * successful header rewrite. Preserve the first error. */
            lsx_dsd_free(wav->native_scratch);wav->native_scratch=NULL;
            return SOX_EOF;
        }
        ft->sox_errno = SOX_SUCCESS;

        /* Call this to flush out any remaining data. */
        switch (wav->formatTag)
        {
        case WAVE_FORMAT_IMA_ADPCM:
        case WAVE_FORMAT_ADPCM:
            if (xxxAdpcmWriteBlock(ft))
		return SOX_EOF;
            break;
        case WAVE_FORMAT_GSM610:
            if (wavgsmstopwrite(ft))
		return SOX_EOF;
            break;
        }

        /* Add a pad byte if the number of data bytes is odd.
           See wavwritehdr() above for the calculation. */
        if (wav->formatTag != WAVE_FORMAT_GSM610) {
          size_t pad=(size_t)((wav->numSamples + wav->samplesPerBlock - 1)/wav->samplesPerBlock*wav->blockAlign) % 2;
          pad_result=graph_wav_reserve(ft,wav,pad)?SOX_EOF:lsx_padbytes(ft,pad);
        }

        free(wav->packet);
        free(wav->samples);
        free(wav->lsx_ms_adpcm_i_coefs);
        lsx_dsd_free(wav->native_scratch);
        wav->native_scratch = NULL;
        if (pad_result != SOX_SUCCESS) return SOX_EOF;

        /* All samples are already written out. */
        /* If file header needs fixing up, for example it needs the */
        /* the number of samples in a field, seek back and write them here. */
        if (wav->numSamples <= 0xffffffff &&
            ft->signal.length && ft->signal.channels &&
            wav->numSamples == ft->signal.length / ft->signal.channels) {
          /* This fast path leaves the first header in place.  If that header
           * had to use MS_UNSPEC because the RIFF size overflowed while the
           * sample count still fit, emit the advisory here; suppressing first-
           * header warnings previously made this successful path silent. */
          wav_emit_size_warnings(
              lsx_wav_retained_header_warning_actions(&wav->sizeWarnings));
          return SOX_SUCCESS;
        }
        if (!ft->seekable)
          return SOX_EOF;

        /* When using open_memstream(), seeking back and closing truncates
         * the buffer to the new offset and fseek(SEEK_END) doesn't work either
         * so remember the actual length, rewrite the header and then seek back
         * to where we were.
         */
        { off_t o = ftell(ft->fp);
          int result;

          if (o < 0) {
                lsx_fail_errno(ft, errno, "can't tell output position to rewrite header");
                return SOX_EOF;
          }
          if (lsx_seeki(ft, (off_t)0, SEEK_SET) != 0)
          {
                lsx_fail_errno(ft,SOX_EOF,"can't rewind output file to rewrite header");
                return SOX_EOF;
          }
          /* The old header may contain nonzero provisional sizes.  A
           * sparse seek cannot overwrite them with zero: force real writes
           * only while replacing the header, then restore seekability. */
          ft->seekable = sox_false;
          result = wavwritehdr(ft, 1);
          ft->seekable = sox_true;
          if (fseek(ft->fp, o, SEEK_SET) != 0) {
                lsx_fail_errno(ft, errno, "can't restore output position after rewriting header");
                result = SOX_EOF;
          }

          return result;
        }
}

/*
 * Return a string corresponding to the wave format type.
 */
static char *wav_format_str(unsigned wFormatTag)
{
        switch (wFormatTag)
        {
                case WAVE_FORMAT_UNKNOWN:
                        return "Microsoft Official Unknown";
                case WAVE_FORMAT_PCM:
                        return "Microsoft PCM";
                case WAVE_FORMAT_ADPCM:
                        return "Microsoft ADPCM";
                case WAVE_FORMAT_IEEE_FLOAT:
                       return "IEEE Float";
                case WAVE_FORMAT_ALAW:
                        return "Microsoft A-law";
                case WAVE_FORMAT_MULAW:
                        return "Microsoft U-law";
                case WAVE_FORMAT_OKI_ADPCM:
                        return "OKI ADPCM format.";
                case WAVE_FORMAT_IMA_ADPCM:
                        return "IMA ADPCM";
                case WAVE_FORMAT_DIGISTD:
                        return "Digistd format.";
                case WAVE_FORMAT_DIGIFIX:
                        return "Digifix format.";
                case WAVE_FORMAT_DOLBY_AC2:
                        return "Dolby AC2";
                case WAVE_FORMAT_GSM610:
                        return "GSM 6.10";
                case WAVE_FORMAT_ROCKWELL_ADPCM:
                        return "Rockwell ADPCM";
                case WAVE_FORMAT_ROCKWELL_DIGITALK:
                        return "Rockwell DIGITALK";
                case WAVE_FORMAT_G721_ADPCM:
                        return "G.721 ADPCM";
                case WAVE_FORMAT_G728_CELP:
                        return "G.728 CELP";
                case WAVE_FORMAT_MPEG:
                        return "MPEG";
                case WAVE_FORMAT_MPEGLAYER3:
                        return "MPEG Layer 3";
                case WAVE_FORMAT_G726_ADPCM:
                        return "G.726 ADPCM";
                case WAVE_FORMAT_G722_ADPCM:
                        return "G.722 ADPCM";
                default:
                        return "Unknown";
        }
}

static int seek_wav(sox_format_t * ft, sox_uint64_t offset)
{
  priv_t *wav = (priv_t *)ft->priv;
  uint64_t frame;
  int rc;

  if (!ft->signal.channels || offset % ft->signal.channels)
    return SOX_EOF;
  frame = offset / ft->signal.channels;

  /* WAV49 GSM is predictive: jumping directly to a compressed block would
   * return different samples without decoder state reconstruction. Refuse
   * seeks rather than incorrectly claim to have reached an exact target. */
  if (wav->formatTag == WAVE_FORMAT_GSM610 ||
      (ft->encoding.bits_per_sample & 7)) {
    lsx_fail_errno(ft, SOX_ENOTSUP, "seeking not supported with this encoding");
    return SOX_EOF;
  }

  if ((size_t)(off_t)wav->dataStart != wav->dataStart)
    return SOX_EOF;
  rc = lsx_offset_seek(ft, (off_t)wav->dataStart, offset);
  if (rc == SOX_SUCCESS) {
    wav->numSamples = frame < wav->originalSamples ?
      wav->originalSamples - frame : 0;
    wav->native_frames_done = frame;
    wav->native_access = 0;
    wav->native_failed = false;
  }
  return rc;
}

/* ---------------- Private, exact binary64 WAV access -------------------
 * The legacy parser, seek and close functions remain the single owner of
 * the physical stream and its frame counters. The client uses frame units.
 */
static const uint8_t native_wav_guid_tail[14] = {
  0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71
};

static uint64_t native_word(const unsigned char *b, unsigned bytes, bool big)
{
  uint64_t u = 0;
  unsigned i;
  if (big) for (i=0; i<bytes; ++i) u = (u << 8) | b[i];
  else for (i=0; i<bytes; ++i) u |= (uint64_t)b[i] << (8*i);
  return u;
}

static void native_put_word(unsigned char *b, uint64_t u, unsigned bytes, bool big)
{
  unsigned i;
  for (i=0; i<bytes; ++i) {
    unsigned at = big ? bytes-1-i : i;
    b[at] = (unsigned char)(u >> (8*i));
  }
}

/* Only native RF64 admission needs exact ds64 facts. Do not let this
 * validation narrow the legacy libsox WAV reader: it must still decode its
 * historical short ds64 variants and retain the same errors on missing ones.
 * This is a single fixed-size read from the existing format FILE, not a
 * second chunk walker or a duration-proportional allocation. */
/* Resolve only native-read ancillary size sentinels. The ds64 table
 * contains 12-byte (FourCC, uint64 size) entries; its declared count must
 * describe the complete payload. Read on demand, without unbounded storage
 * and without affecting ordinary sox_open_read(). Entries for repeated IDs
 * are consumed in their recorded order. */
static int native_rf64_ancillary_size(sox_format_t *ft,
    const char *fourcc, uint64_t *length)
{
  priv_t *w = (priv_t *)ft->priv;
  FILE *fp = (FILE *)ft->fp;
  unsigned char count_bytes[4], entry[12];
  uint32_t count, i;
  off_t saved;
  int result = SOX_EOF;
  if (!ft->seekable || !fp || !w || !w->native_ds64_body_offset ||
      w->native_ds64_body_length < 28 ||
      (w->native_ds64_body_length-28) % 12 ||
      (w->native_ds64_body_length-28)/12 > UINT32_MAX ||
      w->native_ds64_body_length > (uint64_t)INT64_MAX-20 ||
      (saved = ftello(fp)) < 0)
    return SOX_EOF;
  if (fseeko(fp, w->native_ds64_body_offset+24, SEEK_SET) ||
      fread(count_bytes, 1, sizeof(count_bytes), fp) != sizeof(count_bytes))
    goto restore;
  count = (uint32_t)native_word(count_bytes, 4, false);
  if (count != (w->native_ds64_body_length-28)/12 || !count ||
      fseeko(fp, w->native_ds64_body_offset+28, SEEK_SET))
    goto restore;
  if (!w->native_ds64_table_used) {
    size_t bytes = (size_t)count/8 + ((count & 7u) != 0);
    w->native_ds64_table_used = lsx_dsd_calloc(bytes, 1);
    if (!w->native_ds64_table_used) goto restore;
  }
  for (i=0; i<count; ++i) {
    if (fread(entry, 1, sizeof(entry), fp) != sizeof(entry)) break;
    if (!memcmp(entry, fourcc, 4) &&
        !(w->native_ds64_table_used[i/8] & (1u << (i & 7u)))) {
      *length = native_word(entry+4, 8, false);
      w->native_ds64_table_used[i/8] |= (unsigned char)(1u << (i & 7u));
      result = SOX_SUCCESS;
      break;
    }
  }
restore:
  if (fseeko(fp, saved, SEEK_SET)) return SOX_EOF;
  return result;
}

static void native_check_rf64_ds64(const sox_format_t *ft, priv_t *w)
{
  unsigned char body[28];
  FILE *fp = (FILE *)ft->fp;
  off_t saved;
  bool read_ok;
  if (w->native_rf64_checked) return;
  w->native_rf64_checked = true;
  if (!ft->seekable || !fp || w->native_ds64_body_offset != 20 ||
      w->native_ds64_body_length < sizeof(body) ||
      (saved = ftello(fp)) < 0) return;
  read_ok = fseeko(fp, w->native_ds64_body_offset, SEEK_SET) == 0 &&
      fread(body, 1, sizeof(body), fp) == sizeof(body);
  if (fseeko(fp, saved, SEEK_SET)) return;
  if (!read_ok) return;
  w->native_rf64_riff_size = native_word(body, 8, false);
  w->native_rf64_frames = native_word(body + 16, 8, false);
  /* The ds64 table may contain other chunk sizes. Validate its exact
   * declared extent without allocating, traversing or interpreting the
   * optional entries: the actual PCM data length has its own ds64 field. */
  w->native_rf64_bad =
      (uint64_t)native_word(body + 24, 4, false) !=
        (w->native_ds64_body_length - sizeof(body)) / 12 ||
      (w->native_ds64_body_length - sizeof(body)) % 12 != 0 ||
      w->native_rf64_riff_size < 12 ||
      w->native_rf64_riff_size > (uint64_t)INT64_MAX-8 ||
      w->native_rf64_frames > UINT64_MAX / 2;
  w->native_rf64_valid = true;
}

pcm_f64_status lsx_wav_native_facts(const sox_format_t *ft,
    lsx_pcm_f64_wav_facts *facts)
{
  priv_t *w;
  unsigned bits;
  sox_encoding_t enc;
  uint64_t frames;
  pcm_f64_status rc;
  bool rf64_legacy_unspecified_data32;
  if (!ft || !facts || !ft->priv) return PCM_F64_ARGUMENT;
  /* Native-only ds64 validation caches its facts in the WAV instance. */
  w = (priv_t *)ft->priv;
  if (pcm_f64_check_ieee_storage() != PCM_F64_OK)
    return PCM_F64_UNSUPPORTED;
  if (ft->mode == 'r') {
    /* The legacy reader treats these two 32-bit data lengths as an
     * unspecified length. RF64 defines them as exact unless the field is
     * UINT32_MAX; only native admission restores that distinction. */
    rf64_legacy_unspecified_data32 = w->isRF64 &&
        !w->native_data_was_sentinel &&
        (w->native_data_size == UINT32_C(0x7fffffff) ||
         w->native_data_size == MS_UNSPEC);
    if ((w->ignoreSize && !rf64_legacy_unspecified_data32) ||
        w->native_bad_fmt_extent ||
        !w->native_channels || !w->native_rate ||
        !w->native_bits || w->native_bits != w->native_valid_bits ||
        w->native_bits % 8 || w->native_bits > 64 ||
        w->native_channels > 64 ||
        (w->native_header_tag != WAVE_FORMAT_PCM &&
         w->native_header_tag != WAVE_FORMAT_IEEE_FLOAT &&
         w->native_header_tag != WAVE_FORMAT_EXTENSIBLE) ||
        (w->native_ext && memcmp(w->native_guid + 2,
            native_wav_guid_tail, sizeof(native_wav_guid_tail))) ||
        (w->native_ext && (w->native_guid[0] != (uint8_t)w->formatTag ||
            w->native_guid[1] != (uint8_t)(w->formatTag >> 8))) ||
        w->native_channels != ft->signal.channels ||
        w->native_rate != ft->signal.rate ||
        w->native_bits != ft->encoding.bits_per_sample ||
        w->native_block_align != w->native_channels * (w->native_bits/8) ||
        (uint64_t)w->native_rate * w->native_block_align != w->native_byte_rate ||
        w->native_data_size % w->native_block_align)
      return PCM_F64_UNSUPPORTED;
    /* dwChannelMask is descriptive metadata, not a count of payload
     * channels. Legacy WAV accepts partial, excess and unknown bits; the
     * native reader must preserve those headers without inventing roles. */
    bits = w->native_bits;
    enc = w->formatTag == WAVE_FORMAT_IEEE_FLOAT ? SOX_ENCODING_FLOAT :
        bits == 8 ? SOX_ENCODING_UNSIGNED : SOX_ENCODING_SIGN2;
    if (enc != ft->encoding.encoding ||
        (enc == SOX_ENCODING_FLOAT && bits != 32 && bits != 64) ||
        (enc == SOX_ENCODING_SIGN2 && bits != 16 && bits != 24 && bits != 32) ||
        (enc == SOX_ENCODING_UNSIGNED && bits != 8))
      return PCM_F64_UNSUPPORTED;
    frames = w->native_data_size / w->native_block_align;
    if (w->isRF64) {
      native_check_rf64_ds64(ft, w);
      /* Native RF64 requires a structurally valid ds64 and an exact,
       * seekable regular-file extent. Each 32-bit size is authoritative
       * unless it is UINT32_MAX, when the ds64 replacement applies.
       * Legacy reading remains unchanged. Fact is optional for PCM (also
       * extensible PCM); when present it is exact or a 32-bit sentinel. */
      struct stat st;
      int fd=ft->fp ? fileno((FILE*)ft->fp) : -1;
      uint64_t start=ft->data_start;
      if (!w->native_rf64_valid || w->native_rf64_bad || w->native_big ||
          (w->native_fact_present &&
           (w->native_fact_bad ||
            (w->native_fact_frames != UINT32_MAX &&
             (frames > UINT32_MAX || w->native_fact_frames != frames)))) ||
          /* A fact chunk is not required for native read: the PCM frame
           * extent is independently checked against the data chunk. Float
           * RIFF without fact is accepted by the same reader. A zero ds64
           * sample count denotes unspecified, not an empty audio payload. */
          (w->native_rf64_frames && frames!=w->native_rf64_frames) ||
          fd<0 || fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_size<8 ||
          (w->native_rf64_riff32 == UINT32_MAX ?
           w->native_rf64_riff_size : (uint64_t)w->native_rf64_riff32) !=
              (uint64_t)st.st_size-8 ||
          start>(uint64_t)st.st_size ||
          w->native_data_size>(uint64_t)st.st_size-start ||
          (w->native_data_size&1 &&
           w->native_data_size==(uint64_t)st.st_size-start))
        return PCM_F64_UNSUPPORTED;
    }
    if (frames != w->originalSamples ||
        frames > UINT64_MAX / w->native_channels ||
        (ft->signal.length != frames * w->native_channels &&
         !(rf64_legacy_unspecified_data32 && ft->signal.length == SOX_UNSPEC)))
      return PCM_F64_UNSUPPORTED;
  } else if (ft->mode == 'w' && w->native_writer) {
    enc = ft->encoding.encoding;
    bits = ft->encoding.bits_per_sample;
    frames = w->native_length_known ? w->native_frames_expected : 0;
  } else return PCM_F64_UNSUPPORTED;
  memset(facts, 0, sizeof(*facts));
  rc = pcm_f64_format_init(&facts->stream, ft->mode == 'r' ?
      w->native_rate : (uint32_t)ft->signal.rate,
      ft->mode == 'r' ? w->native_channels : ft->signal.channels,
      ft->mode == 'r' || w->native_length_known, frames);
  if (rc != PCM_F64_OK) return rc;
  facts->encoding = enc;
  facts->container_bits = bits;
  facts->valid_bits = ft->mode == 'r' ? w->native_valid_bits : bits;
  facts->speaker_mask = ft->mode == 'r' ? w->native_mask : 0;
  facts->has_speaker_mask = ft->mode == 'r' && w->native_ext;
  facts->big_endian = ft->mode == 'r' ? w->native_big :
      ft->encoding.reverse_bytes == MACHINE_IS_LITTLEENDIAN;
  facts->extensible = ft->mode == 'r' ? w->native_ext : false;
  facts->data_bytes = ft->mode == 'r' ? w->native_data_size :
      frames * (uint64_t)ft->signal.channels * (bits/8);
  return PCM_F64_OK;
}

static pcm_f64_status native_scratch(sox_format_t *ft, priv_t *w, unsigned align)
{
  size_t n;
  if (w->native_scratch) return PCM_F64_OK;
  if (!align || align > 512) return PCM_F64_LIMIT;
  n = (65536 / align) * (size_t)align;
  w->native_scratch = lsx_dsd_malloc(n);
  if (!w->native_scratch) {
    lsx_fail_errno(ft, SOX_ENOMEM, "native WAV scratch allocation failed");
    return PCM_F64_IO;
  }
  w->native_scratch_capacity = n;
  return PCM_F64_OK;
}

pcm_f64_status lsx_wav_native_admit_scratch(sox_format_t *ft,unsigned align)
{return native_scratch(ft,(priv_t *)ft->priv,align);}
void lsx_wav_native_discard_scratch(sox_format_t *ft)
{
  priv_t *w=ft->priv;
  lsx_dsd_free(w->native_scratch);w->native_scratch=NULL;
}
int lsx_wav_native_reserve_header(sox_format_t *ft,uint64_t bytes)
{
  priv_t *w=ft->priv;
  return lsx_dsd_output_reserve(ft,bytes,&w->native_memory_file_bytes);
}

static pcm_f64_progress native_failed(sox_format_t *ft, priv_t *w,
    pcm_f64_status status, const char *message)
{
  pcm_f64_progress p = {0, 0, status};
  w->native_failed = true;
  lsx_fail_errno(ft, SOX_EOF, "%s", message);
  return p;
}

pcm_f64_progress lsx_wav_native_read(sox_format_t *ft, pcm_f64_output out)
{
  pcm_f64_progress p = {0, 0, PCM_F64_ARGUMENT};
  lsx_pcm_f64_wav_facts f;
  priv_t *w;
  size_t frames, nbytes, have, frame, chan;
  unsigned bytes, align;
  if (!ft || ft->mode != 'r' || !ft->priv) return p;
  w = (priv_t*)ft->priv;
  if (w->native_failed) { p.status = PCM_F64_IO; return p; }
  if (w->native_access == 1) { p.status = PCM_F64_STATE; return p; }
  p.status = lsx_wav_native_facts(ft, &f);
  if (p.status != PCM_F64_OK) return p;
  p.status = pcm_f64_validate_output(&f.stream, out);
  if (p.status != PCM_F64_OK) return p;
  if (w->native_frames_done == f.stream.total_frames) {
    p.status = PCM_F64_DONE;
    return p;
  }
  if (!out.capacity_frames) { p.status = PCM_F64_NEED_OUTPUT; return p; }
  /* FLOAT32 widening is arithmetic: DAZ/FTZ or altered rounding can erase
   * subnormals. Check once per read, before consuming any input bytes. */
  if (f.encoding == SOX_ENCODING_FLOAT && f.container_bits == 32 &&
      pcm_f64_check_dsp_env() != PCM_F64_OK)
    return native_failed(ft,w,PCM_F64_UNSUPPORTED,
        "native WAV arithmetic environment unsupported");
  bytes = f.container_bits/8;
  align = f.stream.channels * bytes;
  p.status = native_scratch(ft, w, align);
  if (p.status != PCM_F64_OK) return native_failed(ft,w,p.status,"native WAV scratch unavailable");
  frames = min(out.capacity_frames, w->native_scratch_capacity / align);
  if ((uint64_t)frames > f.stream.total_frames - w->native_frames_done)
    frames = (size_t)(f.stream.total_frames - w->native_frames_done);
  nbytes = frames * align;
  for (have=0; have<nbytes;) {
    size_t n=lsx_readbuf(ft, w->native_scratch+have, nbytes-have);
    if (!n) return native_failed(ft,w,PCM_F64_IO,
        "native WAV input truncated or failed mid-frame/block");
    have+=n;
  }
  /* Reject an entire malformed FLOAT32/FLOAT64 block before publishing
   * even its first valid sample into the caller's output view.  Classify
   * raw IEEE words without evaluating a signaling NaN or changing fenv. */
  if (f.encoding == SOX_ENCODING_FLOAT) {
    /* The exponent's most-significant byte and remaining high bits alone
     * identify infinity/NaN, without unpacking every word twice. */
    unsigned hi = f.big_endian ? 0 : bytes - 1;
    unsigned next = f.big_endian ? 1 : bytes - 2;
    unsigned next_mask = bytes == 8 ? 0xf0u : 0x80u;
    for (frame=0; frame<frames; ++frame) for (chan=0; chan<f.stream.channels; ++chan) {
      const unsigned char *b = w->native_scratch + frame*align + chan*bytes;
      if ((b[hi] & 0x7fu) == 0x7fu && (b[next] & next_mask) == next_mask) {
        lsx_fail_errno(ft, SOX_EOF, "nonfinite WAV at frame %" PRIu64 " channel %zu",
            w->native_frames_done+frame,chan);
        w->native_failed = true; p.status=PCM_F64_NUMERIC; return p;
      }
    }
  }
  /* Native-endian binary64 is already the exact caller representation.
   * After block validation, a bulk copy avoids decoding every word twice. */
  if (f.encoding == SOX_ENCODING_FLOAT && bytes == 8 &&
      f.big_endian == MACHINE_IS_BIGENDIAN) {
    memcpy(out.data, w->native_scratch, nbytes);
  } else {
    for (frame=0; frame<frames; ++frame) for (chan=0; chan<f.stream.channels; ++chan) {
      const unsigned char *b = w->native_scratch + frame*align + chan*bytes;
      uint64_t u = native_word(b,bytes,f.big_endian);
      double d;
      if (f.encoding == SOX_ENCODING_FLOAT && bytes == 8) {
        memcpy(&d,&u,sizeof(d));
      } else if (f.encoding == SOX_ENCODING_FLOAT) {
        uint32_t word = (uint32_t)u;
        float single;
        memcpy(&single,&word,sizeof(single));
        d=(double)single;
      } else if (bytes == 1) {
        pcm_f64_normalize_u8((uint8_t)u,&d);
      } else {
        int64_t signed_code = (int64_t)u;
        if (u & (UINT64_C(1) << (f.container_bits-1)))
          signed_code -= (int64_t)(UINT64_C(1) << f.container_bits);
        pcm_f64_normalize_signed((int32_t)signed_code,f.container_bits,&d);
      }
      out.data[frame*f.stream.channels+chan] = d;
    }
  }
  w->native_access = 2;
  w->native_frames_done += frames;
  w->numSamples -= frames;
  ft->olength += (uint64_t)frames * f.stream.channels;
  p.produced_frames=frames;
  p.status = w->native_frames_done == f.stream.total_frames ? PCM_F64_DONE : PCM_F64_OK;
  return p;
}

pcm_f64_status lsx_wav_native_prepare_write(sox_format_t *ft, uint64_t frames,
    bool length_known, bool keep_mask, uint32_t mask)
{
  priv_t *w;
  if (!ft || !ft->priv || ft->mode != 'w' ||
      !ft->signal.channels || ft->signal.channels > 64 ||
      (length_known && frames > UINT64_MAX/ft->signal.channels) ||
      (!length_known && (!ft->seekable || frames != 0)) ||
      ft->signal.length != (length_known ?
        frames*ft->signal.channels : 0))
    return PCM_F64_ARGUMENT;
  w = (priv_t*)ft->priv;
  w->native_writer = true;
  w->native_access = 2;
  w->native_length_known = length_known;
  w->native_frames_expected = frames;
  w->native_frames_done = 0;
  w->native_writer_mask_present = keep_mask;
  w->native_writer_mask = mask;
  return PCM_F64_OK;
}

bool lsx_wav_native_is_writer(const sox_format_t *ft)
{
  return ft && ft->mode == 'w' && ft->priv && ((const priv_t *)ft->priv)->native_writer;
}

pcm_f64_progress lsx_wav_native_write(sox_format_t *ft, pcm_f64_input in)
{
  pcm_f64_progress p = {0, 0, PCM_F64_ARGUMENT};
  lsx_pcm_f64_wav_facts f;
  priv_t *w;
  size_t offset, take, i, bytes, align;
  if (!ft || ft->mode != 'w' || !ft->priv) return p;
  w = (priv_t*)ft->priv;
  if (w->native_failed) { p.status=PCM_F64_IO; return p; }
  if (!w->native_writer || w->native_access != 2) {
    p.status=PCM_F64_STATE; return p;
  }
  p.status = lsx_wav_native_facts(ft,&f);
  if (p.status != PCM_F64_OK) return p;
  if (!in.data && in.frames) return p.status=PCM_F64_ARGUMENT,p;
  if (in.frames > SIZE_MAX/f.stream.channels ||
      (uint64_t)in.frames > UINT64_MAX-w->native_frames_done ||
      (w->native_length_known &&
       (w->native_frames_done > f.stream.total_frames ||
        (uint64_t)in.frames > f.stream.total_frames-w->native_frames_done))) {
    p.status = PCM_F64_LIMIT;
    return p;
  }
  /* Every proposed write must fit its final native container, even when
   * the total length was initially unknown. RIFX cannot promote to RF64.
   * Also refuse before crossing the host's signed seekable-file offsets. */
  {
    lsx_wav_native_sizes_t ns;
    uint64_t next=w->native_frames_done+(uint64_t)in.frames;
    bool extensible = (w->native_writer_mask_present || w->metadata.layout ||
        ((f.encoding==SOX_ENCODING_SIGN2 || f.encoding==SOX_ENCODING_UNSIGNED) &&
         (f.container_bits>16 || f.stream.channels>2))) &&
        strcmp(ft->filetype,"wavpcm");
    uint16_t fmt_size = extensible ? 40 :
        f.encoding==SOX_ENCODING_FLOAT ? 18 : 16;
    bool fact = extensible || f.encoding==SOX_ENCODING_FLOAT;
    if (!lsx_wav_native_sizes(next,f.stream.channels*(f.container_bits/8),
            fmt_size,fact,f.big_endian,&ns) ||
        (ft->seekable && ns.file_bytes >
           (sizeof(off_t)>=8 ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX)) ||
        (ns.header_bytes != w->native_header_bytes)) {
      p.status=PCM_F64_LIMIT;
      return p;
    }
  }
  if (!in.frames) { p.status=PCM_F64_NEED_INPUT; return p; }
  if ((f.encoding != SOX_ENCODING_FLOAT || f.container_bits == 32) &&
      pcm_f64_check_dsp_env() != PCM_F64_OK) {
    return native_failed(ft,w,PCM_F64_UNSUPPORTED,"native WAV arithmetic environment unsupported");
  }
  bytes=f.container_bits/8;
  align=bytes*f.stream.channels;
  p.status=native_scratch(ft,w,align);
  if (p.status!=PCM_F64_OK) return native_failed(ft,w,p.status,"native WAV scratch unavailable");
  for (offset=0;offset<in.frames;offset+=take) {
    uint64_t saturated_in_chunk=0;
    take=min(in.frames-offset,w->native_scratch_capacity/align);
    i=0;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (f.encoding==SOX_ENCODING_FLOAT && bytes==8 && !f.big_endian &&
        pcm_f64_all_finite(in.data+offset*f.stream.channels,take*f.stream.channels)) {
      memcpy(w->native_scratch,in.data+offset*f.stream.channels,take*align);
      i=take*f.stream.channels;
    }
#endif
    for (;i<take*f.stream.channels;++i) {
      const double *value = &in.data[(offset*f.stream.channels)+i];
      uint64_t word;
      pcm_f64_word_class kind;
      if (pcm_f64_classify(value,&kind)!=PCM_F64_OK || kind!=PCM_F64_WORD_FINITE) {
        lsx_fail_errno(ft,SOX_EOF,"nonfinite native WAV output at frame %" PRIu64 " channel %zu",
            w->native_frames_done+i/f.stream.channels,i%f.stream.channels);
        w->native_failed=true; p.status=PCM_F64_NUMERIC; return p;
      }
      if (f.encoding==SOX_ENCODING_FLOAT && bytes==8) {
        memcpy(&word,value,sizeof(word));
      } else if (f.encoding==SOX_ENCODING_FLOAT) {
        volatile float narrowed=(float)*value;
        uint32_t b32;
        float nf=narrowed;
        memcpy(&b32,&nf,sizeof(b32));
        if ((b32 & UINT32_C(0x7f800000)) == UINT32_C(0x7f800000)) {
          lsx_fail_errno(ft,SOX_EOF,"nonfinite FLOAT32 result at frame %" PRIu64 " channel %zu",
              w->native_frames_done+i/f.stream.channels,i%f.stream.channels);
          w->native_failed=true; p.status=PCM_F64_NUMERIC; return p;
        }
        word=b32;
      } else {
        int32_t aligned;
        int64_t code;
        bool saturated;
        pcm_f64_status rc=pcm_f64_quantize_int(*value,f.container_bits,&aligned,&saturated);
        if (rc!=PCM_F64_OK) return native_failed(ft,w,rc,"native WAV quantization failed");
        if (saturated) ++saturated_in_chunk;
        code=(int64_t)aligned / (INT64_C(1)<<(32-f.container_bits));
        word=(uint32_t)(code + (bytes==1 ? 128 : 0));
      }
      native_put_word(w->native_scratch+i*bytes,word,(unsigned)bytes,f.big_endian);
    }
    {
      size_t written;
      if (lsx_dsd_memory_active() &&
          lsx_dsd_output_reserve(ft,take*align,&w->native_memory_file_bytes))
        {w->native_failed=true;p.status=PCM_F64_IO;return p;}
      written=lsx_writebuf(ft,w->native_scratch,take*align);
      size_t full=written/align;
      w->numSamples+=full;
      w->native_frames_done+=full;
      ft->olength+=(uint64_t)full*f.stream.channels;
      p.consumed_frames+=full;
      if (written!=take*align) {
        w->native_failed=true;
        lsx_fail_errno(ft,SOX_EOF,"native WAV short write at frame %" PRIu64,
            w->native_frames_done);
        p.status=PCM_F64_IO;
        return p;
      }
      /* The report's physical writer-clips counter is target saturation,
       * separate from the CLI's nominal PCM excursion count. Only a fully
       * committed block contributes to this successful-output counter. */
      ft->clips=UINT64_MAX-ft->clips<saturated_in_chunk?
          UINT64_MAX:ft->clips+saturated_in_chunk;
    }
  }
  p.status=PCM_F64_OK;
  return p;
}

/* Emit a run of genuine zero-valued audio without a size-proportional heap
 * or physical allocation. Used by the private qualification probe to drive
 * the actual wavwritehdr/stopwrite_wav through real >4 GiB file offsets.
 * The output is seekable, owned by this writer and truncated at admission;
 * holes therefore read as zero and cannot expose previous file contents. */
pcm_f64_status lsx_wav_native_sparse_zero_frames(sox_format_t *ft,
    uint64_t frames)
{
#if defined(HAVE_UNISTD_H) && !defined(_WIN32)
  priv_t *w;
  lsx_pcm_f64_wav_facts f;
  lsx_wav_native_sizes_t ns;
  uint64_t next, delta;
  off_t here;
  bool extensible, fact;
  uint16_t fmt_size;
  if (!ft || !ft->priv || ft->mode!='w' || !ft->seekable)
    return PCM_F64_UNSUPPORTED;
  w=(priv_t*)ft->priv;
  if (!w->native_writer || w->native_access!=2 || w->native_failed)
    return PCM_F64_STATE;
  if (lsx_wav_native_facts(ft,&f)!=PCM_F64_OK) return PCM_F64_UNSUPPORTED;
  if (frames>UINT64_MAX-w->native_frames_done ||
      (w->native_length_known &&
       (w->native_frames_done>w->native_frames_expected ||
        frames>w->native_frames_expected-w->native_frames_done)))
    return PCM_F64_LIMIT;
  next=w->native_frames_done+frames;
  extensible=(w->native_writer_mask_present || w->metadata.layout ||
      ((f.encoding==SOX_ENCODING_SIGN2 || f.encoding==SOX_ENCODING_UNSIGNED) &&
       (f.container_bits>16 || f.stream.channels>2))) &&
      strcmp(ft->filetype,"wavpcm");
  fmt_size=extensible ? 40 : f.encoding==SOX_ENCODING_FLOAT ? 18 : 16;
  fact=extensible || f.encoding==SOX_ENCODING_FLOAT;
  if (!lsx_wav_native_sizes(next,f.stream.channels*(f.container_bits/8),
          fmt_size,fact,f.big_endian,&ns) ||
      ns.header_bytes!=w->native_header_bytes ||
      ns.file_bytes>(sizeof(off_t)>=8 ? (uint64_t)INT64_MAX : (uint64_t)INT32_MAX))
    return PCM_F64_LIMIT;
  if (!frames) return PCM_F64_OK;
  delta=frames*f.stream.channels*(f.container_bits/8);
  here=ftello(ft->fp);
  if (here<0 || (uint64_t)here!=w->native_header_bytes +
          w->native_frames_done*f.stream.channels*(f.container_bits/8) ||
      delta>(uint64_t)INT64_MAX || fseeko(ft->fp,(off_t)delta,SEEK_CUR))
    return native_failed(ft,w,PCM_F64_IO,"native WAV sparse zero-run seek failed").status;
  ft->last_byte_was_zero=sox_true;
  w->native_frames_done=next;
  w->numSamples+=frames;
  ft->olength+=frames*f.stream.channels;
  return PCM_F64_OK;
#else
  (void)ft; (void)frames;
  return PCM_F64_UNSUPPORTED;
#endif
}

LSX_FORMAT_HANDLER(wav)
{
  static char const * const names[] = {"wav", "wavpcm", "amb", NULL};
  static unsigned const write_encodings[] = {
    SOX_ENCODING_SIGN2, 16, 24, 32, 0,
    SOX_ENCODING_UNSIGNED, 8, 0,
    SOX_ENCODING_ULAW, 8, 0,
    SOX_ENCODING_ALAW, 8, 0,
    SOX_ENCODING_GSM, 0,
    SOX_ENCODING_MS_ADPCM, 4, 0,
    SOX_ENCODING_IMA_ADPCM, 4, 0,
    SOX_ENCODING_FLOAT, 32, 64, 0,
    0};
  static sox_format_handler_t const handler = {SOX_LIB_VERSION_CODE,
    "Microsoft audio format", names, SOX_FILE_LIT_END,
    startread_wav, read_samples_wav, stopread_wav,
    startwrite_wav, write_samples_wav, stopwrite_wav,
    seek_wav, write_encodings, NULL, sizeof(priv_t)
  };
  return &handler;
}
