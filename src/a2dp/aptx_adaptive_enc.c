/* Capture-block adapter shared by the console packer and host parity tests. */
#include "aptx_adaptive.h"

#include <string.h>

int hb_aptx_adaptive_feed_s16(void *handle, hb_aptx_adaptive_capture *capture,
                              const int16_t *pcm, int frames,
                              uint8_t *out, uint32_t out_cap,
                              hb_aptx_adaptive_emit emit, void *ctx)
{
    int off = 0;
    static const int16_t empty[2] = {0, 0};
    hb_aptx_adaptive_info info;

    if (!handle || !capture || capture->frames >= 48 || frames < 0 ||
        (!pcm && frames) || !out || !emit ||
        hb_aptx_adaptive_info_get(handle, &info) || out_cap < info.packet_bytes ||
        info.sample_rate != 48000) return 0;
    while (off < frames) {
        unsigned take = 48 - capture->frames;
        if (take > (unsigned)(frames - off)) take = (unsigned)(frames - off);
        memcpy(capture->pcm + capture->frames * 2, pcm + off * 2,
               take * 2 * sizeof *pcm);
        capture->frames += take;
        off += (int)take;
        if (capture->frames == 48) {
            uint32_t used = 0;
            int n;
            if (hb_aptx_adaptive_info_get(handle, &info)) return 0;
            n = hb_aptx_adaptive_encode_s16(handle, capture->pcm, 48,
                                            out, out_cap, &used);
            if (n < 0 || used != 48) return 0;
            capture->frames = 0;
            if (n > 0) emit(ctx, out, n, &info);
            /* Never leave a complete packet queued, even after a quality
             * change. Empty pushes do not pad a partial final period. */
            while (n > 0) {
                if (hb_aptx_adaptive_info_get(handle, &info)) return 0;
                n = hb_aptx_adaptive_encode_s16(handle, empty, 0,
                                                out, out_cap, &used);
                if (n < 0 || used != 0) return 0;
                if (n > 0) emit(ctx, out, n, &info);
            }
        }
    }
    return 1;
}
