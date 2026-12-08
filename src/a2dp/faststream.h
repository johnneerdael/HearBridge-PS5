/* CSR FastStream (vendor 0x0000000A, codec 0x0001), music direction.
 * FastStream is SBC with a fixed setup: 48 kHz, joint stereo, 16 blocks,
 * 8 subbands, loudness allocation, bitpool 29. Each 71-byte SBC frame is
 * padded to 72 bytes; three frames go in one media packet with no RTP or
 * media payload header. The 16 kHz voice backchannel is not implemented.
 *
 * Media Codec element (12 octets):
 *   [0]     0x07                 Media Codec
 *   [1]     10                   bytes after the length
 *   [2]     0x00                 audio
 *   [3]     0xFF                 non-A2DP / vendor
 *   [4..7]  0x0A 0x00 0x00 0x00  Qualcomm/CSR, little endian
 *   [8..9]  0x01 0x00            FastStream, little endian
 *   [10]    direction           0x01 music, 0x02 voice
 *   [11]    rates               low nibble music (0x01 = 48k, 0x02 = 44.1k)
 *                               high nibble voice (0x02 = 16k)
 */
#ifndef HEARBRIDGE_FASTSTREAM_H
#define HEARBRIDGE_FASTSTREAM_H

#include <stdint.h>

#define HB_FASTSTREAM_VENDOR_ID 0x0000000AU
#define HB_FASTSTREAM_CODEC_ID  0x0001U
#define HB_FASTSTREAM_IE_LEN    12

#define HB_FASTSTREAM_DIR_MUSIC 0x01
#define HB_FASTSTREAM_DIR_VOICE 0x02
#define HB_FASTSTREAM_RATE_44100 0x02
#define HB_FASTSTREAM_RATE_48000 0x01
#define HB_FASTSTREAM_VOICE_16000 0x02

#define HB_FASTSTREAM_BITPOOL 29
#define HB_FASTSTREAM_BLOCK 128       /* PCM frames per SBC frame */
#define HB_FASTSTREAM_FRAME_BYTES 72  /* padded SBC frame */
#define HB_FASTSTREAM_FRAMES_PER_PACKET 3
#define HB_FASTSTREAM_PACKET_BYTES \
    (HB_FASTSTREAM_FRAME_BYTES * HB_FASTSTREAM_FRAMES_PER_PACKET)

typedef struct {
    int present;
    uint8_t cfg[HB_FASTSTREAM_IE_LEN];
    int direction;
    int music_rate;             /* HB_FASTSTREAM_RATE_* mask, low nibble */
    int voice_rate;             /* HB_FASTSTREAM_VOICE_* mask, high nibble */
} hb_faststream_caps;

typedef struct {
    uint8_t cfg[HB_FASTSTREAM_IE_LEN];
    int sample_rate;            /* 48000 */
} faststream_config;

/* Parse all service capabilities. Returns 1 when FastStream is present. */
int hb_faststream_parse_caps(const uint8_t *caps, int len,
                             hb_faststream_caps *out);

/* Choose the music direction at 48 kHz. Returns 1 or 0 with *why. */
int hb_faststream_pick(const hb_faststream_caps *caps, faststream_config *out,
                       const char **why);

int hb_faststream_build_ie(uint8_t out[HB_FASTSTREAM_IE_LEN],
                           const faststream_config *cfg);

typedef struct faststream_enc faststream_enc;

faststream_enc *faststream_enc_open(void);
void faststream_enc_close(faststream_enc *e);

/* Feed interleaved s16 stereo. Consumes up to *consumed frames; when a
 * 3-frame FastStream packet is ready, writes it to out and sets *len /
 * *frames_out. Returns 1 = packet written, 0 = no packet yet, -1 error. */
int faststream_enc_feed(faststream_enc *e, const int16_t *pcm, int frames,
                        int *consumed, uint8_t *out, int out_max, int *len,
                        int *frames_out);

int faststream_enc_block(const faststream_enc *e);
int faststream_enc_frame_bytes(const faststream_enc *e);
int faststream_enc_kbps(const faststream_enc *e);

#endif
