/* aptX Adaptive: A2DP capability bytes and the Rust C ABI. */
#include "aptx_adaptive.h"
#include "avdtp.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } \
                         else printf("ok   %s\n", m); } while (0)

static uint8_t R1_CAPS[HB_APTX_ADAPTIVE_IE_LEN] = {
    0x07, 0x2a, 0x00, 0xff,
    0xd7, 0x00, 0x00, 0x00, 0xad, 0x00,
    0x12, 0x0a,                  /* 48 kHz + source type 2, stereo/joint */
    0x50, 0x64, 0x64, 0x64, 0xff, 0xff, 0x00, 0x00, 0xaa,
};

static uint8_t R2_CAPS[HB_APTX_ADAPTIVE_IE_LEN] = {
    0x07, 0x2a, 0x00, 0xff,
    0xd7, 0x00, 0x00, 0x00, 0xad, 0x00,
    0x12, 0x0a,
    0x50, 0x64, 0x64, 0x64, 0xff, 0xff, 0x00, 0x01,
    0x92, 0x00, 0x00, 0x0f,
    0x02, 0x03, 0x03, 0x03, 0x00, 0xaa,
};

static void caps_tests(void)
{
    hb_aptx_adaptive_caps caps;
    aptx_adaptive_config cfg;
    const char *why = NULL;
    int i;

    CHECK(hb_aptx_adaptive_parse_caps(R1_CAPS, sizeof R1_CAPS, &caps),
          "caps: R1 parsed");
    CHECK(caps.present && caps.level == HB_APTX_ADAPTIVE_LEVEL_R1,
          "caps: R1 level");
    CHECK(hb_aptx_adaptive_pick(&caps, &cfg, &why), "config: R1 picked");
    CHECK(cfg.cfg[10] == 0x12 && cfg.cfg[11] == HB_APTX_ADAPTIVE_CH_STEREO,
          "config: 48 kHz source type 2, stereo");
    CHECK(cfg.cfg[12] == 0x50 && cfg.cfg[13] == 0x64,
          "config: R1 latency bytes kept");
    CHECK(hb_aptx_adaptive_parse_caps(R2_CAPS, sizeof R2_CAPS, &caps),
          "caps: R2 parsed");
    CHECK(caps.level == HB_APTX_ADAPTIVE_LEVEL_R2, "caps: R2 level");
    CHECK(hb_aptx_adaptive_pick(&caps, &cfg, &why), "config: R2 picked");
    CHECK(cfg.cfg[19] == 0x01 && cfg.cfg[20] == 0x92,
          "config: R2 extension and source features");

    for (i = 0; i < HB_APTX_ADAPTIVE_IE_LEN; i++) {
        uint8_t truncated[HB_APTX_ADAPTIVE_IE_LEN];
        memcpy(truncated, R1_CAPS, sizeof truncated);
        if (i >= 2) truncated[1] = (uint8_t)(i - 2);
        if (hb_aptx_adaptive_parse_caps(truncated, i, &caps)) break;
    }
    CHECK(i == HB_APTX_ADAPTIVE_IE_LEN, "caps: every truncated element rejected");

    /* 44.1 kHz only, no 48 kHz. */
    memcpy(R1_CAPS + 10, "\x09\x0a", 2);
    CHECK(hb_aptx_adaptive_parse_caps(R1_CAPS, sizeof R1_CAPS, &caps) &&
              !hb_aptx_adaptive_pick(&caps, &cfg, &why),
          "reject: 44.1 kHz only");
    R1_CAPS[10] = 0x12;
}

