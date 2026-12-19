// ============================================================================
// test_allstar_codecs.c — 7-Codec Round-Trip SNR & SHA-256 Verification
// ============================================================================
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sw/allstar_codecs.h"
#include "../sw/allstar_audio_dsp.h"
#include "../sw/allstar_crypto.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int test_sha256_nist(void) {
    const uint8_t msg[] = "abc";
    const uint8_t exp[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    uint8_t got[32];
    asl_sha256(msg, 3, got);
    if (memcmp(got, exp, 32) != 0) {
        fprintf(stderr, "FAIL: SHA-256 NIST vector mismatch\n");
        return 1;
    }
    printf("[1/3] PASS: FIPS 180-4 SHA-256 NIST test vector verified.\n");
    return 0;
}

static int test_codec_priority(void) {
    uint32_t mask = ASL_FMT_ALL_SUPPORTED;
    const uint32_t expected[] = {
        ASL_FMT_SLIN, ASL_FMT_ULAW, ASL_FMT_ALAW,
        ASL_FMT_G726, ASL_FMT_G726_AAL2, ASL_FMT_ADPCM, ASL_FMT_GSM
    };
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        uint32_t pick = asl_codec_pick_best(mask);
        if (pick != expected[i]) {
            fprintf(stderr, "FAIL: priority step %zu got 0x%04X expected 0x%04X\n", i, pick, expected[i]);
            return 1;
        }
        mask &= ~pick;
    }
    if (strcmp(ASL_IAX_CODEC_PREFS_STR, "HDEFNGC") != 0) {
        fprintf(stderr, "FAIL: IAX2 CODEC_PREFS string mismatch: %s\n", ASL_IAX_CODEC_PREFS_STR);
        return 1;
    }
    printf("[2/3] PASS: 7-codec priority order verified (SLIN > ULAW > ALAW > G726 > G726-AAL2 > ADPCM > GSM).\n");
    return 0;
}

static int test_codec_snr(void) {
    const struct { uint32_t fmt; double min_snr_db; int exp_wire; } cases[] = {
        { ASL_FMT_SLIN,      80.0, 320 },
        { ASL_FMT_ULAW,      34.0, 160 },
        { ASL_FMT_ALAW,      34.0, 160 },
        { ASL_FMT_G726,      24.0,  80 },
        { ASL_FMT_G726_AAL2, 24.0,  80 },
        { ASL_FMT_ADPCM,     20.0,  80 },
        { ASL_FMT_GSM,       15.0,  33 },
    };
    const int nframes = 25;
    int16_t src[160 * 25];
    for (int i = 0; i < 160 * nframes; ++i) {
        double s = 12000.0 * sin(2.0 * M_PI * 1000.0 * i / 8000.0) +
                   4000.0 * sin(2.0 * M_PI * 420.0 * i / 8000.0);
        src[i] = (int16_t)llround(s);
    }

    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        AslCodecCtx ctx;
        asl_codec_ctx_init(&ctx);
        int16_t dec[160 * 25];
        memset(dec, 0, sizeof(dec));
        for (int f = 0; f < nframes; ++f) {
            uint8_t wire[360];
            int wlen = asl_codec_encode(&ctx, cases[c].fmt, src + f * 160, 160, wire, (int)sizeof(wire));
            if (wlen != cases[c].exp_wire) {
                fprintf(stderr, "FAIL: %s wire len=%d expected=%d\n",
                        asl_codec_name(cases[c].fmt), wlen, cases[c].exp_wire);
                asl_codec_ctx_destroy(&ctx);
                return 1;
            }
            int dcnt = asl_codec_decode(&ctx, cases[c].fmt, wire, wlen, dec + f * 160, 160);
            if (dcnt != 160) {
                fprintf(stderr, "FAIL: %s decoded=%d expected=160\n", asl_codec_name(cases[c].fmt), dcnt);
                asl_codec_ctx_destroy(&ctx);
                return 1;
            }
        }
        asl_codec_ctx_destroy(&ctx);

        // Best-lag correlation SNR across frames 5..24 (handles codec framing delay)
        double best_snr = -99.0;
        for (int lag = -80; lag <= 80; ++lag) {
            double sig = 0.0, err = 0.0;
            for (int i = 800; i < 160 * nframes - 100; ++i) {
                double r = (double)src[i];
                double y = (double)dec[i + lag];
                sig += r * r;
                err += (r - y) * (r - y);
            }
            double snr = 10.0 * log10((sig + 1e-6) / (err + 1e-6));
            if (snr > best_snr) best_snr = snr;
        }
        printf("      %-9s (%3d kbps, %3d B/20ms): SNR = %5.1f dB (min %.1f dB)\n",
               asl_codec_name(cases[c].fmt), asl_codec_kbps(cases[c].fmt),
               cases[c].exp_wire, best_snr, cases[c].min_snr_db);
        if (best_snr < cases[c].min_snr_db) {
            fprintf(stderr, "FAIL: %s SNR %.1f dB below %.1f dB\n",
                    asl_codec_name(cases[c].fmt), best_snr, cases[c].min_snr_db);
            return 1;
        }
    }
    printf("[3/4] PASS: All 7 IAX2 audio codecs passed round-trip SNR verification.\n");
    return 0;
}

