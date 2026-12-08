/* LC3plus (Fraunhofer) over classic A2DP: capability bytes, negotiation and
 * the encoder wrapper. The codec itself is Google's Apache-2.0 liblc3 in
 * src/third_party/liblc3.
 *
 * LC3plus is a vendor codec on A2DP (company 0x08A9, codec 0x0001), not the
 * LE Audio LC3 profile. BlueALSA's `a2dp-lc3plus.c` is the reference for the
 * information element and RTP payload header.
 *
 * Media Codec element (14 octets):
 *   [0]     0x07                 Media Codec
 *   [1]     12                   length of the bytes that follow
 *   [2]     0x00                 audio (AVDTP media type 0)
 *   [3]     0xFF                 non-A2DP / vendor
 *   [4..7]  0xA9 0x08 0x00 0x00  Fraunhofer IIS, little endian
 *   [8..9]  0x01 0x00            LC3plus, little endian
 *   [10]    frame duration      1 = 2.5 ms, 2 = 5 ms, 4 = 10 ms
 *   [11]    channel mode        0x40 stereo, 0x80 mono
 *   [12..13] sampling frequency 0x01 0x00 = 48 kHz (big endian)
 *
 * RTP payload header (1 octet, after the 12-byte RTP header):
 *   bits 3:0 frame count, bits 5:7 fragmentation flags. We never fragment:
 *   each packet holds whole stereo LC3plus frames and stays under 20 ms.
 *
 * The RTP timestamp clock is 96 kHz, matching BlueALSA and the LC3plus
 * A2DP profile, even when the PCM rate is 48 kHz.
 */
#ifndef HEARBRIDGE_LC3PLUS_H
#define HEARBRIDGE_LC3PLUS_H

#include <stdint.h>

#define HB_LC3PLUS_VENDOR_ID 0x000008A9U   /* Fraunhofer IIS */
#define HB_LC3PLUS_CODEC_ID  0x0001U

/* Full Media Codec element, service category included. */
#define HB_LC3PLUS_IE_LEN 14

/* Frame-duration bits in octet 10. */
#define HB_LC3PLUS_FRAME_2P5 0x01
#define HB_LC3PLUS_FRAME_5   0x02
#define HB_LC3PLUS_FRAME_10  0x04

/* Channel-mode bits in octet 11. */
#define HB_LC3PLUS_CH_MONO   0x80
#define HB_LC3PLUS_CH_STEREO 0x40

/* Sampling-frequency bits in octets 12-13 (big endian). */
#define HB_LC3PLUS_RATE_48000 0x0100
#define HB_LC3PLUS_RATE_96000 0x0080

#define HB_LC3PLUS_RTP_CLOCK 96000

/* The sink's advertised options. */
typedef struct {
    int present;
    uint8_t cfg[HB_LC3PLUS_IE_LEN]; /* raw Media Codec element */
    int frame_duration;             /* HB_LC3PLUS_FRAME_* mask */
    int channel_mode;               /* HB_LC3PLUS_CH_* mask */
    unsigned sampling_freq;         /* HB_LC3PLUS_RATE_* mask */
} hb_lc3plus_caps;

/* The configuration we send in SetConfiguration. */
typedef struct {
    uint8_t cfg[HB_LC3PLUS_IE_LEN]; /* full Media Codec element */
    int frame_us;                   /* 2500, 5000 or 10000 */
    int sample_rate;                /* 48000 */
} lc3plus_config;

/* Find and decode the LC3plus element in a service capability list.
 * Returns 1 when found, 0 otherwise. Pure. */
int hb_lc3plus_parse_caps(const uint8_t *caps, int len, hb_lc3plus_caps *out);

/* Choose 48 kHz stereo and the longest advertised frame duration (10, 5,
 * then 2.5 ms). Returns 1 and fills `out`, or 0 and sets *why. Pure. */
int hb_lc3plus_pick(const hb_lc3plus_caps *caps, lc3plus_config *out,
                    const char **why);

/* Copy the full Media Codec element for SET_CONFIGURATION. */
int hb_lc3plus_build_ie(uint8_t out[HB_LC3PLUS_IE_LEN],
                        const lc3plus_config *cfg);

/* Encoded-frame packetizer. */
typedef struct lc3plus_enc lc3plus_enc;

/* `media_payload_max` is the room for LC3plus frames in one media packet:
 * the peer media MTU minus the 12-byte RTP and 1-byte LC3plus headers. */
lc3plus_enc *lc3plus_enc_open(const lc3plus_config *cfg, int media_payload_max);
void lc3plus_enc_close(lc3plus_enc *e);

/* Feed interleaved s16 stereo. Consumes up to *consumed frames (which may
 * be less than `frames` when a whole packet is ready). When a complete media
 * payload is ready, writes it to `out` and sets *len / *frames_out.
 * Returns 1 = payload written, 0 = consumed but no payload yet, -1 = error. */
int lc3plus_enc_feed(lc3plus_enc *e, const int16_t *pcm, int frames,
                     int *consumed, uint8_t *out, int out_max, int *len,
                     int *frames_out);

/* Samples per channel in one frame (480 / 240 / 120 at 48 kHz). */
int lc3plus_enc_block(const lc3plus_enc *e);
/* Encoded bytes for one stereo frame (both channels). */
int lc3plus_enc_block_bytes(const lc3plus_enc *e);
/* Total coded bitrate, both channels, kbps. */
int lc3plus_enc_kbps(const lc3plus_enc *e);
/* Frame duration in microseconds. */
int lc3plus_enc_frame_us(const lc3plus_enc *e);

#endif
