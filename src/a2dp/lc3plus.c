/* LC3plus A2DP wire helpers and liblc3 encoder wrapper. See lc3plus.h and
 * BlueALSA's src/a2dp-lc3plus.c for the reference format. */
#include "lc3plus.h"

#include "lc3.h"

#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static unsigned le16(const uint8_t *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

int hb_lc3plus_parse_caps(const uint8_t *caps, int len, hb_lc3plus_caps *out)
{
    int i = 0;

    if (out) memset(out, 0, sizeof *out);
    if (!caps || len <= 0 || !out) return 0;

    while (i + 1 < len) {
        unsigned char cat = caps[i];
        unsigned char clen = caps[i + 1];
        if (i + 2 + clen > len) break;
        if (cat == 0x07 && clen >= 12) {
            unsigned media = (unsigned)((caps[i + 2] >> 4) & 0x0F);
            unsigned codec_type = caps[i + 3];
            if (media == 0 && codec_type == 0xFF &&
                le32(caps + i + 4) == HB_LC3PLUS_VENDOR_ID &&
                le16(caps + i + 8) == HB_LC3PLUS_CODEC_ID) {
                memcpy(out->cfg, caps + i, HB_LC3PLUS_IE_LEN);
                out->present = 1;
                out->frame_duration = caps[i + 10] & 0x0F;
                out->channel_mode = caps[i + 11];
                out->sampling_freq = ((unsigned)caps[i + 12] << 8) |
                                     caps[i + 13];
                return 1;
            }
        }
        i += 2 + clen;
    }
    return 0;
}

int hb_lc3plus_build_ie(uint8_t out[HB_LC3PLUS_IE_LEN],
                        const lc3plus_config *cfg)
{
    if (!out || !cfg) return 0;
    memcpy(out, cfg->cfg, HB_LC3PLUS_IE_LEN);
    return HB_LC3PLUS_IE_LEN;
}

int hb_lc3plus_pick(const hb_lc3plus_caps *caps, lc3plus_config *out,
                    const char **why)
{
    int frame, frame_us;

    if (why) *why = NULL;
    if (!caps || !out) return 0;
    if (!caps->present) {
        if (why) *why = "the headset does not advertise LC3plus";
        return 0;
    }
    if (!(caps->sampling_freq & HB_LC3PLUS_RATE_48000)) {
        if (why) *why = (caps->sampling_freq & HB_LC3PLUS_RATE_96000)
            ? "the headset takes 96 kHz LC3plus but not 48 kHz (no resampler)"
            : "the headset takes no 48 kHz LC3plus";
        return 0;
    }
    if (!(caps->channel_mode & HB_LC3PLUS_CH_STEREO)) {
        if (why) *why = "the headset takes mono LC3plus only (no downmix)";
        return 0;
    }

    /* BlueALSA's order: prefer the longest frame, then the next. 10 ms is
     * the plain LC3 bitstream; 5/2.5 ms use the LC3plus extensions. */
    if (caps->frame_duration & HB_LC3PLUS_FRAME_10) {
        frame = HB_LC3PLUS_FRAME_10;
        frame_us = 10000;
    } else if (caps->frame_duration & HB_LC3PLUS_FRAME_5) {
        frame = HB_LC3PLUS_FRAME_5;
        frame_us = 5000;
    } else if (caps->frame_duration & HB_LC3PLUS_FRAME_2P5) {
        frame = HB_LC3PLUS_FRAME_2P5;
        frame_us = 2500;
    } else {
        if (why) *why = "the headset advertises no usable LC3plus frame duration";
        return 0;
    }

    memset(out, 0, sizeof *out);
    out->cfg[0] = 0x07;
    out->cfg[1] = 12;                         /* bytes after the length */
    out->cfg[2] = 0x00;                       /* audio */
    out->cfg[3] = 0xFF;                       /* non-A2DP / vendor */
    out->cfg[4] = HB_LC3PLUS_VENDOR_ID & 0xFF;
    out->cfg[5] = (HB_LC3PLUS_VENDOR_ID >> 8) & 0xFF;
    out->cfg[6] = (HB_LC3PLUS_VENDOR_ID >> 16) & 0xFF;
    out->cfg[7] = (HB_LC3PLUS_VENDOR_ID >> 24) & 0xFF;
    out->cfg[8] = HB_LC3PLUS_CODEC_ID & 0xFF;
    out->cfg[9] = (HB_LC3PLUS_CODEC_ID >> 8) & 0xFF;
    out->cfg[10] = (uint8_t)frame;
    out->cfg[11] = HB_LC3PLUS_CH_STEREO;
    out->cfg[12] = (uint8_t)(HB_LC3PLUS_RATE_48000 >> 8);
    out->cfg[13] = (uint8_t)HB_LC3PLUS_RATE_48000;
    out->frame_us = frame_us;
    out->sample_rate = 48000;
    return 1;
}

struct lc3plus_enc {
    lc3_encoder_t enc[2];
    void *mem[2];
    int frame_us;
    int frame_samples;
    int frame_bytes;        /* per channel */
    int block_bytes;        /* both channels */
    int per_ch_bitrate;
    int media_max;
    int16_t carry[480 * 2];
    int carry_n;
    uint8_t payload[2048];
    int payload_len;
    int frames;
};

