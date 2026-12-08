/* Include the signaling TU to exercise its real static selection/config
 * builders. Unused link I/O is discarded by the host linker. */
#include "../src/a2dp/avdtp.c"

static uint8_t response[128];
static int response_len;

int btlink_l2_send(btlink *link, unsigned scid, const unsigned char *data, int len)
{
    (void)link;
    (void)scid;
    if (len < 0 || len > (int)sizeof response) return 0;
    memcpy(response, data, (size_t)len);
    response_len = len;
    return 1;
}

int main(void)
{
    static const uint8_t caps[44] = {
        7, 42, 0, 0xff, 0xd7, 0, 0, 0, 0xad, 0, 0x12, 0x0a,
        0x50, 0x64, 0x64, 0x64, 0xff, 0xff, 0, 0, 0xaa
    };
    int failed = 0, mode;
    for (mode = 0; mode < 2; mode++) {
        avdtp_session s;
        uint8_t element[128], payload[656] = {0}, packet[1024];
        int selected, len, n, samples = mode ? 480 : 672;
        memset(&s, 0, sizeof s);
        if (!avdtp_parse_codec_caps(caps, sizeof caps, &s.sink)) return 2;
        selected = mode ? HB_CODEC_APTX_ADAPTIVE_LL : HB_CODEC_APTX_ADAPTIVE;
        if (!pick_codec_config(&s, selected)) return 2;
        printf("%s negotiation: requested codec=%d, actual codec=%d; "
               "generic cfg capacity=%zu, Adaptive IE=%d\n",
               mode ? "LL" : "HQ", selected, s.codec.codec,
               sizeof s.codec.cfg, HB_APTX_ADAPTIVE_IE_LEN);
        if (s.codec.codec != selected) failed |= 1;
        if (s.codec.cfg_len != 44 || s.aptx_adaptive_cfg_len != 44 ||
            memcmp(s.codec.cfg, s.aptx_adaptive_cfg, 44) ||
            s.codec.aptx_adaptive.profile != mode)
            failed |= 1;
        len = build_codec_element(&s, element);
        s.rtp_seq = 0x1234;
        s.rtp_ts = 0x98765432;
        s.rtp_ssrc = 0x48524247; /* same initial value as avdtp_setup */
        n = avdtp_build_media(&s, payload, mode ? 348 : 656, samples, 1,
                              packet, sizeof packet);
        printf("%s framing: codec=%d, config=%d bytes/type=%02x, "
               "media=%d bytes, timestamp=%02x%02x%02x%02x, "
               "SSRC=%02x%02x%02x%02x\n",
               mode ? "LL" : "HQ", s.codec.codec, len, element[3], n,
               packet[4], packet[5], packet[6], packet[7],
               packet[8], packet[9], packet[10], packet[11]);
        if (s.codec.codec != selected || len != 44 || element[3] != 0xff ||
            n != (mode ? 360 : 668) || packet[4] || packet[5] ||
            packet[6] != (uint8_t)(samples >> 8) ||
            packet[7] != (uint8_t)samples ||
            packet[8] || packet[9] || packet[10] ||
            packet[11] != (mode ? 0xa1 : 0xa3))
            failed |= 2;
        {
            unsigned char body[128], cmd[3] = {0, 0x04, 4};
            int body_len = build_set_config(&s, body, 0);
            if (body_len != 48 || memcmp(body + 4, s.aptx_adaptive_cfg, 44))
                failed |= 2;
            s.configured = 1;
            avdtp_answer_remote(&s, 0x40, cmd, sizeof cmd);
            if (response_len != 48 || memcmp(response + 4, s.aptx_adaptive_cfg, 44))
                failed |= 2;
        }
        /* Auto must never select manual-only LL. */
        s.have_aptx_adaptive_sep = 1;
        s.aptx_adaptive_sep = s.sink;
        if (!pick_codec_config(&s, HB_CODEC_AUTO) ||
            s.codec.codec != HB_CODEC_APTX_ADAPTIVE ||
            s.codec.aptx_adaptive.profile != HB_APTX_ADAPTIVE_PROFILE_HQ)
            failed |= 1;
    }
    if (!failed) puts("all aptX Adaptive negotiation/framing integration tests passed");
    return failed;
}
