// ============================================================================
// allstar_lpc_synth.h — TalkiePCM TI TMS5220 / TMC0281 LPC-10 Voice Synth (C)
// ============================================================================
// Direct C port of pschatzmann/TalkiePCM (TalkiePCM.h), originally by Peter
// Knight (going-digital/Talkie, Copyright 2011) and adapted for 8 kSPS 16-bit
// PCM output by Phil Schatzmann. Released under GNU GPLv3.
//
// Upstream: https://github.com/pschatzmann/TalkiePCM
// ============================================================================
#ifndef ALLSTAR_LPC_SYNTH_H
#define ALLSTAR_LPC_SYNTH_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define ASL_TALKIE_CHIRP_SIZE 41

static const uint8_t ASL_TALKIE_ENERGY[0x10] = {
    0x00, 0x02, 0x03, 0x04, 0x05, 0x07, 0x0a, 0x0f,
    0x14, 0x20, 0x29, 0x39, 0x51, 0x72, 0xa1, 0xff
};

static const uint8_t ASL_TALKIE_PERIOD[0x40] = {
    0x00, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
    0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E,
    0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26,
    0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2D, 0x2F, 0x31,
    0x33, 0x35, 0x36, 0x39, 0x3B, 0x3D, 0x3F, 0x42,
    0x45, 0x47, 0x49, 0x4D, 0x4F, 0x51, 0x55, 0x57,
    0x5C, 0x5F, 0x63, 0x66, 0x6A, 0x6E, 0x73, 0x77,
    0x7B, 0x80, 0x85, 0x8A, 0x8F, 0x95, 0x9A, 0xA0
};

static const int16_t ASL_TALKIE_K1[0x20] = {
    (int16_t)0x82C0, (int16_t)0x8380, (int16_t)0x83C0, (int16_t)0x8440,
    (int16_t)0x84C0, (int16_t)0x8540, (int16_t)0x8600, (int16_t)0x8780,
    (int16_t)0x8880, (int16_t)0x8980, (int16_t)0x8AC0, (int16_t)0x8C00,
    (int16_t)0x8D40, (int16_t)0x8F00, (int16_t)0x90C0, (int16_t)0x92C0,
    (int16_t)0x9900, (int16_t)0xA140, (int16_t)0xAB80, (int16_t)0xB840,
    (int16_t)0xC740, (int16_t)0xD8C0, (int16_t)0xEBC0, (int16_t)0x0000,
    (int16_t)0x1440, (int16_t)0x2740, (int16_t)0x38C0, (int16_t)0x47C0,
    (int16_t)0x5480, (int16_t)0x5EC0, (int16_t)0x6700, (int16_t)0x6D40
};

static const int16_t ASL_TALKIE_K2[0x20] = {
    (int16_t)0xAE00, (int16_t)0xB480, (int16_t)0xBB80, (int16_t)0xC340,
    (int16_t)0xCB80, (int16_t)0xD440, (int16_t)0xDDC0, (int16_t)0xE780,
    (int16_t)0xF180, (int16_t)0xFBC0, (int16_t)0x0600, (int16_t)0x1040,
    (int16_t)0x1A40, (int16_t)0x2400, (int16_t)0x2D40, (int16_t)0x3600,
    (int16_t)0x3E40, (int16_t)0x45C0, (int16_t)0x4CC0, (int16_t)0x5300,
    (int16_t)0x5880, (int16_t)0x5DC0, (int16_t)0x6240, (int16_t)0x6640,
    (int16_t)0x69C0, (int16_t)0x6CC0, (int16_t)0x6F80, (int16_t)0x71C0,
    (int16_t)0x73C0, (int16_t)0x7580, (int16_t)0x7700, (int16_t)0x7E80
};

static const int8_t ASL_TALKIE_K3[0x10] = {
    (int8_t)0x92, (int8_t)0x9F, (int8_t)0xAD, (int8_t)0xBA,
    (int8_t)0xC8, (int8_t)0xD5, (int8_t)0xE3, (int8_t)0xF0,
    (int8_t)0xFE, (int8_t)0x0B, (int8_t)0x19, (int8_t)0x26,
    (int8_t)0x34, (int8_t)0x41, (int8_t)0x4F, (int8_t)0x5C
};