static void encoder_test(void)
{
    void *h;
    hb_aptx_adaptive_info info;
    int16_t pcm[672 * 2];
    uint8_t out[1024];
    uint32_t used = 0;
    int i, n, packets = 0;

    h = hb_aptx_adaptive_new(HB_APTX_ADAPTIVE_PROFILE_HQ,
                             HB_APTX_ADAPTIVE_LEVEL_R1, 48000, 679);
    CHECK(h != NULL, "rust: encoder created");
    if (!h) return;
    CHECK(hb_aptx_adaptive_info_get(h, &info) == 0, "rust: info");
    CHECK(info.packet_bytes == 656 && info.period_ms == 14 &&
              info.samples_per_channel == 672 && info.bitrate == 364000 &&
              info.config == 1,
          "rust: Px7 R1 row 364 kbps / 14 ms / 656 B");
    CHECK(hb_aptx_adaptive_request_level(h, 4) == 1,
          "rust: level request accepted");
    for (i = 0; i < 672 * 2; i++)
        pcm[i] = (int16_t)((i * 7919) % 20000 - 10000);
    for (i = 0; i < 4; i++) {
        n = hb_aptx_adaptive_encode_s16(h, pcm, 672, out, sizeof out, &used);
        CHECK(n >= 0 && used == 672, "rust: one period consumed");
        if (n > 0) {
            CHECK(n == 656, "rust: 656-byte packet");
            packets++;
        }
    }
    CHECK(packets >= 3, "rust: packets emitted");
    hb_aptx_adaptive_free(h);

    h = hb_aptx_adaptive_new(HB_APTX_ADAPTIVE_PROFILE_LL,
                             HB_APTX_ADAPTIVE_LEVEL_R1, 48000, 679);
    CHECK(h != NULL && hb_aptx_adaptive_info_get(h, &info) == 0,
          "rust: LL encoder created");
    CHECK(info.packet_bytes == 348 && info.period_ms == 10 &&
              info.samples_per_channel == 480 && info.bitrate == 265000 &&
              info.profile == HB_APTX_ADAPTIVE_PROFILE_LL,
          "rust: LL 265 kbps / 10 ms / 348 B");
    hb_aptx_adaptive_free(h);

    used = 123;
    CHECK(hb_aptx_adaptive_encode_s16(NULL, pcm, 672, out, sizeof out, &used) == -1 &&
              used == 0, "rust: invalid handle consumes no input");
    h = hb_aptx_adaptive_new(0, 0, 48000, 679);
    if (!h) { CHECK(0, "rust: retry encoder created"); return; }
    used = 123;
    CHECK(hb_aptx_adaptive_encode_s16(h, pcm, 672, out, 655, &used) == -1 &&
              used == 0, "rust: small output consumes no input");
    CHECK(hb_aptx_adaptive_encode_s16(h, pcm, 672, out, sizeof out, &used) >= 0 &&
              used == 672, "rust: small-output failure can be retried");
    hb_aptx_adaptive_free(h);
    CHECK(!hb_aptx_adaptive_new(2, 0, 48000, 679) &&
          !hb_aptx_adaptive_new(0, 2, 48000, 679) &&
          !hb_aptx_adaptive_new(0, 0, 32000, 679),
          "rust: unsupported profiles, levels and rates rejected");
    h = hb_aptx_adaptive_new(1, 0, 48000, 360);
    CHECK(h != NULL && !hb_aptx_adaptive_new(1, 0, 48000, 359),
          "rust: LL MTU boundary includes all 12 RTP bytes");
    hb_aptx_adaptive_free(h);
    for (i = 0; i <= 1044; i++) {
        h = hb_aptx_adaptive_new(0, 0, 48000, (uint32_t)i);
        if (h) {
            if (hb_aptx_adaptive_info_get(h, &info) ||
                info.packet_bytes + HB_APTX_ADAPTIVE_RTP_HEADER > (unsigned)i) {
                hb_aptx_adaptive_free(h);
                break;
            }
            hb_aptx_adaptive_free(h);
        }
    }
    CHECK(i == 1045, "rust: every HQ MTU through 1044 fits or is rejected");
}

typedef struct {
    int count, bad;
    uint32_t first_samples, last_samples;
} capture_count;

static void count_packet(void *ctx, const uint8_t *packet, int len,
                          const hb_aptx_adaptive_info *info)
{
    capture_count *c = ctx;
    (void)packet;
    if (!c->count) c->first_samples = info->samples_per_channel;
    c->last_samples = info->samples_per_channel;
    c->count++;
    if (len != (int)info->packet_bytes || !info->samples_per_channel) c->bad++;
}

