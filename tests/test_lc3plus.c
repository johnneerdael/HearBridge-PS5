/* LC3plus A2DP capability bytes, liblc3 encoder and media framing. */
#include "avdtp.h"
#include "hsprefs.h"
#include "lc3plus.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c, m) do { if (!(c)) { printf("FAIL %s\n", m); fails++; } \
                         else printf("ok   %s\n", m); } while (0)

static uint8_t SINK_LC3PLUS[HB_LC3PLUS_IE_LEN] = {
    0x07, 0x0c, 0x00, 0xff,
    0xa9, 0x08, 0x00, 0x00,      /* Fraunhofer IIS, LE */
    0x01, 0x00,                  /* LC3plus, LE */
    HB_LC3PLUS_FRAME_10, HB_LC3PLUS_CH_STEREO,
    0x01, 0x00                   /* 48 kHz, big endian */
};

static uint8_t SINK_5MS[HB_LC3PLUS_IE_LEN] = {
    0x07, 0x0c, 0x00, 0xff,
    0xa9, 0x08, 0x00, 0x00,
    0x01, 0x00,
    HB_LC3PLUS_FRAME_5, HB_LC3PLUS_CH_STEREO,
    0x01, 0x00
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
    hb_lc3plus_caps caps;
    lc3plus_config cfg;
    const char *why = NULL;

    CHECK(hb_lc3plus_parse_caps(SINK_LC3PLUS, HB_LC3PLUS_IE_LEN, &caps),
          "caps: LC3plus parsed");
    CHECK(caps.present && caps.frame_duration == HB_LC3PLUS_FRAME_10 &&
              caps.channel_mode == HB_LC3PLUS_CH_STEREO &&
              caps.sampling_freq == HB_LC3PLUS_RATE_48000,
          "caps: 10 ms, stereo, 48 kHz");
    CHECK(hb_lc3plus_pick(&caps, &cfg, &why), "config: picked");
    CHECK(cfg.frame_us == 10000 && cfg.sample_rate == 48000,
          "config: 10 ms at 48 kHz");
    {
        static const uint8_t want[HB_LC3PLUS_IE_LEN] = {
            0x07, 0x0c, 0x00, 0xff,
            0xa9, 0x08, 0x00, 0x00,
            0x01, 0x00,
            HB_LC3PLUS_FRAME_10, HB_LC3PLUS_CH_STEREO,
            0x01, 0x00
        };
        CHECK(!memcmp(cfg.cfg, want, sizeof want), "config: exact wire bytes");
    }

    CHECK(hb_lc3plus_parse_caps(SINK_5MS, HB_LC3PLUS_IE_LEN, &caps),
          "caps: 5 ms parsed");
    CHECK(hb_lc3plus_pick(&caps, &cfg, &why) && cfg.frame_us == 5000,
          "config: falls back to 5 ms");

    memcpy(SINK_5MS, SINK_LC3PLUS, sizeof SINK_5MS);
    SINK_5MS[10] = HB_LC3PLUS_FRAME_5;
    SINK_5MS[12] = 0x00;
    SINK_5MS[13] = 0x80;          /* 96 kHz only */
    CHECK(hb_lc3plus_parse_caps(SINK_5MS, HB_LC3PLUS_IE_LEN, &caps) &&
              !hb_lc3plus_pick(&caps, &cfg, &why),
          "reject: 96 kHz only (no resampler)");

    memcpy(SINK_5MS, SINK_LC3PLUS, sizeof SINK_5MS);
    SINK_5MS[11] = HB_LC3PLUS_CH_MONO;
    CHECK(hb_lc3plus_parse_caps(SINK_5MS, HB_LC3PLUS_IE_LEN, &caps) &&
              !hb_lc3plus_pick(&caps, &cfg, &why),
          "reject: mono only (no downmix)");
}

static void avdtp_caps_test(void)
{
    uint8_t caps[2 + 2 + 6 + HB_LC3PLUS_IE_LEN + 2];
    avdtp_sink_info si;
    int n = 0;

    caps[n++] = 0x01; caps[n++] = 0x00;               /* Media Transport */
    caps[n++] = 0x07; caps[n++] = 0x06;               /* SBC */
    caps[n++] = 0x00; caps[n++] = 0x00;
    caps[n++] = 0x13; caps[n++] = 0xff;
    caps[n++] = 0x02; caps[n++] = 0x35;
    memcpy(caps + n, SINK_LC3PLUS, HB_LC3PLUS_IE_LEN); n += HB_LC3PLUS_IE_LEN;
    caps[n++] = 0x08; caps[n++] = 0x00;               /* Delay Reporting */

    memset(&si, 0, sizeof si);
    CHECK(avdtp_parse_codec_caps(caps, n, &si), "avdtp: LC3plus capabilities parsed");
    CHECK(si.have_lc3plus && si.lc3plus.frame_duration == HB_LC3PLUS_FRAME_10,
          "avdtp: LC3plus kept");
    CHECK(si.have_sbc && si.delay_report, "avdtp: SBC + delay reporting still parsed");
}

