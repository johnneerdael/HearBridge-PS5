/* CSR FastStream A2DP wire helpers and SBC wrapper. See faststream.h and
 * BlueALSA's src/a2dp-faststream.c / BlueCaster's sbc/faststream.rs. */
#include "faststream.h"

#include "sbc.h"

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

int hb_faststream_parse_caps(const uint8_t *caps, int len,
                             hb_faststream_caps *out)
{
    int i = 0;

    if (out) memset(out, 0, sizeof *out);
    if (!caps || len <= 0 || !out) return 0;

    while (i + 1 < len) {
        unsigned char cat = caps[i];
        unsigned char clen = caps[i + 1];
        if (i + 2 + clen > len) break;
        if (cat == 0x07 && clen >= 10) {
            unsigned media = (unsigned)((caps[i + 2] >> 4) & 0x0F);
            unsigned codec_type = caps[i + 3];
            if (media == 0 && codec_type == 0xFF &&
                le32(caps + i + 4) == HB_FASTSTREAM_VENDOR_ID &&
                le16(caps + i + 8) == HB_FASTSTREAM_CODEC_ID) {
                memcpy(out->cfg, caps + i, HB_FASTSTREAM_IE_LEN);
                out->present = 1;
                out->direction = caps[i + 10];
                out->music_rate = caps[i + 11] & 0x0F;
                out->voice_rate = (caps[i + 11] >> 4) & 0x0F;
                return 1;
            }
        }
        i += 2 + clen;
    }
    return 0;
}

int hb_faststream_pick(const hb_faststream_caps *caps, faststream_config *out,
                       const char **why)
{
    if (why) *why = NULL;
    if (!caps || !out) return 0;
    if (!caps->present) {
        if (why) *why = "the headset does not advertise FastStream";
        return 0;
    }
    if (!(caps->direction & HB_FASTSTREAM_DIR_MUSIC)) {
        if (why) *why = "the headset advertises the FastStream voice direction only";
        return 0;
    }
    if (!(caps->music_rate & HB_FASTSTREAM_RATE_48000)) {
        if (why) *why = (caps->music_rate & HB_FASTSTREAM_RATE_44100)
            ? "the headset takes 44.1 kHz FastStream but not 48 kHz (no resampler)"
            : "the headset takes no 48 kHz FastStream";
        return 0;
    }

    memset(out, 0, sizeof *out);
    out->cfg[0] = 0x07;
    out->cfg[1] = 10;                         /* bytes after the length */
    out->cfg[2] = 0x00;                       /* audio */
    out->cfg[3] = 0xFF;                       /* non-A2DP / vendor */
    out->cfg[4] = HB_FASTSTREAM_VENDOR_ID & 0xFF;
    out->cfg[5] = (HB_FASTSTREAM_VENDOR_ID >> 8) & 0xFF;
    out->cfg[6] = (HB_FASTSTREAM_VENDOR_ID >> 16) & 0xFF;
    out->cfg[7] = (HB_FASTSTREAM_VENDOR_ID >> 24) & 0xFF;
    out->cfg[8] = HB_FASTSTREAM_CODEC_ID & 0xFF;
    out->cfg[9] = (HB_FASTSTREAM_CODEC_ID >> 8) & 0xFF;
    out->cfg[10] = HB_FASTSTREAM_DIR_MUSIC;   /* no voice backchannel */
    out->cfg[11] = HB_FASTSTREAM_RATE_48000;  /* music 48 kHz, no voice */
    out->sample_rate = 48000;
    return 1;
}

int hb_faststream_build_ie(uint8_t out[HB_FASTSTREAM_IE_LEN],
                           const faststream_config *cfg)
{
    if (!out || !cfg) return 0;
    memcpy(out, cfg->cfg, HB_FASTSTREAM_IE_LEN);
    return HB_FASTSTREAM_IE_LEN;
}

struct faststream_enc {
    sbc_encoder *sbc;
    int frame_bytes;             /* 71 */
    uint8_t packet[HB_FASTSTREAM_PACKET_BYTES];
    int frames;
};

faststream_enc *faststream_enc_open(void)
{
    sbc_config sc;
    faststream_enc *e;

    e = (faststream_enc *)calloc(1, sizeof *e);
    if (!e) return NULL;

    memset(&sc, 0, sizeof sc);
    sc.sample_rate = 48000;
    sc.channels = 2;
    sc.bitpool = HB_FASTSTREAM_BITPOOL;
    sc.blocks = 16;
    sc.subbands = 8;
    sc.allocation = 0;           /* loudness */
    sc.joint_stereo = 1;
    e->sbc = sbc_encoder_open(&sc);
    if (!e->sbc) {
        free(e);
        return NULL;
    }
    e->frame_bytes = (int)sbc_encoder_frame_bytes(e->sbc);
    if (e->frame_bytes <= 0 || e->frame_bytes > HB_FASTSTREAM_FRAME_BYTES ||
        sbc_encoder_frame_samples(e->sbc) != HB_FASTSTREAM_BLOCK) {
        sbc_encoder_close(e->sbc);
        free(e);
        return NULL;
    }
    return e;
}

void faststream_enc_close(faststream_enc *e)
{
    if (!e) return;
    sbc_encoder_close(e->sbc);
    free(e);
}

int faststream_enc_block(const faststream_enc *e)
{
    return e ? HB_FASTSTREAM_BLOCK : 0;
}

int faststream_enc_frame_bytes(const faststream_enc *e)
{
    return e ? HB_FASTSTREAM_FRAME_BYTES : 0;
}

int faststream_enc_kbps(const faststream_enc *e)
{
    (void)e;
    return 216;                  /* 8 * 72 * 48000 / 128 / 1000 */
}

int faststream_enc_feed(faststream_enc *e, const int16_t *pcm, int frames,
                        int *consumed, uint8_t *out, int out_max, int *len,
                        int *frames_out)
{
    uint8_t raw[3 * 80];
    int room, n, raw_n, nf, i;

    *consumed = 0;
    *len = 0;
    *frames_out = 0;
    if (!e || !pcm || !out || !len || !frames_out || frames < 0) return -1;
    if (frames == 0) return 0;

    /* Encode at most the frames we can add to the current packet. */
    room = (HB_FASTSTREAM_FRAMES_PER_PACKET - e->frames) * HB_FASTSTREAM_BLOCK;
    n = frames < room ? frames : room;
    if (n <= 0) return 0;
    raw_n = sbc_encoder_encode(e->sbc, pcm, n, raw, (int)sizeof raw);
    if (raw_n < 0) return -1;
    *consumed = n;
    if (raw_n == 0) return 0;
    if (raw_n % e->frame_bytes != 0) return -1;

    nf = raw_n / e->frame_bytes;
    for (i = 0; i < nf && e->frames < HB_FASTSTREAM_FRAMES_PER_PACKET; i++) {
        uint8_t *dst = e->packet + e->frames * HB_FASTSTREAM_FRAME_BYTES;
        memset(dst, 0, HB_FASTSTREAM_FRAME_BYTES);
        memcpy(dst, raw + i * e->frame_bytes, (size_t)e->frame_bytes);
        e->frames++;
    }

    if (e->frames == HB_FASTSTREAM_FRAMES_PER_PACKET) {
        if ((int)sizeof e->packet > out_max) return -1;
        memcpy(out, e->packet, sizeof e->packet);
        *len = (int)sizeof e->packet;
        *frames_out = e->frames;
        e->frames = 0;
        return 1;
    }
    return 0;
}