static void capture_test(void)
{
    int profile, level, i;
    int16_t silence[1024 * 2] = {0};
    uint8_t out[1024];
    for (profile = 0; profile < 2; profile++) {
        for (level = 0; level < 2; level++) {
            void *h = hb_aptx_adaptive_new(profile, level, 48000, 679);
            hb_aptx_adaptive_info info;
            capture_count c = {0};
            hb_aptx_adaptive_capture capture = {0};
            int ok = h && !hb_aptx_adaptive_info_get(h, &info);
            if (!ok) { CHECK(0, "capture: encoder open"); continue; }
            /* Thirty seconds in the real console's 1024-frame blocks. */
            for (i = 0; i < 30 * 48000; i += 1024) {
                int frames = 30 * 48000 - i;
                if (frames > 1024) frames = 1024;
                if (!hb_aptx_adaptive_feed_s16(h, &capture, silence, frames, out, sizeof out,
                                               count_packet, &c)) ok = 0;
            }
            CHECK(ok && !c.bad && c.count >=
                      (30 * 48000 / (int)info.samples_per_channel) - 1,
                  "capture: 30 seconds HQ/LL R1/R2 fully drained");
            i = c.count;
            CHECK(hb_aptx_adaptive_feed_s16(h, &capture, NULL, 0, out, sizeof out,
                                            count_packet, &c) && c.count == i,
                  "capture: no complete packets left queued");
            hb_aptx_adaptive_free(h);
        }
    }
    {
        void *h = hb_aptx_adaptive_new(0, 0, 48000, 679);
        capture_count c = {0};
        hb_aptx_adaptive_capture capture = {0};
        int ok = h && hb_aptx_adaptive_request_level(h, 4);
        if (h) {
            ok = ok && hb_aptx_adaptive_feed_s16(h, &capture, silence, 1024, out, sizeof out,
                                                 count_packet, &c) &&
                 hb_aptx_adaptive_feed_s16(h, &capture, silence, 1024, out, sizeof out,
                                           count_packet, &c);
        }
        CHECK(ok && c.count >= 2 && c.first_samples == 672 && c.last_samples == 576,
              "capture: timestamps use the emitted row across a quality change");
        hb_aptx_adaptive_free(h);
    }
}

static void media_test(void)
{
    avdtp_session s;
    uint8_t payload[656], pkt[1024];
    int n, i;

    memset(&s, 0, sizeof s);
    s.codec.codec = HB_CODEC_APTX_ADAPTIVE;
    s.codec.aptx_adaptive.profile = HB_APTX_ADAPTIVE_PROFILE_HQ;
    s.rtp_seq = 1;
    memset(payload, 0xA5, sizeof payload);
    n = avdtp_build_media(&s, payload, (int)sizeof payload, 672, 1,
                          pkt, (int)sizeof pkt);
    CHECK(n == 12 + 656, "media: RTP + aptX Adaptive payload");
    CHECK(pkt[0] == 0x80 && pkt[1] == 0x60, "media: V=2 PT=96");
    CHECK(pkt[2] == 0 && pkt[3] == 1, "media: sequence");
    CHECK(pkt[4] == 0 && pkt[5] == 0 && pkt[6] == 0x02 && pkt[7] == 0xA0,
          "media: timestamp = 672 samples/ch, not a running clock");
    CHECK(pkt[8] == 0 && pkt[9] == 0 && pkt[10] == 0 && pkt[11] == 0xA3,
          "media: HQ SSRC 0xA3");
    for (i = 0; i < 656; i++) if (pkt[12 + i] != 0xA5) break;
    CHECK(i == 656 && s.rtp_seq == 2, "media: payload and next sequence");

    s.codec.codec = HB_CODEC_APTX_ADAPTIVE_LL;
    s.codec.aptx_adaptive.profile = HB_APTX_ADAPTIVE_PROFILE_LL;
    n = avdtp_build_media(&s, payload, 348, 480, 1, pkt, (int)sizeof pkt);
    CHECK(n == 12 + 348 && pkt[8] == 0 && pkt[11] == 0xA1,
          "media: LL SSRC 0xA1");
    CHECK(pkt[4] == 0 && pkt[5] == 0 && pkt[6] == 1 && pkt[7] == 0xe0,
          "media: negotiated LL ID uses 480 samples/ch");
}

int main(void)
{
    caps_tests();
    encoder_test();
    capture_test();
    media_test();
    if (fails) {
        printf("FAILED: %d\n", fails);
        return 1;
    }
    printf("all aptX Adaptive tests passed\n");
    return 0;
}
