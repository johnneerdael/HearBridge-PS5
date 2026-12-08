/* aptX Adaptive (Qualcomm vendor 0x00D7, codec 0x00AD) for classic A2DP.
 *
 * The encoder is the MIT `aptx-adaptive` crate, ported to no_std Rust and
 * built as a PS5 staticlib in src/third_party/aptx_adaptive. This file keeps
 * the A2DP capability element and the RTP framing in C, matching the
 * `aptx-native` / PipeWire reference:
 *
 *   RTP 12-byte header (V=2 PT=96, seq, timestamp, SSRC)
 *   codec packet, 16-bit words byte-swapped (done by the Rust Stream)
 *
 * No media payload header. The RTP timestamp low 16 bits are samples per
 * channel in this packet; the SSRC is 0xA3 for HQ and 0xA1 for LL.
 */
#ifndef HEARBRIDGE_APTX_ADAPTIVE_H
#define HEARBRIDGE_APTX_ADAPTIVE_H

#include <stdint.h>

#define HB_APTX_ADAPTIVE_VENDOR_ID 0x000000D7U
#define HB_APTX_ADAPTIVE_CODEC_ID  0x00ADU

/* 2 bytes media/codec type + 40-byte vendor payload. */
#define HB_APTX_ADAPTIVE_IE_LEN 44
#define HB_APTX_ADAPTIVE_PAYLOAD_LEN 40
#define HB_APTX_ADAPTIVE_RTP_HEADER 12

/* Vendor payload offsets. */
#define HB_APTX_ADAPTIVE_VENDOR 0
#define HB_APTX_ADAPTIVE_RATES 6
#define HB_APTX_ADAPTIVE_CHANNELS 7
#define HB_APTX_ADAPTIVE_EXT_VERSION 15
#define HB_APTX_ADAPTIVE_FEATURES 16
#define HB_APTX_ADAPTIVE_APTX_DATA 8
#define HB_APTX_ADAPTIVE_R2_DATA_END 26
#define HB_APTX_ADAPTIVE_BITS_PER_SAMPLE 26

#define HB_APTX_ADAPTIVE_RATE_44100 0x08
#define HB_APTX_ADAPTIVE_RATE_48000 0x10
#define HB_APTX_ADAPTIVE_RATE_96000 0x20
#define HB_APTX_ADAPTIVE_RATE_44100_ALT 0x40
#define HB_APTX_ADAPTIVE_SOURCE_TYPE_HOST 0x02

#define HB_APTX_ADAPTIVE_CH_STEREO 0x02
#define HB_APTX_ADAPTIVE_CH_JOINT 0x08

#define HB_APTX_ADAPTIVE_PROFILE_HQ 0
#define HB_APTX_ADAPTIVE_PROFILE_LL 1
#define HB_APTX_ADAPTIVE_LEVEL_R1 0
#define HB_APTX_ADAPTIVE_LEVEL_R2 1

typedef struct {
    int present;
    uint8_t cfg[HB_APTX_ADAPTIVE_IE_LEN]; /* full Media Codec element */
    int sample_rate;
    int level;   /* R1 or R2 */
    int profile; /* HQ */
} hb_aptx_adaptive_caps;

typedef struct {
    uint8_t cfg[HB_APTX_ADAPTIVE_IE_LEN];
    int sample_rate;
    int level;
    int profile;
} aptx_adaptive_config;

int hb_aptx_adaptive_parse_caps(const uint8_t *caps, int len,
                                hb_aptx_adaptive_caps *out);
int hb_aptx_adaptive_pick(const hb_aptx_adaptive_caps *caps,
                          aptx_adaptive_config *out, const char **why);
int hb_aptx_adaptive_build_ie(uint8_t out[HB_APTX_ADAPTIVE_IE_LEN],
                              const aptx_adaptive_config *cfg);
int hb_aptx_adaptive_is_codec(int codec);

/* C ABI implemented by the no_std Rust staticlib. */
typedef struct {
    uint32_t packet_bytes;
    uint32_t period_ms;
    uint32_t samples_per_channel;
    uint32_t bitrate;
    uint32_t config;
    uint32_t profile;
    uint32_t level;
    uint32_t sample_rate;
} hb_aptx_adaptive_info;

void *hb_aptx_adaptive_new(uint32_t profile, uint32_t level, uint32_t rate,
                           uint32_t mtu);
void hb_aptx_adaptive_free(void *handle);
int hb_aptx_adaptive_info_get(const void *handle, hb_aptx_adaptive_info *info);
int hb_aptx_adaptive_encode_s16(void *handle, const int16_t *pcm,
                                uint32_t frames, uint8_t *out,
                                uint32_t out_cap, uint32_t *consumed);
void hb_aptx_adaptive_set_bitrate(void *handle, uint32_t bps);
int hb_aptx_adaptive_request_level(void *handle, uint32_t level);

/* Feed one capture block and drain every complete packet before returning.
 * info describes the emitted packet, before any pending quality change.
 * emit must not re-enter or destroy the encoder. Returns 1 on success, 0 on
 * invalid arguments or an encode error. Transport failures belong to emit. */
typedef void (*hb_aptx_adaptive_emit)(void *ctx, const uint8_t *packet,
                                     int bytes,
                                     const hb_aptx_adaptive_info *info);
/* Zero-initialize once for each new encoder. One ms at 48 kHz divides all
 * supported HQ/LL periods; capture boundaries must not alter packet timing. */
typedef struct {
    int16_t pcm[48 * 2];
    unsigned frames;
} hb_aptx_adaptive_capture;
int hb_aptx_adaptive_feed_s16(void *handle, hb_aptx_adaptive_capture *capture,
                              const int16_t *pcm, int frames,
                              uint8_t *out, uint32_t out_cap,
                              hb_aptx_adaptive_emit emit, void *ctx);

#endif