static int test_post_dsp_dtmf(void) {
    // Simulate real FM HT DTMF "*55" + "*355553#" with 103.5 Hz CTCSS PL + +6 dB/oct FM pre-emphasis twist
    static const double rfreq[4] = {697.0, 770.0, 852.0, 941.0};
    static const double cfreq[4] = {1209.0, 1336.0, 1477.0, 1633.0};
    const char* seq = "*55*355553#";
    AllstarAudioDsp adsp;
    AllstarSwDtmf dt;
    allstar_audio_dsp_init(&adsp);
    allstar_sw_dtmf_init(&dt);

    char decoded[32] = "";
    int dlen = 0;
    int t = 0;
    for (const char* p = seq; *p; ++p) {
        int ri = 0, ci = 0;
        switch (*p) {
            case '1': ri=0; ci=0; break; case '2': ri=0; ci=1; break; case '3': ri=0; ci=2; break;
            case '4': ri=1; ci=0; break; case '5': ri=1; ci=1; break; case '6': ri=1; ci=2; break;
            case '7': ri=2; ci=0; break; case '8': ri=2; ci=1; break; case '9': ri=2; ci=2; break;
            case '*': ri=3; ci=0; break; case '0': ri=3; ci=1; break; case '#': ri=3; ci=2; break;
            default: break;
        }
        // 70 ms tone (560 smp) + 50 ms gap (400 smp), with strong 103.5 Hz PL + +6 dB/oct FM pre-emphasis!
        for (int s = 0; s < 960; s += 160) {
            int16_t buf[160];
            for (int k = 0; k < 160; ++k, ++t) {
                double pl = 1200.0 * sin(2.0 * M_PI * 103.5 * (double)t / 8000.0);
                double sig = pl;
                if (s + k < 560) {
                    // Realistic FM pre-emphasis boosts high-group tone by ~2.5x relative to low-group tone
                    double fr = rfreq[ri], fc = cfreq[ci];
                    sig += 900.0 * (fr / 1000.0) * sin(2.0 * M_PI * fr * (double)t / 8000.0)
                         + 1200.0 * (fc / 1000.0) * sin(2.0 * M_PI * fc * (double)t / 8000.0);
                }
                buf[k] = (int16_t)llround(sig);
            }
            allstar_audio_dsp_rx(&adsp, buf, 160, 1, 1, 103.5);
            char digs[4];
            int nd = allstar_sw_dtmf_feed(&dt, buf, 160, digs, 4);
            for (int j = 0; j < nd && dlen + 1 < (int)sizeof(decoded); ++j) {
                decoded[dlen++] = digs[j];
                decoded[dlen] = '\0';
            }
        }
    }
    if (strcmp(decoded, seq) != 0) {
        fprintf(stderr, "FAIL: post-DSP DTMF expected '%s' got '%s'\n", seq, decoded);
        return 1;
    }
    printf("[4/5] PASS: Post-DSP ITU-T Q.24 DTMF decoded '%s' cleanly with 103.5 Hz PL + FM pre-emphasis.\n", decoded);
    return 0;
}