lc3plus_enc *lc3plus_enc_open(const lc3plus_config *cfg, int media_payload_max)
{
    lc3plus_enc *e;
    unsigned size;
    int ch;

    if (!cfg || cfg->sample_rate != 48000 || media_payload_max <= 0)
        return NULL;
    if (cfg->frame_us != 2500 && cfg->frame_us != 5000 &&
        cfg->frame_us != 10000)
        return NULL;

    e = (lc3plus_enc *)calloc(1, sizeof *e);
    if (!e) return NULL;
    e->frame_us = cfg->frame_us;
    e->frame_samples = lc3_frame_samples(e->frame_us, 48000);
    if (e->frame_samples <= 0 || e->frame_samples > 480) goto fail;

    /* 320 kbps total is the top of Bluetooth LC3 and fits one 10 ms frame
     * in a normal 679-byte A2DP media MTU. Drop the per-channel bitrate if
     * the peer's MTU is unusually small, but never below LC3's 64 kbps. */
    e->per_ch_bitrate = 160000;
    e->frame_bytes = lc3_frame_bytes(e->frame_us, e->per_ch_bitrate);
    while (e->frame_bytes > 0 && 2 * e->frame_bytes > media_payload_max &&
           e->per_ch_bitrate > 64000) {
        e->per_ch_bitrate -= 16000;
        e->frame_bytes = lc3_frame_bytes(e->frame_us, e->per_ch_bitrate);
    }
    e->block_bytes = 2 * e->frame_bytes;
    if (e->frame_bytes < LC3_MIN_FRAME_BYTES ||
        e->block_bytes > media_payload_max ||
        e->block_bytes > (int)sizeof e->payload)
        goto fail;
    e->media_max = media_payload_max;

    size = lc3_encoder_size(e->frame_us, 48000);
    if (!size) goto fail;
    for (ch = 0; ch < 2; ch++) {
        e->mem[ch] = malloc(size);
        if (!e->mem[ch]) goto fail;
        e->enc[ch] = lc3_setup_encoder(e->frame_us, 48000, 0, e->mem[ch]);
        if (!e->enc[ch]) goto fail;
    }
    return e;

fail:
    lc3plus_enc_close(e);
    return NULL;
}

void lc3plus_enc_close(lc3plus_enc *e)
{
    int ch;
    if (!e) return;
    for (ch = 0; ch < 2; ch++) {
        e->enc[ch] = NULL;
        free(e->mem[ch]);
        e->mem[ch] = NULL;
    }
    free(e);
}

int lc3plus_enc_block(const lc3plus_enc *e)
{
    return e ? e->frame_samples : 0;
}

int lc3plus_enc_block_bytes(const lc3plus_enc *e)
{
    return e ? e->block_bytes : 0;
}

int lc3plus_enc_kbps(const lc3plus_enc *e)
{
    return e ? e->per_ch_bitrate * 2 / 1000 : 0;
}

int lc3plus_enc_frame_us(const lc3plus_enc *e)
{
    return e ? e->frame_us : 0;
}

int lc3plus_enc_feed(lc3plus_enc *e, const int16_t *pcm, int frames,
                     int *consumed, uint8_t *out, int out_max, int *len,
                     int *frames_out)
{
    int took = 0;

    *consumed = 0;
    *len = 0;
    *frames_out = 0;
    if (!e || !pcm || !out || !len || !frames_out || frames < 0) return -1;
    if (frames == 0) return 0;

    /* A previous packet was held back only because a whole frame did not
     * fit. Hand it out before consuming new PCM. */
    if (e->frames && e->payload_len + e->block_bytes > e->media_max) {
        if (e->payload_len > out_max) return -1;
        memcpy(out, e->payload, (size_t)e->payload_len);
        *len = e->payload_len;
        *frames_out = e->frames;
        e->payload_len = 0;
        e->frames = 0;
        return 1;
    }

    while (took < frames && e->carry_n < e->frame_samples) {
        int n = frames - took;
        int room = e->frame_samples - e->carry_n;
        if (n > room) n = room;
        memcpy(e->carry + e->carry_n * 2, pcm + took * 2,
               (size_t)n * 2 * sizeof(int16_t));
        e->carry_n += n;
        took += n;
    }

    if (e->carry_n == e->frame_samples) {
        int ch;
        for (ch = 0; ch < 2; ch++) {
            if (lc3_encode(e->enc[ch], LC3_PCM_FORMAT_S16,
                           e->carry + ch, 2, e->frame_bytes,
                           e->payload + e->payload_len +
                               ch * e->frame_bytes) != 0)
                return -1;
        }
        e->carry_n = 0;
        e->payload_len += e->block_bytes;
        e->frames++;

        /* Whole frames only; at most 15 per packet and 20 ms of audio. */
        if (e->payload_len + e->block_bytes > e->media_max ||
            e->frames >= 15 ||
            (e->frames + 1) * e->frame_us > 20000) {
            if (e->payload_len > out_max) return -1;
            memcpy(out, e->payload, (size_t)e->payload_len);
            *len = e->payload_len;
            *frames_out = e->frames;
            e->payload_len = 0;
            e->frames = 0;
            *consumed = took;
            return 1;
        }
    }

    *consumed = took;
    return 0;
}