static void encoder_test(void)
{
    hb_lc3plus_caps caps;
    lc3plus_config cfg;
    lc3plus_enc *e;
    int16_t pcm[480 * 2];
    uint8_t out[2048];
    int f, packets = 0, frames = 0, total = 0;

    CHECK(hb_lc3plus_parse_caps(SINK_LC3PLUS, HB_LC3PLUS_IE_LEN, &caps) &&
              hb_lc3plus_pick(&caps, &cfg, NULL), "enc: config");
    e = lc3plus_enc_open(&cfg, 666);
    CHECK(e != NULL, "enc: open 10 ms / 666-byte payload");
    if (!e) return;
    CHECK(lc3plus_enc_block(e) == 480 && lc3plus_enc_block_bytes(e) == 400 &&
              lc3plus_enc_kbps(e) == 320 && lc3plus_enc_frame_us(e) == 10000,
          "enc: 480 samples, 400 bytes, 320 kbps, 10 ms");

    for (f = 0; f < 100; f++) {
        int used = 0, len = 0, nf = 0, r;
        fill_pcm(pcm, 480);
        r = lc3plus_enc_feed(e, pcm, 480, &used, out, (int)sizeof out, &len, &nf);
        CHECK(r == 1 && used == 480 && len == 400 && nf == 1,
              "enc: one 10 ms frame per packet");
        if (r != 1) break;
        total += len;
        packets++;
        frames += nf;
    }
    CHECK(packets == 100 && frames == 100 && total == 40000,
          "enc: 100 packets, 100 frames, 40 KB");
    CHECK(out[0] != 0 || out[1] != 0, "enc: payload is not empty");
    lc3plus_enc_close(e);

    memcpy(SINK_5MS, SINK_LC3PLUS, sizeof SINK_5MS);
    SINK_5MS[10] = HB_LC3PLUS_FRAME_5;
    CHECK(hb_lc3plus_parse_caps(SINK_5MS, HB_LC3PLUS_IE_LEN, &caps) &&
              hb_lc3plus_pick(&caps, &cfg, NULL), "enc: 5 ms config");
    e = lc3plus_enc_open(&cfg, 666);
    CHECK(e != NULL, "enc: open 5 ms / 666-byte payload");
    if (e) {
        CHECK(lc3plus_enc_block(e) == 240 && lc3plus_enc_block_bytes(e) == 200,
              "enc: 240 samples / 200 bytes per 5 ms frame");
        packets = frames = 0;
        for (f = 0; f < 300; f++) {
            int used = 0, len = 0, nf = 0, r;
            fill_pcm(pcm, 240);
            r = lc3plus_enc_feed(e, pcm, 240, &used, out, (int)sizeof out, &len, &nf);
            if (f % 3 != 2) {
                CHECK(r == 0 && used == 240, "enc: 5 ms frames accumulate");
            } else {
                CHECK(r == 1 && len == 600 && nf == 3,
                      "enc: three 5 ms frames per 15 ms packet");
                packets++;
                frames += nf;
            }
        }
        CHECK(packets == 100 && frames == 300, "enc: 100 packets, 300 frames");
        lc3plus_enc_close(e);
    }
}

static void media_test(void)
{
    avdtp_session s;
    uint8_t payload[600], pkt[1024];
    int n;

    memset(&s, 0, sizeof s);
    s.codec.codec = HB_CODEC_LC3PLUS;
    s.rtp_seq = 1;
    s.rtp_ts = 0;
    s.rtp_ssrc = 0x48524247;
    memset(payload, 0xA5, sizeof payload);

    n = avdtp_build_media(&s, payload, 400, 480, 1, pkt, (int)sizeof pkt);
    CHECK(n == 12 + 1 + 400, "media: RTP + 1-byte LC3plus header + payload");
    CHECK(pkt[12] == 1, "media: one frame in the header");
    CHECK(s.rtp_seq == 2 && s.rtp_ts == 960,
          "media: RTP clock advances 960 for 10 ms at 96 kHz");

    n = avdtp_build_media(&s, payload, 600, 240 * 3, 3, pkt, (int)sizeof pkt);
    CHECK(n == 12 + 1 + 600 && pkt[12] == 3, "media: three 5 ms frames");
    CHECK(s.rtp_ts == 960 + 1440, "media: 15 ms advances 1440 at 96 kHz");
}

int main(void)
{
    caps_tests();
    avdtp_caps_test();
    encoder_test();
    media_test();
    CHECK(hb_codec_from_key("lc3plus") == HB_CODEC_LC3PLUS,
          "prefs: lc3plus key");
    if (fails) {
        printf("FAILED: %d\n", fails);
        return 1;
    }
    printf("all LC3plus tests passed\n");
    return 0;
}