static int test_dev_meter_cal(void) {
    AllstarDevMeter m;
    allstar_dev_meter_reset(&m);
    // Feed 100 ms of 1 kHz tone at exact +/-3.00 kHz deviation + 1.2 kHz DC LO offset + single-sample 20 kHz click!
    int16_t buf[800];
    for (int i = 0; i < 800; ++i) {
        double v = 1.2 * 1950.0 + 3.0 * 1950.0 * sin(2.0 * M_PI * 1000.0 * (double)i / 8000.0);
        if (i == 405) v = 32760.0; // single-sample click must be rejected!
        buf[i] = (int16_t)llround(v);
    }
    double d3 = allstar_dev_meter_feed(&m, buf, 800, 1.0);
    if (fabs(d3 - 3.0) > 0.25) {
        fprintf(stderr, "FAIL: dev meter 3.00 kHz cal got %.2f kHz\n", d3);
        return 1;
    }
    allstar_dev_meter_reset(&m);
    for (int i = 0; i < 800; ++i) {
        double v = -0.8 * 1950.0 + 5.0 * 1950.0 * sin(2.0 * M_PI * 1000.0 * (double)i / 8000.0);
        buf[i] = (int16_t)llround(v);
    }
    double d5 = allstar_dev_meter_feed(&m, buf, 800, 1.0);
    if (fabs(d5 - 5.0) > 0.35) {
        fprintf(stderr, "FAIL: dev meter 5.00 kHz cal got %.2f kHz\n", d5);
        return 1;
    }
    printf("[5/6] PASS: Service-monitor FM deviation meter calibrated (3.00->%.2f kHz, 5.00->%.2f kHz, click+DC immune).\n", d3, d5);
    return 0;
}

static int test_g726_silence_stability(void) {
    // Regression test for ITU-T G.726 FLOAT A/B negative-zero signed representation (0x20 - 0x400 = -992):
    // Excite predictor with 1 kHz speech-level tone, then feed 80 B of 0xFF (-0 codewords, Asterisk silence).
    // With the old unsigned 0xFC20 bug, predictor taps exploded and emitted huge popping spikes!
    AslCodecCtx ctx;
    asl_codec_ctx_init(&ctx);
    int16_t pcm[160], dec[160];
    uint8_t wire[80];
    for (int f = 0; f < 5; ++f) {
        for (int i = 0; i < 160; ++i) {
            pcm[i] = (int16_t)llround(10000.0 * sin(2.0 * M_PI * 750.0 * (double)(f * 160 + i) / 8000.0));
        }
        int wl = asl_codec_encode(&ctx, ASL_FMT_G726_AAL2, pcm, 160, wire, (int)sizeof(wire));
        if (wl != 80) return 1;
        int dl = asl_codec_decode(&ctx, ASL_FMT_G726_AAL2, wire, wl, dec, 160);
        if (dl != 160) return 1;
    }
    // Now decode 2 frames of 0xFF (G.726 -0 silence codewords)
    memset(wire, 0xFF, sizeof(wire));
    if (asl_codec_decode(&ctx, ASL_FMT_G726_AAL2, wire, 80, dec, 160) != 160) return 1;
    if (ctx.g726_dec.dq[0] != (0x20 - 0x400)) {
        fprintf(stderr, "FAIL: G.726 -0 dq[0]=%d expected %d\n", ctx.g726_dec.dq[0], 0x20 - 0x400);
        return 1;
    }
    if (asl_codec_decode(&ctx, ASL_FMT_G726_AAL2, wire, 80, dec, 160) != 160) return 1;
    int max_sil = 0;
    for (int i = 0; i < 160; ++i) {
        int a = dec[i] < 0 ? -dec[i] : dec[i];
        if (a > max_sil) max_sil = a;
    }
    asl_codec_ctx_destroy(&ctx);
    if (max_sil > 32) {
        fprintf(stderr, "FAIL: G.726 -0 silence predictor instability (peak=%d > 32)\n", max_sil);
        return 1;
    }
    printf("[6/6] PASS: G.726-AAL2 ITU-T negative-zero & predictor stability verified (silence peak=%d, dq[0]=%d).\n",
           max_sil, 0x20 - 0x400);
    return 0;
}

int main(void) {
    printf("=== LibreNode 7-Codec, DTMF, DevMeter & Crypto Verification ===\n");
    if (test_sha256_nist() != 0) return 1;
    if (test_codec_priority() != 0) return 1;
    if (test_codec_snr() != 0) return 1;
    if (test_post_dsp_dtmf() != 0) return 1;
    if (test_dev_meter_cal() != 0) return 1;
    if (test_g726_silence_stability() != 0) return 1;
    printf("=== ALL CODEC, DTMF, DEVMETER & CRYPTO TESTS PASSED! ===\n");
    return 0;
}
