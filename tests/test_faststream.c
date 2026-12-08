/* CSR FastStream: A2DP capability element, fixed SBC wrapper and raw
 * three-frame media packets. */
#include "avdtp.h"
#include "faststream.h"
#include "hsprefs.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } \
                         else printf("ok   %s\n", m); } while (0)

static uint8_t SINK_CAPS[HB_FASTSTREAM_IE_LEN] = {
    0x07, 0x0a, 0x00, 0xff,
    0x0a, 0x00, 0x00, 0x00,      /* CSR/Qualcomm, LE */
    0x01, 0x00,                  /* FastStream, LE */
    HB_FASTSTREAM_DIR_MUSIC,     /* music only */
    HB_FASTSTREAM_RATE_48000     /* music 48 kHz, no voice */
};

static uint32_t lcg = 1;

static void fill_pcm(int16_t *pcm, int frames)
{
    int i;
    for (i = 0; i < frames * 2; i++) {
        lcg = lcg * 1664525u + 1013904223u;
        pcm[i] = (int16_t)(lcg >> 16);
    }
}

static void caps_tests(void)
{
    hb_faststream_caps caps;
    faststream_config cfg;
    const char *why = NULL;

    CHECK(hb_faststream_parse_caps(SINK_CAPS, HB_FASTSTREAM_IE_LEN, &caps),
          "caps: FastStream parsed");
    CHECK(caps.present && caps.direction == HB_FASTSTREAM_DIR_MUSIC &&
              caps.music_rate == HB_FASTSTREAM_RATE_48000,
          "caps: music direction, 48 kHz");
    CHECK(hb_faststream_pick(&caps, &cfg, &why), "config: picked");
    {
        static const uint8_t want[HB_FASTSTREAM_IE_LEN] = {
            0x07, 0x0a, 0x00, 0xff, 0x0a, 0x00, 0x00, 0x00,
            0x01, 0x00, HB_FASTSTREAM_DIR_MUSIC, HB_FASTSTREAM_RATE_48000
        };
        CHECK(!memcmp(cfg.cfg, want, sizeof want), "config: exact wire bytes");
    }

    SINK_CAPS[11] = HB_FASTSTREAM_RATE_44100;
    CHECK(hb_faststream_parse_caps(SINK_CAPS, HB_FASTSTREAM_IE_LEN, &caps) &&
              !hb_faststream_pick(&caps, &cfg, &why),
          "reject: 44.1 kHz only (no resampler)");

    SINK_CAPS[11] = HB_FASTSTREAM_RATE_48000;
    SINK_CAPS[10] = HB_FASTSTREAM_DIR_VOICE;
    CHECK(hb_faststream_parse_caps(SINK_CAPS, HB_FASTSTREAM_IE_LEN, &caps) &&
              !hb_faststream_pick(&caps, &cfg, &why),
          "reject: voice direction only");
    SINK_CAPS[10] = HB_FASTSTREAM_DIR_MUSIC;
}

static void avdtp_caps_test(void)
{
    uint8_t caps[2 + 2 + 6 + HB_FASTSTREAM_IE_LEN + 2];
    avdtp_sink_info si;
    int n = 0;

    caps[n++] = 0x01; caps[n++] = 0x00;      /* Media Transport */
    caps[n++] = 0x07; caps[n++] = 0x06;      /* SBC */
    caps[n++] = 0x00; caps[n++] = 0x00;
    caps[n++] = 0x13; caps[n++] = 0xff;
    caps[n++] = 0x02; caps[n++] = 0x35;
    memcpy(caps + n, SINK_CAPS, HB_FASTSTREAM_IE_LEN);
    n += HB_FASTSTREAM_IE_LEN;
    caps[n++] = 0x08; caps[n++] = 0x00;      /* delay reporting */

    memset(&si, 0, sizeof si);
    CHECK(avdtp_parse_codec_caps(caps, n, &si), "avdtp: FastStream caps parsed");
    CHECK(si.have_faststream && si.faststream.direction == HB_FASTSTREAM_DIR_MUSIC,
          "avdtp: FastStream kept");
    CHECK(si.have_sbc && si.delay_report, "avdtp: SBC + delay still parsed");
}

static void encoder_test(void)
{
    faststream_enc *e;
    int16_t pcm[384 * 2];
    uint8_t out[512];
    int used = 0, len = 0, nf = 0, r;

    e = faststream_enc_open();
    CHECK(e != NULL, "enc: open");
    if (!e) return;
    CHECK(faststream_enc_block(e) == 128 && faststream_enc_frame_bytes(e) == 72 &&
              faststream_enc_kbps(e) == 216,
          "enc: 128 samples, 72-byte frames, 216 kbps");

    fill_pcm(pcm, 384);
    r = faststream_enc_feed(e, pcm, 384, &used, out, (int)sizeof out, &len, &nf);
    CHECK(r == 1 && used == 384 && len == 216 && nf == 3,
          "enc: three 128-sample frames -> one 216-byte packet");
    CHECK(out[0] == 0x9c && out[1] == 0xfd && out[2] == HB_FASTSTREAM_BITPOOL,
          "enc: SBC sync/frequency/blocks/subbands/joint and bitpool 29");
    CHECK(out[71] == 0 && out[72] == 0x9c && out[143] == 0 && out[144] == 0x9c,
          "enc: each 71-byte frame is padded to 72 bytes");

    fill_pcm(pcm, 128);
    r = faststream_enc_feed(e, pcm, 128, &used, out, (int)sizeof out, &len, &nf);
    CHECK(r == 0 && used == 128, "enc: first frame of the next packet is held");
    fill_pcm(pcm, 256);
    r = faststream_enc_feed(e, pcm, 256, &used, out, (int)sizeof out, &len, &nf);
    CHECK(r == 1 && used == 256 && len == 216 && nf == 3,
          "enc: next two frames complete the packet");

    faststream_enc_close(e);
}

static void media_test(void)
{
    avdtp_session s;
    uint8_t payload[HB_FASTSTREAM_PACKET_BYTES];
    uint8_t pkt[512];
    int n;

    memset(&s, 0, sizeof s);
    s.codec.codec = HB_CODEC_FASTSTREAM;
    s.rtp_seq = 7;
    s.rtp_ts = 123;
    memset(payload, 0xA5, sizeof payload);

    n = avdtp_build_media(&s, payload, (int)sizeof payload,
                          HB_FASTSTREAM_BLOCK * 3, 3, pkt, (int)sizeof pkt);
    CHECK(n == (int)sizeof payload && !memcmp(pkt, payload, sizeof payload),
          "media: FastStream is raw, no RTP or media header");
    CHECK(s.rtp_seq == 7 && s.rtp_ts == 123,
          "media: raw FastStream does not advance RTP counters");
}

int main(void)
{
    caps_tests();
    avdtp_caps_test();
    encoder_test();
    media_test();
    CHECK(hb_codec_from_key("faststream") == HB_CODEC_FASTSTREAM,
          "prefs: faststream key");
    if (fails) {
        printf("FAILED: %d\n", fails);
        return 1;
    }
    printf("all FastStream tests passed\n");
    return 0;
}
