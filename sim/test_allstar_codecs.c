// ============================================================================
// test_allstar_codecs.c — 7-Codec Round-Trip SNR & SHA-256 Verification
// ============================================================================
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sw/allstar_codecs.h"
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
    printf("[3/3] PASS: All 7 IAX2 audio codecs passed round-trip SNR verification.\n");
    return 0;
}

int main(void) {
    printf("=== SDR-AllStar 7-Codec & Crypto Verification ===\n");
    if (test_sha256_nist() != 0) return 1;
    if (test_codec_priority() != 0) return 1;
    if (test_codec_snr() != 0) return 1;
    printf("=== ALL CODEC & CRYPTO TESTS PASSED! ===\n");
    return 0;
}
