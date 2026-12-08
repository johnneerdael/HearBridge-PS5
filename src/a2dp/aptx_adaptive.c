/* aptX Adaptive A2DP capability bytes and RTP packet framing. See
 * aptx_adaptive.h and docs/PROTOCOL-EXPANSION.md. */
#include "aptx_adaptive.h"
#include "hsprefs.h"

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

int hb_aptx_adaptive_parse_caps(const uint8_t *caps, int len,
                                hb_aptx_adaptive_caps *out)
{
    int i = 0;

    if (out) memset(out, 0, sizeof *out);
    if (!caps || len <= 0 || !out) return 0;

    while (i + 1 < len) {
        unsigned char cat = caps[i];
        unsigned char clen = caps[i + 1];
        if (i + 2 + clen > len) break;
        if (cat == 0x07 && clen >= 2 + HB_APTX_ADAPTIVE_PAYLOAD_LEN) {
            unsigned media = (unsigned)((caps[i + 2] >> 4) & 0x0F);
            unsigned codec_type = caps[i + 3];
            if (media == 0 && codec_type == 0xFF &&
                le32(caps + i + 4) == HB_APTX_ADAPTIVE_VENDOR_ID &&
                le16(caps + i + 8) == HB_APTX_ADAPTIVE_CODEC_ID) {
                unsigned vendor_len = clen - 2;
                if (vendor_len > HB_APTX_ADAPTIVE_PAYLOAD_LEN)
                    vendor_len = HB_APTX_ADAPTIVE_PAYLOAD_LEN;
                memset(out->cfg, 0, sizeof out->cfg);
                out->cfg[0] = 0x07;
                out->cfg[1] = 42;                 /* 2 + 40 */
                out->cfg[2] = caps[i + 2];
                out->cfg[3] = caps[i + 3];
                memcpy(out->cfg + 4, caps + i + 4, vendor_len);
                out->present = 1;
                out->sample_rate = 48000;
                out->profile = HB_APTX_ADAPTIVE_PROFILE_HQ;
                out->level = out->cfg[4 + HB_APTX_ADAPTIVE_EXT_VERSION] == 1
                                 ? HB_APTX_ADAPTIVE_LEVEL_R2
                                 : HB_APTX_ADAPTIVE_LEVEL_R1;
                return 1;
            }
        }
        i += 2 + clen;
    }
    return 0;
}

int hb_aptx_adaptive_pick(const hb_aptx_adaptive_caps *caps,
                          aptx_adaptive_config *out, const char **why)
{
    unsigned rate, channels;

    if (why) *why = NULL;
    if (!caps || !out) return 0;
    if (!caps->present) {
        if (why) *why = "the headset does not advertise aptX Adaptive";
        return 0;
    }
    rate = caps->cfg[4 + HB_APTX_ADAPTIVE_RATES] & 0xF8;
    channels = caps->cfg[4 + HB_APTX_ADAPTIVE_CHANNELS] & 0x3F;
    if (!(rate & HB_APTX_ADAPTIVE_RATE_48000)) {
        if (why) *why = (rate & (HB_APTX_ADAPTIVE_RATE_44100 |
                                 HB_APTX_ADAPTIVE_RATE_44100_ALT))
            ? "the headset takes 44.1 kHz aptX Adaptive but not 48 kHz (no resampler)"
            : "the headset takes no 48 kHz aptX Adaptive";
        return 0;
    }
    if (!(channels & (HB_APTX_ADAPTIVE_CH_STEREO | HB_APTX_ADAPTIVE_CH_JOINT))) {
        if (why) *why = "the headset takes no stereo aptX Adaptive";
        return 0;
    }

    memcpy(out->cfg, caps->cfg, sizeof out->cfg);
    out->level = caps->level;
    out->cfg[4 + HB_APTX_ADAPTIVE_RATES] =
        HB_APTX_ADAPTIVE_RATE_48000 | HB_APTX_ADAPTIVE_SOURCE_TYPE_HOST;
    out->cfg[4 + HB_APTX_ADAPTIVE_CHANNELS] =
        (channels & HB_APTX_ADAPTIVE_CH_STEREO)
            ? HB_APTX_ADAPTIVE_CH_STEREO
            : HB_APTX_ADAPTIVE_CH_JOINT;
    out->sample_rate = 48000;
    out->profile = HB_APTX_ADAPTIVE_PROFILE_HQ;

    if (out->level == HB_APTX_ADAPTIVE_LEVEL_R2) {
        /* Same source-features block a working Snapdragon source sends. */
        static const uint8_t r2[18] = {
            0x50, 0x64, 0x64, 0x64, 0xff, 0xff, 0x00, 0x01,
            0x92, 0x00, 0x00, 0x0f, 0x02, 0x03, 0x03, 0x03,
            0x00, 0xaa
        };
        memcpy(out->cfg + 4 + HB_APTX_ADAPTIVE_APTX_DATA, r2, sizeof r2);
        out->cfg[4 + HB_APTX_ADAPTIVE_BITS_PER_SAMPLE] = 0x02;
        memset(out->cfg + 4 + HB_APTX_ADAPTIVE_BITS_PER_SAMPLE + 1, 0,
               HB_APTX_ADAPTIVE_PAYLOAD_LEN -
                   HB_APTX_ADAPTIVE_BITS_PER_SAMPLE - 1);
    } else {
        /* R1 echoes the sink's latency bytes, but zero HQ gets 200 ms and
         * LL0 is at least 80 ms. */
        static const uint8_t defaults[4] = { 0x50, 0x64, 0x64, 0x64 };
        int i;
        for (i = 0; i < 4; i++) {
            uint8_t *p = out->cfg + 4 + HB_APTX_ADAPTIVE_APTX_DATA + i;
            if (*p == 0) *p = defaults[i];
        }
        if (out->cfg[4 + HB_APTX_ADAPTIVE_APTX_DATA] < 0x50)
            out->cfg[4 + HB_APTX_ADAPTIVE_APTX_DATA] = 0x50;
        memset(out->cfg + 4 + HB_APTX_ADAPTIVE_R2_DATA_END, 0,
               HB_APTX_ADAPTIVE_PAYLOAD_LEN - HB_APTX_ADAPTIVE_R2_DATA_END);
    }
    return 1;
}

int hb_aptx_adaptive_build_ie(uint8_t out[HB_APTX_ADAPTIVE_IE_LEN],
                              const aptx_adaptive_config *cfg)
{
    if (!out || !cfg) return 0;
    memcpy(out, cfg->cfg, HB_APTX_ADAPTIVE_IE_LEN);
    return HB_APTX_ADAPTIVE_IE_LEN;
}

int hb_aptx_adaptive_is_codec(int codec)
{
    return codec == HB_CODEC_APTX_ADAPTIVE ||
           codec == HB_CODEC_APTX_ADAPTIVE_LL;
}