static const int8_t ASL_TALKIE_K4[0x10] = {
    (int8_t)0xAE, (int8_t)0xBC, (int8_t)0xCA, (int8_t)0xD8,
    (int8_t)0xE6, (int8_t)0xF4, (int8_t)0x01, (int8_t)0x0F,
    (int8_t)0x1D, (int8_t)0x2B, (int8_t)0x39, (int8_t)0x47,
    (int8_t)0x55, (int8_t)0x63, (int8_t)0x71, (int8_t)0x7E
};

static const int8_t ASL_TALKIE_K5[0x10] = {
    (int8_t)0xAE, (int8_t)0xBA, (int8_t)0xC5, (int8_t)0xD1,
    (int8_t)0xDD, (int8_t)0xE8, (int8_t)0xF4, (int8_t)0xFF,
    (int8_t)0x0B, (int8_t)0x17, (int8_t)0x22, (int8_t)0x2E,
    (int8_t)0x39, (int8_t)0x45, (int8_t)0x51, (int8_t)0x5C
};

static const int8_t ASL_TALKIE_K6[0x10] = {
    (int8_t)0xC0, (int8_t)0xCB, (int8_t)0xD6, (int8_t)0xE1,
    (int8_t)0xEC, (int8_t)0xF7, (int8_t)0x03, (int8_t)0x0E,
    (int8_t)0x19, (int8_t)0x24, (int8_t)0x2F, (int8_t)0x3A,
    (int8_t)0x45, (int8_t)0x50, (int8_t)0x5B, (int8_t)0x66
};

static const int8_t ASL_TALKIE_K7[0x10] = {
    (int8_t)0xB3, (int8_t)0xBF, (int8_t)0xCB, (int8_t)0xD7,
    (int8_t)0xE3, (int8_t)0xEF, (int8_t)0xFB, (int8_t)0x07,
    (int8_t)0x13, (int8_t)0x1F, (int8_t)0x2B, (int8_t)0x37,
    (int8_t)0x43, (int8_t)0x4F, (int8_t)0x5A, (int8_t)0x66
};

static const int8_t ASL_TALKIE_K8[0x08] = {
    (int8_t)0xC0, (int8_t)0xD8, (int8_t)0xF0, (int8_t)0x07,
    (int8_t)0x1F, (int8_t)0x37, (int8_t)0x4F, (int8_t)0x66
};

static const int8_t ASL_TALKIE_K9[0x08] = {
    (int8_t)0xC0, (int8_t)0xD4, (int8_t)0xE8, (int8_t)0xFC,
    (int8_t)0x10, (int8_t)0x25, (int8_t)0x39, (int8_t)0x4D
};

static const int8_t ASL_TALKIE_K10[0x08] = {
    (int8_t)0xCD, (int8_t)0xDF, (int8_t)0xF1, (int8_t)0x04,
    (int8_t)0x16, (int8_t)0x20, (int8_t)0x3B, (int8_t)0x4D
};

static const uint8_t ASL_TALKIE_CHIRP[ASL_TALKIE_CHIRP_SIZE] = {
    0x00, 0x2a, 0xd4, 0x32, 0xb2, 0x12, 0x25, 0x14, 0x02, 0xe1, 0xc5,
    0x02, 0x5f, 0x5a, 0x05, 0x0f, 0x26, 0xfc, 0xa5, 0xa5, 0xd6, 0xdd,
    0xdc, 0xfc, 0x25, 0x2b, 0x22, 0x21, 0x0f, 0xff, 0xf8, 0xee, 0xed,
    0xef, 0xf7, 0xf6, 0xfa, 0x00, 0x03, 0x02, 0x01
};

typedef struct {
    const uint8_t* data;
    size_t         len;
    size_t         byte_idx;
    uint8_t        bit_idx;
} AslTalkieReader;

static inline uint8_t asl_talkie_rev(uint8_t a) {
    a = (uint8_t)((a >> 4) | (a << 4));
    a = (uint8_t)(((a & 0xccU) >> 2) | ((a & 0x33U) << 2));
    a = (uint8_t)(((a & 0xaaU) >> 1) | ((a & 0x55U) << 1));
    return a;
}

