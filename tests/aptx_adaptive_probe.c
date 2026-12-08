/* Differential driver for validate_aptx_adaptive.py; not a hardware test. */
#include "aptx_adaptive.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The reference-compatible s32 entry point is intentionally not in the
 * production header: production capture supplies s16. */
extern int hb_aptx_adaptive_encode(void *, const int32_t *, uint32_t,
                                  uint8_t *, uint32_t);

static void word(FILE *f, uint32_t v)
{
    unsigned char b[4] = {v, v >> 8, v >> 16, v >> 24};
    if (fwrite(b, 1, 4, f) != 4) exit(2);
}

typedef struct {
    FILE *file;
    unsigned packets, largest;
    void *handle;
    int levels;
} sink;

static void emit(void *ctx, const uint8_t *packet, int n,
                  const hb_aptx_adaptive_info *info)
{
    sink *s = ctx;
    unsigned next = s->packets + 1;
    unsigned level = !s->levels ? 0 : next == 3 ? 2 : next == 9 ? 4 :
                     next == 15 ? 1 : next == 21 ? 3 : 0;
    int accepted = level ? hb_aptx_adaptive_request_level(s->handle, level) : 0;
    if (n != (int)info->packet_bytes) exit(2);
    word(s->file, (uint32_t)n);
    word(s->file, info->samples_per_channel);
    word(s->file, info->period_ms);
    word(s->file, info->bitrate);
    word(s->file, level);
    word(s->file, (unsigned)accepted);
    if (fwrite(packet, 1, (size_t)n, s->file) != (size_t)n) exit(2);
    s->packets++;
    if ((unsigned)n > s->largest) s->largest = (unsigned)n;
}

int main(int argc, char **argv)
{
    FILE *input, *output;
    if (argc == 4 && !strcmp(argv[1], "caps")) {
        uint8_t ie[255], payload[253];
        hb_aptx_adaptive_caps caps;
        aptx_adaptive_config cfg;
        size_t len;
        input = fopen(argv[2], "rb");
        if (!input) return 2;
        len = fread(payload, 1, sizeof payload, input);
        fclose(input);
        ie[0] = 7;
        ie[1] = (uint8_t)(len + 2);
        ie[2] = 0;
        ie[3] = 0xff;
        if (len > sizeof ie - 4) return 2;
        memcpy(ie + 4, payload, len);
        if (!hb_aptx_adaptive_parse_caps(ie, (int)len + 4, &caps) ||
            !hb_aptx_adaptive_pick(&caps, &cfg, NULL)) return 1;
        output = fopen(argv[3], "wb");
        if (!output) return 2;
        if (fwrite(cfg.cfg + 4, 1, 40, output) != 40) return 2;
        return fclose(output) != 0 ? 2 : 0;
    }
    if (argc != 9 && argc != 10) return 2;
    {
        unsigned profile = (unsigned)atoi(argv[1]);
        unsigned level = (unsigned)atoi(argv[2]);
        unsigned mtu = (unsigned)atoi(argv[3]);
        unsigned chunk = (unsigned)atoi(argv[4]);
        int promote = atoi(argv[5]), drain = atoi(argv[6]);
        int16_t pcm[2048 * 2];
        int32_t wide[2048 * 2];
        uint8_t packet[2048], bytes[sizeof pcm];
        void *h = hb_aptx_adaptive_new(profile, level, 48000, mtu);
        hb_aptx_adaptive_info info;
        sink capture;
        hb_aptx_adaptive_capture pending = {0};
        size_t nread, i;
        if (!h) return 1;
        if (!chunk || chunk > 2048 ||
            hb_aptx_adaptive_info_get(h, &info)) return 2;
        input = fopen(argv[7], "rb");
        output = fopen(argv[8], "wb");
        if (!input || !output) return 2;
        word(output, info.packet_bytes);
        word(output, info.period_ms);
        word(output, info.samples_per_channel);
        word(output, info.bitrate);
        word(output, info.config);
        word(output, info.profile);
        word(output, info.level);
        word(output, info.sample_rate);
        capture = (sink){output, 0, 0, h, argc == 10};
        while ((nread = fread(bytes, 1, chunk * 4, input)) != 0) {
            uint32_t used = 0;
            int n;
            if (nread % 4) return 2;
            for (i = 0; i < nread / 2; i++) {
                unsigned u = bytes[2 * i] | ((unsigned)bytes[2 * i + 1] << 8);
                int sample = u < 32768 ? (int)u : (int)u - 65536;
                pcm[i] = (int16_t)sample;
                wide[i] = sample * 256; /* s16 -> reference S24_32 */
            }
            if (promote == 2) {
                if (!hb_aptx_adaptive_feed_s16(h, &pending, pcm, (int)nread / 4,
                                               packet, sizeof packet, emit, &capture))
                    return 2;
                continue;
            }
            if (hb_aptx_adaptive_info_get(h, &info)) return 2;
            if (promote) {
                n = hb_aptx_adaptive_encode(h, wide, (uint32_t)nread / 4,
                                             packet, sizeof packet);
            } else {
                n = hb_aptx_adaptive_encode_s16(h, pcm, (uint32_t)nread / 4,
                                                 packet, sizeof packet, &used);
                if (n >= 0 && used != nread / 4) return 2;
            }
            for (;;) {
                if (n < 0) return 2;
                if (n > 0) {
                    emit(&capture, packet, n, &info);
                }
                if (!drain || !n) break;
                if (hb_aptx_adaptive_info_get(h, &info)) return 2;
                n = promote
                    ? hb_aptx_adaptive_encode(h, wide, 0, packet, sizeof packet)
                    : hb_aptx_adaptive_encode_s16(h, pcm, 0, packet,
                                                   sizeof packet, &used);
            }
        }
        if (ferror(input)) return 2;
        fclose(input);
        if (fclose(output)) return 2;
        hb_aptx_adaptive_free(h);
        printf("%u packets, largest RTP packet %u, MTU %u\n",
               capture.packets, capture.largest + 12, mtu);
    }
    return 0;
}