static inline uint8_t asl_talkie_getbits(AslTalkieReader* r, uint8_t bits) {
    if (!r->data || r->byte_idx >= r->len) return 0;
    uint16_t data = (uint16_t)asl_talkie_rev(r->data[r->byte_idx]) << 8;
    if (r->bit_idx + bits > 8 && (r->byte_idx + 1U) < r->len) {
        data |= (uint16_t)asl_talkie_rev(r->data[r->byte_idx + 1U]);
    }
    data = (uint16_t)(data << r->bit_idx);
    uint8_t val = (uint8_t)(data >> (16U - bits));
    r->bit_idx = (uint8_t)(r->bit_idx + bits);
    if (r->bit_idx >= 8U) {
        r->bit_idx = (uint8_t)(r->bit_idx - 8U);
        r->byte_idx++;
    }
    return val;
}

static inline int asl_talkie_clip(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// Synthesize one TalkiePCM TMS5220 LPC-10 ROM word into 8 kSPS int16_t PCM.
// Exact bit-for-bit lattice math from pschatzmann/TalkiePCM (TalkiePCM.h).
// speed_pct: speech cadence (60 = slow/deliberate, 100 = normal 25ms/frame, 150 = brisk)
static int asl_lpc_decode_clip_ex(const uint8_t* lpc_data, size_t lpc_len,
                                  int16_t* out_pcm, int max_samples, int speed_pct) {
    if (!lpc_data || lpc_len == 0 || !out_pcm || max_samples <= 0) return 0;
    if (speed_pct < 60) speed_pct = 60;
    if (speed_pct > 150) speed_pct = 150;
    int frame_smp = (200 * 100 + speed_pct / 2) / speed_pct;
    if (frame_smp < 120) frame_smp = 120;
    if (frame_smp > 340) frame_smp = 340;

    AslTalkieReader rd;
    rd.data     = lpc_data;
    rd.len      = lpc_len;
    rd.byte_idx = 0;
    rd.bit_idx  = 0;

    uint8_t synthPeriod = 0;
    int16_t synthK1 = 0, synthK2 = 0;
    int8_t  synthK3 = 0, synthK4 = 0, synthK5 = 0, synthK6 = 0;
    int8_t  synthK7 = 0, synthK8 = 0, synthK9 = 0, synthK10 = 0;
    int16_t x[10] = {0};
    int16_t nextSample = 0;
    uint8_t periodCounter = 0;
    uint16_t synthRand = 1;
    uint8_t energy = 0;
    uint16_t synthEnergy = 0;
    float dc_x1 = 0.0f, dc_y1 = 0.0f;
    int out_n = 0;

    for (int guard = 0; guard < 300 && out_n < max_samples; ++guard) {
        energy = asl_talkie_getbits(&rd, 4);
        if (energy == 0U) {
            synthEnergy = 0;
        } else if (energy == 0x0FU) {
            synthEnergy = 0;
            synthK1 = 0; synthK2 = 0;
            synthK3 = 0; synthK4 = 0; synthK5 = 0; synthK6 = 0;
            synthK7 = 0; synthK8 = 0; synthK9 = 0; synthK10 = 0;
        } else {
            synthEnergy = ASL_TALKIE_ENERGY[energy];
            uint8_t repeat = asl_talkie_getbits(&rd, 1);
            synthPeriod = ASL_TALKIE_PERIOD[asl_talkie_getbits(&rd, 6)];
            if (!repeat) {
                synthK1 = ASL_TALKIE_K1[asl_talkie_getbits(&rd, 5)];
                synthK2 = ASL_TALKIE_K2[asl_talkie_getbits(&rd, 5)];
                synthK3 = ASL_TALKIE_K3[asl_talkie_getbits(&rd, 4)];
                synthK4 = ASL_TALKIE_K4[asl_talkie_getbits(&rd, 4)];
                if (synthPeriod) {
                    synthK5  = ASL_TALKIE_K5[asl_talkie_getbits(&rd, 4)];
                    synthK6  = ASL_TALKIE_K6[asl_talkie_getbits(&rd, 4)];
                    synthK7  = ASL_TALKIE_K7[asl_talkie_getbits(&rd, 4)];
                    synthK8  = ASL_TALKIE_K8[asl_talkie_getbits(&rd, 3)];
                    synthK9  = ASL_TALKIE_K9[asl_talkie_getbits(&rd, 3)];
                    synthK10 = ASL_TALKIE_K10[asl_talkie_getbits(&rd, 3)];
                }
            }
        }

        // Frame duration scaled by speech cadence (default 200 smp = 25 ms @ 8 kSPS)
        for (int j = 0; j < frame_smp && out_n < max_samples; ++j) {
            // Remove unsigned-chirp DC bias (60 Hz HPF) & scale signed 10-bit -> 16-bit PCM (~3.2 kHz NBFM dev)
            float sx = (float)nextSample;
            float sy = sx - dc_x1 + 0.96f * dc_y1;
            dc_x1 = sx;
            dc_y1 = sy;
            int pcm = (int)(sy * 48.0f);
            out_pcm[out_n++] = (int16_t)asl_talkie_clip(pcm, -24000, 24000);

            int16_t u[11];
            memset(u, 0, sizeof(u));
            if (synthPeriod) {
                if (periodCounter < synthPeriod) periodCounter++;
                else periodCounter = 0;
                if (periodCounter < ASL_TALKIE_CHIRP_SIZE) {
                    u[10] = (int16_t)(((uint32_t)ASL_TALKIE_CHIRP[periodCounter] * (uint32_t)synthEnergy) >> 8);
                } else {
                    u[10] = 0;
                }
            } else {
                synthRand = (uint16_t)((synthRand >> 1) ^ ((synthRand & 1U) ? 0xB800U : 0U));
                u[10] = (synthRand & 1U) ? (int16_t)synthEnergy : (int16_t)(-(int)synthEnergy);
            }

            // Lattice filter forward path (exact TalkiePCM.h lines 426..435)
            u[9] = (int16_t)(u[10] - (((int32_t)synthK10 * x[9]) >> 7));
            u[8] = (int16_t)(u[9]  - (((int32_t)synthK9  * x[8]) >> 7));
            u[7] = (int16_t)(u[8]  - (((int32_t)synthK8  * x[7]) >> 7));
            u[6] = (int16_t)(u[7]  - (((int32_t)synthK7  * x[6]) >> 7));
            u[5] = (int16_t)(u[6]  - (((int32_t)synthK6  * x[5]) >> 7));
            u[4] = (int16_t)(u[5]  - (((int32_t)synthK5  * x[4]) >> 7));
            u[3] = (int16_t)(u[4]  - (((int32_t)synthK4  * x[3]) >> 7));
            u[2] = (int16_t)(u[3]  - (((int32_t)synthK3  * x[2]) >> 7));
            u[1] = (int16_t)(u[2]  - (((int32_t)synthK2  * x[1]) >> 15));
            u[0] = (int16_t)(u[1]  - (((int32_t)synthK1  * x[0]) >> 15));

            u[0] = (int16_t)asl_talkie_clip(u[0], -512, 511);

            // Lattice filter reverse path (exact TalkiePCM.h lines 441..450)
            x[9] = (int16_t)(x[8] + (((int32_t)synthK9 * u[8]) >> 7));
            x[8] = (int16_t)(x[7] + (((int32_t)synthK8 * u[7]) >> 7));
            x[7] = (int16_t)(x[6] + (((int32_t)synthK7 * u[6]) >> 7));
            x[6] = (int16_t)(x[5] + (((int32_t)synthK6 * u[5]) >> 7));
            x[5] = (int16_t)(x[4] + (((int32_t)synthK5 * u[4]) >> 7));
            x[4] = (int16_t)(x[3] + (((int32_t)synthK4 * u[3]) >> 7));
            x[3] = (int16_t)(x[2] + (((int32_t)synthK3 * u[2]) >> 7));
            x[2] = (int16_t)(x[1] + (((int32_t)synthK2 * u[1]) >> 15));
            x[1] = (int16_t)(x[0] + (((int32_t)synthK1 * u[0]) >> 15));
            x[0] = u[0];

            nextSample = u[0];
        }

        if (energy == 0x0FU) break;
    }

    // 5 ms smooth fade-in/out to eliminate any DC/step click between words
    int fade = (out_n >= 40) ? 40 : (out_n / 2);
    for (int i = 0; i < fade; ++i) {
        out_pcm[i] = (int16_t)((out_pcm[i] * i) / fade);
        out_pcm[out_n - fade + i] = (int16_t)((out_pcm[out_n - fade + i] * (fade - 1 - i)) / fade);
    }
    return out_n;
}

static inline int asl_lpc_decode_clip(const uint8_t* lpc_data, size_t lpc_len,
                                      int16_t* out_pcm, int max_samples) {
    return asl_lpc_decode_clip_ex(lpc_data, lpc_len, out_pcm, max_samples, 100);
}

#endif // ALLSTAR_LPC_SYNTH_H
