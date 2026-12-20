// ============================================================================
// allstar_daemon.c — LibreNode Standalone FPGA RF Hotspot Daemon (Zynq-7020 / AD936x)
// ============================================================================
// Drives our Full-DSP Zynq-7020 NBFM FPGA core (rtl/allstar_fm_axi.v @ 0x43C50000)
// and provides a complete SHARI-like simplex/split hotspot experience:
//   - Native AllStarLink (IAX2 UDP :4569) + EchoLink (RTP/RTCP) networking
//   - Hardware 8-Tone Goertzel DTMF command & user-programmable macro engine
//   - RF Audio Parrot (*55), Hardware Morse CW ID (*80 + periodic), Courtesy Beep
//   - Secure encrypted credential vault (passwords redacted in all GET responses)
//   - USB Wi-Fi dongle status & WPA2 configuration helper (wpa_cli / wlan0)
//   - Standalone Web UI & JSON HTTP API (default 0.0.0.0:8089)
// ============================================================================
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <math.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "allstar_config.h"
#include "allstar_auth.h"
#include "allstar_fpga.h"
#include "allstar_audio_dsp.h"
#include "allstar_voice_prompts.h"
#include "allstar_lpc_synth.h"
#include "allstar_lpc_vocab.h"
#include "allstar_net.h"
#include "allstar_weather.h"

#define ASL_DTMF_LOG_MAX   24
#define ASL_PARROT_MAX_SMP (8000 * 15) // Up to 15 seconds of 8 kSPS parrot recording
#define ASL_VOICE_MAX_SMP  (8000 * 24) // Up to 24 seconds of 8 kSPS spoken voice announcements

typedef struct {
    time_t ts;
    char   source[16]; // "rf_hw" or "web"
    char   digits[32];
    char   result[96];
} DtmfLogEntry;

typedef struct {
    pthread_mutex_t lock;
    AllstarConfig   cfg;
    AllstarFpga     fpga;
    AllstarAudioDsp adsp;
    AllstarSwDtmf   sw_dtmf;
    AllstarDevMeter dev_meter;
    AllstarNet      net;
    AllstarFpgaStatus hw_st;

    // Hardware DTMF command accumulator
    char            dtmf_buf[32];
    int             dtmf_len;
    time_t          dtmf_last_ts;
    DtmfLogEntry    dtmf_log[ASL_DTMF_LOG_MAX];
    int             dtmf_log_cnt;

    // Parrot (*55) state machine
    int             parrot_armed;
    int             parrot_recording;
    int             parrot_playing;
    int16_t*        parrot_buf;
    int             parrot_len;
    int             parrot_pos;
    int             parrot_prekey_done;
    uint16_t        parrot_tx_underrun_start;
    double          parrot_max_dev_khz;
    int             parrot_fb_pending;
    int             parrot_fb_grade; // 0=NO_AUDIO, 1=VERY_LOW, 2=LOW, 3=GOOD, 4=HIGH, 5=CLIPPING
    double          parrot_fb_dev_khz;
    double          parrot_fb_rms_db;
    double          parrot_fb_peak_db;

    // Spoken voice announcement playback queue (IP / DHCP telemetry over RF TX)
    int             voice_playing;
    int             voice_prekey_done;
    int16_t*        voice_buf;
    int             voice_len;
    int             voice_pos;
    uint32_t        voice_due_ms;

    // PTT / TOT / Hang / CW ID timers
    time_t          tx_start_ts;
    int             tot_tripped;
    uint32_t        last_tx_audio_ms;
    time_t          last_cw_id_ts;
    int             cw_id_activity_seen;
    uint32_t        last_keyup_activity_ms;
    int             prev_cor;
    int             prev_sql;
    uint32_t        sql_open_since_ms;
    int             courtesy_pending;
    uint32_t        courtesy_due_ms;
    int             beep_fire_pending;
    uint32_t        beep_fire_due_ms;
    int             cw_fire_pending;
    uint32_t        cw_fire_due_ms;
    char            cw_fire_text[32];
    uint32_t        parrot_due_ms;
    uint32_t        tx_hold_until_ms;
    uint32_t        rx_blank_until_ms;
    uint32_t        net_jbuf_first_ms;
    int             test_carrier_active;
    time_t          test_carrier_start_ts;
    time_t          last_rf_heal_check_ts;
    // DHCP lease auto-announce watcher (/tmp/librenode_dhcp_lease)
    int             dhcp_ip_pending;
    char            dhcp_ip_str[32];
    char            dhcp_ip_iface[24];
    uint32_t        dhcp_ip_due_ms;
    time_t          dhcp_lease_last_check_ts;
    time_t          dhcp_lease_seen_mtime;
    char            dhcp_lease_seen_seq[48];
    // Live weather cache & scheduled Time/Weather announcements
    AslWeatherData  wx_cache;
    int             wx_fetching;
    time_t          last_wx_refresh_try;
    int             last_time_sched_key;
    time_t          last_time_interval_ts;
    time_t          last_wx_interval_ts;
    int             sched_time_pending;
    int             sched_wx_pending;
    // Live RX->NET audio telemetry accumulator per keyup
    int             net_tx_frames;
    double          net_tx_sum_sq;
    int             net_tx_peak;
    double          net_tx_max_dev;
    // Live AllStar audio VU meter envelopes (0.0..1.0 normalized amplitude)
    double          net_rx_vu_env;
    uint32_t        net_rx_vu_ms;
    double          net_tx_vu_env;
    uint32_t        net_tx_vu_ms;
    char            status_msg[128];
} AllstarDaemon;

static void asl_vu_update(double* env, uint32_t* last_ms, const int16_t* pcm, int n, uint32_t now_ms) {
    if (!env || !pcm || n <= 0) return;
    double sum_sq = 0.0;
    int pk = 0;
    for (int i = 0; i < n; ++i) {
        int v = pcm[i];
        int av = v < 0 ? -v : v;
        if (av > pk) pk = av;
        sum_sq += (double)v * (double)v;
    }
    double rms = sqrt(sum_sq / (double)n) / 32768.0;
    double pkn = (double)pk / 32768.0;
    double lvl = rms * 0.70 + pkn * 0.30;
    if (lvl > 1.0) lvl = 1.0;
    if (lvl > *env) *env = lvl;
    else *env = (*env) * 0.75 + lvl * 0.25;
    if (last_ms) *last_ms = now_ms;
}

static double asl_vu_to_dbfs(double env, uint32_t last_ms, uint32_t now_ms) {
    uint32_t age = now_ms - last_ms;
    if (age >= 600U || env <= 0.001) return -60.0;
    if (age > 120U) {
        double decay = 1.0 - (double)(age - 120U) / 480.0;
        if (decay <= 0.0) return -60.0;
        env *= decay;
    }
    double db = 20.0 * log10(env > 1e-6 ? env : 1e-6);
    if (db < -60.0) db = -60.0;
    if (db > 0.0) db = 0.0;
    return db;
}

static volatile sig_atomic_t g_stop = 0;
static AllstarDaemon g_asl;

static void on_sig(int s) { (void)s; g_stop = 1; }

static int asl_get_local_ipv4(char* ip_out, size_t ip_sz, char* iface_out, size_t iface_sz) {
    if (ip_out && ip_sz > 0) ip_out[0] = '\0';
    if (iface_out && iface_sz > 0) iface_out[0] = '\0';
    struct ifaddrs* ifa = NULL;
    if (getifaddrs(&ifa) != 0 || !ifa) return 0;
    int best_score = -1;
    char best_ip[32] = "";
    char best_if[24] = "";
    for (struct ifaddrs* p = ifa; p != NULL; p = p->ifa_next) {
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        if (!(p->ifa_flags & IFF_UP)) continue;
        if (p->ifa_flags & IFF_LOOPBACK) continue;
        char buf[INET_ADDRSTRLEN] = "";
        const struct sockaddr_in* sin = (const struct sockaddr_in*)p->ifa_addr;
        if (!inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) continue;
        if (strncmp(buf, "127.", 4) == 0 || strcmp(buf, "0.0.0.0") == 0) continue;
        const char* nm = p->ifa_name ? p->ifa_name : "";
        int score = 60;
        if (strncmp(buf, "169.254.", 8) == 0) {
            score = 5;
        } else if (strcmp(nm, "eth0") == 0) {
            score = 100;
        } else if (strcmp(nm, "wlan0") == 0) {
            score = 90;
        } else if (strncmp(nm, "eth", 3) == 0 || strncmp(nm, "en", 2) == 0 ||
                   strncmp(nm, "wl", 2) == 0 || strcmp(nm, "usb1") == 0) {
            score = 80;
        } else if (strncmp(nm, "tailscale", 9) == 0) {
            score = 40;
        } else if (strcmp(nm, "usb0") == 0) {
            score = 20;
        } else if (strncmp(nm, "docker", 6) == 0 || strncmp(nm, "br-", 3) == 0 || strncmp(nm, "veth", 4) == 0) {
            score = 10;
        }
        if (p->ifa_flags & IFF_RUNNING) score += 2;
        if (score > best_score) {
            best_score = score;
            snprintf(best_ip, sizeof(best_ip), "%.31s", buf);
            snprintf(best_if, sizeof(best_if), "%.23s", nm);
        }
    }
    freeifaddrs(ifa);
    if (best_score < 0 || !best_ip[0]) return 0;
    if (ip_out && ip_sz > 0) snprintf(ip_out, ip_sz, "%s", best_ip);
    if (iface_out && iface_sz > 0) snprintf(iface_out, iface_sz, "%s", best_if);
    return 1;
}

static void asl_format_ip_cw(const char* ip, char* cw_out, size_t sz) {
    if (!cw_out || sz == 0) return;
    if (!ip || !ip[0]) {
        snprintf(cw_out, sz, "NO IP");
        return;
    }
    char clean[24];
    size_t j = 0;
    for (size_t i = 0; ip[i] && j + 1 < sizeof(clean); ++i) {
        char c = ip[i];
        if (c >= '0' && c <= '9') clean[j++] = c;
        else if (c == '.') clean[j++] = ' ';
    }
    clean[j] = '\0';
    snprintf(cw_out, sz, "IP %s", clean[0] ? clean : "NONE");
}

static void asl_voice_append_silence(AllstarDaemon* d, int ms) {
    if (!d || !d->voice_buf || ms <= 0) return;
    int n = (ms * 8000) / 1000;
    int space = ASL_VOICE_MAX_SMP - d->voice_len;
    if (n > space) n = space;
    if (n > 0) {
        memset(d->voice_buf + d->voice_len, 0, (size_t)n * sizeof(int16_t));
        d->voice_len += n;
    }
}

static int asl_valid_voice_engine(const char* s) {
    return (s && (strcmp(s, "tmc0281") == 0 || strcmp(s, "voice") == 0 || strcmp(s, "cw") == 0)) ? 1 : 0;
}

static const char* asl_voice_engine_label(const char* eng) {
    if (eng && strcmp(eng, "voice") == 0) return "Natural Voice";
    if (eng && strcmp(eng, "cw") == 0)    return "CW";
    return "TalkiePCM";
}

static int asl_voice_gap_ms(const AllstarDaemon* d) {
    int g = d ? d->cfg.voice_word_gap_ms : 55;
    if (g < 15) g = 15;
    if (g > 250) g = 250;
    return g;
}

static int asl_voice_speed_pct(const AllstarDaemon* d) {
    int spd = d ? d->cfg.voice_speed_pct : 105;
    if (spd < 65 || spd > 150) spd = 105;
    return spd;
}

// ---- Standalone Natural Spoken Voice Engine (8 kHz G.711 u-law, Piper en_US-lessac-medium) ----
static void asl_voice_append_ulaw(AllstarDaemon* d, const uint8_t* data, size_t len) {
    if (!d || !d->voice_buf || !data || len == 0) return;
    int space = ASL_VOICE_MAX_SMP - d->voice_len;
    if (space <= 0) return;
    int got = asl_voice_decode_clip_ex(data, len, d->voice_buf + d->voice_len, space, asl_voice_speed_pct(d));
    if (got > 0) d->voice_len += got;
}

static void asl_vp_append_w(AllstarDaemon* d, const uint8_t* data, size_t len, int extra_pause_ms) {
    asl_voice_append_ulaw(d, data, len);
    int gap = asl_voice_gap_ms(d) + extra_pause_ms;
    if (gap > 0) asl_voice_append_silence(d, gap);
}

static void asl_vp_append_num(AllstarDaemon* d, int n) {
    if (n < 0) {
        asl_vp_append_w(d, ASL_VP_MINUS, sizeof(ASL_VP_MINUS), 0);
        n = -n;
    }
    if (n > 999) n = 999;
    static const struct { const uint8_t* data; size_t len; } U[20] = {
        { ASL_VP_0,  sizeof(ASL_VP_0)  }, { ASL_VP_1,  sizeof(ASL_VP_1)  },
        { ASL_VP_2,  sizeof(ASL_VP_2)  }, { ASL_VP_3,  sizeof(ASL_VP_3)  },
        { ASL_VP_4,  sizeof(ASL_VP_4)  }, { ASL_VP_5,  sizeof(ASL_VP_5)  },
        { ASL_VP_6,  sizeof(ASL_VP_6)  }, { ASL_VP_7,  sizeof(ASL_VP_7)  },
        { ASL_VP_8,  sizeof(ASL_VP_8)  }, { ASL_VP_9,  sizeof(ASL_VP_9)  },
        { ASL_VP_10, sizeof(ASL_VP_10) }, { ASL_VP_11, sizeof(ASL_VP_11) },
        { ASL_VP_12, sizeof(ASL_VP_12) }, { ASL_VP_13, sizeof(ASL_VP_13) },
        { ASL_VP_14, sizeof(ASL_VP_14) }, { ASL_VP_15, sizeof(ASL_VP_15) },
        { ASL_VP_16, sizeof(ASL_VP_16) }, { ASL_VP_17, sizeof(ASL_VP_17) },
        { ASL_VP_18, sizeof(ASL_VP_18) }, { ASL_VP_19, sizeof(ASL_VP_19) }
    };
    static const struct { const uint8_t* data; size_t len; } T[10] = {
        { NULL, 0 }, { NULL, 0 },
        { ASL_VP_20, sizeof(ASL_VP_20) }, { ASL_VP_30, sizeof(ASL_VP_30) },
        { ASL_VP_40, sizeof(ASL_VP_40) }, { ASL_VP_50, sizeof(ASL_VP_50) },
        { ASL_VP_60, sizeof(ASL_VP_60) }, { ASL_VP_70, sizeof(ASL_VP_70) },
        { ASL_VP_80, sizeof(ASL_VP_80) }, { ASL_VP_90, sizeof(ASL_VP_90) }
    };
    if (n >= 100) {
        int h = n / 100;
        asl_vp_append_w(d, U[h].data, U[h].len, 0);
        asl_vp_append_w(d, ASL_VP_HUNDRED, sizeof(ASL_VP_HUNDRED), 0);
        n %= 100;
        if (n == 0) return;
    }
    if (n < 20) {
        asl_vp_append_w(d, U[n].data, U[n].len, 0);
    } else {
        int tens = n / 10;
        int ones = n % 10;
        asl_vp_append_w(d, T[tens].data, T[tens].len, 0);
        if (ones > 0) asl_vp_append_w(d, U[ones].data, U[ones].len, 0);
    }
}

static void asl_vp_append_time_locked(AllstarDaemon* d, const struct tm* lt) {
    asl_vp_append_w(d, ASL_VP_THE, sizeof(ASL_VP_THE), 0);
    asl_vp_append_w(d, ASL_VP_TIME, sizeof(ASL_VP_TIME), 0);
    asl_vp_append_w(d, ASL_VP_IS, sizeof(ASL_VP_IS), 35);
    if (d->cfg.time_use_24h) {
        if (lt->tm_hour == 0) {
            asl_vp_append_w(d, ASL_VP_0, sizeof(ASL_VP_0), 0);
            asl_vp_append_w(d, ASL_VP_0, sizeof(ASL_VP_0), 0);
        } else if (lt->tm_hour < 10) {
            asl_vp_append_w(d, ASL_VP_OH, sizeof(ASL_VP_OH), 0);
            asl_vp_append_num(d, lt->tm_hour);
        } else {
            asl_vp_append_num(d, lt->tm_hour);
        }
        if (lt->tm_min == 0) {
            asl_vp_append_w(d, ASL_VP_HUNDRED, sizeof(ASL_VP_HUNDRED), 0);
            asl_vp_append_w(d, ASL_VP_HOURS, sizeof(ASL_VP_HOURS), 0);
        } else if (lt->tm_min < 10) {
            asl_vp_append_w(d, ASL_VP_OH, sizeof(ASL_VP_OH), 0);
            asl_vp_append_num(d, lt->tm_min);
            asl_vp_append_w(d, ASL_VP_HOURS, sizeof(ASL_VP_HOURS), 0);
        } else {
            asl_vp_append_num(d, lt->tm_min);
            asl_vp_append_w(d, ASL_VP_HOURS, sizeof(ASL_VP_HOURS), 0);
        }
        if (d->cfg.time_tz_offset_min == 0) {
            asl_vp_append_w(d, ASL_VP_UTC, sizeof(ASL_VP_UTC), 0);
        }
    } else {
        int hr12 = lt->tm_hour % 12;
        if (hr12 == 0) hr12 = 12;
        asl_vp_append_num(d, hr12);
        if (lt->tm_min == 0) {
            asl_vp_append_w(d, ASL_VP_OCLOCK, sizeof(ASL_VP_OCLOCK), 0);
        } else if (lt->tm_min < 10) {
            asl_vp_append_w(d, ASL_VP_OH, sizeof(ASL_VP_OH), 0);
            asl_vp_append_num(d, lt->tm_min);
        } else {
            asl_vp_append_num(d, lt->tm_min);
        }
        if (lt->tm_hour < 12) asl_vp_append_w(d, ASL_VP_AM, sizeof(ASL_VP_AM), 0);
        else                  asl_vp_append_w(d, ASL_VP_PM, sizeof(ASL_VP_PM), 0);
    }
}

static void asl_vp_append_weather_locked(AllstarDaemon* d, const AslWeatherData* w) {
    if (!w || !w->valid) return;
    asl_vp_append_w(d, ASL_VP_CURRENT, sizeof(ASL_VP_CURRENT), 0);
    asl_vp_append_w(d, ASL_VP_WEATHER, sizeof(ASL_VP_WEATHER), 80);

    if (strcmp(w->sky, "clear") == 0)          asl_vp_append_w(d, ASL_VP_CLEAR, sizeof(ASL_VP_CLEAR), 0);
    else if (strcmp(w->sky, "scattered") == 0) asl_vp_append_w(d, ASL_VP_SCATTERED, sizeof(ASL_VP_SCATTERED), 0);
    else if (strcmp(w->sky, "broken") == 0)    asl_vp_append_w(d, ASL_VP_BROKEN, sizeof(ASL_VP_BROKEN), 0);
    else if (strcmp(w->sky, "overcast") == 0)  asl_vp_append_w(d, ASL_VP_OVERCAST, sizeof(ASL_VP_OVERCAST), 0);

    if (strcmp(w->precip, "rain") == 0)              asl_vp_append_w(d, ASL_VP_RAIN, sizeof(ASL_VP_RAIN), 0);
    else if (strcmp(w->precip, "showers") == 0)      asl_vp_append_w(d, ASL_VP_SHOWERS, sizeof(ASL_VP_SHOWERS), 0);
    else if (strcmp(w->precip, "drizzle") == 0)      asl_vp_append_w(d, ASL_VP_DRIZZLE, sizeof(ASL_VP_DRIZZLE), 0);
    else if (strcmp(w->precip, "snow") == 0)         asl_vp_append_w(d, ASL_VP_SNOW, sizeof(ASL_VP_SNOW), 0);
    else if (strcmp(w->precip, "sleet") == 0)        asl_vp_append_w(d, ASL_VP_SLEET, sizeof(ASL_VP_SLEET), 0);
    else if (strcmp(w->precip, "freezing") == 0)     asl_vp_append_w(d, ASL_VP_FREEZING, sizeof(ASL_VP_FREEZING), 0);
    else if (strcmp(w->precip, "hail") == 0)         asl_vp_append_w(d, ASL_VP_HAIL, sizeof(ASL_VP_HAIL), 0);
    else if (strcmp(w->precip, "thunderstorm") == 0) asl_vp_append_w(d, ASL_VP_THUNDERSTORM, sizeof(ASL_VP_THUNDERSTORM), 0);
    else if (strcmp(w->precip, "storm") == 0)        asl_vp_append_w(d, ASL_VP_STORM, sizeof(ASL_VP_STORM), 0);
    else if (strcmp(w->precip, "fog") == 0)          asl_vp_append_w(d, ASL_VP_FOG, sizeof(ASL_VP_FOG), 0);
    else if (strcmp(w->precip, "mist") == 0)         asl_vp_append_w(d, ASL_VP_MIST, sizeof(ASL_VP_MIST), 0);
    else if (strcmp(w->precip, "haze") == 0)         asl_vp_append_w(d, ASL_VP_HAZE, sizeof(ASL_VP_HAZE), 0);
    else if (strcmp(w->precip, "smoke") == 0)        asl_vp_append_w(d, ASL_VP_SMOKE, sizeof(ASL_VP_SMOKE), 0);

    if (w->sky[0] || w->precip[0]) asl_voice_append_silence(d, 70);

    int tval = (int)llround(d->cfg.wx_metric ? w->temp_c : w->temp_f);
    asl_vp_append_w(d, ASL_VP_TEMPERATURE, sizeof(ASL_VP_TEMPERATURE), 0);
    asl_vp_append_num(d, tval);
    asl_vp_append_w(d, ASL_VP_DEGREES, sizeof(ASL_VP_DEGREES), 0);
    if (d->cfg.wx_metric) asl_vp_append_w(d, ASL_VP_CELSIUS, sizeof(ASL_VP_CELSIUS), 60);
    else                  asl_vp_append_w(d, ASL_VP_FAHRENHEIT, sizeof(ASL_VP_FAHRENHEIT), 60);

    if (w->wind_mph >= 1.5 && w->wind_deg >= 0) {
        static const struct { const uint8_t* data; size_t len; } DIRS[8] = {
            { ASL_VP_NORTH,     sizeof(ASL_VP_NORTH)     },
            { ASL_VP_NORTHEAST, sizeof(ASL_VP_NORTHEAST) },
            { ASL_VP_EAST,      sizeof(ASL_VP_EAST)      },
            { ASL_VP_SOUTHEAST, sizeof(ASL_VP_SOUTHEAST) },
            { ASL_VP_SOUTH,     sizeof(ASL_VP_SOUTH)     },
            { ASL_VP_SOUTHWEST, sizeof(ASL_VP_SOUTHWEST) },
            { ASL_VP_WEST,      sizeof(ASL_VP_WEST)      },
            { ASL_VP_NORTHWEST, sizeof(ASL_VP_NORTHWEST) }
        };
        int idx = (((w->wind_deg + 22) % 360) / 45) & 7;
        int wspd = (int)llround(d->cfg.wx_metric ? (w->wind_mph * 1.60934) : w->wind_mph);
        if (wspd < 1) wspd = 1;
        asl_vp_append_w(d, ASL_VP_WIND, sizeof(ASL_VP_WIND), 0);
        asl_vp_append_w(d, DIRS[idx].data, DIRS[idx].len, 0);
        asl_vp_append_w(d, ASL_VP_AT, sizeof(ASL_VP_AT), 0);
        asl_vp_append_num(d, wspd);
        if (d->cfg.wx_metric) {
            asl_vp_append_w(d, ASL_VP_KILOMETERS, sizeof(ASL_VP_KILOMETERS), 0);
        } else {
            asl_vp_append_w(d, ASL_VP_MILES, sizeof(ASL_VP_MILES), 0);
        }
        asl_vp_append_w(d, ASL_VP_PER, sizeof(ASL_VP_PER), 0);
        asl_vp_append_w(d, ASL_VP_HOUR, sizeof(ASL_VP_HOUR), 0);
        if (w->wind_gust_mph >= w->wind_mph + 5.0) {
            int gspd = (int)llround(d->cfg.wx_metric ? (w->wind_gust_mph * 1.60934) : w->wind_gust_mph);
            asl_vp_append_w(d, ASL_VP_GUSTING_TO, sizeof(ASL_VP_GUSTING_TO), 0);
            asl_vp_append_num(d, gspd);
        }
    }
}

// ---- Standalone TalkiePCM TMS5220 LPC-10 Voice Engine ----
static void asl_voice_append_lpc(AllstarDaemon* d, const uint8_t* data, size_t len) {
    if (!d || !d->voice_buf || !data || len == 0) return;
    int space = ASL_VOICE_MAX_SMP - d->voice_len;
    if (space <= 0) return;
    int got = asl_lpc_decode_clip_ex(data, len, d->voice_buf + d->voice_len, space, asl_voice_speed_pct(d));
    if (got > 0) d->voice_len += got;
}

static void asl_voice_append_w(AllstarDaemon* d, const uint8_t* data, size_t len, int extra_pause_ms) {
    asl_voice_append_lpc(d, data, len);
    int gap = asl_voice_gap_ms(d) + extra_pause_ms;
    if (gap > 0) asl_voice_append_silence(d, gap);
}

static void asl_voice_append_w_num(AllstarDaemon* d, int n) {
    if (n < 0) {
        asl_voice_append_w(d, ASL_LPC_W_MINUS, sizeof(ASL_LPC_W_MINUS), 0);
        n = -n;
    }
    if (n > 999) n = 999;
    static const struct { const uint8_t* data; size_t len; } U[20] = {
        { ASL_LPC_W_0,  sizeof(ASL_LPC_W_0)  }, { ASL_LPC_W_1,  sizeof(ASL_LPC_W_1)  },
        { ASL_LPC_W_2,  sizeof(ASL_LPC_W_2)  }, { ASL_LPC_W_3,  sizeof(ASL_LPC_W_3)  },
        { ASL_LPC_W_4,  sizeof(ASL_LPC_W_4)  }, { ASL_LPC_W_5,  sizeof(ASL_LPC_W_5)  },
        { ASL_LPC_W_6,  sizeof(ASL_LPC_W_6)  }, { ASL_LPC_W_7,  sizeof(ASL_LPC_W_7)  },
        { ASL_LPC_W_8,  sizeof(ASL_LPC_W_8)  }, { ASL_LPC_W_9,  sizeof(ASL_LPC_W_9)  },
        { ASL_LPC_W_10, sizeof(ASL_LPC_W_10) }, { ASL_LPC_W_11, sizeof(ASL_LPC_W_11) },
        { ASL_LPC_W_12, sizeof(ASL_LPC_W_12) }, { ASL_LPC_W_13, sizeof(ASL_LPC_W_13) },
        { ASL_LPC_W_14, sizeof(ASL_LPC_W_14) }, { ASL_LPC_W_15, sizeof(ASL_LPC_W_15) },
        { ASL_LPC_W_16, sizeof(ASL_LPC_W_16) }, { ASL_LPC_W_17, sizeof(ASL_LPC_W_17) },
        { ASL_LPC_W_18, sizeof(ASL_LPC_W_18) }, { ASL_LPC_W_19, sizeof(ASL_LPC_W_19) }
    };
    static const struct { const uint8_t* data; size_t len; } T[10] = {
        { NULL, 0 }, { NULL, 0 },
        { ASL_LPC_W_20, sizeof(ASL_LPC_W_20) }, { ASL_LPC_W_30, sizeof(ASL_LPC_W_30) },
        { ASL_LPC_W_40, sizeof(ASL_LPC_W_40) }, { ASL_LPC_W_50, sizeof(ASL_LPC_W_50) },
        { ASL_LPC_W_60, sizeof(ASL_LPC_W_60) }, { ASL_LPC_W_70, sizeof(ASL_LPC_W_70) },
        { ASL_LPC_W_80, sizeof(ASL_LPC_W_80) }, { ASL_LPC_W_90, sizeof(ASL_LPC_W_90) }
    };
    if (n >= 100) {
        int h = n / 100;
        asl_voice_append_w(d, U[h].data, U[h].len, 0);
        asl_voice_append_w(d, ASL_LPC_W_HUNDRED, sizeof(ASL_LPC_W_HUNDRED), 0);
        n %= 100;
        if (n == 0) return;
    }
    if (n < 20) {
        asl_voice_append_w(d, U[n].data, U[n].len, 0);
    } else {
        int tens = n / 10;
        int ones = n % 10;
        asl_voice_append_w(d, T[tens].data, T[tens].len, 0);
        if (ones > 0) asl_voice_append_w(d, U[ones].data, U[ones].len, 0);
    }
}

static void asl_local_tm(time_t now, int tz_offset_min, struct tm* out) {
    time_t adj = now + (time_t)tz_offset_min * 60;
    gmtime_r(&adj, out);
}

static int asl_in_quiet_hours(int hr, int start_hr, int end_hr) {
    if (start_hr == end_hr) return 0;
    if (start_hr < end_hr) return (hr >= start_hr && hr < end_hr) ? 1 : 0;
    return (hr >= start_hr || hr < end_hr) ? 1 : 0;
}

static void asl_voice_append_time_locked(AllstarDaemon* d, const struct tm* lt) {
    asl_voice_append_w(d, ASL_LPC_W_THE, sizeof(ASL_LPC_W_THE), 0);
    asl_voice_append_w(d, ASL_LPC_W_TIME, sizeof(ASL_LPC_W_TIME), 0);
    asl_voice_append_w(d, ASL_LPC_W_IS, sizeof(ASL_LPC_W_IS), 35);
    if (d->cfg.time_use_24h) {
        if (lt->tm_hour == 0) {
            asl_voice_append_w(d, ASL_LPC_W_0, sizeof(ASL_LPC_W_0), 0);
            asl_voice_append_w(d, ASL_LPC_W_0, sizeof(ASL_LPC_W_0), 0);
        } else if (lt->tm_hour < 10) {
            asl_voice_append_w(d, ASL_LPC_W_OH, sizeof(ASL_LPC_W_OH), 0);
            asl_voice_append_w_num(d, lt->tm_hour);
        } else {
            asl_voice_append_w_num(d, lt->tm_hour);
        }
        if (lt->tm_min == 0) {
            asl_voice_append_w(d, ASL_LPC_W_HUNDRED, sizeof(ASL_LPC_W_HUNDRED), 0);
            asl_voice_append_w(d, ASL_LPC_W_HOURS, sizeof(ASL_LPC_W_HOURS), 0);
        } else if (lt->tm_min < 10) {
            asl_voice_append_w(d, ASL_LPC_W_OH, sizeof(ASL_LPC_W_OH), 0);
            asl_voice_append_w_num(d, lt->tm_min);
            asl_voice_append_w(d, ASL_LPC_W_HOURS, sizeof(ASL_LPC_W_HOURS), 0);
        } else {
            asl_voice_append_w_num(d, lt->tm_min);
            asl_voice_append_w(d, ASL_LPC_W_HOURS, sizeof(ASL_LPC_W_HOURS), 0);
        }
        if (d->cfg.time_tz_offset_min == 0) {
            asl_voice_append_w(d, ASL_LPC_W_GREENWICH, sizeof(ASL_LPC_W_GREENWICH), 0);
        }
    } else {
        int hr12 = lt->tm_hour % 12;
        if (hr12 == 0) hr12 = 12;
        asl_voice_append_w_num(d, hr12);
        if (lt->tm_min == 0) {
            asl_voice_append_w(d, ASL_LPC_W_OCLOCK, sizeof(ASL_LPC_W_OCLOCK), 0);
        } else if (lt->tm_min < 10) {
            asl_voice_append_w(d, ASL_LPC_W_OH, sizeof(ASL_LPC_W_OH), 0);
            asl_voice_append_w_num(d, lt->tm_min);
        } else {
            asl_voice_append_w_num(d, lt->tm_min);
        }
        if (lt->tm_hour < 12) asl_voice_append_w(d, ASL_LPC_W_AM, sizeof(ASL_LPC_W_AM), 0);
        else                  asl_voice_append_w(d, ASL_LPC_W_PM, sizeof(ASL_LPC_W_PM), 0);
    }
}

static void asl_voice_append_weather_locked(AllstarDaemon* d, const AslWeatherData* w) {
    if (!w || !w->valid) return;
    asl_voice_append_w(d, ASL_LPC_W_CURRENT, sizeof(ASL_LPC_W_CURRENT), 0);
    asl_voice_append_w(d, ASL_LPC_W_WEATHER, sizeof(ASL_LPC_W_WEATHER), 80);

    if (strcmp(w->sky, "clear") == 0)          asl_voice_append_w(d, ASL_LPC_W_CLEAR, sizeof(ASL_LPC_W_CLEAR), 0);
    else if (strcmp(w->sky, "scattered") == 0) asl_voice_append_w(d, ASL_LPC_W_SCATTERED, sizeof(ASL_LPC_W_SCATTERED), 0);
    else if (strcmp(w->sky, "broken") == 0)    asl_voice_append_w(d, ASL_LPC_W_BROKEN, sizeof(ASL_LPC_W_BROKEN), 0);
    else if (strcmp(w->sky, "overcast") == 0)  asl_voice_append_w(d, ASL_LPC_W_OVERCAST, sizeof(ASL_LPC_W_OVERCAST), 0);

    if (strcmp(w->precip, "rain") == 0)              asl_voice_append_w(d, ASL_LPC_W_RAIN, sizeof(ASL_LPC_W_RAIN), 0);
    else if (strcmp(w->precip, "showers") == 0)      asl_voice_append_w(d, ASL_LPC_W_SHOWERS, sizeof(ASL_LPC_W_SHOWERS), 0);
    else if (strcmp(w->precip, "drizzle") == 0)      asl_voice_append_w(d, ASL_LPC_W_DRIZZLE, sizeof(ASL_LPC_W_DRIZZLE), 0);
    else if (strcmp(w->precip, "snow") == 0)         asl_voice_append_w(d, ASL_LPC_W_SNOW, sizeof(ASL_LPC_W_SNOW), 0);
    else if (strcmp(w->precip, "sleet") == 0)        asl_voice_append_w(d, ASL_LPC_W_SLEET, sizeof(ASL_LPC_W_SLEET), 0);
    else if (strcmp(w->precip, "freezing") == 0)     asl_voice_append_w(d, ASL_LPC_W_FREEZING, sizeof(ASL_LPC_W_FREEZING), 0);
    else if (strcmp(w->precip, "hail") == 0)         asl_voice_append_w(d, ASL_LPC_W_HAIL, sizeof(ASL_LPC_W_HAIL), 0);
    else if (strcmp(w->precip, "thunderstorm") == 0) asl_voice_append_w(d, ASL_LPC_W_THUNDERSTORM, sizeof(ASL_LPC_W_THUNDERSTORM), 0);
    else if (strcmp(w->precip, "storm") == 0)        asl_voice_append_w(d, ASL_LPC_W_STORM, sizeof(ASL_LPC_W_STORM), 0);
    else if (strcmp(w->precip, "fog") == 0)          asl_voice_append_w(d, ASL_LPC_W_FOG, sizeof(ASL_LPC_W_FOG), 0);
    else if (strcmp(w->precip, "mist") == 0)         asl_voice_append_w(d, ASL_LPC_W_MIST, sizeof(ASL_LPC_W_MIST), 0);
    else if (strcmp(w->precip, "haze") == 0)         asl_voice_append_w(d, ASL_LPC_W_HAZE, sizeof(ASL_LPC_W_HAZE), 0);
    else if (strcmp(w->precip, "smoke") == 0)        asl_voice_append_w(d, ASL_LPC_W_SMOKE, sizeof(ASL_LPC_W_SMOKE), 0);

    if (w->sky[0] || w->precip[0]) asl_voice_append_silence(d, 70);

    int tval = (int)llround(d->cfg.wx_metric ? w->temp_c : w->temp_f);
    asl_voice_append_w(d, ASL_LPC_W_TEMPERATURE, sizeof(ASL_LPC_W_TEMPERATURE), 0);
    asl_voice_append_w_num(d, tval);
    asl_voice_append_w(d, ASL_LPC_W_DEGREES, sizeof(ASL_LPC_W_DEGREES), 0);
    if (d->cfg.wx_metric) asl_voice_append_w(d, ASL_LPC_W_CELSIUS, sizeof(ASL_LPC_W_CELSIUS), 60);
    else                  asl_voice_append_w(d, ASL_LPC_W_FAHRENHEIT, sizeof(ASL_LPC_W_FAHRENHEIT), 60);

    if (w->wind_mph >= 1.5 && w->wind_deg >= 0) {
        static const struct { const uint8_t* data; size_t len; } DIRS[8] = {
            { ASL_LPC_W_NORTH,     sizeof(ASL_LPC_W_NORTH)     },
            { ASL_LPC_W_NORTHEAST, sizeof(ASL_LPC_W_NORTHEAST) },
            { ASL_LPC_W_EAST,      sizeof(ASL_LPC_W_EAST)      },
            { ASL_LPC_W_SOUTHEAST, sizeof(ASL_LPC_W_SOUTHEAST) },
            { ASL_LPC_W_SOUTH,     sizeof(ASL_LPC_W_SOUTH)     },
            { ASL_LPC_W_SOUTHWEST, sizeof(ASL_LPC_W_SOUTHWEST) },
            { ASL_LPC_W_WEST,      sizeof(ASL_LPC_W_WEST)      },
            { ASL_LPC_W_NORTHWEST, sizeof(ASL_LPC_W_NORTHWEST) }
        };
        int idx = (((w->wind_deg + 22) % 360) / 45) & 7;
        int wspd = (int)llround(d->cfg.wx_metric ? (w->wind_mph * 1.60934) : w->wind_mph);
        if (wspd < 1) wspd = 1;
        asl_voice_append_w(d, ASL_LPC_W_WIND, sizeof(ASL_LPC_W_WIND), 0);
        asl_voice_append_w(d, DIRS[idx].data, DIRS[idx].len, 0);
        asl_voice_append_w(d, ASL_LPC_W_AT, sizeof(ASL_LPC_W_AT), 0);
        asl_voice_append_w_num(d, wspd);
        if (!d->cfg.wx_metric) {
            asl_voice_append_w(d, ASL_LPC_W_MILES, sizeof(ASL_LPC_W_MILES), 0);
            asl_voice_append_w(d, ASL_LPC_W_PER, sizeof(ASL_LPC_W_PER), 0);
            asl_voice_append_w(d, ASL_LPC_W_HOUR, sizeof(ASL_LPC_W_HOUR), 0);
        }
        if (w->wind_gust_mph >= w->wind_mph + 5.0) {
            int gspd = (int)llround(d->cfg.wx_metric ? (w->wind_gust_mph * 1.60934) : w->wind_gust_mph);
            asl_voice_append_w(d, ASL_LPC_W_GUSTING_TO, sizeof(ASL_LPC_W_GUSTING_TO), 0);
            asl_voice_append_w_num(d, gspd);
        }
    }
}

static void* asl_wx_fetch_thread(void* arg) {
    AllstarDaemon* d = (AllstarDaemon*)arg;
    pthread_mutex_lock(&d->lock);
    AllstarConfig cfg_copy = d->cfg;
    int sim = d->fpga.sim_mode;
    pthread_mutex_unlock(&d->lock);

    AslWeatherData res;
    int rc = asl_wx_fetch(&cfg_copy, sim, &res);

    pthread_mutex_lock(&d->lock);
    if (rc == 0) {
        d->wx_cache = res;
    } else {
        snprintf(d->wx_cache.error, sizeof(d->wx_cache.error), "%.127s", res.error);
        if (!d->wx_cache.valid || (time(NULL) - d->wx_cache.fetched_ts) > 10800) {
            d->wx_cache.valid = 0;
        }
    }
    d->wx_fetching = 0;
    pthread_mutex_unlock(&d->lock);
    return NULL;
}

static void asl_wx_start_async_locked(AllstarDaemon* d) {
    if (d->wx_fetching) return;
    d->wx_fetching = 1;
    d->last_wx_refresh_try = time(NULL);
    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&tid, &attr, asl_wx_fetch_thread, d) != 0) {
        d->wx_fetching = 0;
    }
    pthread_attr_destroy(&attr);
}

static void asl_trigger_time_announce_locked(AllstarDaemon* d, int include_wx, const char* tag,
                                             char* msg_out, size_t msg_sz) {
    struct tm lt;
    asl_local_tm(time(NULL), d->cfg.time_tz_offset_min, &lt);
    char tstr[32];
    if (d->cfg.time_use_24h) {
        snprintf(tstr, sizeof(tstr), "%02d:%02d%s", lt.tm_hour, lt.tm_min,
                 d->cfg.time_tz_offset_min == 0 ? " UTC" : "");
    } else {
        int h12 = lt.tm_hour % 12;
        if (h12 == 0) h12 = 12;
        snprintf(tstr, sizeof(tstr), "%d:%02d %s", h12, lt.tm_min, lt.tm_hour < 12 ? "AM" : "PM");
    }
    if (d->cfg.tx_inhibit) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "%s: %s (TX inhibited)", tag ? tag : "Time", tstr);
        return;
    }
    uint32_t now_ms = asl_now_ms();
    const char* t_eng = d->cfg.time_voice_engine[0] ? d->cfg.time_voice_engine : "tmc0281";
    const char* w_eng = d->cfg.wx_voice_engine[0]   ? d->cfg.wx_voice_engine   : "tmc0281";
    int t_cw = (strcmp(t_eng, "cw") == 0);
    int w_cw = (strcmp(w_eng, "cw") == 0);
    int do_wx = (include_wx && d->wx_cache.valid);

    if (!t_cw && d->voice_buf) {
        d->voice_len = 0;
        d->voice_pos = 0;
        asl_voice_append_silence(d, 120);
        if (strcmp(t_eng, "voice") == 0) asl_vp_append_time_locked(d, &lt);
        else                             asl_voice_append_time_locked(d, &lt);
        if (do_wx && !w_cw) {
            asl_voice_append_silence(d, 220);
            if (strcmp(w_eng, "voice") == 0) asl_vp_append_weather_locked(d, &d->wx_cache);
            else                             asl_voice_append_weather_locked(d, &d->wx_cache);
        } else if (do_wx && w_cw) {
            // Separate CW weather follows immediately after spoken time finishes
            d->sched_wx_pending = 1;
        }
        asl_voice_append_silence(d, 140);
        d->voice_playing     = 1;
        d->voice_prekey_done = 0;
        d->voice_due_ms      = now_ms + (d->fpga.ptt_state ? 40U : 220U);
        allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
        d->last_tx_audio_ms  = now_ms;
        d->tx_hold_until_ms  = now_ms + 300U;
        if (msg_out && msg_sz > 0) {
            if (do_wx) snprintf(msg_out, msg_sz, "%s: %s (%s) + WX %.0f%s (%s)",
                                tag ? tag : "Time", tstr, asl_voice_engine_label(t_eng),
                                d->cfg.wx_metric ? d->wx_cache.temp_c : d->wx_cache.temp_f,
                                d->cfg.wx_metric ? "C" : "F", asl_voice_engine_label(w_eng));
            else       snprintf(msg_out, msg_sz, "%s: %s (%s)",
                                tag ? tag : "Time", tstr, asl_voice_engine_label(t_eng));
        }
        return;
    }
    char cw[32];
    if (do_wx && w_cw) {
        snprintf(cw, sizeof(cw), "%02d%02d WX %.0f%s", lt.tm_hour, lt.tm_min,
                 d->cfg.wx_metric ? d->wx_cache.temp_c : d->wx_cache.temp_f,
                 d->cfg.wx_metric ? "C" : "F");
    } else {
        snprintf(cw, sizeof(cw), "%02d%02d", lt.tm_hour, lt.tm_min);
        if (do_wx && !w_cw) d->sched_wx_pending = 1;
    }
    int was_ptt = d->fpga.ptt_state;
    uint32_t lead_ms = was_ptt ? 40U : 240U;
    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
    d->cw_fire_pending = 1;
    d->cw_fire_due_ms  = now_ms + lead_ms;
    snprintf(d->cw_fire_text, sizeof(d->cw_fire_text), "%.31s", cw);
    d->last_tx_audio_ms = now_ms;
    d->tx_hold_until_ms = now_ms + lead_ms + 300U;
    if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "%s: %s (CW: %s)", tag ? tag : "Time", tstr, cw);
}

static void asl_trigger_weather_announce_locked(AllstarDaemon* d, const char* tag,
                                                char* msg_out, size_t msg_sz) {
    if (!d->wx_cache.valid) {
        asl_wx_start_async_locked(d);
        if (msg_out && msg_sz > 0) {
            snprintf(msg_out, msg_sz, "%s: Weather not cached yet (fetching from %s)",
                     tag ? tag : "Weather", d->cfg.wx_source[0] ? d->cfg.wx_source : "nws_metar");
        }
        return;
    }
    if (d->cfg.tx_inhibit) {
        if (msg_out && msg_sz > 0) {
            snprintf(msg_out, msg_sz, "%.24s: %.80s (TX inhibited)", tag ? tag : "Weather", d->wx_cache.summary);
        }
        return;
    }
    uint32_t now_ms = asl_now_ms();
    const char* w_eng = d->cfg.wx_voice_engine[0] ? d->cfg.wx_voice_engine : "tmc0281";
    int use_cw = (strcmp(w_eng, "cw") == 0);
    if (!use_cw && d->voice_buf) {
        d->voice_len = 0;
        d->voice_pos = 0;
        asl_voice_append_silence(d, 120);
        if (strcmp(w_eng, "voice") == 0) asl_vp_append_weather_locked(d, &d->wx_cache);
        else                             asl_voice_append_weather_locked(d, &d->wx_cache);
        asl_voice_append_silence(d, 140);
        d->voice_playing     = 1;
        d->voice_prekey_done = 0;
        d->voice_due_ms      = now_ms + (d->fpga.ptt_state ? 40U : 220U);
        allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
        d->last_tx_audio_ms  = now_ms;
        d->tx_hold_until_ms  = now_ms + 300U;
        if (msg_out && msg_sz > 0) {
            snprintf(msg_out, msg_sz, "%.24s: %.76s (%s)",
                     tag ? tag : "Weather", d->wx_cache.summary, asl_voice_engine_label(w_eng));
        }
        return;
    }
    char cw[32];
    snprintf(cw, sizeof(cw), "WX %.0f%s %s %.0f",
             d->cfg.wx_metric ? d->wx_cache.temp_c : d->wx_cache.temp_f,
             d->cfg.wx_metric ? "C" : "F",
             asl_wx_compass_short(d->wx_cache.wind_deg),
             d->cfg.wx_metric ? (d->wx_cache.wind_mph * 1.60934) : d->wx_cache.wind_mph);
    int was_ptt = d->fpga.ptt_state;
    uint32_t lead_ms = was_ptt ? 40U : 240U;
    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
    d->cw_fire_pending = 1;
    d->cw_fire_due_ms  = now_ms + lead_ms;
    snprintf(d->cw_fire_text, sizeof(d->cw_fire_text), "%.31s", cw);
    d->last_tx_audio_ms = now_ms;
    d->tx_hold_until_ms = now_ms + lead_ms + 300U;
    if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "%s: %s (CW)", tag ? tag : "Weather", cw);
}

static void asl_trigger_ip_announce_locked(AllstarDaemon* d, const char* override_ip,
                                           const char* override_iface, int is_dhcp, const char* tag,
                                           char* msg_out, size_t msg_sz) {
    char ip[32] = "", ifn[24] = "";
    if (override_ip && override_ip[0]) {
        snprintf(ip, sizeof(ip), "%.31s", override_ip);
        if (override_iface && override_iface[0]) snprintf(ifn, sizeof(ifn), "%.23s", override_iface);
    } else {
        (void)asl_get_local_ipv4(ip, sizeof(ip), ifn, sizeof(ifn));
    }
    if (d->cfg.tx_inhibit) {
        if (msg_out && msg_sz > 0) {
            snprintf(msg_out, msg_sz, "%s: %s%s%s (TX inhibited)",
                     tag ? tag : "IP", ip[0] ? ip : "none",
                     ifn[0] ? " on " : "", ifn[0] ? ifn : "");
        }
        return;
    }
    uint32_t now_ms = asl_now_ms();
    const char* i_eng = d->cfg.ip_voice_engine[0] ? d->cfg.ip_voice_engine : "tmc0281";
    int use_cw = (strcmp(i_eng, "cw") == 0);
    int use_ulaw = (strcmp(i_eng, "voice") == 0);
    if (!use_cw && d->voice_buf) {
        d->voice_len = 0;
        d->voice_pos = 0;
        asl_voice_append_silence(d, 120);
        if (!ip[0]) {
            if (use_ulaw) {
                asl_voice_append_ulaw(d, ASL_VP_NO_NETWORK, sizeof(ASL_VP_NO_NETWORK));
            } else {
                asl_voice_append_lpc(d, ASL_LPC_NO, sizeof(ASL_LPC_NO));
                asl_voice_append_silence(d, 70);
                asl_voice_append_lpc(d, ASL_LPC_LINE, sizeof(ASL_LPC_LINE));
            }
        } else {
            if (is_dhcp) {
                if (use_ulaw) {
                    asl_voice_append_ulaw(d, ASL_VP_DHCP, sizeof(ASL_VP_DHCP));
                } else {
                    asl_voice_append_lpc(d, ASL_LPC_D, sizeof(ASL_LPC_D));
                    asl_voice_append_silence(d, 40);
                    asl_voice_append_lpc(d, ASL_LPC_H, sizeof(ASL_LPC_H));
                    asl_voice_append_silence(d, 40);
                    asl_voice_append_lpc(d, ASL_LPC_C, sizeof(ASL_LPC_C));
                    asl_voice_append_silence(d, 40);
                    asl_voice_append_lpc(d, ASL_LPC_P, sizeof(ASL_LPC_P));
                }
                asl_voice_append_silence(d, 150);
            }
            if (use_ulaw) {
                asl_voice_append_ulaw(d, ASL_VP_IP_ADDRESS, sizeof(ASL_VP_IP_ADDRESS));
            } else {
                asl_voice_append_lpc(d, ASL_LPC_I, sizeof(ASL_LPC_I));
                asl_voice_append_silence(d, 40);
                asl_voice_append_lpc(d, ASL_LPC_P, sizeof(ASL_LPC_P));
                asl_voice_append_silence(d, 70);
                asl_voice_append_lpc(d, ASL_LPC_NUMBER, sizeof(ASL_LPC_NUMBER));
            }
            int wg = asl_voice_gap_ms(d);
            int dg = (wg * 7) / 10;
            if (dg < 20) dg = 20;
            asl_voice_append_silence(d, wg + 70);
            for (const char* p = ip; *p; ++p) {
                if (use_ulaw) {
                    AslVoiceClip clip = asl_voice_digit(*p);
                    if (clip.data && clip.len > 0) {
                        if (*p == '.') asl_voice_append_silence(d, wg + 15);
                        asl_voice_append_ulaw(d, clip.data, clip.len);
                        asl_voice_append_silence(d, (*p == '.') ? (wg + 55) : dg);
                    }
                } else {
                    AslLpcClip clip = asl_lpc_digit(*p);
                    if (clip.data && clip.len > 0) {
                        if (*p == '.') asl_voice_append_silence(d, wg + 15);
                        asl_voice_append_lpc(d, clip.data, clip.len);
                        asl_voice_append_silence(d, (*p == '.') ? (wg + 55) : dg);
                    }
                }
            }
        }
        asl_voice_append_silence(d, 140);
        d->voice_playing     = 1;
        d->voice_prekey_done = 0;
        d->voice_due_ms      = now_ms + (d->fpga.ptt_state ? 40U : 220U);
        allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
        d->last_tx_audio_ms  = now_ms;
        d->tx_hold_until_ms  = now_ms + 300U;
        if (msg_out && msg_sz > 0) {
            snprintf(msg_out, msg_sz, "%s: %s%s%s (%s)",
                     tag ? tag : "IP", ip[0] ? ip : "none",
                     ifn[0] ? " on " : "", ifn[0] ? ifn : "",
                     asl_voice_engine_label(i_eng));
        }
        return;
    }
    // Fallback to hardware CW only if voice buffer allocation failed
    char cw[32];
    asl_format_ip_cw(ip, cw, sizeof(cw));
    int was_ptt = d->fpga.ptt_state;
    uint32_t lead_ms = was_ptt ? 40U : 240U;
    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
    d->cw_fire_pending = 1;
    d->cw_fire_due_ms  = now_ms + lead_ms;
    snprintf(d->cw_fire_text, sizeof(d->cw_fire_text), "%.31s", cw);
    d->last_tx_audio_ms = now_ms;
    d->tx_hold_until_ms = now_ms + lead_ms + 300U;
    if (msg_out && msg_sz > 0) {
        snprintf(msg_out, msg_sz, "%s: %s%s%s (CW: %s)",
                 tag ? tag : "IP", ip[0] ? ip : "none",
                 ifn[0] ? " on " : "", ifn[0] ? ifn : "", cw);
    }
}

static void dtmf_log_push(AllstarDaemon* d, const char* source, const char* digits, const char* result);

// Local Parrot (*55) 55553-style audio level & FM deviation analyzer + standalone feedback engine
static const char* asl_parrot_grade_name(int grade) {
    switch (grade) {
        case 0: return "NO AUDIO";
        case 1: return "VERY LOW";
        case 2: return "LOW";
        case 3: return "GOOD";
        case 4: return "HIGH";
        case 5: return "CLIPPING";
        default: return "GOOD";
    }
}

static void asl_parrot_analyze_and_prep_locked(AllstarDaemon* d, int start, int count) {
    if (!d || !d->parrot_buf || count <= 0) return;
    double tot_sq = 0.0;
    double act_sq = 0.0;
    int act_smp = 0;
    int clip_cnt = 0;
    int pk = 0;

    // Evaluate 20 ms (160-sample) frames so pauses between words don't bias active speech RMS low
    for (int off = 0; off < count; off += 160) {
        int n = (count - off < 160) ? (count - off) : 160;
        double fsq = 0.0;
        int fclip = 0;
        for (int i = 0; i < n; ++i) {
            int v = d->parrot_buf[start + off + i];
            int av = v < 0 ? -v : v;
            if (av > pk) pk = av;
            if (av >= 31500) fclip++;
            fsq += (double)v * (double)v;
        }
        tot_sq += fsq;
        double frms = sqrt(fsq / (double)n);
        // Active speech gate: > -42 dBFS (~260)
        if (frms >= 260.0) {
            act_sq += fsq;
            act_smp += n;
            clip_cnt += fclip;
        }
    }
    double rms = (act_smp >= 320) ? sqrt(act_sq / (double)act_smp) : sqrt(tot_sq / (double)count);
    double rms_db = 20.0 * log10(fmax(1.0, rms) / 32768.0);
    double peak_db = 20.0 * log10(fmax(1.0, (double)pk) / 32768.0);
    double clip_ratio = (act_smp > 0) ? ((double)clip_cnt / (double)act_smp) : 0.0;
    double dev_khz = d->parrot_max_dev_khz;
    double dev_clip_lim = d->cfg.bw_narrow ? 2.65 : 4.85;
    double dev_high_lim = d->cfg.bw_narrow ? 2.30 : 4.30;

    int grade = 3; // GOOD
    if (act_smp < 320 || rms_db < -38.0 || peak_db < -28.0) {
        grade = 0; // NO_AUDIO
    } else if (clip_ratio > 0.004 || dev_khz > dev_clip_lim) {
        grade = 5; // CLIPPING
    } else if (rms_db > -10.5 || peak_db >= -1.2 || dev_khz > dev_high_lim) {
        grade = 4; // HIGH
    } else if (rms_db < -26.0 && peak_db < -14.0) {
        grade = 1; // VERY_LOW
    } else if (rms_db < -20.0 && peak_db < -8.0) {
        grade = 2; // LOW
    } else {
        grade = 3; // GOOD
    }

    d->parrot_fb_grade   = grade;
    d->parrot_fb_dev_khz = dev_khz;
    d->parrot_fb_rms_db  = rms_db;
    d->parrot_fb_peak_db = peak_db;
    d->parrot_fb_pending = d->cfg.parrot_feedback_en ? 1 : 0;

    char rep[128];
    if (dev_khz >= 0.25) {
        snprintf(rep, sizeof(rep), "Parrot (*55): Audio %s · Peak %.1f kHz · RMS %.1f dBFS%s",
                 asl_parrot_grade_name(grade), dev_khz, rms_db,
                 d->cfg.parrot_feedback_en ? "" : " (voice report muted)");
    } else {
        snprintf(rep, sizeof(rep), "Parrot (*55): Audio %s · RMS %.1f dBFS · Peak %.1f dBFS%s",
                 asl_parrot_grade_name(grade), rms_db, peak_db,
                 d->cfg.parrot_feedback_en ? "" : " (voice report muted)");
    }
    fprintf(stderr, "allstar: parrot RX %.2fs (%d smp) grade=%s rms=%.1f dBFS peak=%.1f dBFS dev=%.2f kHz clip=%.2f%%\n",
            count / 8000.0, count, asl_parrot_grade_name(grade), rms_db, peak_db, dev_khz, clip_ratio * 100.0);
    dtmf_log_push(d, "parrot", "*55", rep);
    snprintf(d->status_msg, sizeof(d->status_msg), "%.127s", rep);
}

static void asl_trigger_parrot_feedback_locked(AllstarDaemon* d) {
    if (!d || !d->cfg.parrot_feedback_en || d->cfg.tx_inhibit) return;
    uint32_t now_ms = asl_now_ms();
    const char* p_eng = d->cfg.parrot_voice_engine[0] ? d->cfg.parrot_voice_engine : "voice";
    int grade = d->parrot_fb_grade;
    double dev = d->parrot_fb_dev_khz;
    int dev10 = (int)llround(dev * 10.0);
    if (dev10 < 0) dev10 = 0;
    if (dev10 > 99) dev10 = 99;
    int dw = dev10 / 10;
    int df = dev10 % 10;

    if (strcmp(p_eng, "cw") == 0) {
        char cw[32];
        const char* tag = (grade == 0) ? "NO AUD" :
                          (grade == 1) ? "VLOW" :
                          (grade == 2) ? "LOW" :
                          (grade == 3) ? "OK" :
                          (grade == 4) ? "HIGH" : "CLIP";
        if (grade > 0 && dev10 >= 3) snprintf(cw, sizeof(cw), "%s %d.%dK", tag, dw, df);
        else                         snprintf(cw, sizeof(cw), "%s", tag);
        int was_ptt = d->fpga.ptt_state;
        uint32_t lead_ms = was_ptt ? 120U : 240U;
        allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
        d->cw_fire_pending = 1;
        d->cw_fire_due_ms  = now_ms + lead_ms;
        snprintf(d->cw_fire_text, sizeof(d->cw_fire_text), "%.31s", cw);
        d->last_tx_audio_ms = now_ms;
        d->tx_hold_until_ms = now_ms + lead_ms + 300U;
        return;
    }

    if (!d->voice_buf) return;
    d->voice_len = 0;
    d->voice_pos = 0;
    asl_voice_append_silence(d, 260); // Crisp pause after user's playback while keeping PTT held

    if (strcmp(p_eng, "voice") == 0) {
        switch (grade) {
            case 0: asl_vp_append_w(d, ASL_VP_PARROT_NO_AUDIO, sizeof(ASL_VP_PARROT_NO_AUDIO), 40); break;
            case 1: asl_vp_append_w(d, ASL_VP_PARROT_VERY_LOW, sizeof(ASL_VP_PARROT_VERY_LOW), 40); break;
            case 2: asl_vp_append_w(d, ASL_VP_PARROT_LOW,      sizeof(ASL_VP_PARROT_LOW),      40); break;
            case 3: asl_vp_append_w(d, ASL_VP_PARROT_GOOD,     sizeof(ASL_VP_PARROT_GOOD),     40); break;
            case 4: asl_vp_append_w(d, ASL_VP_PARROT_HIGH,     sizeof(ASL_VP_PARROT_HIGH),     40); break;
            default:asl_vp_append_w(d, ASL_VP_PARROT_CLIPPING, sizeof(ASL_VP_PARROT_CLIPPING), 40); break;
        }
        if (grade > 0 && dev10 >= 3) {
            asl_voice_append_silence(d, 130);
            asl_vp_append_w(d, ASL_VP_PEAK_DEV, sizeof(ASL_VP_PEAK_DEV), 0);
            asl_vp_append_num(d, dw);
            asl_vp_append_w(d, ASL_VP_POINT, sizeof(ASL_VP_POINT), 0);
            asl_vp_append_num(d, df);
            asl_vp_append_w(d, ASL_VP_KHZ, sizeof(ASL_VP_KHZ), 0);
        }
    } else {
        // Standalone TalkiePCM TMS5220 parrot report
        switch (grade) {
            case 0:
                asl_voice_append_w(d, ASL_LPC_W_TEST, sizeof(ASL_LPC_W_TEST), 0);
                asl_voice_append_w(d, ASL_LPC_W_FAIL, sizeof(ASL_LPC_W_FAIL), 40);
                break;
            case 1:
            case 2:
                asl_voice_append_w(d, ASL_LPC_W_CHECK, sizeof(ASL_LPC_W_CHECK), 0);
                asl_voice_append_w(d, ASL_LPC_W_LOW,   sizeof(ASL_LPC_W_LOW),   40);
                break;
            case 3:
                asl_voice_append_w(d, ASL_LPC_W_CHECK, sizeof(ASL_LPC_W_CHECK), 0);
                asl_voice_append_w(d, ASL_LPC_W_PASS,  sizeof(ASL_LPC_W_PASS),  40);
                break;
            case 4:
                asl_voice_append_w(d, ASL_LPC_W_CHECK, sizeof(ASL_LPC_W_CHECK), 0);
                asl_voice_append_w(d, ASL_LPC_W_HIGH,  sizeof(ASL_LPC_W_HIGH),  40);
                break;
            default:
                asl_voice_append_w(d, ASL_LPC_W_CAUTION, sizeof(ASL_LPC_W_CAUTION), 0);
                asl_voice_append_w(d, ASL_LPC_W_OVER,    sizeof(ASL_LPC_W_OVER),    0);
                asl_voice_append_w(d, ASL_LPC_W_RANGE,   sizeof(ASL_LPC_W_RANGE),   40);
                break;
        }
        if (grade > 0 && dev10 >= 3) {
            asl_voice_append_silence(d, 130);
            asl_voice_append_w_num(d, dw);
            asl_voice_append_w(d, ASL_LPC_W_POINT, sizeof(ASL_LPC_W_POINT), 0);
            asl_voice_append_w_num(d, df);
            asl_voice_append_w(d, ASL_LPC_W_KILO,  sizeof(ASL_LPC_W_KILO),  0);
            asl_voice_append_w(d, ASL_LPC_W_HERTZ, sizeof(ASL_LPC_W_HERTZ), 0);
        }
    }
    asl_voice_append_silence(d, 140);
    d->voice_playing     = 1;
    d->voice_prekey_done = d->fpga.ptt_state ? 1 : 0; // Seamless single-TX continuation!
    d->voice_due_ms      = now_ms + (d->fpga.ptt_state ? 0U : 220U);
    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
    d->last_tx_audio_ms  = now_ms;
    d->tx_hold_until_ms  = now_ms + 300U;
}

static void asl_poll_dhcp_lease_locked(AllstarDaemon* d, time_t now, uint32_t now_ms) {
    if ((now - d->dhcp_lease_last_check_ts) < 2) return;
    d->dhcp_lease_last_check_ts = now;
    const char* path = getenv("LIBRENODE_DHCP_LEASE_FILE");
    if (!path || !path[0]) path = "/tmp/librenode_dhcp_lease";
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0) return;
    if (d->dhcp_lease_seen_mtime != 0 && st.st_mtime == d->dhcp_lease_seen_mtime) return;
    FILE* f = fopen(path, "rb");
    if (!f) return;
    char line[128] = "";
    if (!fgets(line, sizeof(line), f)) { fclose(f); return; }
    fclose(f);
    char ip[32] = "", ifn[24] = "", seq[48] = "";
    int nf = sscanf(line, "%31s %23s %47s", ip, ifn, seq);
    if (nf < 1) return;
    struct in_addr ina;
    if (inet_pton(AF_INET, ip, &ina) != 1) return;
    d->dhcp_lease_seen_mtime = st.st_mtime;
    char key[48];
    snprintf(key, sizeof(key), "%.23s:%.22s", ip, seq[0] ? seq : "0");
    if (strcmp(key, d->dhcp_lease_seen_seq) == 0) return;
    snprintf(d->dhcp_lease_seen_seq, sizeof(d->dhcp_lease_seen_seq), "%.47s", key);
    if (!d->cfg.announce_ip_on_dhcp) return;
    d->dhcp_ip_pending = 1;
    snprintf(d->dhcp_ip_str, sizeof(d->dhcp_ip_str), "%.31s", ip);
    snprintf(d->dhcp_ip_iface, sizeof(d->dhcp_ip_iface), "%.23s", ifn[0] ? ifn : "eth0");
    d->dhcp_ip_due_ms = now_ms + 3000U;
}

static int asl_valid_ipv4(const char* s) {
    if (!s || !s[0]) return 0;
    struct in_addr ina;
    return inet_pton(AF_INET, s, &ina) == 1;
}

static int asl_valid_netmask(const char* s) {
    if (!s || !s[0]) return 0;
    struct in_addr ina;
    if (inet_pton(AF_INET, s, &ina) != 1) return 0;
    uint32_t m = ntohl(ina.s_addr);
    if (m == 0 || m == 0xFFFFFFFFU) return 0;
    uint32_t inv = ~m;
    return ((inv & (inv + 1U)) == 0);
}

static int asl_netmask_to_prefix(const char* s) {
    struct in_addr ina;
    if (!s || inet_pton(AF_INET, s, &ina) != 1) return 24;
    uint32_t m = ntohl(ina.s_addr);
    int pfx = 0;
    while (m & 0x80000000U) { pfx++; m <<= 1; }
    return (pfx > 0 && pfx < 32) ? pfx : 24;
}

static int asl_valid_hostname(const char* s) {
    if (!s || !s[0]) return 0;
    size_t n = strlen(s);
    if (n > 32) return 0;
    if (s[0] == '-' || s[n - 1] == '-') return 0;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-')) return 0;
    }
    return 1;
}

static int asl_run_exec_capture(const char* prog, char* const argv[], char* out, size_t out_sz) {
    if (out && out_sz > 0) out[0] = '\0';
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(pfd[1]);
        for (int fd = 3; fd < 256; ++fd) close(fd);
        execvp(prog, argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t pos = 0;
    if (out && out_sz > 1) {
        ssize_t r;
        while ((r = read(pfd[0], out + pos, out_sz - 1 - pos)) > 0) {
            pos += (size_t)r;
            if (pos + 1 >= out_sz) break;
        }
        out[pos] = '\0';
        while (pos > 0 && (out[pos - 1] == '\n' || out[pos - 1] == '\r' || out[pos - 1] == ' ')) {
            out[--pos] = '\0';
        }
    }
    close(pfd[0]);
    int st = 0;
    (void)waitpid(pid, &st, 0);
    return (WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : -1;
}

static int asl_fw_getenv(const char* key, char* out, size_t out_sz) {
    if (out && out_sz > 0) out[0] = '\0';
    if (access("/usr/sbin/fw_printenv", X_OK) != 0) return -1;
    char kbuf[64];
    snprintf(kbuf, sizeof(kbuf), "%.63s", key);
    char* argv[] = { (char*)"/usr/sbin/fw_printenv", (char*)"-n", kbuf, NULL };
    return asl_run_exec_capture("/usr/sbin/fw_printenv", argv, out, out_sz);
}

static int asl_fw_setenv(const char* key, const char* val) {
    if (access("/usr/sbin/fw_setenv", X_OK) != 0) return -1;
    char kbuf[64], vbuf[128];
    snprintf(kbuf, sizeof(kbuf), "%.63s", key);
    if (val && val[0]) {
        snprintf(vbuf, sizeof(vbuf), "%.127s", val);
        char* argv[] = { (char*)"/usr/sbin/fw_setenv", kbuf, vbuf, NULL };
        return asl_run_exec_capture("/usr/sbin/fw_setenv", argv, NULL, 0);
    } else {
        char* argv[] = { (char*)"/usr/sbin/fw_setenv", kbuf, NULL };
        return asl_run_exec_capture("/usr/sbin/fw_setenv", argv, NULL, 0);
    }
}

static void asl_get_iface_ipv4_mask(const char* ifname, char* ip_out, size_t ip_sz, char* mask_out, size_t mask_sz) {
    if (ip_out && ip_sz > 0) ip_out[0] = '\0';
    if (mask_out && mask_sz > 0) mask_out[0] = '\0';
    struct ifaddrs* ifa = NULL;
    if (getifaddrs(&ifa) != 0 || !ifa) return;
    for (struct ifaddrs* p = ifa; p != NULL; p = p->ifa_next) {
        if (!p->ifa_name || strcmp(p->ifa_name, ifname) != 0) continue;
        if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
        const struct sockaddr_in* sin = (const struct sockaddr_in*)p->ifa_addr;
        if (ip_out && ip_sz > 0) inet_ntop(AF_INET, &sin->sin_addr, ip_out, (socklen_t)ip_sz);
        if (mask_out && mask_sz > 0 && p->ifa_netmask && p->ifa_netmask->sa_family == AF_INET) {
            const struct sockaddr_in* sm = (const struct sockaddr_in*)p->ifa_netmask;
            inet_ntop(AF_INET, &sm->sin_addr, mask_out, (socklen_t)mask_sz);
        }
        break;
    }
    freeifaddrs(ifa);
}

static void asl_get_iface_gw(const char* pref_if, char* gw_out, size_t gw_sz) {
    if (gw_out && gw_sz > 0) gw_out[0] = '\0';
    FILE* f = fopen("/proc/net/route", "r");
    if (!f) return;
    char line[256];
    if (!fgets(line, sizeof(line), f)) { fclose(f); return; } // header
    char fallback_gw[32] = "";
    while (fgets(line, sizeof(line), f)) {
        char iface[32];
        unsigned long dest = 0, gw = 0, flags = 0;
        if (sscanf(line, "%31s %lx %lx %lx", iface, &dest, &gw, &flags) == 4) {
            if (dest == 0 && (flags & 0x2) && gw != 0) {
                struct in_addr ina;
                ina.s_addr = (uint32_t)gw;
                char tmp[32] = "";
                if (inet_ntop(AF_INET, &ina, tmp, sizeof(tmp))) {
                    if (pref_if && strcmp(iface, pref_if) == 0) {
                        snprintf(gw_out, gw_sz, "%s", tmp);
                        fclose(f);
                        return;
                    }
                    if (!fallback_gw[0]) snprintf(fallback_gw, sizeof(fallback_gw), "%s", tmp);
                }
            }
        }
    }
    fclose(f);
    if (fallback_gw[0] && gw_out && gw_sz > 0) snprintf(gw_out, gw_sz, "%s", fallback_gw);
}

static void asl_read_sysfs_str(const char* path, char* out, size_t sz) {
    if (out && sz > 0) out[0] = '\0';
    FILE* f = fopen(path, "r");
    if (!f) return;
    if (fgets(out, (int)sz, f)) {
        size_t n = strlen(out);
        while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' ')) out[--n] = '\0';
    }
    fclose(f);
}

typedef struct {
    char eth_mode[16];      // "dhcp" or "static"
    char static_ip[32];
    char static_netmask[32];
    char static_gateway[32];
    char hostname[40];
} AslNetCfg;

static void asl_net_cfg_load(AslNetCfg* nc, int sim_mode) {
    memset(nc, 0, sizeof(*nc));
    snprintf(nc->eth_mode, sizeof(nc->eth_mode), "dhcp");
    snprintf(nc->static_netmask, sizeof(nc->static_netmask), "255.255.255.0");
    snprintf(nc->hostname, sizeof(nc->hostname), "librenode");

    if (sim_mode || access("/usr/sbin/fw_printenv", X_OK) != 0) {
        char p[256];
        snprintf(p, sizeof(p), "%s/network_cfg.json", allstar_cfg_dir());
        FILE* f = fopen(p, "rb");
        if (f) {
            char buf[1024];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            buf[n] = '\0';
            fclose(f);
            (void)asl_jstr(buf, "eth_mode", nc->eth_mode, sizeof(nc->eth_mode));
            (void)asl_jstr(buf, "static_ip", nc->static_ip, sizeof(nc->static_ip));
            (void)asl_jstr(buf, "static_netmask", nc->static_netmask, sizeof(nc->static_netmask));
            (void)asl_jstr(buf, "static_gateway", nc->static_gateway, sizeof(nc->static_gateway));
            (void)asl_jstr(buf, "hostname", nc->hostname, sizeof(nc->hostname));
        }
        return;
    }
    char ip[32] = "", nm[32] = "", gw[32] = "", hn[40] = "";
    if (asl_fw_getenv("ipaddr_eth", ip, sizeof(ip)) == 0 && ip[0] &&
        strcmp(ip, "dhcp") != 0 && strcmp(ip, "AP") != 0 && asl_valid_ipv4(ip)) {
        snprintf(nc->eth_mode, sizeof(nc->eth_mode), "static");
        snprintf(nc->static_ip, sizeof(nc->static_ip), "%.31s", ip);
    }
    if (asl_fw_getenv("netmask_eth", nm, sizeof(nm)) == 0 && asl_valid_netmask(nm)) {
        snprintf(nc->static_netmask, sizeof(nc->static_netmask), "%.31s", nm);
    }
    if (asl_fw_getenv("gateway_eth", gw, sizeof(gw)) == 0 && asl_valid_ipv4(gw)) {
        snprintf(nc->static_gateway, sizeof(nc->static_gateway), "%.31s", gw);
    }
    if (asl_fw_getenv("hostname", hn, sizeof(hn)) == 0 && asl_valid_hostname(hn)) {
        snprintf(nc->hostname, sizeof(nc->hostname), "%.39s", hn);
    } else {
        asl_read_sysfs_str("/etc/hostname", hn, sizeof(hn));
        if (asl_valid_hostname(hn)) snprintf(nc->hostname, sizeof(nc->hostname), "%.39s", hn);
    }
}

static int asl_net_cfg_save(const AslNetCfg* nc, int sim_mode) {
    // Always persist a readable copy under cfg_dir
    char p[256];
    snprintf(p, sizeof(p), "%s/network_cfg.json", allstar_cfg_dir());
    FILE* f = fopen(p, "wb");
    if (f) {
        fprintf(f, "{\"eth_mode\":\"%s\",\"static_ip\":\"%s\",\"static_netmask\":\"%s\",\"static_gateway\":\"%s\",\"hostname\":\"%s\"}\n",
                nc->eth_mode, nc->static_ip, nc->static_netmask, nc->static_gateway, nc->hostname);
        fclose(f);
    }
    if (sim_mode || access("/usr/sbin/fw_setenv", X_OK) != 0) return 0;
    if (strcmp(nc->eth_mode, "static") == 0) {
        if (asl_fw_setenv("ipaddr_eth", nc->static_ip) != 0) return -1;
        (void)asl_fw_setenv("netmask_eth", nc->static_netmask[0] ? nc->static_netmask : "255.255.255.0");
        (void)asl_fw_setenv("gateway_eth", nc->static_gateway);
    } else {
        // Clear ipaddr_eth so S40network & ifplugd use DHCP on boot/replug
        (void)asl_fw_setenv("ipaddr_eth", "");
        (void)asl_fw_setenv("gateway_eth", "");
    }
    if (nc->hostname[0] && asl_valid_hostname(nc->hostname)) {
        (void)asl_fw_setenv("hostname", nc->hostname);
    }
    return 0;
}

static void asl_net_apply_eth0_bg(const AslNetCfg* nc, int dhcp_fallback_en) {
    // Detached child applies eth0 change ~1s after HTTP 200 response so client receives reply cleanly
    pid_t pid = fork();
    if (pid != 0) return;
    if (fork() != 0) _exit(0);
    setsid();
    for (int fd = 3; fd < 256; ++fd) close(fd);
    sleep(1);
    if (nc->hostname[0] && asl_valid_hostname(nc->hostname)) {
        FILE* hf = fopen("/etc/hostname", "wb");
        if (hf) { fprintf(hf, "%s\n", nc->hostname); fclose(hf); }
        char hbuf[40];
        snprintf(hbuf, sizeof(hbuf), "%.39s", nc->hostname);
        char* hargv[] = { (char*)"/bin/hostname", hbuf, NULL };
        (void)asl_run_exec_capture("/bin/hostname", hargv, NULL, 0);
    }
    // Rewrite only the eth0 stanza in /etc/network/interfaces cleanly (preserve lo, usb0, usb1, wlan0)
    char mac[32] = "";
    asl_read_sysfs_str("/sys/class/net/eth0/address", mac, sizeof(mac));
    FILE* inf = fopen("/etc/network/interfaces", "r");
    char outbuf[4096];
    size_t opos = 0;
    int in_eth0 = 0, wrote_eth0 = 0;
    if (inf) {
        char line[256];
        while (fgets(line, sizeof(line), inf)) {
            if (strncmp(line, "auto eth0", 9) == 0 || strncmp(line, "iface eth0 ", 11) == 0) {
                in_eth0 = 1;
                if (!wrote_eth0) {
                    wrote_eth0 = 1;
                    if (strcmp(nc->eth_mode, "static") == 0) {
                        opos += (size_t)snprintf(outbuf + opos, sizeof(outbuf) - opos,
                            "auto eth0\niface eth0 inet static\n\taddress %s\n\tnetmask %s\n",
                            nc->static_ip, nc->static_netmask[0] ? nc->static_netmask : "255.255.255.0");
                        if (nc->static_gateway[0]) {
                            opos += (size_t)snprintf(outbuf + opos, sizeof(outbuf) - opos, "\tgateway %s\n", nc->static_gateway);
                        }
                        if (mac[0]) {
                            opos += (size_t)snprintf(outbuf + opos, sizeof(outbuf) - opos, "\thwaddress ether %s\n", mac);
                        }
                    } else {
                        opos += (size_t)snprintf(outbuf + opos, sizeof(outbuf) - opos,
                            "auto eth0\niface eth0 inet dhcp\n");
                        if (mac[0]) {
                            opos += (size_t)snprintf(outbuf + opos, sizeof(outbuf) - opos, "\thwaddress ether %s\n", mac);
                        }
                    }
                }
                continue;
            }
            if (in_eth0) {
                if (line[0] == '\t' || line[0] == ' ') continue;
                in_eth0 = 0;
            }
            if (opos + strlen(line) + 1 < sizeof(outbuf)) {
                memcpy(outbuf + opos, line, strlen(line));
                opos += strlen(line);
                outbuf[opos] = '\0';
            }
        }
        fclose(inf);
        if (wrote_eth0) {
            FILE* wf = fopen("/etc/network/interfaces", "wb");
            if (wf) { fwrite(outbuf, 1, opos, wf); fclose(wf); }
        }
    }
    // Stop any running udhcpc on eth0
    FILE* pf = fopen("/var/run/udhcpc.eth0.pid", "r");
    if (pf) {
        int upid = 0;
        if (fscanf(pf, "%d", &upid) == 1 && upid > 1) kill((pid_t)upid, SIGTERM);
        fclose(pf);
        unlink("/var/run/udhcpc.eth0.pid");
    }
    unlink("/tmp/librenode_dhcp_fallback");
    if (strcmp(nc->eth_mode, "static") == 0) {
        char cidr[48];
        snprintf(cidr, sizeof(cidr), "%s/%d", nc->static_ip, asl_netmask_to_prefix(nc->static_netmask));
        char* f_argv[] = { (char*)"ip", (char*)"addr", (char*)"flush", (char*)"dev", (char*)"eth0", NULL };
        char* a_argv[] = { (char*)"ip", (char*)"addr", (char*)"add", cidr, (char*)"dev", (char*)"eth0", NULL };
        char* u_argv[] = { (char*)"ip", (char*)"link", (char*)"set", (char*)"eth0", (char*)"up", NULL };
        (void)asl_run_exec_capture("ip", f_argv, NULL, 0);
        (void)asl_run_exec_capture("ip", a_argv, NULL, 0);
        (void)asl_run_exec_capture("ip", u_argv, NULL, 0);
        if (nc->static_gateway[0]) {
            char gwbuf[32];
            snprintf(gwbuf, sizeof(gwbuf), "%.31s", nc->static_gateway);
            char* r_argv[] = { (char*)"ip", (char*)"route", (char*)"replace", (char*)"default", (char*)"via", gwbuf, (char*)"dev", (char*)"eth0", NULL };
            (void)asl_run_exec_capture("ip", r_argv, NULL, 0);
        }
        if (dhcp_fallback_en && access("/etc/init.d/S99librenode", X_OK) == 0) {
            char* fb_argv[] = { (char*)"/etc/init.d/S99librenode", (char*)"dhcp-fallback", NULL };
            (void)asl_run_exec_capture("/etc/init.d/S99librenode", fb_argv, NULL, 0);
        }
    } else {
        char hopt[64];
        snprintf(hopt, sizeof(hopt), "hostname:%s", nc->hostname[0] ? nc->hostname : "librenode");
        char* u_argv[] = {
            (char*)"/sbin/udhcpc", (char*)"-i", (char*)"eth0", (char*)"-x", hopt,
            (char*)"-s", (char*)"/usr/share/udhcpc/default.script",
            (char*)"-p", (char*)"/var/run/udhcpc.eth0.pid", (char*)"-b", NULL
        };
        (void)asl_run_exec_capture("/sbin/udhcpc", u_argv, NULL, 0);
    }
    _exit(0);
}

static int asl_is_ui_path(const char* path) {
    if (!path) return 0;
    return strcmp(path, "/") == 0 ||
           strcmp(path, "/index.html") == 0 ||
           strcmp(path, "/allstar_node") == 0 ||
           strcmp(path, "/allstar_rf") == 0 ||
           strcmp(path, "/allstar_links") == 0 ||
           strcmp(path, "/allstar_dtmf") == 0 ||
           strcmp(path, "/announcements") == 0 ||
           strcmp(path, "/network") == 0 ||
           strcmp(path, "/security") == 0 ||
           strcmp(path, "/guide") == 0;
}

static void dtmf_log_push(AllstarDaemon* d, const char* source, const char* digits, const char* result) {
    if (d->dtmf_log_cnt >= ASL_DTMF_LOG_MAX) {
        memmove(&d->dtmf_log[0], &d->dtmf_log[1], sizeof(DtmfLogEntry) * (ASL_DTMF_LOG_MAX - 1));
        d->dtmf_log_cnt = ASL_DTMF_LOG_MAX - 1;
    }
    DtmfLogEntry* e = &d->dtmf_log[d->dtmf_log_cnt++];
    e->ts = time(NULL);
    snprintf(e->source, sizeof(e->source), "%.15s", source);
    snprintf(e->digits, sizeof(e->digits), "%.31s", digits);
    snprintf(e->result, sizeof(e->result), "%.95s", result);
}

// Execute a single DTMF command string (built-in app_rpt commands + user custom macros)
// Caller must hold d->lock!
static void allstar_exec_dtmf_locked(AllstarDaemon* d, const char* source, const char* raw_cmd) {
    if (!raw_cmd || !raw_cmd[0]) return;
    char cmd[32];
    size_t clen = 0;
    for (const char* p = raw_cmd; *p && clen + 1 < sizeof(cmd); ++p) {
        char c = (char)toupper((unsigned char)*p);
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'D') || c == '*' || c == '#') {
            cmd[clen++] = c;
        }
    }
    cmd[clen] = '\0';
    // Strip trailing '#' terminator if present
    while (clen > 1 && cmd[clen - 1] == '#') cmd[--clen] = '\0';
    if (!cmd[0]) return;

    // Optional PIN check for RF-originated commands
    if (strcmp(source, "rf_hw") == 0 && d->cfg.dtmf_pin[0]) {
        size_t plen = strlen(d->cfg.dtmf_pin);
        if (strncmp(cmd, d->cfg.dtmf_pin, plen) != 0) {
            dtmf_log_push(d, source, cmd, "Rejected (DTMF PIN mismatch)");
            return;
        }
        memmove(cmd, cmd + plen, strlen(cmd + plen) + 1);
    }

    char msg[128] = "";

    // 1. Check user-defined custom DTMF macros first (highest priority!)
    for (int i = 0; i < d->cfg.macro_cnt; ++i) {
        const AllstarDtmfMacro* m = &d->cfg.macros[i];
        if (!m->enabled || strcmp(m->code, cmd) != 0) continue;
        if (strcmp(m->action, "connect_allstar") == 0) {
            char err[96] = "";
            if (allstar_net_connect(&d->net, &d->cfg, PEER_NET_ALLSTAR, m->target, 0, m->label, err, sizeof(err)) == 0)
                snprintf(msg, sizeof(msg), "Macro '%s': Connected AllStar %s", m->label, m->target);
            else
                snprintf(msg, sizeof(msg), "Macro '%s' failed: %s", m->label, err);
        } else if (strcmp(m->action, "monitor_allstar") == 0) {
            char err[96] = "";
            if (allstar_net_connect(&d->net, &d->cfg, PEER_NET_ALLSTAR, m->target, 1, m->label, err, sizeof(err)) == 0)
                snprintf(msg, sizeof(msg), "Macro '%s': Monitoring AllStar %s", m->label, m->target);
            else
                snprintf(msg, sizeof(msg), "Macro '%s' failed: %s", m->label, err);
        } else if (strcmp(m->action, "connect_echolink") == 0) {
            char err[96] = "";
            if (allstar_net_connect(&d->net, &d->cfg, PEER_NET_ECHOLINK, m->target, 0, m->label, err, sizeof(err)) == 0)
                snprintf(msg, sizeof(msg), "Macro '%s': Connected EchoLink %s", m->label, m->target);
            else
                snprintf(msg, sizeof(msg), "Macro '%s' failed: %s", m->label, err);
        } else if (strcmp(m->action, "disconnect_node") == 0) {
            int rem = allstar_net_disconnect(&d->net, m->target);
            snprintf(msg, sizeof(msg), "Macro '%s': Disconnected %d link(s)", m->label, rem);
        } else if (strcmp(m->action, "disconnect_all") == 0) {
            int rem = allstar_net_disconnect(&d->net, "all");
            snprintf(msg, sizeof(msg), "Macro '%s': Disconnected all (%d link(s))", m->label, rem);
        } else if (strcmp(m->action, "switch_preset") == 0) {
            int idx = atoi(m->target);
            if (idx >= 0 && idx < d->cfg.preset_cnt) {
                const AllstarRfPreset* pr = &d->cfg.presets[idx];
                d->cfg.rx_freq_mhz = pr->rx_freq_mhz;
                d->cfg.tx_freq_mhz = pr->tx_freq_mhz;
                d->cfg.rx_ctcss_hz = pr->rx_ctcss_hz;
                d->cfg.tx_ctcss_hz = pr->tx_ctcss_hz;
                d->cfg.rx_dcs_code = pr->rx_dcs_code;
                d->cfg.tx_dcs_code = pr->tx_dcs_code;
                d->cfg.bw_narrow   = pr->bw_narrow;
                snprintf(d->cfg.sql_mode, sizeof(d->cfg.sql_mode), "%s", pr->sql_mode);
                allstar_fpga_apply_config(&d->fpga, &d->cfg);
                (void)allstar_config_save(&d->cfg);
                snprintf(msg, sizeof(msg), "Macro '%s': Switched RF to %s (%.4f MHz)", m->label, pr->label, pr->rx_freq_mhz);
            } else {
                snprintf(msg, sizeof(msg), "Macro '%s': Preset #%d not found", m->label, idx);
            }
        } else if (strcmp(m->action, "parrot_test") == 0) {
            d->parrot_armed = 1;
            d->parrot_len = 0;
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, "PARROT");
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
            snprintf(msg, sizeof(msg), "Macro '%s': RF Parrot armed — key HT and speak!", m->label);
        } else if (strcmp(m->action, "cw_id") == 0) {
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, d->cfg.cw_id_text);
            d->last_cw_id_ts = time(NULL);
            d->cw_id_activity_seen = 0;
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
            snprintf(msg, sizeof(msg), "Macro '%s': Triggered CW ID '%s'", m->label, d->cfg.cw_id_text);
        } else if (strcmp(m->action, "announce_status") == 0) {
            int cnt = 0;
            for (int k = 0; k < ASL_MAX_PEERS; ++k) if (d->net.peers[k].active) cnt++;
            char cw[32];
            snprintf(cw, sizeof(cw), "LINK %d", cnt);
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, cw);
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
            snprintf(msg, sizeof(msg), "Macro '%s': Announced %d active link(s)", m->label, cnt);
        } else if (strcmp(m->action, "announce_ip") == 0) {
            asl_trigger_ip_announce_locked(d, NULL, NULL, 0, "Macro IP", msg, sizeof(msg));
        } else if (strcmp(m->action, "announce_time") == 0) {
            asl_trigger_time_announce_locked(d, d->cfg.wx_announce_en && d->cfg.wx_with_time_en, "Macro Time", msg, sizeof(msg));
        } else if (strcmp(m->action, "announce_weather") == 0) {
            asl_trigger_weather_announce_locked(d, "Macro Weather", msg, sizeof(msg));
        } else if (strcmp(m->action, "toggle_tx_inhibit") == 0) {
            d->cfg.tx_inhibit = !d->cfg.tx_inhibit;
            if (d->cfg.tx_inhibit) allstar_fpga_set_ptt(&d->fpga, &d->cfg, 0);
            allstar_fpga_apply_config(&d->fpga, &d->cfg);
            (void)allstar_config_save(&d->cfg);
            snprintf(msg, sizeof(msg), "Macro '%s': TX Inhibit = %s", m->label, d->cfg.tx_inhibit ? "ON" : "OFF");
        }
        dtmf_log_push(d, source, cmd, msg);
        snprintf(d->status_msg, sizeof(d->status_msg), "%.127s", msg);
        return;
    }

    // 2. Standard app_rpt / SHARI built-in DTMF commands
    if (strcmp(cmd, "*73") == 0 || strcmp(cmd, "*71") == 0) {
        if (!d->cfg.dtmf_allow_disconnect) {
            snprintf(msg, sizeof(msg), "Blocked: disconnect commands disabled");
        } else {
            int rem = allstar_net_disconnect(&d->net, "all");
            snprintf(msg, sizeof(msg), "Disconnected all nodes (%d)", rem);
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, "DISC");
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
        }
    } else if (strncmp(cmd, "*1", 2) == 0 && cmd[2]) {
        if (!d->cfg.dtmf_allow_disconnect) {
            snprintf(msg, sizeof(msg), "Blocked: *1 disconnect disabled");
        } else {
            int rem = allstar_net_disconnect(&d->net, cmd + 2);
            snprintf(msg, sizeof(msg), "Disconnect node %s (%d removed)", cmd + 2, rem);
        }
    } else if (strncmp(cmd, "*2", 2) == 0 && cmd[2]) {
        if (!d->cfg.dtmf_allow_connect) {
            snprintf(msg, sizeof(msg), "Blocked: *2 monitor connect disabled");
        } else {
            char err[96] = "";
            if (allstar_net_connect(&d->net, &d->cfg, PEER_NET_ALLSTAR, cmd + 2, 1, NULL, err, sizeof(err)) == 0)
                snprintf(msg, sizeof(msg), "Monitor-only connected AllStar %s", cmd + 2);
            else
                snprintf(msg, sizeof(msg), "Monitor connect %s failed: %s", cmd + 2, err);
        }
    } else if (strncmp(cmd, "*3", 2) == 0 && cmd[2]) {
        if (!d->cfg.dtmf_allow_connect) {
            snprintf(msg, sizeof(msg), "Blocked: *3 connect disabled");
        } else {
            const char* tgt = cmd + 2;
            char err[96] = "";
            // Standard app_rpt convention: *33xxxxxx (7 digits starting with 3) dials EchoLink!
            if (tgt[0] == '3' && strlen(tgt) == 7) {
                const char* el_node = tgt + 1;
                while (el_node[0] == '0' && el_node[1]) el_node++;
                if (allstar_net_connect(&d->net, &d->cfg, PEER_NET_ECHOLINK, el_node, 0, NULL, err, sizeof(err)) == 0)
                    snprintf(msg, sizeof(msg), "Connected EchoLink node %s", el_node);
                else
                    snprintf(msg, sizeof(msg), "EchoLink connect %s failed: %s", el_node, err);
            } else {
                if (allstar_net_connect(&d->net, &d->cfg, PEER_NET_ALLSTAR, tgt, 0, NULL, err, sizeof(err)) == 0)
                    snprintf(msg, sizeof(msg), "Connected AllStar node %s (transceive)", tgt);
                else
                    snprintf(msg, sizeof(msg), "AllStar connect %s failed: %s", tgt, err);
            }
        }
    } else if (strcmp(cmd, "*55") == 0) {
        if (!d->cfg.dtmf_allow_parrot) {
            snprintf(msg, sizeof(msg), "Blocked: *55 RF parrot disabled");
        } else {
            d->parrot_armed = 1;
            d->parrot_len = 0;
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, "P");
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
            snprintf(msg, sizeof(msg), "RF Parrot armed (*55) — key HT and speak");
        }
    } else if (strcmp(cmd, "*70") == 0) {
        if (!d->cfg.dtmf_allow_status) {
            snprintf(msg, sizeof(msg), "Blocked: *70 status disabled");
        } else {
            int cnt = 0;
            for (int k = 0; k < ASL_MAX_PEERS; ++k) if (d->net.peers[k].active) cnt++;
            char cw[32];
            snprintf(cw, sizeof(cw), "LINK %d", cnt);
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, cw);
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
            snprintf(msg, sizeof(msg), "Status (*70): %d active link(s)", cnt);
        }
    } else if (strcmp(cmd, "*80") == 0) {
        if (!d->cfg.dtmf_allow_cwid) {
            snprintf(msg, sizeof(msg), "Blocked: *80 CW ID disabled");
        } else {
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            allstar_fpga_trigger_cw(&d->fpga, &d->cfg, d->cfg.cw_id_text);
            d->last_cw_id_ts = time(NULL);
            d->cw_id_activity_seen = 0;
            d->last_tx_audio_ms = asl_now_ms();
            d->tx_hold_until_ms = d->last_tx_audio_ms + 250;
            snprintf(msg, sizeof(msg), "Sent CW ID (*80): %s", d->cfg.cw_id_text);
        }
    } else if (strcmp(cmd, "*81") == 0) {
        if (!d->cfg.dtmf_allow_status) {
            snprintf(msg, sizeof(msg), "Blocked: *81 time announce disabled");
        } else {
            asl_trigger_time_announce_locked(d, 0, "Time (*81)", msg, sizeof(msg));
        }
    } else if (strcmp(cmd, "*82") == 0 || strcmp(cmd, "*A1") == 0) {
        if (!d->cfg.dtmf_allow_status) {
            snprintf(msg, sizeof(msg), "Blocked: %s IP announce disabled", cmd);
        } else {
            asl_trigger_ip_announce_locked(d, NULL, NULL, 0, "IP (*82)", msg, sizeof(msg));
        }
    } else if (strcmp(cmd, "*83") == 0 || strcmp(cmd, "*A2") == 0) {
        if (!d->cfg.dtmf_allow_status) {
            snprintf(msg, sizeof(msg), "Blocked: %s weather announce disabled", cmd);
        } else {
            asl_trigger_weather_announce_locked(d, "Weather (*83)", msg, sizeof(msg));
        }
    } else {
        snprintf(msg, sizeof(msg), "Unknown DTMF command '%s'", cmd);
    }

    dtmf_log_push(d, source, cmd, msg);
    snprintf(d->status_msg, sizeof(d->status_msg), "%.127s", msg);
}

static void asl_write_wav_8k(const char* path, const int16_t* pcm, int n) {
    if (!path || !*path || !pcm || n <= 0) return;
    FILE* f = fopen(path, "wb");
    if (!f) return;
    uint32_t data_sz = (uint32_t)n * 2U;
    uint32_t riff_sz = 36U + data_sz;
    uint32_t sr = 8000U, br = 16000U, fmt_sz = 16U;
    uint16_t pcm_fmt = 1U, ch = 1U, align = 2U, bps = 16U;
    fwrite("RIFF", 1, 4, f); fwrite(&riff_sz, 4, 1, f); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); fwrite(&fmt_sz, 4, 1, f); fwrite(&pcm_fmt, 2, 1, f);
    fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bps, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data_sz, 4, 1, f);
    fwrite(pcm, 2, (size_t)n, f);
    fclose(f);
}

static void asl_append_raw_pcm(const char* env_name, const int16_t* pcm, int n) {
    if (!pcm || n <= 0) return;
    const char* p = getenv(env_name);
    if (!p || !*p) return;
    FILE* f = fopen(p, "ab");
    if (!f) return;
    fwrite(pcm, sizeof(int16_t), (size_t)n, f);
    fclose(f);
}

// ----------------------------------------------------------------------------
// Real-Time DSP / Audio / PTT / DTMF Worker Thread (10 ms tick = 80 samples)
// ----------------------------------------------------------------------------
static void* allstar_dsp_thread(void* arg) {
    AllstarDaemon* d = (AllstarDaemon*)arg;
    int16_t rx_pcm[240];
    int16_t tx_pcm[384];
    int rx_accum = 0;

    while (!g_stop) {
        usleep(5000); // 5 ms tick (40 samples @ 8 kSPS -> smooth zero-underrun FIFO pumping)
        pthread_mutex_lock(&d->lock);
        uint32_t now_ms = asl_now_ms();
        time_t now = time(NULL);

        // 1. Poll FPGA telemetry & network sockets
        allstar_fpga_read_status(&d->fpga, &d->hw_st);
        if (d->hw_st.sql_open && !d->prev_sql) {
            d->sql_open_since_ms = now_ms;
        }
        d->prev_sql = d->hw_st.sql_open;
        allstar_net_try_register(&d->net, &d->cfg);
        allstar_net_poll(&d->net, &d->cfg);

        // 1b. Every 2 s when idle, verify AD9361 wasn't retuned externally via IIO
        if (!d->fpga.sim_mode && !d->fpga.ptt_state && (now - d->last_rf_heal_check_ts) >= 2) {
            d->last_rf_heal_check_ts = now;
            if (allstar_fpga_check_and_heal(&d->fpga, &d->cfg)) {
                snprintf(d->status_msg, sizeof(d->status_msg),
                         "Auto-restored AD9361 RF config (%.4f MHz) after external retune",
                         d->cfg.rx_freq_mhz);
            }
        }

        // Half-duplex simplex RX blanking: while we are transmitting (plus 300 ms post-PTT
        // decay), ignore our own TX->RX RF leakage so we never echo our own TX to AllStar,
        // never chop incoming AllStar voice, and never ping-pong courtesy beeps on unkey!
        if (d->fpga.ptt_state || d->hw_st.ptt_active) {
            d->rx_blank_until_ms = now_ms + 300;
        }
        int rx_blanked = (d->fpga.ptt_state || d->hw_st.ptt_active ||
                          (int32_t)(d->rx_blank_until_ms - now_ms) > 0) ? 1 : 0;
        int eff_cor = rx_blanked ? 0 : d->hw_st.cor_active;

        // 2. Drain any Hardware/Sim DTMF FIFO (discard while RX is blanked during our own TX)
        char ch = 0;
        while (allstar_fpga_pop_dtmf(&d->fpga, &ch)) {
            if (rx_blanked || !d->cfg.dtmf_en) continue;
            if (d->dtmf_len < (int)sizeof(d->dtmf_buf) - 1) {
                d->dtmf_buf[d->dtmf_len++] = ch;
                d->dtmf_buf[d->dtmf_len]   = '\0';
            }
            d->dtmf_last_ts = now;
            fprintf(stderr, "allstar: HW DTMF digit '%c' (buf='%s')\n", ch, d->dtmf_buf);
            if (ch == '#') {
                allstar_exec_dtmf_locked(d, "rf_hw", d->dtmf_buf);
                d->dtmf_len = 0;
                d->dtmf_buf[0] = '\0';
            }
        }

        // Signal AllStarLink app_rpt RADIO_KEY (12) on local HT COR rising edge!
        if (!rx_blanked && !d->prev_cor && eff_cor && !d->parrot_armed && !d->parrot_recording) {
            allstar_net_set_local_key(&d->net, 1);
        }

        // 3. Drain FPGA RX Audio FIFO -> calibrated dev meter -> precision 8 kSPS biquad DSP -> Post-DSP DTMF -> Net/Parrot
        int got = allstar_fpga_pop_rx_audio(&d->fpga, rx_pcm + rx_accum, 160 - rx_accum);
        if (eff_cor) {
            if (got > 0) {
                if ((uint32_t)(now_ms - d->sql_open_since_ms) >= 120U) {
                    double dkhz = allstar_dev_meter_feed(&d->dev_meter, rx_pcm + rx_accum, got, d->cfg.rx_audio_gain);
                    if (dkhz > d->net_tx_max_dev) d->net_tx_max_dev = dkhz;
                    if (d->parrot_recording && dkhz > d->parrot_max_dev_khz) d->parrot_max_dev_khz = dkhz;
                }
                allstar_audio_dsp_rx(&d->adsp, rx_pcm + rx_accum, got, d->cfg.hpf_en, d->cfg.deemph_en, d->cfg.rx_ctcss_hz);
                // Post-DSP ITU-T Q.24 Goertzel DTMF decoder (clean 750 us de-emphasized & PL-stripped audio!)
                if (d->cfg.dtmf_en && !d->parrot_recording) {
                    char sw_digs[8];
                    int nd = allstar_sw_dtmf_feed(&d->sw_dtmf, rx_pcm + rx_accum, got, sw_digs, (int)sizeof(sw_digs));
                    for (int k = 0; k < nd; ++k) {
                        if (d->dtmf_len < (int)sizeof(d->dtmf_buf) - 1) {
                            d->dtmf_buf[d->dtmf_len++] = sw_digs[k];
                            d->dtmf_buf[d->dtmf_len]   = '\0';
                        }
                        d->dtmf_last_ts = now;
                        fprintf(stderr, "allstar: RF DTMF digit '%c' (buf='%s')\n", sw_digs[k], d->dtmf_buf);
                        if (sw_digs[k] == '#') {
                            allstar_exec_dtmf_locked(d, "rf_dsp", d->dtmf_buf);
                            d->dtmf_len = 0;
                            d->dtmf_buf[0] = '\0';
                        }
                    }
                }
                if (d->parrot_armed) {
                    d->parrot_armed = 0;
                    d->parrot_recording = 1;
                    d->parrot_len = 0;
                    d->parrot_max_dev_khz = 0.0;
                    d->parrot_fb_pending = 0;
                }
                if (d->parrot_recording && d->parrot_buf) {
                    int space = ASL_PARROT_MAX_SMP - d->parrot_len;
                    int cp = (got < space) ? got : space;
                    if (cp > 0) {
                        memcpy(d->parrot_buf + d->parrot_len, rx_pcm + rx_accum, (size_t)cp * sizeof(int16_t));
                        d->parrot_len += cp;
                    }
                } else {
                    if (d->cfg.dtmf_mute_audio && (d->sw_dtmf.active || d->dtmf_len > 0)) {
                        memset(rx_pcm + rx_accum, 0, (size_t)got * sizeof(int16_t));
                    }
                    rx_accum += got;
                    if (rx_accum >= 160) {
                        for (int k = 0; k < 160; ++k) {
                            int v = rx_pcm[k];
                            int av = v < 0 ? -v : v;
                            if (av > d->net_tx_peak) d->net_tx_peak = av;
                            d->net_tx_sum_sq += (double)v * (double)v;
                        }
                        d->net_tx_frames++;
                        asl_vu_update(&d->net_tx_vu_env, &d->net_tx_vu_ms, rx_pcm, 160, now_ms);
                        asl_append_raw_pcm("ALLSTAR_DUMP_NET_TX", rx_pcm, 160);
                        allstar_net_send_audio(&d->net, rx_pcm, 160);
                        rx_accum = 0;
                    }
                }
            }
        } else {
            if (rx_accum > 0 || d->prev_cor) {
                allstar_audio_dsp_reset_rx(&d->adsp);
                allstar_sw_dtmf_reset(&d->sw_dtmf);
                allstar_dev_meter_reset(&d->dev_meter);
            }
            rx_accum = 0;
        }

        // Auto-execute buffered DTMF command when HT unkeys or 2s inter-digit timeout expires
        if (!rx_blanked && d->dtmf_len > 0 && ((!eff_cor && d->prev_cor) || (now - d->dtmf_last_ts >= 2))) {
            allstar_exec_dtmf_locked(d, "rf_dsp", d->dtmf_buf);
            d->dtmf_len = 0;
            d->dtmf_buf[0] = '\0';
        }

        // Detect HT unkey (COR falling edge, never triggered by our own TX!)
        if (!eff_cor && d->prev_cor) {
            allstar_net_set_local_key(&d->net, 0);
            if (d->net_tx_frames > 0) {
                double n_smp = (double)d->net_tx_frames * 160.0;
                double rms = sqrt(d->net_tx_sum_sq / n_smp);
                double rms_db = 20.0 * log10((rms + 1e-6) / 32768.0);
                double pk_db  = 20.0 * log10(((double)d->net_tx_peak + 1e-6) / 32768.0);
                fprintf(stderr, "allstar: RX->NET summary: %.2fs (%d frames) | RMS=%.1f dBFS Peak=%.1f dBFS | MaxDev=%.2f kHz\n",
                        n_smp / 8000.0, d->net_tx_frames, rms_db, pk_db, d->net_tx_max_dev);
                fflush(stderr);
            }
            d->net_tx_frames = 0;
            d->net_tx_sum_sq = 0.0;
            d->net_tx_peak   = 0;
            d->net_tx_max_dev = 0.0;
        }
        if (!rx_blanked && d->prev_cor && !eff_cor) {
            if (d->parrot_recording && d->parrot_len > 1200) {
                // Trim 50 ms head & tail squelch transient and wait 220 ms for HT TX->RX turnaround
                d->parrot_recording   = 0;
                d->parrot_playing     = 1;
                d->parrot_prekey_done = 0;
                d->parrot_pos         = 400;
                d->parrot_len        -= 400;
                d->parrot_due_ms      = now_ms + 220;
                // Analyze active speech RMS, clipping & peak FM deviation (AllStar 55553 style)
                int pcnt = d->parrot_len - d->parrot_pos;
                if (pcnt > 0 && d->parrot_buf) {
                    asl_parrot_analyze_and_prep_locked(d, d->parrot_pos, pcnt);
                    const char* dump_path = getenv("ALLSTAR_DUMP_PARROT");
                    if (dump_path && *dump_path) asl_write_wav_8k(dump_path, d->parrot_buf + d->parrot_pos, pcnt);
                }
            } else if (d->parrot_recording) {
                d->parrot_recording = 0;
                d->parrot_len       = 0;
            } else if (d->cfg.courtesy_en && !d->parrot_armed && !d->fpga.ptt_state) {
                d->courtesy_pending = 1;
                d->courtesy_due_ms  = now_ms + 120;
            }
        }
        d->prev_cor = eff_cor;

        // 4. TX Audio Pump (380-sample / 47.5 ms FPGA FIFO watermark -> zero underruns / zero clicks!)
        int want_tx = 0;
        int tx_fill_room = 380 - d->hw_st.tx_fifo_lvl;
        if (tx_fill_room < 0) tx_fill_room = 0;
        if (tx_fill_room > 380) tx_fill_room = 380;

        if (d->parrot_playing && d->parrot_buf) {
            if ((int32_t)(now_ms - d->parrot_due_ms) >= 0) {
                if (!d->parrot_prekey_done) {
                    // Key TX LO first & prime 40 ms clean carrier lead-in so HT CTCSS opens smoothly
                    static const int16_t zeros[320] = {0};
                    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
                    allstar_fpga_push_tx_audio(&d->fpga, zeros, 320, 1.0);
                    d->parrot_prekey_done = 1;
                    d->parrot_tx_underrun_start = d->hw_st.tx_underruns;
                    want_tx = 1;
                    d->last_tx_audio_ms = now_ms;
                } else {
                    int rem = d->parrot_len - d->parrot_pos;
                    if (rem > 0) {
                        int chunk = (rem < tx_fill_room) ? rem : tx_fill_room;
                        if (chunk > 0) {
                            int16_t tx_proc[384];
                            allstar_audio_dsp_tx(&d->adsp, d->parrot_buf + d->parrot_pos, tx_proc, chunk,
                                                 d->cfg.tx_audio_gain, d->cfg.hpf_en, d->cfg.preemph_en);
                            allstar_fpga_push_tx_audio(&d->fpga, tx_proc, chunk, 1.0);
                            d->parrot_pos += chunk;
                        }
                        want_tx = 1;
                        d->last_tx_audio_ms = now_ms;
                    } else if (d->hw_st.tx_fifo_lvl > 0) {
                        want_tx = 1;
                        d->last_tx_audio_ms = now_ms;
                    } else {
                        uint16_t ur_delta = (uint16_t)(d->hw_st.tx_underruns - d->parrot_tx_underrun_start);
                        fprintf(stderr, "allstar: parrot TX done (tx_underruns_delta=%u)\n", (unsigned)ur_delta);
                        d->parrot_playing = 0;
                        allstar_audio_dsp_reset_tx(&d->adsp);
                        if (d->parrot_fb_pending) {
                            d->parrot_fb_pending = 0;
                            asl_trigger_parrot_feedback_locked(d);
                            want_tx = 1;
                            d->last_tx_audio_ms = now_ms;
                        }
                    }
                }
            }
        } else if (d->voice_playing && d->voice_buf) {
            want_tx = 1;
            d->last_tx_audio_ms = now_ms;
            if ((int32_t)(now_ms - d->voice_due_ms) >= 0) {
                if (!d->voice_prekey_done) {
                    static const int16_t zeros[320] = {0};
                    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
                    allstar_audio_dsp_reset_tx(&d->adsp);
                    allstar_fpga_push_tx_audio(&d->fpga, zeros, 320, 1.0);
                    d->voice_prekey_done = 1;
                } else {
                    int rem = d->voice_len - d->voice_pos;
                    if (rem > 0) {
                        int chunk = (rem < tx_fill_room) ? rem : tx_fill_room;
                        if (chunk > 0) {
                            int16_t tx_proc[384];
                            allstar_audio_dsp_tx(&d->adsp, d->voice_buf + d->voice_pos, tx_proc, chunk,
                                                 d->cfg.tx_audio_gain, d->cfg.hpf_en, d->cfg.preemph_en);
                            allstar_fpga_push_tx_audio(&d->fpga, tx_proc, chunk, 1.0);
                            d->voice_pos += chunk;
                        }
                    } else if (d->hw_st.tx_fifo_lvl == 0) {
                        d->voice_playing = 0;
                        allstar_audio_dsp_reset_tx(&d->adsp);
                    }
                }
            }
        } else if (!eff_cor) {
            // Simplex priority: only transmit remote network audio when local HT is not transmitting!
            // Pre-buffer 80 ms (640 samples = 4 IAX2 packets) before keying PTT from idle so WAN
            // and multi-site voter jitter never underruns the FPGA TX FIFO mid-speech (fallback after 110 ms for short beeps).
            int net_avail = allstar_net_rx_avail(&d->net);
            int net_ready = 0;
            if (d->fpga.ptt_state) {
                net_ready = (net_avail > 0);
                if (net_avail == 0) d->net_jbuf_first_ms = 0;
            } else if (net_avail > 0) {
                if (d->net_jbuf_first_ms == 0) d->net_jbuf_first_ms = now_ms;
                if (net_avail >= 640 || (int32_t)(now_ms - d->net_jbuf_first_ms) >= 110) {
                    net_ready = 1;
                    d->net_jbuf_first_ms = 0;
                }
            } else {
                d->net_jbuf_first_ms = 0;
            }

            if (net_ready && tx_fill_room > 0) {
                int lead = 0;
                if (!d->fpga.ptt_state) {
                    // Key TX LO first + up to 20 ms clean carrier lead-in (clamped so FIFO never overflows!)
                    static const int16_t net_lead[160] = {0};
                    lead = (tx_fill_room > 160) ? 160 : tx_fill_room;
                    allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
                    if (lead > 0) allstar_fpga_push_tx_audio(&d->fpga, net_lead, lead, 1.0);
                }
                int room_after = tx_fill_room - lead;
                int got_tx = (room_after > 0) ? allstar_net_mix_rx_audio(&d->net, tx_pcm, room_after) : 0;
                if (got_tx > 0) {
                    asl_vu_update(&d->net_rx_vu_env, &d->net_rx_vu_ms, tx_pcm, got_tx, now_ms);
                    asl_append_raw_pcm("ALLSTAR_DUMP_NET_RX", tx_pcm, got_tx);
                    int16_t tx_proc[384];
                    allstar_audio_dsp_tx(&d->adsp, tx_pcm, tx_proc, got_tx,
                                         d->cfg.tx_audio_gain, d->cfg.hpf_en, d->cfg.preemph_en);
                    allstar_fpga_push_tx_audio(&d->fpga, tx_proc, got_tx, 1.0);
                }
                want_tx = 1;
                d->last_tx_audio_ms = now_ms;
            } else if (d->fpga.ptt_state && (d->hw_st.tx_fifo_lvl > 0 || net_avail > 0)) {
                want_tx = 1;
                d->last_tx_audio_ms = now_ms;
            } else if (!d->fpga.ptt_state) {
                allstar_audio_dsp_reset_tx(&d->adsp);
            }
        }

        // Courtesy tone trigger (with 240 ms pre-key lead-in from standby so HT squelch opens first!)
        if (d->courtesy_pending && !eff_cor && (int32_t)(now_ms - d->courtesy_due_ms) >= 0) {
            int was_ptt = d->fpga.ptt_state;
            d->courtesy_pending = 0;
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            uint32_t lead_ms = was_ptt ? 40U : 240U;
            uint32_t bms = (uint32_t)(d->cfg.courtesy_ms >= 20 && d->cfg.courtesy_ms <= 1000 ? d->cfg.courtesy_ms : 90);
            d->beep_fire_pending = 1;
            d->beep_fire_due_ms  = now_ms + lead_ms;
            d->last_tx_audio_ms  = now_ms;
            d->tx_hold_until_ms  = now_ms + lead_ms + bms + 180U;
            want_tx = 1;
        }
        if (d->beep_fire_pending) {
            want_tx = 1;
            d->last_tx_audio_ms = now_ms;
            if ((int32_t)(now_ms - d->beep_fire_due_ms) >= 0) {
                d->beep_fire_pending = 0;
                allstar_fpga_trigger_beep(&d->fpga, &d->cfg);
                uint32_t bms = (uint32_t)(d->cfg.courtesy_ms >= 20 && d->cfg.courtesy_ms <= 1000 ? d->cfg.courtesy_ms : 90);
                if ((int32_t)(d->tx_hold_until_ms - (now_ms + bms + 160U)) < 0) {
                    d->tx_hold_until_ms = now_ms + bms + 160U;
                }
            }
        }

        // Watch /tmp/librenode_dhcp_lease for fresh DHCP leases and auto-announce IP over RF TX
        asl_poll_dhcp_lease_locked(d, now, now_ms);
        if (d->dhcp_ip_pending && (int32_t)(now_ms - d->dhcp_ip_due_ms) >= 0) {
            if (!d->cfg.announce_ip_on_dhcp || d->cfg.tx_inhibit) {
                d->dhcp_ip_pending = 0;
            } else if (!eff_cor && !d->fpga.ptt_state && !d->parrot_playing &&
                       !d->parrot_recording && !d->voice_playing && !d->cw_fire_pending && !d->hw_st.cw_busy) {
                d->dhcp_ip_pending = 0;
                char amsg[128] = "";
                asl_trigger_ip_announce_locked(d, d->dhcp_ip_str, d->dhcp_ip_iface, 1, "DHCP IP", amsg, sizeof(amsg));
                dtmf_log_push(d, "dhcp", "DHCP", amsg);
                snprintf(d->status_msg, sizeof(d->status_msg), "%.127s", amsg);
                want_tx = 1;
            } else {
                d->dhcp_ip_due_ms = now_ms + 1000U;
            }
        }

        // Background Weather pre-refresh (non-blocking thread) & Scheduled Time/Weather announcements
        if ((d->cfg.wx_announce_en || (d->cfg.time_announce_en && d->cfg.wx_with_time_en)) && !d->wx_fetching) {
            int need_wx = (!d->wx_cache.valid && (now - d->last_wx_refresh_try) >= 60) ||
                          (d->wx_cache.valid && (now - d->wx_cache.fetched_ts) >= 900 && (now - d->last_wx_refresh_try) >= 120);
            if (need_wx) asl_wx_start_async_locked(d);
        }
        if ((d->cfg.time_announce_en || d->cfg.wx_announce_en) && !d->cfg.tx_inhibit) {
            struct tm ltm;
            asl_local_tm(now, d->cfg.time_tz_offset_min, &ltm);
            int quiet = asl_in_quiet_hours(ltm.tm_hour, d->cfg.time_quiet_start_hr, d->cfg.time_quiet_end_hr);
            if (!quiet) {
                if (d->cfg.time_announce_en) {
                    int mkey = ltm.tm_yday * 1440 + ltm.tm_hour * 60 + ltm.tm_min;
                    int due = 0;
                    if (strcmp(d->cfg.time_announce_mode, "half_hourly") == 0) {
                        if ((ltm.tm_min == 0 || ltm.tm_min == 30) && ltm.tm_sec <= 10 && mkey != d->last_time_sched_key) due = 1;
                    } else if (strcmp(d->cfg.time_announce_mode, "interval") == 0) {
                        int iv = d->cfg.time_announce_interval_min;
                        if (iv < 5) iv = 5;
                        if (d->last_time_interval_ts > 0 && (now - d->last_time_interval_ts) >= (time_t)iv * 60) due = 1;
                    } else {
                        int tmin = d->cfg.time_announce_minute;
                        if (tmin < 0 || tmin > 59) tmin = 0;
                        if (ltm.tm_min == tmin && ltm.tm_sec <= 10 && mkey != d->last_time_sched_key) due = 1;
                    }
                    if (due) {
                        d->last_time_sched_key = mkey;
                        d->last_time_interval_ts = now;
                        d->sched_time_pending = 1;
                    }
                }
                if (d->cfg.wx_announce_en && !(d->cfg.time_announce_en && d->cfg.wx_with_time_en)) {
                    int wiv = d->cfg.wx_announce_interval_min;
                    if (wiv < 15) wiv = 15;
                    if (d->last_wx_interval_ts > 0 && (now - d->last_wx_interval_ts) >= (time_t)wiv * 60) {
                        d->last_wx_interval_ts = now;
                        d->sched_wx_pending = 1;
                    }
                }
            }
        }
        if (!d->cfg.tx_inhibit && (d->sched_time_pending || d->sched_wx_pending)) {
            int chan_idle = (!eff_cor && !d->fpga.ptt_state && !d->parrot_playing && !d->parrot_recording &&
                             !d->voice_playing && !d->cw_fire_pending && !d->hw_st.cw_busy &&
                             allstar_net_rx_avail(&d->net) == 0);
            if (chan_idle && d->sched_time_pending) {
                d->sched_time_pending = 0;
                char amsg[128] = "";
                asl_trigger_time_announce_locked(d, d->cfg.wx_announce_en && d->cfg.wx_with_time_en,
                                                 "Scheduled Time", amsg, sizeof(amsg));
                dtmf_log_push(d, "sched", "TIME", amsg);
                snprintf(d->status_msg, sizeof(d->status_msg), "%.127s", amsg);
                want_tx = 1;
            } else if (chan_idle && d->sched_wx_pending) {
                d->sched_wx_pending = 0;
                char amsg[128] = "";
                asl_trigger_weather_announce_locked(d, "Scheduled WX", amsg, sizeof(amsg));
                dtmf_log_push(d, "sched", "WX", amsg);
                snprintf(d->status_msg, sizeof(d->status_msg), "%.127s", amsg);
                want_tx = 1;
            }
        }

        // Activity-Only FCC Part 97.119 CW Station ID:
        // Announces ONLY on/during real keyups (local COR or non-CW RF TX); completely silent when idle!
        int non_cw_tx_active = (want_tx || d->beep_fire_pending || d->test_carrier_active);
        if (eff_cor || non_cw_tx_active) {
            d->cw_id_activity_seen = 1;
            d->last_keyup_activity_ms = now_ms;
        }
        uint32_t cw_tail_win_ms = (uint32_t)((d->cfg.hang_ms > 0 ? d->cfg.hang_ms : 350) + 1500);
        int in_keyup_window = d->cw_id_activity_seen &&
                              (non_cw_tx_active ||
                               (int32_t)(now_ms - d->last_keyup_activity_ms) <= (int32_t)cw_tail_win_ms);
        if (d->cfg.cw_id_en && !d->cfg.tx_inhibit && d->cfg.cw_id_text[0] &&
            d->cfg.cw_id_interval_sec >= 60 && in_keyup_window &&
            !eff_cor && !d->cw_fire_pending && !d->hw_st.cw_busy &&
            !d->courtesy_pending && !d->beep_fire_pending && !d->hw_st.beep_busy &&
            !d->voice_playing && !d->parrot_playing &&
            (d->last_cw_id_ts == 0 || (now - d->last_cw_id_ts) >= d->cfg.cw_id_interval_sec)) {
            int was_ptt = d->fpga.ptt_state;
            d->last_cw_id_ts = now;
            d->cw_id_activity_seen = 0;
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            uint32_t lead_ms = was_ptt ? 40U : 240U;
            d->cw_fire_pending = 1;
            d->cw_fire_due_ms  = now_ms + lead_ms;
            snprintf(d->cw_fire_text, sizeof(d->cw_fire_text), "%.31s", d->cfg.cw_id_text);
            d->last_tx_audio_ms = now_ms;
            d->tx_hold_until_ms = now_ms + lead_ms + 300U;
            want_tx = 1;
        }
        if (d->cw_fire_pending) {
            want_tx = 1;
            d->last_tx_audio_ms = now_ms;
            if ((int32_t)(now_ms - d->cw_fire_due_ms) >= 0) {
                d->cw_fire_pending = 0;
                allstar_fpga_trigger_cw(&d->fpga, &d->cfg, d->cw_fire_text);
                if ((int32_t)(d->tx_hold_until_ms - (now_ms + 250U)) < 0) {
                    d->tx_hold_until_ms = now_ms + 250U;
                }
            }
        }

        // Continuous Key-Up (Dead-Carrier bench/tuning mode) with hard 3-min (180s) TOT
        if (d->test_carrier_active) {
            int cap_tot = (d->cfg.tot_sec > 0 && d->cfg.tot_sec < 180) ? d->cfg.tot_sec : 180;
            if (d->cfg.tx_inhibit) {
                d->test_carrier_active = 0;
                snprintf(d->status_msg, sizeof(d->status_msg), "Continuous Carrier stopped (TX Inhibited)");
            } else if (d->test_carrier_start_ts > 0 && (now - d->test_carrier_start_ts) >= cap_tot) {
                d->test_carrier_active = 0;
                d->tot_tripped = 1;
                snprintf(d->status_msg, sizeof(d->status_msg), "Continuous Carrier TOT (%ds) reached — unkeyed!", cap_tot);
            } else {
                want_tx = 1;
                d->last_tx_audio_ms = now_ms;
            }
        }

        // Keep PTT up while CW/beep busy, within initial CDC hold window, or within hang time
        if (d->hw_st.cw_busy || d->hw_st.beep_busy ||
            (int32_t)(d->tx_hold_until_ms - now_ms) > 0) {
            want_tx = 1;
            d->last_tx_audio_ms = now_ms;
        }
        if (d->fpga.ptt_state && !want_tx &&
            (int32_t)(now_ms - d->last_tx_audio_ms) < d->cfg.hang_ms) {
            want_tx = 1;
        }

        // Time-Out Timer (TOT) enforcement
        if (want_tx && !d->tot_tripped) {
            if (!d->fpga.ptt_state || d->tx_start_ts == 0) d->tx_start_ts = now;
            if (d->cfg.tot_sec > 0 && (now - d->tx_start_ts) >= d->cfg.tot_sec) {
                d->tot_tripped = 1;
                d->test_carrier_active = 0;
                allstar_fpga_set_ptt(&d->fpga, &d->cfg, 0);
                snprintf(d->status_msg, sizeof(d->status_msg), "TX Time-Out Timer (%ds) tripped — unkeyed!", d->cfg.tot_sec);
            } else {
                allstar_fpga_set_ptt(&d->fpga, &d->cfg, 1);
            }
        } else {
            allstar_fpga_set_ptt(&d->fpga, &d->cfg, 0);
            if (!want_tx) {
                d->tot_tripped = 0;
                d->tx_start_ts = 0;
            }
        }

        // Auto-clear simulated CW busy flag
        if (d->fpga.sim_mode && d->fpga.sim_cw_busy && (now_ms - d->last_tx_audio_ms) > 500) {
            d->fpga.sim_cw_busy = 0;
        }

        pthread_mutex_unlock(&d->lock);
    }
    return NULL;
}

// ----------------------------------------------------------------------------
// USB Wi-Fi Dongle Helper (standard Linux wpa_supplicant / wlan0)
// ----------------------------------------------------------------------------
static void build_wifi_json(char* out, size_t sz) {
    int present = (access("/sys/class/net/wlan0", F_OK) == 0) ? 1 : 0;
    char ssid[64] = "", ip[48] = "", state[32] = "unavailable";
    if (present) {
        snprintf(state, sizeof(state), "disconnected");
        FILE* p = popen("wpa_cli -i wlan0 status 2>/dev/null", "r");
        if (p) {
            char line[160];
            while (fgets(line, sizeof(line), p)) {
                size_t l = strlen(line);
                while (l > 0 && (line[l-1] == '\n' || line[l-1] == '\r')) line[--l] = '\0';
                if (strncmp(line, "ssid=", 5) == 0) snprintf(ssid, sizeof(ssid), "%.63s", line + 5);
                else if (strncmp(line, "ip_address=", 11) == 0) snprintf(ip, sizeof(ip), "%.47s", line + 11);
                else if (strncmp(line, "wpa_state=", 10) == 0) snprintf(state, sizeof(state), "%.31s", line + 10);
            }
            pclose(p);
        }
    }
    char e_ssid[128], e_ip[96], e_st[64];
    allstar_json_esc(ssid, e_ssid, sizeof(e_ssid));
    allstar_json_esc(ip, e_ip, sizeof(e_ip));
    allstar_json_esc(state, e_st, sizeof(e_st));
    snprintf(out, sz,
             "{\"ok\":true,\"present\":%s,\"interface\":\"wlan0\",\"state\":\"%s\","
             "\"ssid\":\"%s\",\"ip\":\"%s\",\"note\":\"Plug a supported USB Wi-Fi dongle (RT5370 / RTL8192CU / RTL8188EU) into the SDR USB-OTG port.\"}",
             present ? "true" : "false", e_st, e_ssid, e_ip);
}

static int apply_wifi_config(const char* ssid, const char* psk, char* err, size_t err_sz) {
    if (!ssid || !ssid[0] || strlen(ssid) > 32) {
        snprintf(err, err_sz, "SSID must be 1..32 characters");
        return -1;
    }
    for (const char* p = ssid; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20 || c > 0x7E || c == '"' || c == '\\' || c == '`' || c == '$' || c == ';' || c == '{' || c == '}') {
            snprintf(err, err_sz, "SSID contains disallowed characters");
            return -1;
        }
    }
    if (psk && psk[0]) {
        if (strlen(psk) < 8 || strlen(psk) > 63) {
            snprintf(err, err_sz, "WPA2 passphrase must be 8..63 characters");
            return -1;
        }
        for (const char* p = psk; *p; ++p) {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20 || c > 0x7E || c == '"' || c == '\\' || c == '`' || c == '$' || c == ';' || c == '{' || c == '}') {
                snprintf(err, err_sz, "Passphrase contains disallowed characters");
                return -1;
            }
        }
    }
    if (access("/sys/class/net/wlan0", F_OK) != 0) {
        snprintf(err, err_sz, "No USB Wi-Fi adapter (wlan0) detected on this SDR");
        return -1;
    }
    FILE* f = fopen("/etc/wpa_supplicant.conf", "w");
    if (!f) {
        snprintf(err, err_sz, "Cannot write /etc/wpa_supplicant.conf (%s)", strerror(errno));
        return -1;
    }
    fprintf(f, "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\nnetwork={\n  ssid=\"%s\"\n", ssid);
    if (psk && psk[0]) fprintf(f, "  psk=\"%s\"\n", psk);
    else fprintf(f, "  key_mgmt=NONE\n");
    fprintf(f, "}\n");
    fclose(f);
    (void)chmod("/etc/wpa_supplicant.conf", 0600);
    if (system("wpa_cli -i wlan0 reconfigure >/dev/null 2>&1 || (killall -q wpa_supplicant; wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant.conf && udhcpc -b -i wlan0) >/dev/null 2>&1") < 0) {}
    return 0;
}

// ----------------------------------------------------------------------------
// Status JSON builder & HTTP Request Handler (:8090)
// ----------------------------------------------------------------------------
static void build_weather_json(AllstarDaemon* d, char* out, size_t sz) {
    pthread_mutex_lock(&d->lock);
    AslWeatherData w = d->wx_cache;
    int fetching = d->wx_fetching;
    int metric = d->cfg.wx_metric;
    int tz_min = d->cfg.time_tz_offset_min;
    int use_24h = d->cfg.time_use_24h;
    int qstart = d->cfg.time_quiet_start_hr;
    int qend = d->cfg.time_quiet_end_hr;
    pthread_mutex_unlock(&d->lock);

    struct tm lt;
    asl_local_tm(time(NULL), tz_min, &lt);
    char ltime[40];
    if (use_24h) {
        snprintf(ltime, sizeof(ltime), "%02d:%02d%s", lt.tm_hour, lt.tm_min, tz_min == 0 ? " UTC" : "");
    } else {
        int h12 = lt.tm_hour % 12;
        if (h12 == 0) h12 = 12;
        snprintf(ltime, sizeof(ltime), "%d:%02d %s", h12, lt.tm_min, lt.tm_hour < 12 ? "AM" : "PM");
    }
    int in_quiet = asl_in_quiet_hours(lt.tm_hour, qstart, qend);

    char esrc[48], estn[96], esky[48], epre[48], esum[320], eerr[256];
    allstar_json_esc(w.source_used, esrc, sizeof(esrc));
    allstar_json_esc(w.station, estn, sizeof(estn));
    allstar_json_esc(w.sky, esky, sizeof(esky));
    allstar_json_esc(w.precip, epre, sizeof(epre));
    allstar_json_esc(w.summary, esum, sizeof(esum));
    allstar_json_esc(w.error, eerr, sizeof(eerr));

    snprintf(out, sz,
             "{\"ok\":true,\"valid\":%s,\"fetching\":%s,\"fetched_ts\":%lld,"
             "\"source_used\":\"%s\",\"station\":\"%s\","
             "\"temp_f\":%.1f,\"temp_c\":%.1f,\"humidity_pct\":%d,"
             "\"wind_mph\":%.1f,\"wind_gust_mph\":%.1f,\"wind_deg\":%d,\"wind_dir\":\"%s\","
             "\"sky\":\"%s\",\"precip\":\"%s\",\"summary\":\"%s\",\"error\":\"%s\","
             "\"metric\":%s,\"local_time\":\"%s\",\"in_quiet_hours\":%s}",
             w.valid ? "true" : "false", fetching ? "true" : "false", (long long)w.fetched_ts,
             esrc, estn, w.temp_f, w.temp_c, w.humidity_pct,
             w.wind_mph, w.wind_gust_mph, w.wind_deg, asl_wx_compass_short(w.wind_deg),
             esky, epre, esum, eerr, metric ? "true" : "false", ltime, in_quiet ? "true" : "false");
}

static void build_status_json(AllstarDaemon* d, char* out, size_t sz) {
    pthread_mutex_lock(&d->lock);
    char e_msg[256], e_iax[192], e_el[256], e_node[48], e_cs[48], e_elcs[48];
    char e_elmode[48], e_eldisc[48], e_elpxn[96], e_elpxa[128], e_elsrvmsg[256];
    allstar_json_esc(d->status_msg, e_msg, sizeof(e_msg));
    allstar_json_esc(d->net.iax_reg_status, e_iax, sizeof(e_iax));
    allstar_json_esc(d->net.el_reg_status, e_el, sizeof(e_el));
    allstar_json_esc(d->cfg.allstar_node, e_node, sizeof(e_node));
    allstar_json_esc(d->cfg.allstar_callsign, e_cs, sizeof(e_cs));
    allstar_json_esc(d->cfg.echolink_callsign, e_elcs, sizeof(e_elcs));
    allstar_json_esc(d->cfg.echolink_mode, e_elmode, sizeof(e_elmode));
    int el_dir_cnt = 0, el_px_conn = 0, el_px_rtt = -1, el_px_scan = 0;
    char el_disc_raw[24] = "", el_pxn_raw[48] = "", el_pxa_raw[80] = "", el_smsg_raw[160] = "";
    pthread_mutex_lock(&d->net.el.lock);
    el_dir_cnt = d->net.el.dir_count;
    el_px_conn = d->net.el.proxy_connected;
    el_px_rtt  = d->net.el.active_proxy_rtt_ms;
    el_px_scan = d->net.el.proxy_scanning;
    snprintf(el_disc_raw, sizeof(el_disc_raw), "%s", d->net.el.discovered_node);
    snprintf(el_pxn_raw, sizeof(el_pxn_raw), "%s", d->net.el.active_proxy_name);
    snprintf(el_pxa_raw, sizeof(el_pxa_raw), "%s", d->net.el.active_proxy_addr);
    snprintf(el_smsg_raw, sizeof(el_smsg_raw), "%s", d->net.el.server_msg);
    pthread_mutex_unlock(&d->net.el.lock);
    allstar_json_esc(el_disc_raw[0] ? el_disc_raw : d->cfg.echolink_node, e_eldisc, sizeof(e_eldisc));
    allstar_json_esc(el_pxn_raw, e_elpxn, sizeof(e_elpxn));
    allstar_json_esc(el_pxa_raw, e_elpxa, sizeof(e_elpxa));
    allstar_json_esc(el_smsg_raw, e_elsrvmsg, sizeof(e_elsrvmsg));

    time_t now_st = time(NULL);
    long tx_el = (d->fpga.ptt_state && d->tx_start_ts > 0 && now_st >= d->tx_start_ts) ? (long)(now_st - d->tx_start_ts) : 0L;
    int eff_tot = (d->cfg.tot_sec > 0 && d->cfg.tot_sec < 180) ? d->cfg.tot_sec : 180;
    // Determine active codec summary, network keying states & live AllStar audio VU levels
    uint32_t active_fmt = 0;
    int any_link = 0;
    int any_established = 0;
    int net_rx_keyed = 0;
    int net_tx_keyed = 0;
    char codec_warn_buf[160] = "";
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        const AllstarPeer* p = &d->net.peers[i];
        if (!p->active) continue;
        any_link = 1;
        if (p->established) any_established = 1;
        if (p->remote_ptt || p->keyed) net_rx_keyed = 1;
        if (p->local_keyed) net_tx_keyed = 1;
        if (!active_fmt && asl_codec_is_supported(p->codec_fmt)) active_fmt = p->codec_fmt;
        if (p->codec_warn[0] && !codec_warn_buf[0]) {
            snprintf(codec_warn_buf, sizeof(codec_warn_buf), "%s", p->codec_warn);
        }
    }
    if (!codec_warn_buf[0] && d->net.last_codec_warn[0]) {
        snprintf(codec_warn_buf, sizeof(codec_warn_buf), "%s", d->net.last_codec_warn);
    }
    uint32_t now_ms_st = asl_now_ms();
    double net_rx_dbfs = asl_vu_to_dbfs(d->net_rx_vu_env, d->net_rx_vu_ms, now_ms_st);
    double net_tx_dbfs = asl_vu_to_dbfs(d->net_tx_vu_env, d->net_tx_vu_ms, now_ms_st);
    double asl_audio_dbfs = -60.0;
    const char* asl_audio_dir = "idle";
    if (net_rx_dbfs > -58.0 && (net_rx_dbfs >= net_tx_dbfs || !d->hw_st.cor_active)) {
        asl_audio_dbfs = net_rx_dbfs;
        asl_audio_dir = "rx";
    } else if (net_tx_dbfs > -58.0) {
        asl_audio_dbfs = net_tx_dbfs;
        asl_audio_dir = "tx";
    }
    const char* node_tx_src = "Idle";
    if (d->hw_st.ptt_active) {
        if (d->test_carrier_active) node_tx_src = "Test Carrier";
        else if (d->parrot_playing) node_tx_src = "Parrot";
        else if (d->voice_playing) node_tx_src = "Voice Announce";
        else if (d->hw_st.cw_busy || d->cw_fire_pending) node_tx_src = "CW ID";
        else if (d->hw_st.beep_busy || d->beep_fire_pending) node_tx_src = "Roger Beep";
        else if (net_rx_keyed || net_rx_dbfs > -58.0) node_tx_src = "AllStar Audio";
        else node_tx_src = "Hang Tail";
    }
    char e_cwarn[256], e_lalert[320];
    allstar_json_esc(codec_warn_buf, e_cwarn, sizeof(e_cwarn));
    allstar_json_esc(d->net.last_link_alert, e_lalert, sizeof(e_lalert));
    const char* active_codec_str = active_fmt ? asl_codec_name(active_fmt) : (any_established ? "UNDETECTED" : (any_link ? "CONNECTING" : "IDLE"));
    long long eff_rx_if_hz = 0, eff_tx_if_hz = 0;
    allstar_fpga_eff_if_hz(&d->fpga, &d->cfg, &eff_rx_if_hz, &eff_tx_if_hz, NULL);
    double st_trim = 1.0 + (d->cfg.ppm_trim * 1e-6);
    double eff_rx_lo_mhz = d->cfg.rx_freq_mhz * st_trim - (double)eff_rx_if_hz * 1e-6;
    double eff_tx_lo_mhz = d->cfg.tx_freq_mhz * st_trim - (double)eff_tx_if_hz * 1e-6;
    char cur_ip[32] = "", cur_if[24] = "", e_ip[64], e_if[48];
    (void)asl_get_local_ipv4(cur_ip, sizeof(cur_ip), cur_if, sizeof(cur_if));
    allstar_json_esc(cur_ip, e_ip, sizeof(e_ip));
    allstar_json_esc(cur_if, e_if, sizeof(e_if));
    int dhcp_fb = (access("/tmp/librenode_dhcp_fallback", F_OK) == 0) ? 1 : 0;
    size_t pos = 0;
    pos += (size_t)snprintf(out + pos, (pos < sz) ? (sz - pos) : 0,
        "{\"ok\":true,\"sim_mode\":%s,\"fpga_version\":\"0x%08X\",\"tunable_if\":%s,"
        "\"ip_addr\":\"%s\",\"ip_iface\":\"%s\",\"dhcp_fallback\":%s,"
        "\"rx_freq_mhz\":%.6f,\"tx_freq_mhz\":%.6f,\"bw_khz\":%.1f,"
        "\"rx_if_khz\":%.1f,\"tx_if_khz\":%.1f,\"rx_lo_mhz\":%.6f,\"tx_lo_mhz\":%.6f,"
        "\"rx_rf_bw_khz\":%.0f,\"tx_rf_bw_khz\":%.0f,"
        "\"tx_port\":%d,\"rx_port\":%d,\"tx_inhibit\":%s,"
        "\"ptt_active\":%s,\"node_tx_keyed\":%s,\"node_tx_source\":\"%s\","
        "\"net_rx_keyed\":%s,\"net_tx_keyed\":%s,"
        "\"allstar_rx_dbfs\":%.1f,\"allstar_tx_dbfs\":%.1f,"
        "\"allstar_audio_dbfs\":%.1f,\"allstar_audio_dir\":\"%s\","
        "\"cor_active\":%s,\"sql_open\":%s,"
        "\"ctcss_lock\":%s,\"dcs_lock\":%s,\"dtmf_active\":%s,"
        "\"cw_busy\":%s,\"beep_busy\":%s,\"tot_tripped\":%s,\"parrot_armed\":%s,"
        "\"test_carrier_active\":%s,\"tx_elapsed_s\":%ld,\"tot_sec\":%d,"
        "\"rssi_raw\":%u,\"rssi_dbm\":%.1f,\"noise_raw\":%u,\"peak_dev_khz\":%.2f,"
        "\"rx_fifo\":%d,\"tx_fifo\":%d,\"tx_underruns\":%u,"
        "\"active_codec\":\"%s\",\"active_codec_kbps\":%d,\"codec_warning\":\"%s\",\"link_alert\":\"%s\","
        "\"allstar_enabled\":%s,\"allstar_node\":\"%s\",\"allstar_callsign\":\"%s\","
        "\"allstar_registered\":%s,\"allstar_reg_status\":\"%s\","
        "\"echolink_enabled\":%s,\"echolink_mode\":\"%s\",\"echolink_callsign\":\"%s\","
        "\"echolink_discovered_node\":\"%s\",\"echolink_dir_count\":%d,"
        "\"echolink_proxy_connected\":%s,\"echolink_proxy_rtt_ms\":%d,\"echolink_proxy_scanning\":%s,"
        "\"echolink_proxy_name\":\"%s\",\"echolink_proxy_addr\":\"%s\","
        "\"echolink_server_msg\":\"%s\","
        "\"echolink_registered\":%s,\"echolink_reg_status\":\"%s\","
        "\"status_msg\":\"%s\",\"links\":[",
        d->fpga.sim_mode ? "true" : "false", d->fpga.version,
        (d->fpga.version >= 0x00010200U) ? "true" : "false",
        e_ip, e_if, dhcp_fb ? "true" : "false",
        d->cfg.rx_freq_mhz, d->cfg.tx_freq_mhz, d->cfg.bw_narrow ? 12.5 : 25.0,
        (double)eff_rx_if_hz / 1000.0, (double)eff_tx_if_hz / 1000.0, eff_rx_lo_mhz, eff_tx_lo_mhz,
        (double)asl_calc_rf_bw_hz(eff_rx_if_hz) / 1000.0, (double)asl_calc_rf_bw_hz(eff_tx_if_hz) / 1000.0,
        d->cfg.tx_port, d->cfg.rx_port, d->cfg.tx_inhibit ? "true" : "false",
        d->hw_st.ptt_active ? "true" : "false", d->hw_st.ptt_active ? "true" : "false", node_tx_src,
        net_rx_keyed ? "true" : "false", net_tx_keyed ? "true" : "false",
        net_rx_dbfs, net_tx_dbfs,
        asl_audio_dbfs, asl_audio_dir,
        d->hw_st.cor_active ? "true" : "false",
        d->hw_st.sql_open ? "true" : "false", d->hw_st.ctcss_lock ? "true" : "false",
        d->hw_st.dcs_lock ? "true" : "false", (d->hw_st.dtmf_active || d->sw_dtmf.active) ? "true" : "false",
        d->hw_st.cw_busy ? "true" : "false", d->hw_st.beep_busy ? "true" : "false",
        d->tot_tripped ? "true" : "false", (d->parrot_armed || d->parrot_recording) ? "true" : "false",
        d->test_carrier_active ? "true" : "false", tx_el, eff_tot,
        d->hw_st.rssi_raw, d->hw_st.rssi_dbm, d->hw_st.noise_raw,
        (d->hw_st.cor_active && !d->hw_st.ptt_active &&
         (uint32_t)(now_ms_st - d->sql_open_since_ms) >= 120U)
            ? (d->fpga.sim_mode ? d->hw_st.peak_dev_khz : d->dev_meter.env_khz) : 0.0,
        d->hw_st.rx_fifo_lvl, d->hw_st.tx_fifo_lvl, d->hw_st.tx_underruns,
        active_codec_str, asl_codec_kbps(active_fmt), e_cwarn, e_lalert,
        d->cfg.allstar_enabled ? "true" : "false", e_node, e_cs,
        d->net.iax_registered ? "true" : "false", e_iax,
        d->cfg.echolink_enabled ? "true" : "false", e_elmode, e_elcs,
        e_eldisc, el_dir_cnt,
        el_px_conn ? "true" : "false", el_px_rtt, el_px_scan ? "true" : "false", e_elpxn, e_elpxa,
        e_elsrvmsg,
        d->net.el_registered ? "true" : "false", e_el,
        e_msg);

    int lcnt = 0;
    time_t now = time(NULL);
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        const AllstarPeer* p = &d->net.peers[i];
        if (!p->active) continue;
        char ln[48], ll[96], lw[192];
        allstar_json_esc(p->node, ln, sizeof(ln));
        allstar_json_esc(p->label, ll, sizeof(ll));
        allstar_json_esc(p->codec_warn, lw, sizeof(lw));
        int cok = asl_codec_is_supported(p->codec_fmt);
        const char* cname = cok ? asl_codec_name(p->codec_fmt)
                                : (!p->established ? "CONNECTING"
                                   : (p->codec_mismatch ? "UNSUPPORTED" : "DETECTING"));
        pos += (size_t)snprintf(out + pos, (pos < sz) ? (sz - pos) : 0,
            "%s{\"network\":\"%s\",\"node\":\"%s\",\"label\":\"%s\","
            "\"mode\":\"%s\",\"established\":%s,\"keyed\":%s,\"elapsed_s\":%ld,"
            "\"codec\":\"%s\",\"codec_kbps\":%d,\"codec_ok\":%s,\"codec_warn\":\"%s\"}",
            lcnt++ ? "," : "",
            p->network == PEER_NET_ECHOLINK ? "echolink" : "allstar",
            ln, ll, p->monitor_only ? "monitor" : "transceive",
            p->established ? "true" : "false",
            p->keyed ? "true" : "false", (long)(now - p->connected_at),
            cname, asl_codec_kbps(p->codec_fmt), cok ? "true" : "false", lw);
    }

    pos += (size_t)snprintf(out + pos, (pos < sz) ? (sz - pos) : 0, "],\"dtmf_log\":[");
    for (int i = d->dtmf_log_cnt - 1; i >= 0; --i) {
        const DtmfLogEntry* e = &d->dtmf_log[i];
        char ds[32], dd[64], dr[192];
        allstar_json_esc(e->source, ds, sizeof(ds));
        allstar_json_esc(e->digits, dd, sizeof(dd));
        allstar_json_esc(e->result, dr, sizeof(dr));
        pos += (size_t)snprintf(out + pos, (pos < sz) ? (sz - pos) : 0,
            "%s{\"ts\":%ld,\"source\":\"%s\",\"digits\":\"%s\",\"result\":\"%s\"}",
            (i == d->dtmf_log_cnt - 1) ? "" : ",", (long)e->ts, ds, dd, dr);
    }
    snprintf(out + pos, (pos < sz) ? (sz - pos) : 0, "]}");
    pthread_mutex_unlock(&d->lock);
}

static void write_all_fd(int fd, const void* buf, size_t len) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

// Strict server-side input sanitizers & validators (zero XSS / command / JSON injection)
static void asl_san_digits(char* s, size_t max_len) {
    if (!s) return;
    size_t o = 0;
    for (size_t i = 0; s[i] && o < max_len; ++i) {
        if (isdigit((unsigned char)s[i])) s[o++] = s[i];
    }
    s[o] = '\0';
}

static void asl_san_callsign(char* s, size_t max_len) {
    if (!s) return;
    size_t o = 0;
    for (size_t i = 0; s[i] && o < max_len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c == '-' || c == '/') s[o++] = (char)toupper(c);
    }
    s[o] = '\0';
}

static void asl_san_cw(char* s, size_t max_len) {
    if (!s) return;
    size_t o = 0;
    for (size_t i = 0; s[i] && o < max_len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c == ' ' || c == '/' || c == '-' || c == '.') s[o++] = (char)toupper(c);
    }
    s[o] = '\0';
}

static void asl_san_dtmf(char* s, size_t max_len) {
    if (!s) return;
    size_t o = 0;
    for (size_t i = 0; s[i] && o < max_len; ++i) {
        char c = (char)toupper((unsigned char)s[i]);
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'D') || c == '*' || c == '#') s[o++] = c;
    }
    s[o] = '\0';
}

static void asl_san_label(char* s, size_t max_len) {
    if (!s) return;
    size_t o = 0;
    for (size_t i = 0; s[i] && o < max_len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7E) continue;
        if (c == '<' || c == '>' || c == '"' || c == '\'' || c == '`' || c == '\\' || c == ';' || c == '|' || c == '$') continue;
        s[o++] = (char)c;
    }
    s[o] = '\0';
}

static void asl_san_wx_station(char* s, size_t max_len) {
    if (!s) return;
    size_t o = 0;
    for (size_t i = 0; s[i] && o < max_len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (isalnum(c) || c == ' ' || c == ',' || c == '.' || c == '-' || c == '_' || c == '+') s[o++] = (char)c;
    }
    s[o] = '\0';
}

static int asl_pem_is_safe(const char* pem, const char* begin_marker, const char* end_marker) {
    if (!pem || !pem[0]) return 0;
    if (!strstr(pem, begin_marker) || !strstr(pem, end_marker)) return 0;
    for (const char* p = pem; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n' || c == '\r' || c == '\t') continue;
        if (c < 0x20 || c > 0x7E) return 0;
    }
    return 1;
}

static void send_http_json_cookie(int fd, int code, const char* st, const char* json, const char* extra_hdr) {
    char hdr[1024];
    size_t blen = strlen(json);
    int hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 %d %s\r\n"
                      "Content-Type: application/json\r\n"
                      "X-Content-Type-Options: nosniff\r\n"
                      "X-Frame-Options: DENY\r\n"
                      "Referrer-Policy: no-referrer\r\n"
                      "Permissions-Policy: camera=(), microphone=(), geolocation=()\r\n"
                      "Cache-Control: no-store\r\n"
                      "%s"
                      "Content-Length: %zu\r\n"
                      "Connection: close\r\n\r\n",
                      code, st, (extra_hdr && extra_hdr[0]) ? extra_hdr : "", blen);
    if (hl > 0) write_all_fd(fd, hdr, (size_t)hl);
    if (blen > 0) write_all_fd(fd, json, blen);
}

static void send_http_json(int fd, int code, const char* st, const char* json) {
    send_http_json_cookie(fd, code, st, json, NULL);
}

static void send_http_redirect(int fd, const char* location) {
    char hdr[512];
    int hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 302 Found\r\n"
                      "Location: %s\r\n"
                      "Cache-Control: no-store\r\n"
                      "Content-Length: 0\r\n"
                      "Connection: close\r\n\r\n",
                      location);
    if (hl > 0) write_all_fd(fd, hdr, (size_t)hl);
}

static AslRateTable g_login_rl;
static AslRateTable g_reg_rl;

static char g_html_path[256] = "";

static void send_http_html_file(int fd, const char* fpath) {
    FILE* f = (fpath && fpath[0]) ? fopen(fpath, "rb") : NULL;
    if (!f) {
        const char* fallback = "<!doctype html><html><body style='background:#151618;color:#eee;font-family:sans-serif;padding:24px'><h2>LibreNode Daemon Running</h2><p>Web UI HTML not found. Pass <code>-H /path/to/index.html</code> or run <code>make web</code>.</p></body></html>";
        char hdr[256];
        size_t blen = strlen(fallback);
        int hl = snprintf(hdr, sizeof(hdr),
                          "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                          "X-Content-Type-Options: nosniff\r\nX-Frame-Options: SAMEORIGIN\r\n"
                          "Cache-Control: no-cache\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                          blen);
        if (hl > 0) write_all_fd(fd, hdr, (size_t)hl);
        write_all_fd(fd, fallback, blen);
        return;
    }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz <= 0 || fsz > 8 * 1024 * 1024) {
        fclose(f);
        send_http_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"Invalid HTML size\"}");
        return;
    }
    char* buf = (char*)malloc((size_t)fsz);
    if (!buf) {
        fclose(f);
        send_http_json(fd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"OOM\"}");
        return;
    }
    size_t got = fread(buf, 1, (size_t)fsz, f);
    fclose(f);
    char hdr[768];
    int hl = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
                      "X-Content-Type-Options: nosniff\r\n"
                      "X-Frame-Options: DENY\r\n"
                      "Referrer-Policy: no-referrer\r\n"
                      "Permissions-Policy: camera=(), microphone=(), geolocation=()\r\n"
                      "Content-Security-Policy: default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'self'; frame-ancestors 'none'; form-action 'self'\r\n"
                      "Cache-Control: no-cache\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                      got);
    if (hl > 0) write_all_fd(fd, hdr, (size_t)hl);
    if (got > 0) write_all_fd(fd, buf, got);
    free(buf);
}

static void asl_extract_host_hdr(const char* req, char* out, size_t sz) {
    out[0] = '\0';
    const char* hdr_end = strstr(req, "\r\n\r\n");
    const char* h = strcasestr(req, "\r\nHost:");
    if (!h || (hdr_end && h >= hdr_end)) return;
    h += 7;
    while (*h == ' ' || *h == '\t') h++;
    size_t i = 0;
    while (h[i] && h[i] != '\r' && h[i] != '\n' && h[i] != ':' && h[i] != '/' && i + 1 < sz) {
        unsigned char c = (unsigned char)h[i];
        if (!isalnum(c) && c != '.' && c != '-') { out[0] = '\0'; return; }
        out[i] = (char)c;
        i++;
    }
    out[i] = '\0';
    if (i > 0 && (out[0] == '-' || out[0] == '.')) out[0] = '\0';
}

// Decode a JSON string that may contain \n escapes (for PEM cert/key uploads)
static int asl_jstr_pem(const char* json, const char* key, char* out, size_t out_sz) {
    if (!json || !key || !out || out_sz < 2) return -1;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if (!p) return -1;
    p = strchr(p + strlen(pat), ':');
    if (!p) return -1;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return -1;
    p++;
    size_t o = 0;
    while (*p && *p != '"' && o + 1 < out_sz) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') out[o++] = '\n';
            else if (*p == 'r') out[o++] = '\r';
            else if (*p == 't') out[o++] = '\t';
            else out[o++] = *p;
            p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    return (*p == '"') ? 0 : -1;
}

static void handle_http_client(int cfd, const char* peer_ip, int forced_https) {
    char* req = (char*)calloc(1, 65536);
    if (!req) { close(cfd); return; }
    ssize_t total = 0;
    struct timeval tv = {2, 0};
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    while (total < 65535) {
        ssize_t n = read(cfd, req + total, (size_t)(65535 - total));
        if (n <= 0) break;
        total += n;
        req[total] = '\0';
        char* he = strstr(req, "\r\n\r\n");
        if (he) {
            size_t cl = 0;
            const char* clp = strcasestr(req, "\r\nContent-Length:");
            if (clp && clp < he) cl = (size_t)strtoul(clp + 17, NULL, 10);
            if ((size_t)(total - (he + 4 - req)) >= cl) break;
        }
    }
    if (total <= 0) { free(req); close(cfd); return; }

    char method[16] = "", raw_path[256] = "", path[256] = "";
    if (sscanf(req, "%15s %255s", method, raw_path) != 2) { free(req); close(cfd); return; }
    snprintf(path, sizeof(path), "%s", raw_path);
    char* q = strchr(path, '?');
    if (q) *q = '\0';
    if (!asl_path_is_safe(raw_path)) {
        send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid path\"}");
        free(req); close(cfd); return;
    }
    const char* body = strstr(req, "\r\n\r\n");
    body = body ? (body + 4) : "";

    char client_ip[48] = "";
    asl_auth_client_ip(req, peer_ip, client_ip);
    int is_https = forced_https || asl_req_is_https(req);
    int via_remote = asl_req_is_remote(req, peer_ip);
    AslAuthConfig ac_cur;
    asl_auth_load(&ac_cur);
    int remote_locked = (via_remote && !ac_cur.enabled) ? 1 : 0;

    AslHttpsConfig hc;
    asl_https_load(&hc);

    // Optional Force-HTTPS redirect for plain HTTP browser hits when cert is installed
    if (strcmp(method, "GET") == 0 && asl_is_ui_path(path) &&
        hc.force_https && !is_https && asl_https_cert_present()) {
        char host[128] = "";
        asl_extract_host_hdr(req, host, sizeof(host));
        if (host[0]) {
            char loc[256];
            if (hc.https_port == 443) snprintf(loc, sizeof(loc), "https://%s/", host);
            else snprintf(loc, sizeof(loc), "https://%s:%d/", host, hc.https_port);
            send_http_redirect(cfd, loc);
            free(req); close(cfd); return;
        }
    }

    // Block cross-site CSRF on ALL state-changing HTTP methods (POST/PUT/DELETE/PATCH)
    if (strcmp(method, "GET") != 0 && strcmp(method, "HEAD") != 0 &&
        strcmp(method, "OPTIONS") != 0 && !asl_origin_allowed(req)) {
        asl_access_log(client_ip, "", "none", "CSRF_BLOCKED", path);
        send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Cross-origin request rejected\"}");
        free(req); close(cfd); return;
    }

    int auth_en = 0, req_role = ASL_ROLE_NONE;
    char req_user[32] = "";
    int req_authed = asl_auth_check_request_role_ex(req, raw_path, peer_ip, &auth_en, req_user, sizeof(req_user), &req_role);

    if (strcmp(method, "OPTIONS") == 0) {
        send_http_json(cfd, 200, "OK", "{\"ok\":true}");
    } else if (strcmp(method, "GET") == 0 && asl_is_ui_path(path)) {
        send_http_html_file(cfd, g_html_path);
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/auth/status") == 0) {
        char cs[16] = "", pcs[16] = "";
        if (req_authed && req_user[0]) asl_users_get_callsign(req_user, cs, sizeof(cs), pcs, sizeof(pcs));
        int pend = (req_authed && asl_role_is_admin(req_role)) ? asl_users_count_pending() : 0;
        char resp[640];
        snprintf(resp, sizeof(resp),
                 "{\"ok\":true,\"enabled\":%s,\"allow_register\":%s,\"authenticated\":%s,"
                 "\"via_remote\":%s,\"remote_locked\":%s,"
                 "\"https_cert\":%s,\"force_https\":%s,\"https_port\":%d,\"is_https\":%s,"
                 "\"username\":\"%s\",\"role\":\"%s\",\"callsign\":\"%s\",\"pending_count\":%d}",
                 auth_en ? "true" : "false",
                 ac_cur.allow_register ? "true" : "false",
                 req_authed ? "true" : "false",
                 via_remote ? "true" : "false",
                 remote_locked ? "true" : "false",
                 asl_https_cert_present() ? "true" : "false",
                 hc.force_https ? "true" : "false",
                 hc.https_port,
                 is_https ? "true" : "false",
                 req_authed ? req_user : "",
                 req_authed ? asl_role_to_str(req_role) : "none",
                 cs, pend);
        send_http_json(cfd, 200, "OK", resp);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/login") == 0) {
        long wait_s = 0;
        if (remote_locked) {
            asl_access_log(client_ip, "", "none", "REMOTE_LOCKED", "Blocked remote login before LAN password setup");
            send_http_json(cfd, 403, "Forbidden",
                           "{\"ok\":false,\"remote_locked\":true,\"error\":\"Remote access is locked until password protection is enabled from the local network (LAN).\"}");
        } else if (!asl_rl_check(&g_login_rl, client_ip, &wait_s)) {
            char detail[96], resp[160];
            snprintf(detail, sizeof(detail), "Login rate-limited (%lds wait)", wait_s);
            asl_access_log(client_ip, "", "none", "RATE_LIMITED", detail);
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"Too many login attempts — retry in %ld s\"}", wait_s);
            send_http_json(cfd, 429, "Too Many Requests", resp);
        } else {
            char u_in[48] = "", p_in[140] = "";
            int rem = 1;
            (void)asl_jstr(body, "username", u_in, sizeof(u_in));
            (void)asl_jstr(body, "password", p_in, sizeof(p_in));
            (void)asl_jbool(body, "remember", &rem);
            AslUser users[ASL_AUTH_MAX_USERS];
            int ucnt = asl_users_load(users);
            int idx = asl_users_find(users, ucnt, u_in);
            int ok_pw = 0;
            char matched_user[32] = "", matched_role[16] = "viewer";
            if (idx >= 0) {
                if (strcmp(users[idx].status, "active") == 0) {
                    char calc[65];
                    asl_auth_hash_pw(users[idx].salt, p_in, calc);
                    if (asl_ct_eq(calc, users[idx].hash)) {
                        ok_pw = 1;
                        snprintf(matched_user, sizeof(matched_user), "%s", users[idx].username);
                        snprintf(matched_role, sizeof(matched_role), "%s", users[idx].role);
                    }
                }
            } else if (ac_cur.enabled && ac_cur.username[0] && strcasecmp(u_in, ac_cur.username) == 0 && strlen(ac_cur.hash) == 64) {
                char calc[65];
                asl_auth_hash_pw(ac_cur.salt, p_in, calc);
                if (asl_ct_eq(calc, ac_cur.hash)) {
                    ok_pw = 1;
                    snprintf(matched_user, sizeof(matched_user), "%s", ac_cur.username);
                    snprintf(matched_role, sizeof(matched_role), "admin");
                }
            } else {
                // Constant-time dummy KDF work so unknown/inactive usernames cannot be enumerated by timing
                char dummy_calc[65];
                asl_auth_hash_pw("0123456789abcdef0123456789abcdef", p_in, dummy_calc);
            }
            if (!ok_pw) {
                asl_rl_record_fail(&g_login_rl, client_ip, 5, 30);
                char det[96];
                snprintf(det, sizeof(det), "Failed login for user '%.31s'", u_in);
                asl_access_log(client_ip, u_in, "none", "LOGIN_FAIL", det);
                send_http_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"Invalid username or password\"}");
            } else {
                asl_rl_clear(&g_login_rl, client_ip);
                long ttl = rem ? (7L * 86400L) : (12L * 3600L);
                char tok[65] = "";
                if (asl_auth_session_create(matched_user, matched_role, ttl, tok) != 0) {
                    send_http_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"Failed to create session\"}");
                } else {
                    asl_access_log(client_ip, matched_user, matched_role, "LOGIN_OK", is_https ? "HTTPS login" : "HTTP login");
                    char cookie_hdr[256], resp[256];
                    snprintf(cookie_hdr, sizeof(cookie_hdr),
                             "Set-Cookie: librenode_auth=%s; Path=/; HttpOnly; SameSite=Lax%s; Max-Age=%ld\r\n",
                             tok, is_https ? "; Secure" : "", ttl);
                    snprintf(resp, sizeof(resp),
                             "{\"ok\":true,\"token\":\"%s\",\"username\":\"%s\",\"role\":\"%s\",\"expires_in\":%ld}",
                             tok, matched_user, matched_role, ttl);
                    send_http_json_cookie(cfd, 200, "OK", resp, cookie_hdr);
                }
            }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/register") == 0) {
        long wait_s = 0;
        if (remote_locked || !ac_cur.enabled) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Account registration requires password protection to be enabled first.\"}");
        } else if (!ac_cur.allow_register) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"New account requests are currently disabled by the administrator.\"}");
        } else if (!asl_rl_check(&g_reg_rl, client_ip, &wait_s)) {
            char resp[160];
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"Too many requests — retry in %ld s\"}", wait_s);
            send_http_json(cfd, 429, "Too Many Requests", resp);
        } else {
            char u_raw[48] = "", u_clean[32] = "", cs_raw[24] = "", cs_clean[16] = "", note_raw[96] = "", note_clean[64] = "", pw[140] = "", pw_err[128] = "";
            (void)asl_jstr(body, "username", u_raw, sizeof(u_raw));
            (void)asl_jstr(body, "callsign", cs_raw, sizeof(cs_raw));
            (void)asl_jstr(body, "note", note_raw, sizeof(note_raw));
            (void)asl_jstr(body, "password", pw, sizeof(pw));
            asl_auth_sanitize_user(u_raw, u_clean, sizeof(u_clean));
            asl_auth_sanitize_text(note_raw, note_clean, sizeof(note_clean));
            AslUser users[ASL_AUTH_MAX_USERS];
            int ucnt = asl_users_load(users);
            int pend_cnt = 0;
            for (int i = 0; i < ucnt; ++i) if (strcmp(users[i].status, "pending") == 0) pend_cnt++;
            if (strlen(u_clean) < 3) {
                send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Username must be 3–24 letters/digits\"}");
            } else if (!asl_auth_validate_callsign(cs_raw, cs_clean, sizeof(cs_clean))) {
                send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Valid amateur callsign is required (e.g. N0CALL)\"}");
            } else if (!asl_auth_validate_password(u_clean, pw, pw_err, sizeof(pw_err))) {
                char e[192], resp[256];
                allstar_json_esc(pw_err, e, sizeof(e));
                snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
                send_http_json(cfd, 400, "Bad Request", resp);
            } else if (asl_users_find(users, ucnt, u_clean) >= 0) {
                send_http_json(cfd, 409, "Conflict", "{\"ok\":false,\"error\":\"Username already exists\"}");
            } else if (ucnt >= ASL_AUTH_MAX_USERS || pend_cnt >= ASL_AUTH_MAX_PENDING) {
                send_http_json(cfd, 429, "Too Many Requests", "{\"ok\":false,\"error\":\"Pending account queue is full\"}");
            } else {
                AslUser nu;
                memset(&nu, 0, sizeof(nu));
                snprintf(nu.username, sizeof(nu.username), "%s", u_clean);
                snprintf(nu.callsign, sizeof(nu.callsign), "%s", cs_clean);
                snprintf(nu.role, sizeof(nu.role), "viewer");
                snprintf(nu.status, sizeof(nu.status), "pending");
                snprintf(nu.note, sizeof(nu.note), "%s", note_clean);
                nu.created = (long long)time(NULL);
                (void)asl_rand_hex(16, nu.salt);
                asl_auth_hash_pw(nu.salt, pw, nu.hash);
                users[ucnt++] = nu;
                if (asl_users_save(users, ucnt) != 0) {
                    send_http_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"Could not save user request\"}");
                } else {
                    asl_rl_record_fail(&g_reg_rl, client_ip, 3, 60);
                    char det[128];
                    snprintf(det, sizeof(det), "New account request '%s' (%s)", nu.username, nu.callsign);
                    asl_access_log(client_ip, nu.username, "pending", "REGISTER_REQ", det);
                    send_http_json(cfd, 200, "OK", "{\"ok\":true,\"message\":\"Access request submitted — awaiting administrator approval.\"}");
                }
            }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/logout") == 0) {
        char tok[65] = "";
        if (asl_auth_extract_token(req, raw_path, tok)) {
            asl_auth_session_revoke(tok);
        }
        if (req_user[0]) asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "LOGOUT", "User signed out");
        char clr_cookie[160];
        snprintf(clr_cookie, sizeof(clr_cookie),
                 "Set-Cookie: librenode_auth=; Path=/; HttpOnly; SameSite=Lax%s; Max-Age=0\r\n",
                 is_https ? "; Secure" : "");
        send_http_json_cookie(cfd, 200, "OK", "{\"ok\":true}", clr_cookie);
    } else if (!req_authed) {
        if (remote_locked) {
            asl_access_log(client_ip, "", "none", "REMOTE_LOCKED", path);
            send_http_json(cfd, 403, "Forbidden",
                           "{\"ok\":false,\"remote_locked\":true,\"error\":\"Remote access locked until password protection is enabled from LAN\"}");
        } else {
            send_http_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"Authentication required\"}");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/config") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            int want_en = ac_cur.enabled;
            (void)asl_jbool(body, "enabled", &want_en);
            char cur_pw[140] = "", new_pw[140] = "", new_user[48] = "", clean_u[32] = "", pw_err[128] = "";
            (void)asl_jstr(body, "current_password", cur_pw, sizeof(cur_pw));
            (void)asl_jstr(body, "new_password", new_pw, sizeof(new_pw));
            (void)asl_jstr(body, "username", new_user, sizeof(new_user));
            asl_auth_sanitize_user(new_user[0] ? new_user : (ac_cur.username[0] ? ac_cur.username : "admin"), clean_u, sizeof(clean_u));
            if (!clean_u[0]) snprintf(clean_u, sizeof(clean_u), "admin");

            if (!want_en && via_remote) {
                send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Password protection cannot be disabled over a remote connection\"}");
            } else {
                // Verify current password when changing existing enabled auth
                int pw_ok = 1;
                if (ac_cur.enabled && strlen(ac_cur.hash) == 64) {
                    char calc[65];
                    asl_auth_hash_pw(ac_cur.salt, cur_pw, calc);
                    if (!asl_ct_eq(calc, ac_cur.hash)) pw_ok = 0;
                }
                if (!pw_ok) {
                    asl_access_log(client_ip, req_user, "admin", "AUTH_CFG_FAIL", "Wrong current password");
                    send_http_json(cfd, 401, "Unauthorized", "{\"ok\":false,\"error\":\"Current password is incorrect\"}");
                } else if (want_en && !new_pw[0] && strlen(ac_cur.hash) != 64) {
                    send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Set an admin password to enable login protection\"}");
                } else if (new_pw[0] && !asl_auth_validate_password(clean_u, new_pw, pw_err, sizeof(pw_err))) {
                    char e[192], resp[256];
                    allstar_json_esc(pw_err, e, sizeof(e));
                    snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
                    send_http_json(cfd, 400, "Bad Request", resp);
                } else {
                    AslAuthConfig nxt = ac_cur;
                    nxt.enabled = want_en ? 1 : 0;
                    snprintf(nxt.username, sizeof(nxt.username), "%s", clean_u);
                    if (new_pw[0]) {
                        (void)asl_rand_hex(16, nxt.salt);
                        asl_auth_hash_pw(nxt.salt, new_pw, nxt.hash);
                    }
                    if (asl_auth_save(&nxt) != 0) {
                        send_http_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"Failed to save auth.json\"}");
                    } else {
                        // Sync primary admin row in users.json
                        AslUser users[ASL_AUTH_MAX_USERS];
                        int ucnt = asl_users_load(users);
                        int idx = asl_users_find(users, ucnt, nxt.username);
                        if (idx < 0 && ucnt < ASL_AUTH_MAX_USERS) {
                            idx = ucnt++;
                            memset(&users[idx], 0, sizeof(AslUser));
                            snprintf(users[idx].username, sizeof(users[idx].username), "%s", nxt.username);
                            snprintf(users[idx].note, sizeof(users[idx].note), "Primary administrator");
                            users[idx].created = (long long)time(NULL);
                        }
                        if (idx >= 0) {
                            snprintf(users[idx].role, sizeof(users[idx].role), "admin");
                            snprintf(users[idx].status, sizeof(users[idx].status), "active");
                            snprintf(users[idx].salt, sizeof(users[idx].salt), "%s", nxt.salt);
                            snprintf(users[idx].hash, sizeof(users[idx].hash), "%s", nxt.hash);
                            (void)asl_users_save(users, ucnt);
                        }
                        asl_auth_sessions_clear();
                        char tok[65] = "", cookie_hdr[256] = "", resp[256];
                        if (nxt.enabled && asl_auth_session_create(nxt.username, "admin", 7L * 86400L, tok) == 0) {
                            snprintf(cookie_hdr, sizeof(cookie_hdr),
                                     "Set-Cookie: librenode_auth=%s; Path=/; HttpOnly; SameSite=Lax%s; Max-Age=%ld\r\n",
                                     tok, is_https ? "; Secure" : "", 7L * 86400L);
                        }
                        asl_access_log(client_ip, nxt.username, "admin", "AUTH_CONFIG",
                                       nxt.enabled ? "Password protection enabled/updated" : "Password protection disabled (LAN)");
                        snprintf(resp, sizeof(resp), "{\"ok\":true,\"enabled\":%s,\"token\":\"%s\"}",
                                 nxt.enabled ? "true" : "false", tok);
                        send_http_json_cookie(cfd, 200, "OK", resp, cookie_hdr);
                    }
                }
            }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/register_toggle") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            int allow = ac_cur.allow_register;
            (void)asl_jbool(body, "allow_register", &allow);
            ac_cur.allow_register = allow ? 1 : 0;
            (void)asl_auth_save(&ac_cur);
            asl_access_log(client_ip, req_user, "admin", "REG_POLICY", allow ? "Open registration enabled" : "Open registration disabled");
            char resp[96];
            snprintf(resp, sizeof(resp), "{\"ok\":true,\"allow_register\":%s}", ac_cur.allow_register ? "true" : "false");
            send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/auth/users") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            AslUser users[ASL_AUTH_MAX_USERS];
            int ucnt = asl_users_load(users);
            size_t cap = 256 + (size_t)ucnt * 256;
            char* out = (char*)malloc(cap);
            if (out) {
                size_t pos = (size_t)snprintf(out, cap, "{\"ok\":true,\"allow_register\":%s,\"users\":[",
                                              ac_cur.allow_register ? "true" : "false");
                for (int i = 0; i < ucnt; ++i) {
                    char eu[64], ecs[32], en[128];
                    allstar_json_esc(users[i].username, eu, sizeof(eu));
                    allstar_json_esc(users[i].callsign, ecs, sizeof(ecs));
                    allstar_json_esc(users[i].note, en, sizeof(en));
                    pos += (size_t)snprintf(out + pos, (pos < cap) ? (cap - pos) : 0,
                                            "%s{\"username\":\"%s\",\"callsign\":\"%s\",\"role\":\"%s\",\"status\":\"%s\",\"note\":\"%s\",\"created\":%lld}",
                                            i ? "," : "", eu, ecs, users[i].role, users[i].status, en, users[i].created);
                }
                snprintf(out + pos, (pos < cap) ? (cap - pos) : 0, "]}");
                send_http_json(cfd, 200, "OK", out);
                free(out);
            }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/auth/users/review") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            char target[32] = "", action[24] = "", role_s[24] = "viewer";
            (void)asl_jstr(body, "username", target, sizeof(target));
            (void)asl_jstr(body, "action", action, sizeof(action));
            (void)asl_jstr(body, "role", role_s, sizeof(role_s));
            AslUser users[ASL_AUTH_MAX_USERS];
            int ucnt = asl_users_load(users);
            int idx = asl_users_find(users, ucnt, target);
            if (idx < 0) {
                send_http_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"User not found\"}");
            } else if (strcasecmp(users[idx].username, ac_cur.username) == 0 &&
                       (strcmp(action, "delete") == 0 || strcmp(action, "disable") == 0 || strcmp(action, "deny") == 0)) {
                send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Cannot remove or disable the primary administrator\"}");
            } else {
                const char* safe_role = (strcmp(role_s, "admin") == 0) ? "admin"
                                      : (strcmp(role_s, "operator") == 0) ? "operator" : "viewer";
                char det[128] = "";
                if (strcmp(action, "approve") == 0 || strcmp(action, "enable") == 0) {
                    snprintf(users[idx].status, sizeof(users[idx].status), "active");
                    snprintf(users[idx].role, sizeof(users[idx].role), "%s", safe_role);
                    snprintf(det, sizeof(det), "Approved/enabled '%s' as %s", users[idx].username, safe_role);
                } else if (strcmp(action, "role") == 0) {
                    snprintf(users[idx].role, sizeof(users[idx].role), "%s", safe_role);
                    asl_auth_session_revoke_user(users[idx].username);
                    snprintf(det, sizeof(det), "Changed role of '%s' -> %s", users[idx].username, safe_role);
                } else if (strcmp(action, "disable") == 0) {
                    snprintf(users[idx].status, sizeof(users[idx].status), "disabled");
                    asl_auth_session_revoke_user(users[idx].username);
                    snprintf(det, sizeof(det), "Disabled account '%s'", users[idx].username);
                } else if (strcmp(action, "deny") == 0 || strcmp(action, "delete") == 0) {
                    snprintf(det, sizeof(det), "Removed account '%s'", users[idx].username);
                    asl_auth_session_revoke_user(users[idx].username);
                    for (int k = idx; k + 1 < ucnt; ++k) users[k] = users[k + 1];
                    ucnt--;
                }
                (void)asl_users_save(users, ucnt);
                asl_access_log(client_ip, req_user, "admin", "USER_REVIEW", det[0] ? det : action);
                send_http_json(cfd, 200, "OK", "{\"ok\":true}");
            }
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/admin/access_log") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            char* j = asl_access_log_read_json();
            if (j) { send_http_json(cfd, 200, "OK", j); free(j); }
            else send_http_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"OOM\"}");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/access_log/clear") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            (void)asl_access_log_clear(client_ip, req_user);
            send_http_json(cfd, 200, "OK", "{\"ok\":true}");
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/admin/https") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            char resp[256];
            snprintf(resp, sizeof(resp),
                     "{\"ok\":true,\"cert_present\":%s,\"force_https\":%s,\"https_port\":%d,\"is_https\":%s}",
                     asl_https_cert_present() ? "true" : "false",
                     hc.force_https ? "true" : "false",
                     hc.https_port,
                     is_https ? "true" : "false");
            send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/admin/https/cert") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            FILE* f = fopen(asl_https_cert_path(), "rb");
            if (!f) {
                send_http_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"No TLS certificate installed\"}");
            } else {
                char pem[16384];
                size_t got = fread(pem, 1, sizeof(pem) - 1, f);
                fclose(f);
                char hdr[256];
                int hl = snprintf(hdr, sizeof(hdr),
                                  "HTTP/1.1 200 OK\r\nContent-Type: application/x-pem-file\r\n"
                                  "Content-Disposition: attachment; filename=\"librenode.crt\"\r\n"
                                  "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                                  got);
                if (hl > 0) write_all_fd(cfd, hdr, (size_t)hl);
                if (got > 0) write_all_fd(cfd, pem, got);
            }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/https") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            int regen = 0;
            (void)asl_jbool(body, "regen_cert", &regen);
            int want_force = hc.force_https;
            if (asl_jbool(body, "force_https", &want_force) == 0) hc.force_https = want_force ? 1 : 0;
            int want_port = hc.https_port;
            if (asl_jint(body, "https_port", &want_port) == 0 && want_port >= 1 && want_port <= 65535) hc.https_port = want_port;

            char* cert_pem = (char*)calloc(1, 16384);
            char* key_pem  = (char*)calloc(1, 16384);
            int has_cert = (cert_pem && asl_jstr_pem(body, "cert_pem", cert_pem, 16384) == 0 && cert_pem[0]);
            int has_key  = (key_pem  && asl_jstr_pem(body, "key_pem",  key_pem,  16384) == 0 && key_pem[0]);
            char err_msg[160] = "";

            if (has_cert || has_key) {
                if (!has_cert || !has_key ||
                    !asl_pem_is_safe(cert_pem, "-----BEGIN CERTIFICATE-----", "-----END CERTIFICATE-----") ||
                    !asl_pem_is_safe(key_pem, "-----BEGIN ", "-----END ")) {
                    snprintf(err_msg, sizeof(err_msg), "Both valid PEM certificate and PEM private key are required");
                } else if (asl_atomic_write_file(asl_https_cert_path(), 0644, cert_pem, strlen(cert_pem)) != 0 ||
                           asl_atomic_write_file(asl_https_key_path(), 0600, key_pem, strlen(key_pem)) != 0) {
                    snprintf(err_msg, sizeof(err_msg), "Failed to store TLS certificate/key");
                } else {
                    asl_https_reload_tls();
                    asl_access_log(client_ip, req_user, "admin", "HTTPS_CERT", "Installed custom PEM TLS certificate");
                }
            } else if (regen) {
                char cn[64] = "";
                (void)asl_jstr(body, "common_name", cn, sizeof(cn));
                if (asl_https_regen_selfsigned(cn) != 0) {
                    snprintf(err_msg, sizeof(err_msg), "Self-signed certificate generation failed (openssl unavailable?)");
                } else {
                    asl_access_log(client_ip, req_user, "admin", "HTTPS_CERT", "Regenerated self-signed TLS certificate");
                }
            }
            free(cert_pem);
            free(key_pem);

            if (err_msg[0]) {
                char e[200], resp[256];
                allstar_json_esc(err_msg, e, sizeof(e));
                snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
                send_http_json(cfd, 400, "Bad Request", resp);
            } else {
                if (hc.force_https && !asl_https_cert_present()) hc.force_https = 0;
                (void)asl_https_save(&hc);
                asl_access_log(client_ip, req_user, "admin", "HTTPS_CONFIG",
                               hc.force_https ? "Force HTTPS redirect enabled" : "Updated HTTPS settings");
                char resp[256];
                snprintf(resp, sizeof(resp),
                         "{\"ok\":true,\"cert_present\":%s,\"force_https\":%s,\"https_port\":%d}",
                         asl_https_cert_present() ? "true" : "false",
                         hc.force_https ? "true" : "false", hc.https_port);
                send_http_json(cfd, 200, "OK", resp);
            }
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/admin/ntp") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            AslNtpConfig nc;
            asl_ntp_load(&nc);
            int synced = 0, stratum = 0;
            char ref_src[64] = "", ref_esc[128] = "";
            asl_ntp_read_status(g_asl.fpga.sim_mode, &synced, &stratum, ref_src, sizeof(ref_src));
            allstar_json_esc(ref_src, ref_esc, sizeof(ref_esc));
            time_t now_t = time(NULL);
            struct tm gtm;
            gmtime_r(&now_t, &gtm);
            char utc_s[48];
            strftime(utc_s, sizeof(utc_s), "%Y-%m-%d %H:%M:%S UTC", &gtm);
            char resp[2048];
            size_t pos = (size_t)snprintf(resp, sizeof(resp),
                                          "{\"ok\":true,\"synced\":%s,\"stratum\":%d,\"ref_source\":\"%s\","
                                          "\"utc_time\":\"%s\",\"epoch\":%lld,\"servers\":[",
                                          synced ? "true" : "false", stratum, ref_esc,
                                          utc_s, (long long)now_t);
            for (int i = 0; i < nc.count; ++i) {
                char se[192];
                allstar_json_esc(nc.servers[i], se, sizeof(se));
                int n = snprintf(resp + pos, sizeof(resp) - pos, "%s\"%s\"", i ? "," : "", se);
                if (n > 0 && pos + (size_t)n < sizeof(resp) - 4) pos += (size_t)n;
            }
            snprintf(resp + pos, sizeof(resp) - pos, "]}");
            send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/ntp") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            int sync_only = 0;
            (void)asl_jbool(body, "sync_now", &sync_only);
            char raw_srv[1536] = "";
            int has_srv = (asl_jstr_pem(body, "servers", raw_srv, sizeof(raw_srv)) == 0);
            AslNtpConfig nc;
            char err_msg[160] = "";
            if (has_srv) {
                if (asl_ntp_parse_list(raw_srv, &nc, err_msg, sizeof(err_msg)) != 0) {
                    char e[200], resp[256];
                    allstar_json_esc(err_msg, e, sizeof(e));
                    snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
                    send_http_json(cfd, 400, "Bad Request", resp);
                } else if (asl_ntp_save(&nc) != 0) {
                    send_http_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"Failed to save NTP server list\"}");
                } else {
                    asl_ntp_apply_chrony(&nc, g_asl.fpga.sim_mode);
                    char det[128];
                    snprintf(det, sizeof(det), "Updated NTP servers (%d): %.80s", nc.count, nc.servers[0]);
                    asl_access_log(client_ip, req_user, "admin", "NTP_CONFIG", det);
                    char resp[2048];
                    size_t pos = (size_t)snprintf(resp, sizeof(resp), "{\"ok\":true,\"servers\":[");
                    for (int i = 0; i < nc.count; ++i) {
                        char se[192];
                        allstar_json_esc(nc.servers[i], se, sizeof(se));
                        int n = snprintf(resp + pos, sizeof(resp) - pos, "%s\"%s\"", i ? "," : "", se);
                        if (n > 0 && pos + (size_t)n < sizeof(resp) - 4) pos += (size_t)n;
                    }
                    snprintf(resp + pos, sizeof(resp) - pos, "]}");
                    send_http_json(cfd, 200, "OK", resp);
                }
            } else if (sync_only) {
                asl_ntp_sync_now(g_asl.fpga.sim_mode);
                asl_access_log(client_ip, req_user, "admin", "NTP_SYNC", "Triggered manual NTP clock sync");
                send_http_json(cfd, 200, "OK", "{\"ok\":true}");
            } else {
                send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Missing servers or sync_now field\"}");
            }
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/admin/network") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            AslNetCfg nc;
            asl_net_cfg_load(&nc, g_asl.fpga.sim_mode);
            char act_ip[32] = "", act_mask[32] = "", act_gw[32] = "", act_if[24] = "eth0";
            char mac[32] = "", carr[8] = "0";
            asl_get_iface_ipv4_mask("eth0", act_ip, sizeof(act_ip), act_mask, sizeof(act_mask));
            if (!act_ip[0]) {
                (void)asl_get_local_ipv4(act_ip, sizeof(act_ip), act_if, sizeof(act_if));
                if (act_if[0]) asl_get_iface_ipv4_mask(act_if, act_ip, sizeof(act_ip), act_mask, sizeof(act_mask));
            }
            asl_get_iface_gw("eth0", act_gw, sizeof(act_gw));
            asl_read_sysfs_str("/sys/class/net/eth0/address", mac, sizeof(mac));
            asl_read_sysfs_str("/sys/class/net/eth0/carrier", carr, sizeof(carr));
            int dhcp_fb_act = (access("/tmp/librenode_dhcp_fallback", F_OK) == 0) ? 1 : 0;
            pthread_mutex_lock(&g_asl.lock);
            int fb_en = g_asl.cfg.dhcp_fallback_en;
            int ann_en = g_asl.cfg.announce_ip_on_dhcp;
            char veng[16];
            snprintf(veng, sizeof(veng), "%s", g_asl.cfg.ip_voice_engine[0] ? g_asl.cfg.ip_voice_engine : "tmc0281");
            pthread_mutex_unlock(&g_asl.lock);
            char resp[1024];
            snprintf(resp, sizeof(resp),
                     "{\"ok\":true,\"eth_mode\":\"%s\",\"static_ip\":\"%s\",\"static_netmask\":\"%s\","
                     "\"static_gateway\":\"%s\",\"hostname\":\"%s\","
                     "\"dhcp_fallback_en\":%s,\"announce_ip_on_dhcp\":%s,\"ip_voice_engine\":\"%s\",\"voice_engine\":\"%s\",\"dhcp_fallback_active\":%s,"
                     "\"active_ip\":\"%s\",\"active_netmask\":\"%s\",\"active_gateway\":\"%s\","
                     "\"active_iface\":\"%s\",\"eth_mac\":\"%s\",\"eth_carrier\":%s}",
                     nc.eth_mode, nc.static_ip, nc.static_netmask, nc.static_gateway, nc.hostname,
                     fb_en ? "true" : "false", ann_en ? "true" : "false", veng, veng, dhcp_fb_act ? "true" : "false",
                     act_ip, act_mask, act_gw, act_if, mac, (carr[0] == '1') ? "true" : "false");
            send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/admin/network") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
            AslNetCfg nc;
            asl_net_cfg_load(&nc, g_asl.fpga.sim_mode);
            char mode_in[16] = "", ip_in[32] = "", nm_in[32] = "", gw_in[32] = "", hn_in[40] = "";
            int has_mode = (asl_jstr(body, "eth_mode", mode_in, sizeof(mode_in)) == 0);
            int has_ip   = (asl_jstr(body, "static_ip", ip_in, sizeof(ip_in)) == 0);
            int has_nm   = (asl_jstr(body, "static_netmask", nm_in, sizeof(nm_in)) == 0);
            int has_gw   = (asl_jstr(body, "static_gateway", gw_in, sizeof(gw_in)) == 0);
            int has_hn   = (asl_jstr(body, "hostname", hn_in, sizeof(hn_in)) == 0);
            int fb_en = -1, ann_en = -1, apply_now = 0;
            int has_fb  = (asl_jbool(body, "dhcp_fallback_en", &fb_en) == 0);
            int has_ann = (asl_jbool(body, "announce_ip_on_dhcp", &ann_en) == 0);
            char veng_in[16] = "";
            int has_veng = (asl_jstr(body, "ip_voice_engine", veng_in, sizeof(veng_in)) == 0);
            if (!has_veng) has_veng = (asl_jstr(body, "voice_engine", veng_in, sizeof(veng_in)) == 0);
            (void)asl_jbool(body, "apply_now", &apply_now);

            const char* err_s = NULL;
            if (has_mode) {
                if (strcmp(mode_in, "dhcp") != 0 && strcmp(mode_in, "static") != 0) {
                    err_s = "eth_mode must be 'dhcp' or 'static'";
                } else {
                    snprintf(nc.eth_mode, sizeof(nc.eth_mode), "%s", mode_in);
                }
            }
            if (!err_s && has_ip) snprintf(nc.static_ip, sizeof(nc.static_ip), "%.31s", ip_in);
            if (!err_s && has_nm) snprintf(nc.static_netmask, sizeof(nc.static_netmask), "%.31s", nm_in);
            if (!err_s && has_gw) snprintf(nc.static_gateway, sizeof(nc.static_gateway), "%.31s", gw_in);
            if (!err_s && has_hn && hn_in[0]) {
                if (!asl_valid_hostname(hn_in)) err_s = "Invalid hostname (use 1-32 letters, digits, or hyphens)";
                else snprintf(nc.hostname, sizeof(nc.hostname), "%.39s", hn_in);
            }
            if (!err_s && strcmp(nc.eth_mode, "static") == 0) {
                if (!asl_valid_ipv4(nc.static_ip)) err_s = "Invalid static IPv4 address";
                else if (!asl_valid_netmask(nc.static_netmask)) err_s = "Invalid subnet mask (e.g. 255.255.255.0)";
                else if (nc.static_gateway[0] && !asl_valid_ipv4(nc.static_gateway)) err_s = "Invalid default gateway IPv4 address";
            }
            if (err_s) {
                char resp[256];
                snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", err_s);
                send_http_json(cfd, 400, "Bad Request", resp);
            } else {
                pthread_mutex_lock(&g_asl.lock);
                if (has_fb)  g_asl.cfg.dhcp_fallback_en = fb_en ? 1 : 0;
                if (has_ann) g_asl.cfg.announce_ip_on_dhcp = ann_en ? 1 : 0;
                if (has_veng && asl_valid_voice_engine(veng_in)) {
                    snprintf(g_asl.cfg.ip_voice_engine, sizeof(g_asl.cfg.ip_voice_engine), "%s", veng_in);
                }
                int eff_fb = g_asl.cfg.dhcp_fallback_en;
                int eff_ann = g_asl.cfg.announce_ip_on_dhcp;
                char eff_veng[16];
                snprintf(eff_veng, sizeof(eff_veng), "%s", g_asl.cfg.ip_voice_engine[0] ? g_asl.cfg.ip_voice_engine : "tmc0281");
                (void)allstar_config_save(&g_asl.cfg);
                pthread_mutex_unlock(&g_asl.lock);
                if (asl_net_cfg_save(&nc, g_asl.fpga.sim_mode) != 0) {
                    send_http_json(cfd, 500, "Internal Server Error", "{\"ok\":false,\"error\":\"Failed to persist Ethernet config to U-Boot env\"}");
                } else {
                    char det[160];
                    snprintf(det, sizeof(det), "eth0=%s%s%s fallback=%d voice_ip=%d ip_engine=%s apply=%d",
                             nc.eth_mode, (strcmp(nc.eth_mode, "static") == 0) ? " " : "",
                             (strcmp(nc.eth_mode, "static") == 0) ? nc.static_ip : "",
                             eff_fb, eff_ann, eff_veng, apply_now);
                    asl_access_log(client_ip, req_user, "admin", "NET_CONFIG", det);
                    char resp[512];
                    snprintf(resp, sizeof(resp),
                             "{\"ok\":true,\"eth_mode\":\"%s\",\"static_ip\":\"%s\",\"static_netmask\":\"%s\","
                             "\"static_gateway\":\"%s\",\"hostname\":\"%s\","
                             "\"dhcp_fallback_en\":%s,\"announce_ip_on_dhcp\":%s,\"ip_voice_engine\":\"%s\",\"voice_engine\":\"%s\",\"applied_live\":%s}",
                             nc.eth_mode, nc.static_ip, nc.static_netmask, nc.static_gateway, nc.hostname,
                             eff_fb ? "true" : "false", eff_ann ? "true" : "false", eff_veng, eff_veng,
                             (apply_now && !g_asl.fpga.sim_mode) ? "true" : "false");
                    send_http_json(cfd, 200, "OK", resp);
                    if (apply_now && !g_asl.fpga.sim_mode) {
                        asl_net_apply_eth0_bg(&nc, eff_fb);
                    }
                }
            }
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/allstar/status") == 0) {
        char* j = (char*)malloc(16384);
        if (j) { build_status_json(&g_asl, j, 16384); send_http_json(cfd, 200, "OK", j); free(j); }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/allstar/config") == 0) {
        char* j = (char*)malloc(32768);
        if (j) {
            pthread_mutex_lock(&g_asl.lock);
            allstar_config_to_safe_json(&g_asl.cfg, j, 32768);
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 200, "OK", j);
            free(j);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/config") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
        pthread_mutex_lock(&g_asl.lock);
        AllstarConfig next = g_asl.cfg;
        (void)asl_jdouble(body, "rx_freq_mhz", &next.rx_freq_mhz);
        (void)asl_jdouble(body, "tx_freq_mhz", &next.tx_freq_mhz);
        (void)asl_jbool(body, "bw_narrow", &next.bw_narrow);
        (void)asl_jint(body, "tx_port", &next.tx_port);
        (void)asl_jint(body, "rx_port", &next.rx_port);
        (void)asl_jdouble(body, "tx_atten_db", &next.tx_atten_db);
        (void)asl_jstr(body, "rx_gain_mode", next.rx_gain_mode, sizeof(next.rx_gain_mode));
        (void)asl_jint(body, "rx_gain_db", &next.rx_gain_db);
        (void)asl_jdouble(body, "ppm_trim", &next.ppm_trim);
        int req_rx_if = (asl_jdouble(body, "rx_if_khz", &next.rx_if_khz) == 0);
        int req_tx_if = (asl_jdouble(body, "tx_if_khz", &next.tx_if_khz) == 0);
        (void)asl_jbool(body, "if_split_en", &next.if_split_en);
        if (asl_jbool(body, "low_if_en", &next.low_if_en) == 0 && !req_rx_if) {
            next.rx_if_khz = next.low_if_en ? 192.0 : 0.0;
            if (!req_tx_if) next.tx_if_khz = next.rx_if_khz;
        }
        if (next.rx_if_khz < -500.0) next.rx_if_khz = -500.0;
        if (next.rx_if_khz >  500.0) next.rx_if_khz =  500.0;
        if (!next.if_split_en) next.tx_if_khz = next.rx_if_khz;
        if (next.tx_if_khz < -500.0) next.tx_if_khz = -500.0;
        if (next.tx_if_khz >  500.0) next.tx_if_khz =  500.0;
        next.low_if_en = (fabs(next.rx_if_khz) >= 0.5 || fabs(next.tx_if_khz) >= 0.5) ? 1 : 0;
        (void)asl_jbool(body, "simplex_rx_lo_pd", &next.simplex_rx_lo_pd);
        (void)asl_jbool(body, "tx_inhibit", &next.tx_inhibit);
        (void)asl_jbool(body, "bench_allow_oob", &next.bench_allow_oob);
        (void)asl_jstr(body, "sql_mode", next.sql_mode, sizeof(next.sql_mode));
        (void)asl_jint(body, "rssi_open_th", &next.rssi_open_th);
        (void)asl_jint(body, "rssi_close_th", &next.rssi_close_th);
        (void)asl_jint(body, "noise_open_th", &next.noise_open_th);
        (void)asl_jint(body, "noise_close_th", &next.noise_close_th);
        (void)asl_jdouble(body, "rx_ctcss_hz", &next.rx_ctcss_hz);
        (void)asl_jdouble(body, "tx_ctcss_hz", &next.tx_ctcss_hz);
        (void)asl_jint(body, "rx_dcs_code", &next.rx_dcs_code);
        (void)asl_jint(body, "tx_dcs_code", &next.tx_dcs_code);
        (void)asl_jbool(body, "dcs_invert", &next.dcs_invert);
        (void)asl_jbool(body, "rev_burst_en", &next.rev_burst_en);
        (void)asl_jbool(body, "deemph_en", &next.deemph_en);
        (void)asl_jbool(body, "preemph_en", &next.preemph_en);
        (void)asl_jbool(body, "hpf_en", &next.hpf_en);
        (void)asl_jdouble(body, "rx_audio_gain", &next.rx_audio_gain);
        (void)asl_jdouble(body, "tx_audio_gain", &next.tx_audio_gain);
        (void)asl_jint(body, "tot_sec", &next.tot_sec);
        (void)asl_jint(body, "hang_ms", &next.hang_ms);
        (void)asl_jbool(body, "courtesy_en", &next.courtesy_en);
        (void)asl_jint(body, "courtesy_hz", &next.courtesy_hz);
        (void)asl_jint(body, "courtesy_ms", &next.courtesy_ms);
        (void)asl_jbool(body, "cw_id_en", &next.cw_id_en);
        (void)asl_jstr(body, "cw_id_text", next.cw_id_text, sizeof(next.cw_id_text));
        (void)asl_jint(body, "cw_id_interval_sec", &next.cw_id_interval_sec);
        (void)asl_jint(body, "cw_wpm", &next.cw_wpm);
        (void)asl_jint(body, "cw_hz", &next.cw_hz);

        (void)asl_jbool(body, "allstar_enabled", &next.allstar_enabled);
        (void)asl_jbool(body, "allstar_allow_inbound", &next.allstar_allow_inbound);
        (void)asl_jstr(body, "allstar_node", next.allstar_node, sizeof(next.allstar_node));
        (void)asl_jstr(body, "allstar_callsign", next.allstar_callsign, sizeof(next.allstar_callsign));
        (void)asl_jint(body, "allstar_iax_port", &next.allstar_iax_port);
        (void)asl_jstr(body, "allstar_reg_server", next.allstar_reg_server, sizeof(next.allstar_reg_server));
        char pw_tmp[128] = "";
        int clr_pw = 0;
        if (asl_jbool(body, "clear_allstar_password", &clr_pw) == 0 && clr_pw) next.allstar_password[0] = '\0';
        else if (asl_jstr(body, "allstar_password", pw_tmp, sizeof(pw_tmp)) == 0 && pw_tmp[0]) {
            snprintf(next.allstar_password, sizeof(next.allstar_password), "%s", pw_tmp);
        }

        (void)asl_jbool(body, "echolink_enabled", &next.echolink_enabled);
        (void)asl_jbool(body, "echolink_allow_inbound", &next.echolink_allow_inbound);
        (void)asl_jstr(body, "echolink_mode", next.echolink_mode, sizeof(next.echolink_mode));
        if (strcmp(next.echolink_mode, "proxy_auto") != 0 &&
            strcmp(next.echolink_mode, "proxy_manual") != 0 &&
            strcmp(next.echolink_mode, "direct") != 0) {
            snprintf(next.echolink_mode, sizeof(next.echolink_mode), "proxy_auto");
        }
        (void)asl_jstr(body, "echolink_callsign", next.echolink_callsign, sizeof(next.echolink_callsign));
        (void)asl_jstr(body, "echolink_node", next.echolink_node, sizeof(next.echolink_node));
        (void)asl_jstr(body, "echolink_server", next.echolink_server, sizeof(next.echolink_server));
        (void)asl_jstr(body, "echolink_location", next.echolink_location, sizeof(next.echolink_location));
        (void)asl_jint(body, "echolink_max_stns", &next.echolink_max_stns);
        (void)asl_jstr(body, "echolink_proxy_host", next.echolink_proxy_host, sizeof(next.echolink_proxy_host));
        (void)asl_jint(body, "echolink_proxy_port", &next.echolink_proxy_port);
        if (next.echolink_proxy_port <= 0 || next.echolink_proxy_port > 65535) next.echolink_proxy_port = 8100;
        pw_tmp[0] = '\0'; clr_pw = 0;
        if (asl_jbool(body, "clear_echolink_password", &clr_pw) == 0 && clr_pw) next.echolink_password[0] = '\0';
        else if (asl_jstr(body, "echolink_password", pw_tmp, sizeof(pw_tmp)) == 0 && pw_tmp[0]) {
            snprintf(next.echolink_password, sizeof(next.echolink_password), "%s", pw_tmp);
        }
        pw_tmp[0] = '\0'; clr_pw = 0;
        if (asl_jbool(body, "clear_echolink_proxy_password", &clr_pw) == 0 && clr_pw) next.echolink_proxy_password[0] = '\0';
        else if (asl_jstr(body, "echolink_proxy_password", pw_tmp, sizeof(pw_tmp)) == 0 && pw_tmp[0]) {
            snprintf(next.echolink_proxy_password, sizeof(next.echolink_proxy_password), "%.63s", pw_tmp);
        }

        (void)asl_jbool(body, "dtmf_en", &next.dtmf_en);
        (void)asl_jbool(body, "dtmf_mute_audio", &next.dtmf_mute_audio);
        (void)asl_jbool(body, "dtmf_allow_connect", &next.dtmf_allow_connect);
        (void)asl_jbool(body, "dtmf_allow_disconnect", &next.dtmf_allow_disconnect);
        (void)asl_jbool(body, "dtmf_allow_status", &next.dtmf_allow_status);
        (void)asl_jbool(body, "dtmf_allow_parrot", &next.dtmf_allow_parrot);
        (void)asl_jbool(body, "dtmf_allow_cwid", &next.dtmf_allow_cwid);
        (void)asl_jbool(body, "announce_ip_on_dhcp", &next.announce_ip_on_dhcp);
        (void)asl_jbool(body, "dhcp_fallback_en", &next.dhcp_fallback_en);
        {
            char veng_in[16] = "", ip_ve[16] = "", tm_ve[16] = "", wx_ve[16] = "";
            int has_ip_ve = (asl_jstr(body, "ip_voice_engine", ip_ve, sizeof(ip_ve)) == 0 && asl_valid_voice_engine(ip_ve));
            int has_tm_ve = (asl_jstr(body, "time_voice_engine", tm_ve, sizeof(tm_ve)) == 0 && asl_valid_voice_engine(tm_ve));
            int has_wx_ve = (asl_jstr(body, "wx_voice_engine", wx_ve, sizeof(wx_ve)) == 0 && asl_valid_voice_engine(wx_ve));
            if (asl_jstr(body, "voice_engine", veng_in, sizeof(veng_in)) == 0 && asl_valid_voice_engine(veng_in)) {
                snprintf(next.voice_engine, sizeof(next.voice_engine), "%s", veng_in);
                if (!has_ip_ve && !has_tm_ve && !has_wx_ve) {
                    snprintf(next.ip_voice_engine, sizeof(next.ip_voice_engine), "%s", veng_in);
                    snprintf(next.time_voice_engine, sizeof(next.time_voice_engine), "%s", veng_in);
                    snprintf(next.wx_voice_engine, sizeof(next.wx_voice_engine), "%s", veng_in);
                }
            }
            if (has_ip_ve) snprintf(next.ip_voice_engine, sizeof(next.ip_voice_engine), "%s", ip_ve);
            if (has_tm_ve) snprintf(next.time_voice_engine, sizeof(next.time_voice_engine), "%s", tm_ve);
            if (has_wx_ve) snprintf(next.wx_voice_engine, sizeof(next.wx_voice_engine), "%s", wx_ve);
            (void)asl_jbool(body, "parrot_feedback_en", &next.parrot_feedback_en);
            char pr_ve[16] = "";
            if (asl_jstr(body, "parrot_voice_engine", pr_ve, sizeof(pr_ve)) == 0 && asl_valid_voice_engine(pr_ve)) {
                snprintf(next.parrot_voice_engine, sizeof(next.parrot_voice_engine), "%s", pr_ve);
            }
        }
        (void)asl_jint(body, "voice_speed_pct", &next.voice_speed_pct);
        if (next.voice_speed_pct < 65) next.voice_speed_pct = 65;
        if (next.voice_speed_pct > 150) next.voice_speed_pct = 150;
        (void)asl_jint(body, "voice_word_gap_ms", &next.voice_word_gap_ms);
        if (next.voice_word_gap_ms < 15) next.voice_word_gap_ms = 15;
        if (next.voice_word_gap_ms > 250) next.voice_word_gap_ms = 250;

        (void)asl_jbool(body, "time_announce_en", &next.time_announce_en);
        {
            char tm_in[16] = "";
            if (asl_jstr(body, "time_announce_mode", tm_in, sizeof(tm_in)) == 0 &&
                (strcmp(tm_in, "hourly") == 0 || strcmp(tm_in, "half_hourly") == 0 || strcmp(tm_in, "interval") == 0)) {
                snprintf(next.time_announce_mode, sizeof(next.time_announce_mode), "%s", tm_in);
            }
        }
        (void)asl_jint(body, "time_announce_minute", &next.time_announce_minute);
        if (next.time_announce_minute < 0) next.time_announce_minute = 0;
        if (next.time_announce_minute > 59) next.time_announce_minute = 59;
        (void)asl_jint(body, "time_announce_interval_min", &next.time_announce_interval_min);
        if (next.time_announce_interval_min < 5) next.time_announce_interval_min = 5;
        if (next.time_announce_interval_min > 1440) next.time_announce_interval_min = 1440;
        (void)asl_jbool(body, "time_use_24h", &next.time_use_24h);
        (void)asl_jint(body, "time_tz_offset_min", &next.time_tz_offset_min);
        if (next.time_tz_offset_min < -720) next.time_tz_offset_min = -720;
        if (next.time_tz_offset_min > 840) next.time_tz_offset_min = 840;
        (void)asl_jint(body, "time_quiet_start_hr", &next.time_quiet_start_hr);
        if (next.time_quiet_start_hr < 0) next.time_quiet_start_hr = 0;
        if (next.time_quiet_start_hr > 23) next.time_quiet_start_hr = 23;
        (void)asl_jint(body, "time_quiet_end_hr", &next.time_quiet_end_hr);
        if (next.time_quiet_end_hr < 0) next.time_quiet_end_hr = 0;
        if (next.time_quiet_end_hr > 23) next.time_quiet_end_hr = 23;

        (void)asl_jbool(body, "wx_announce_en", &next.wx_announce_en);
        (void)asl_jbool(body, "wx_with_time_en", &next.wx_with_time_en);
        (void)asl_jint(body, "wx_announce_interval_min", &next.wx_announce_interval_min);
        if (next.wx_announce_interval_min < 15) next.wx_announce_interval_min = 15;
        if (next.wx_announce_interval_min > 1440) next.wx_announce_interval_min = 1440;
        {
            char ws_in[24] = "";
            if (asl_jstr(body, "wx_source", ws_in, sizeof(ws_in)) == 0 &&
                (strcmp(ws_in, "nws_metar") == 0 || strcmp(ws_in, "open_meteo") == 0 ||
                 strcmp(ws_in, "wttr") == 0 || strcmp(ws_in, "custom_url") == 0)) {
                snprintf(next.wx_source, sizeof(next.wx_source), "%s", ws_in);
            }
        }
        (void)asl_jstr(body, "wx_station", next.wx_station, sizeof(next.wx_station));
        (void)asl_jdouble(body, "wx_lat", &next.wx_lat);
        if (next.wx_lat < -90.0) next.wx_lat = -90.0;
        if (next.wx_lat > 90.0) next.wx_lat = 90.0;
        (void)asl_jdouble(body, "wx_lon", &next.wx_lon);
        if (next.wx_lon < -180.0) next.wx_lon = -180.0;
        if (next.wx_lon > 180.0) next.wx_lon = 180.0;
        (void)asl_jstr(body, "wx_custom_url", next.wx_custom_url, sizeof(next.wx_custom_url));
        (void)asl_jbool(body, "wx_metric", &next.wx_metric);
        pw_tmp[0] = '\0'; clr_pw = 0;
        if (asl_jbool(body, "clear_dtmf_pin", &clr_pw) == 0 && clr_pw) next.dtmf_pin[0] = '\0';
        else if (asl_jstr(body, "dtmf_pin", pw_tmp, sizeof(pw_tmp)) == 0 && pw_tmp[0]) {
            snprintf(next.dtmf_pin, sizeof(next.dtmf_pin), "%.15s", pw_tmp);
        }

        allstar_parse_macros_arr(body, &next);
        allstar_parse_presets_arr(body, &next);
        allstar_parse_favorites_arr(body, &next);

        // Enforce strict allowlists & character boundaries on ALL text fields
        if (strcmp(next.rx_gain_mode, "slow_attack") != 0 && strcmp(next.rx_gain_mode, "manual") != 0) {
            snprintf(next.rx_gain_mode, sizeof(next.rx_gain_mode), "slow_attack");
        }
        if (strcmp(next.sql_mode, "carrier") != 0 && strcmp(next.sql_mode, "ctcss") != 0 &&
            strcmp(next.sql_mode, "dcs") != 0 && strcmp(next.sql_mode, "open") != 0) {
            snprintf(next.sql_mode, sizeof(next.sql_mode), "carrier");
        }
        asl_san_cw(next.cw_id_text, sizeof(next.cw_id_text) - 1);
        asl_san_digits(next.allstar_node, sizeof(next.allstar_node) - 1);
        asl_san_callsign(next.allstar_callsign, sizeof(next.allstar_callsign) - 1);
        asl_san_callsign(next.echolink_callsign, sizeof(next.echolink_callsign) - 1);
        asl_san_digits(next.echolink_node, sizeof(next.echolink_node) - 1);
        asl_san_label(next.echolink_location, sizeof(next.echolink_location) - 1);
        asl_san_wx_station(next.wx_station, sizeof(next.wx_station) - 1);
        asl_san_dtmf(next.dtmf_pin, sizeof(next.dtmf_pin) - 1);
        for (int i = 0; i < next.macro_cnt && i < ALLSTAR_MAX_MACROS; ++i) {
            asl_san_dtmf(next.macros[i].code, sizeof(next.macros[i].code) - 1);
            asl_san_label(next.macros[i].label, sizeof(next.macros[i].label) - 1);
            asl_san_label(next.macros[i].target, sizeof(next.macros[i].target) - 1);
        }
        for (int i = 0; i < next.preset_cnt && i < ALLSTAR_MAX_PRESETS; ++i) {
            asl_san_label(next.presets[i].label, sizeof(next.presets[i].label) - 1);
        }
        for (int i = 0; i < next.fav_cnt && i < ALLSTAR_MAX_FAVORITES; ++i) {
            asl_san_label(next.favorites[i].label, sizeof(next.favorites[i].label) - 1);
            asl_san_callsign(next.favorites[i].node, sizeof(next.favorites[i].node) - 1);
        }

        if (next.allstar_reg_server[0] && !asl_ntp_valid_host(next.allstar_reg_server)) {
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid AllStar registration server hostname\"}");
        } else if (next.echolink_server[0] && !asl_ntp_valid_host(next.echolink_server)) {
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid EchoLink directory server hostname\"}");
        } else if (next.echolink_proxy_host[0] && !asl_ntp_valid_host(next.echolink_proxy_host)) {
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Invalid EchoLink proxy hostname\"}");
        } else if (next.wx_custom_url[0] && !asl_wx_url_is_safe(next.wx_custom_url)) {
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Custom weather URL must be a safe public http:// or https:// URL\"}");
        } else if (!allstar_freq_is_valid_rx(next.rx_freq_mhz) || !allstar_freq_is_valid_rx(next.tx_freq_mhz)) {
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 400, "Bad Request", "{\"ok\":false,\"error\":\"Frequency must be within 70–6000 MHz\"}");
        } else if (!next.bench_allow_oob && !allstar_freq_is_amateur_tx(next.tx_freq_mhz)) {
            pthread_mutex_unlock(&g_asl.lock);
            send_http_json(cfd, 400, "Bad Request",
                           "{\"ok\":false,\"error\":\"TX frequency is outside 2m/1.25m/70cm/33cm amateur bands (enable bench override only with dummy load)\"}");
        } else {
            int wx_changed = (strcmp(g_asl.cfg.wx_source, next.wx_source) != 0 ||
                              strcmp(g_asl.cfg.wx_station, next.wx_station) != 0 ||
                              strcmp(g_asl.cfg.wx_custom_url, next.wx_custom_url) != 0 ||
                              fabs(g_asl.cfg.wx_lat - next.wx_lat) > 1e-4 ||
                              fabs(g_asl.cfg.wx_lon - next.wx_lon) > 1e-4 ||
                              g_asl.cfg.wx_metric != next.wx_metric);
            g_asl.cfg = next;
            if (wx_changed) {
                g_asl.wx_cache.valid = 0;
                asl_wx_start_async_locked(&g_asl);
            }
            allstar_fpga_apply_config(&g_asl.fpga, &g_asl.cfg);
            allstar_net_apply_config(&g_asl.net, &g_asl.cfg);
            g_asl.net.iax_last_reg_try = 0;
            g_asl.net.el_last_reg_try  = 0;
            (void)allstar_config_save(&g_asl.cfg);
            asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "RF_CONFIG", "Updated AllStar RF/node configuration");
            char* j = (char*)malloc(32768);
            if (j) {
                allstar_config_to_safe_json(&g_asl.cfg, j, 32768);
                pthread_mutex_unlock(&g_asl.lock);
                send_http_json(cfd, 200, "OK", j);
                free(j);
            } else {
                pthread_mutex_unlock(&g_asl.lock);
                send_http_json(cfd, 200, "OK", "{\"ok\":true}");
            }
        }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/connect") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        char node[32] = "", network[16] = "allstar", mode[16] = "transceive", label[48] = "";
        (void)asl_jstr(body, "node", node, sizeof(node));
        (void)asl_jstr(body, "network", network, sizeof(network));
        (void)asl_jstr(body, "mode", mode, sizeof(mode));
        (void)asl_jstr(body, "label", label, sizeof(label));
        PeerNetwork pn = (strcmp(network, "echolink") == 0) ? PEER_NET_ECHOLINK : PEER_NET_ALLSTAR;
        if (pn == PEER_NET_ALLSTAR) asl_san_digits(node, sizeof(node) - 1);
        else                        asl_san_callsign(node, sizeof(node) - 1);
        asl_san_label(label, sizeof(label) - 1);
        int mon = (strcmp(mode, "monitor") == 0) ? 1 : 0;
        char err[128] = "";
        pthread_mutex_lock(&g_asl.lock);
        int rc = allstar_net_connect(&g_asl.net, &g_asl.cfg, pn, node, mon, label, err, sizeof(err));
        if (rc == 0) {
            snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "%s %s node %s",
                     mon ? "Monitoring" : "Connected to", pn == PEER_NET_ECHOLINK ? "EchoLink" : "AllStar", node);
            asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "LINK_CONNECT", g_asl.status_msg);
        }
        pthread_mutex_unlock(&g_asl.lock);
        if (rc != 0) {
            char e[192], resp[256];
            allstar_json_esc(err, e, sizeof(e));
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
            send_http_json(cfd, 400, "Bad Request", resp);
        } else {
            char* j = (char*)malloc(16384);
            if (j) { build_status_json(&g_asl, j, 16384); send_http_json(cfd, 200, "OK", j); free(j); }
        }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/disconnect") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        char node[32] = "all";
        (void)asl_jstr(body, "node", node, sizeof(node));
        if (strcmp(node, "all") != 0) asl_san_callsign(node, sizeof(node) - 1);
        pthread_mutex_lock(&g_asl.lock);
        int rem = allstar_net_disconnect(&g_asl.net, node);
        snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "Disconnected %d link(s)", rem);
        asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "LINK_DROP", g_asl.status_msg);
        pthread_mutex_unlock(&g_asl.lock);
        char* j = (char*)malloc(16384);
        if (j) { build_status_json(&g_asl, j, 16384); send_http_json(cfd, 200, "OK", j); free(j); }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/dtmf") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        char digits[32] = "";
        (void)asl_jstr(body, "digits", digits, sizeof(digits));
        asl_san_dtmf(digits, sizeof(digits) - 1);
        pthread_mutex_lock(&g_asl.lock);
        allstar_exec_dtmf_locked(&g_asl, "web", digits);
        asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "DTMF", digits);
        pthread_mutex_unlock(&g_asl.lock);
        char* j = (char*)malloc(16384);
        if (j) { build_status_json(&g_asl, j, 16384); send_http_json(cfd, 200, "OK", j); free(j); }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/announce_ip") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        char amsg[128] = "";
        pthread_mutex_lock(&g_asl.lock);
        asl_trigger_ip_announce_locked(&g_asl, NULL, NULL, 0, "IP (*82)", amsg, sizeof(amsg));
        dtmf_log_push(&g_asl, "web", "*82", amsg);
        snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "%.127s", amsg);
        asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "ANNOUNCE_IP", amsg);
        pthread_mutex_unlock(&g_asl.lock);
        char e[192], resp[256];
        allstar_json_esc(amsg, e, sizeof(e));
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"message\":\"%s\"}", e);
        send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/allstar/weather") == 0) {
        char j[1536];
        build_weather_json(&g_asl, j, sizeof(j));
        send_http_json(cfd, 200, "OK", j);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/weather/refresh") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
            pthread_mutex_lock(&g_asl.lock);
            AllstarConfig cfg_copy = g_asl.cfg;
            int sim = g_asl.fpga.sim_mode;
            pthread_mutex_unlock(&g_asl.lock);

            AslWeatherData res;
            int rc = asl_wx_fetch(&cfg_copy, sim, &res);

            pthread_mutex_lock(&g_asl.lock);
            if (rc == 0) g_asl.wx_cache = res;
            else {
                snprintf(g_asl.wx_cache.error, sizeof(g_asl.wx_cache.error), "%.127s", res.error);
                if (!g_asl.wx_cache.valid) g_asl.wx_cache.valid = 0;
            }
            pthread_mutex_unlock(&g_asl.lock);

            char j[1536];
            build_weather_json(&g_asl, j, sizeof(j));
            send_http_json(cfd, 200, "OK", j);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/announce_time") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
            int inc_wx = 0;
            (void)asl_jbool(body, "include_weather", &inc_wx);
            if (inc_wx) {
                pthread_mutex_lock(&g_asl.lock);
                int need = (!g_asl.wx_cache.valid || (time(NULL) - g_asl.wx_cache.fetched_ts) > 600);
                AllstarConfig cfg_copy = g_asl.cfg;
                int sim = g_asl.fpga.sim_mode;
                pthread_mutex_unlock(&g_asl.lock);
                if (need) {
                    AslWeatherData res;
                    if (asl_wx_fetch(&cfg_copy, sim, &res) == 0) {
                        pthread_mutex_lock(&g_asl.lock);
                        g_asl.wx_cache = res;
                        pthread_mutex_unlock(&g_asl.lock);
                    }
                }
            }
            char amsg[128] = "";
            pthread_mutex_lock(&g_asl.lock);
            asl_trigger_time_announce_locked(&g_asl, inc_wx, "Time (*81)", amsg, sizeof(amsg));
            dtmf_log_push(&g_asl, "web", "*81", amsg);
            snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "%.127s", amsg);
            asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "ANNOUNCE_TIME", amsg);
            pthread_mutex_unlock(&g_asl.lock);
            char e[192], resp[256];
            allstar_json_esc(amsg, e, sizeof(e));
            snprintf(resp, sizeof(resp), "{\"ok\":true,\"message\":\"%s\"}", e);
            send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/announce_weather") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
            pthread_mutex_lock(&g_asl.lock);
            int need = (!g_asl.wx_cache.valid || (time(NULL) - g_asl.wx_cache.fetched_ts) > 600);
            AllstarConfig cfg_copy = g_asl.cfg;
            int sim = g_asl.fpga.sim_mode;
            pthread_mutex_unlock(&g_asl.lock);
            if (need) {
                AslWeatherData res;
                int rc = asl_wx_fetch(&cfg_copy, sim, &res);
                pthread_mutex_lock(&g_asl.lock);
                if (rc == 0) g_asl.wx_cache = res;
                else snprintf(g_asl.wx_cache.error, sizeof(g_asl.wx_cache.error), "%.127s", res.error);
                pthread_mutex_unlock(&g_asl.lock);
            }
            char amsg[128] = "";
            pthread_mutex_lock(&g_asl.lock);
            asl_trigger_weather_announce_locked(&g_asl, "Weather (*83)", amsg, sizeof(amsg));
            dtmf_log_push(&g_asl, "web", "*83", amsg);
            snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "%.127s", amsg);
            asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "ANNOUNCE_WX", amsg);
            pthread_mutex_unlock(&g_asl.lock);
            char e[192], resp[256];
            allstar_json_esc(amsg, e, sizeof(e));
            snprintf(resp, sizeof(resp), "{\"ok\":true,\"message\":\"%s\"}", e);
            send_http_json(cfd, 200, "OK", resp);
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/cw_id") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        pthread_mutex_lock(&g_asl.lock);
        uint32_t now_ms = asl_now_ms();
        int was_ptt = g_asl.fpga.ptt_state;
        uint32_t lead_ms = was_ptt ? 40U : 240U;
        allstar_fpga_set_ptt(&g_asl.fpga, &g_asl.cfg, 1);
        g_asl.cw_fire_pending = 1;
        g_asl.cw_fire_due_ms  = now_ms + lead_ms;
        g_asl.last_cw_id_ts   = time(NULL);
        g_asl.cw_id_activity_seen = 0;
        snprintf(g_asl.cw_fire_text, sizeof(g_asl.cw_fire_text), "%.31s", g_asl.cfg.cw_id_text);
        g_asl.last_tx_audio_ms = now_ms;
        g_asl.tx_hold_until_ms = now_ms + lead_ms + 300U;
        snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "Sent Hardware CW ID: %s", g_asl.cfg.cw_id_text);
        asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "CW_ID", g_asl.cfg.cw_id_text);
        pthread_mutex_unlock(&g_asl.lock);
        send_http_json(cfd, 200, "OK", "{\"ok\":true}");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/test_tone") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        pthread_mutex_lock(&g_asl.lock);
        uint32_t now_ms = asl_now_ms();
        int was_ptt = g_asl.fpga.ptt_state;
        uint32_t lead_ms = was_ptt ? 40U : 240U;
        uint32_t bms = (uint32_t)(g_asl.cfg.courtesy_ms >= 20 && g_asl.cfg.courtesy_ms <= 1000 ? g_asl.cfg.courtesy_ms : 90);
        allstar_fpga_set_ptt(&g_asl.fpga, &g_asl.cfg, 1);
        g_asl.beep_fire_pending = 1;
        g_asl.beep_fire_due_ms  = now_ms + lead_ms;
        g_asl.last_tx_audio_ms  = now_ms;
        g_asl.tx_hold_until_ms  = now_ms + lead_ms + bms + 180U;
        snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "Sent Courtesy Test Tone (%d Hz)", g_asl.cfg.courtesy_hz);
        pthread_mutex_unlock(&g_asl.lock);
        send_http_json(cfd, 200, "OK", "{\"ok\":true}");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/test_carrier") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
        int want = -1;
        (void)asl_jbool(body, "active", &want);
        char err[128] = "";
        pthread_mutex_lock(&g_asl.lock);
        if (want < 0) want = g_asl.test_carrier_active ? 0 : 1;
        if (want) {
            if (g_asl.cfg.tx_inhibit) {
                snprintf(err, sizeof(err), "TX is currently inhibited");
            } else if (!g_asl.cfg.bench_allow_oob && !allstar_freq_is_amateur_tx(g_asl.cfg.tx_freq_mhz)) {
                snprintf(err, sizeof(err), "TX frequency %.4f MHz is outside amateur bands", g_asl.cfg.tx_freq_mhz);
            } else {
                g_asl.tot_tripped = 0;
                g_asl.test_carrier_active = 1;
                g_asl.test_carrier_start_ts = time(NULL);
                g_asl.tx_start_ts = g_asl.test_carrier_start_ts;
                g_asl.last_tx_audio_ms = asl_now_ms();
                int cap_tot = (g_asl.cfg.tot_sec > 0 && g_asl.cfg.tot_sec < 180) ? g_asl.cfg.tot_sec : 180;
                allstar_fpga_set_ptt(&g_asl.fpga, &g_asl.cfg, 1);
                snprintf(g_asl.status_msg, sizeof(g_asl.status_msg),
                         "Continuous Carrier TX ON (TX%d · %ds TOT)", g_asl.cfg.tx_port, cap_tot);
            }
        } else {
            g_asl.test_carrier_active = 0;
            g_asl.test_carrier_start_ts = 0;
            g_asl.last_tx_audio_ms = 0;
            allstar_fpga_set_ptt(&g_asl.fpga, &g_asl.cfg, 0);
            snprintf(g_asl.status_msg, sizeof(g_asl.status_msg), "Continuous Carrier unkeyed");
        }
        pthread_mutex_unlock(&g_asl.lock);
        if (err[0]) {
            char e[192], resp[256];
            allstar_json_esc(err, e, sizeof(e));
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
            send_http_json(cfd, 400, "Bad Request", resp);
        } else {
            asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "TEST_CARRIER", want ? "Carrier keyed" : "Carrier unkeyed");
            char* j = (char*)malloc(16384);
            if (j) { build_status_json(&g_asl, j, 16384); send_http_json(cfd, 200, "OK", j); free(j); }
        }
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/echolink/reconnect") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
            el_client_force_reconnect(&g_asl.net.el);
            asl_access_log(client_ip, req_user, asl_role_to_str(req_role), "ECHOLINK_RECONN", "Triggered EchoLink proxy/directory reconnect");
            send_http_json(cfd, 200, "OK", "{\"ok\":true}");
        }
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/echolink/scan_proxies") == 0) {
        if (!asl_role_can_tx(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Operator privileges required\"}");
        } else {
            el_client_trigger_proxy_scan(&g_asl.net.el);
            send_http_json(cfd, 200, "OK", "{\"ok\":true,\"scanning\":true}");
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/allstar/echolink/proxies") == 0) {
        char* j = (char*)malloc(24576);
        if (j) {
            pthread_mutex_lock(&g_asl.net.el.lock);
            int total_ready = g_asl.net.el.proxy_cnt;
            int scanning = g_asl.net.el.proxy_scanning;
            size_t pos = (size_t)snprintf(j, 24576, "{\"ok\":true,\"total_ready\":%d,\"scanning\":%s,\"proxies\":[",
                                          total_ready, scanning ? "true" : "false");
            int emitted = 0;
            time_t now_px = time(NULL);
            for (int i = 0; i < g_asl.net.el.proxy_cnt && emitted < 30 && pos + 360 < 24576; ++i) {
                const ElProxyInfo* pi = &g_asl.net.el.proxies[i];
                char en[64], eh[128], ec[160], ef[64];
                allstar_json_esc(pi->name, en, sizeof(en));
                allstar_json_esc(pi->host, eh, sizeof(eh));
                allstar_json_esc(pi->comment, ec, sizeof(ec));
                allstar_json_esc(pi->fail_reason, ef, sizeof(ef));
                int is_bad = (pi->bad_until > now_px) ? 1 : 0;
                pos += (size_t)snprintf(j + pos, 24576 - pos,
                    "%s{\"name\":\"%s\",\"host\":\"%s\",\"port\":%u,\"rtt_ms\":%d,"
                    "\"load_used\":%d,\"load_max\":%d,\"load_pct\":%d,"
                    "\"allows_link\":%s,\"unrestricted\":%s,\"accessible\":%s,\"fail_reason\":\"%s\",\"comment\":\"%s\"}",
                    emitted++ ? "," : "", en, eh, (unsigned)pi->port, pi->rtt_ms,
                    pi->load_used, pi->load_max, pi->load_pct,
                    pi->allows_link ? "true" : "false", pi->unrestricted ? "true" : "false",
                    is_bad ? "false" : "true", is_bad ? ef : "", ec);
            }
            pthread_mutex_unlock(&g_asl.net.el.lock);
            snprintf(j + pos, 24576 - pos, "]}");
            send_http_json(cfd, 200, "OK", j);
            free(j);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/allstar/echolink/stations") == 0) {
        char query[48] = "";
        const char* qs = strchr(raw_path, '?');
        if (qs) {
            const char* qp = strstr(qs, "q=");
            if (qp) {
                qp += 2;
                size_t o = 0;
                while (qp[o] && qp[o] != '&' && o + 1 < sizeof(query)) {
                    query[o] = (qp[o] == '+') ? ' ' : qp[o];
                    o++;
                }
                query[o] = '\0';
            }
        }
        char* j = (char*)malloc(16384);
        if (j) {
            size_t pos = (size_t)snprintf(j, 16384, "{\"ok\":true,\"total\":%d,\"stations\":[", g_asl.net.el.dir_count);
            pthread_mutex_lock(&g_asl.net.el.lock);
            int emitted = 0;
            for (int i = 0; i < g_asl.net.el.station_cnt && emitted < 25 && pos + 200 < 16384; ++i) {
                const ElStation* st = &g_asl.net.el.stations[i];
                char id_s[16];
                snprintf(id_s, sizeof(id_s), "%u", (unsigned)st->node_id);
                if (query[0] && !strcasestr(st->callsign, query) && !strcasestr(st->location, query) && !strstr(id_s, query)) {
                    continue;
                }
                char ec[48], eloc[80];
                allstar_json_esc(st->callsign, ec, sizeof(ec));
                allstar_json_esc(st->location, eloc, sizeof(eloc));
                pos += (size_t)snprintf(j + pos, 16384 - pos,
                    "%s{\"callsign\":\"%s\",\"node\":\"%s\",\"location\":\"%s\"}",
                    emitted++ ? "," : "", ec, id_s, eloc);
            }
            pthread_mutex_unlock(&g_asl.net.el.lock);
            snprintf(j + pos, 16384 - pos, "]}");
            send_http_json(cfd, 200, "OK", j);
            free(j);
        }
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/allstar/wifi") == 0) {
        char j[512];
        build_wifi_json(j, sizeof(j));
        send_http_json(cfd, 200, "OK", j);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/allstar/wifi") == 0) {
        if (!asl_role_is_admin(req_role)) {
            send_http_json(cfd, 403, "Forbidden", "{\"ok\":false,\"error\":\"Administrator privileges required\"}");
        } else {
        char ssid[64] = "", psk[96] = "", err[160] = "";
        (void)asl_jstr(body, "ssid", ssid, sizeof(ssid));
        (void)asl_jstr(body, "psk", psk, sizeof(psk));
        if (apply_wifi_config(ssid, psk, err, sizeof(err)) != 0) {
            char e[200], resp[256];
            allstar_json_esc(err, e, sizeof(e));
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"error\":\"%s\"}", e);
            send_http_json(cfd, 400, "Bad Request", resp);
        } else {
            asl_access_log(client_ip, req_user, "admin", "WIFI_CONFIG", ssid);
            char j[512];
            build_wifi_json(j, sizeof(j));
            send_http_json(cfd, 200, "OK", j);
        }
        }
    } else {
        send_http_json(cfd, 404, "Not Found", "{\"ok\":false,\"error\":\"Unknown AllStar endpoint\"}");
    }

    free(req);
    close(cfd);
}

int main(int argc, char** argv) {
    uint32_t fpga_base = 0x43C50000U;
    int http_port = 8089;
    int tls_local_port = 0;
    char bind_ip[64] = "0.0.0.0";
    int force_sim = 0;

    int opt;
    while ((opt = getopt(argc, argv, "f:w:T:b:H:sh")) != -1) {
        switch (opt) {
            case 'f': fpga_base = (uint32_t)strtoul(optarg, NULL, 0); break;
            case 'w': http_port = atoi(optarg); break;
            case 'T': tls_local_port = atoi(optarg); break;
            case 'b': snprintf(bind_ip, sizeof(bind_ip), "%.63s", optarg); break;
            case 'H': snprintf(g_html_path, sizeof(g_html_path), "%.255s", optarg); break;
            case 's': force_sim = 1; break;
            default:
                fprintf(stderr, "Usage: %s [-f 0x43C50000] [-b 0.0.0.0] [-w 8089] [-T 8091 (loopback TLS backend)] [-H /path/to/index.html] [-s (sim mode)]\n", argv[0]);
                return 1;
        }
    }
    if (!g_html_path[0]) {
        const char* cands[] = {
            "/usr/share/librenode/index.html",
            "/boot/librenode/index.html",
            "web/index.html",
            NULL
        };
        for (int i = 0; cands[i]; ++i) {
            if (access(cands[i], R_OK) == 0) {
                snprintf(g_html_path, sizeof(g_html_path), "%s", cands[i]);
                break;
            }
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    memset(&g_asl, 0, sizeof(g_asl));
    pthread_mutex_init(&g_asl.lock, NULL);
    g_asl.parrot_buf = (int16_t*)calloc(ASL_PARROT_MAX_SMP, sizeof(int16_t));
    g_asl.voice_buf  = (int16_t*)calloc(ASL_VOICE_MAX_SMP, sizeof(int16_t));
    time_t boot_ts = time(NULL);
    g_asl.last_cw_id_ts = 0; // Activity-only CW ID: silent while idle; IDs on first real keyup
    g_asl.cw_id_activity_seen = 0;
    g_asl.last_time_sched_key = -1;
    g_asl.last_time_interval_ts = boot_ts;
    g_asl.last_wx_interval_ts = boot_ts;

    allstar_config_load(&g_asl.cfg);
    allstar_audio_dsp_init(&g_asl.adsp);
    allstar_sw_dtmf_init(&g_asl.sw_dtmf);
    (void)allstar_fpga_open(&g_asl.fpga, fpga_base, force_sim);
    allstar_fpga_apply_config(&g_asl.fpga, &g_asl.cfg);
    allstar_net_init_ex(&g_asl.net, &g_asl.cfg, g_asl.fpga.sim_mode);
    snprintf(g_asl.status_msg, sizeof(g_asl.status_msg),
             "LibreNode Ready (%s · %.4f MHz)",
             g_asl.fpga.sim_mode ? "Sim" : "FPGA HW", g_asl.cfg.rx_freq_mhz);

    pthread_t dsp_tid;
    pthread_create(&dsp_tid, NULL, allstar_dsp_thread, &g_asl);

    int sfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    int one = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        snprintf(bind_ip, sizeof(bind_ip), "0.0.0.0");
    }
    addr.sin_port = htons((uint16_t)http_port);
    if (bind(sfd, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(sfd, 16) != 0) {
        fprintf(stderr, "librenode_daemon: failed to bind %s:%d (%s)\n", bind_ip, http_port, strerror(errno));
        g_stop = 1;
        pthread_join(dsp_tid, NULL);
        allstar_fpga_close(&g_asl.fpga);
        return 1;
    }

    int tfd = -1;
    if (tls_local_port > 0 && tls_local_port <= 65535) {
        tfd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (tfd >= 0) {
            setsockopt(tfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
            struct sockaddr_in taddr;
            memset(&taddr, 0, sizeof(taddr));
            taddr.sin_family = AF_INET;
            taddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            taddr.sin_port = htons((uint16_t)tls_local_port);
            if (bind(tfd, (struct sockaddr*)&taddr, sizeof(taddr)) != 0 || listen(tfd, 16) != 0) {
                fprintf(stderr, "librenode_daemon: warning: failed to bind TLS backend 127.0.0.1:%d (%s)\n",
                        tls_local_port, strerror(errno));
                close(tfd);
                tfd = -1;
            }
        }
    }

    fprintf(stderr, "librenode_daemon: listening on http://%s:%d/ (tls-backend=%d, %s, ui=%s)\n",
            bind_ip, http_port, (tfd >= 0) ? tls_local_port : 0,
            g_asl.fpga.sim_mode ? "sim mode" : "FPGA 0x43C50000",
            g_html_path[0] ? g_html_path : "none");

    while (!g_stop) {
        struct timeval tv = {0, 250000};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sfd, &rfds);
        int maxfd = sfd;
        if (tfd >= 0) {
            FD_SET(tfd, &rfds);
            if (tfd > maxfd) maxfd = tfd;
        }
        if (select(maxfd + 1, &rfds, NULL, NULL, &tv) > 0) {
            if (FD_ISSET(sfd, &rfds)) {
                struct sockaddr_in peer;
                socklen_t plen = sizeof(peer);
                int cfd = accept(sfd, (struct sockaddr*)&peer, &plen);
                if (cfd >= 0) {
                    char pip[48] = "127.0.0.1";
                    inet_ntop(AF_INET, &peer.sin_addr, pip, sizeof(pip));
                    handle_http_client(cfd, pip, 0);
                }
            }
            if (tfd >= 0 && FD_ISSET(tfd, &rfds)) {
                struct sockaddr_in peer;
                socklen_t plen = sizeof(peer);
                int cfd = accept(tfd, (struct sockaddr*)&peer, &plen);
                if (cfd >= 0) {
                    char pip[48] = "127.0.0.1";
                    inet_ntop(AF_INET, &peer.sin_addr, pip, sizeof(pip));
                    handle_http_client(cfd, pip, 1);
                }
            }
        }
    }

    if (tfd >= 0) close(tfd);
    close(sfd);
    pthread_join(dsp_tid, NULL);
    allstar_net_disconnect(&g_asl.net, "all");
    allstar_net_close(&g_asl.net);
    allstar_fpga_close(&g_asl.fpga);
    free(g_asl.parrot_buf);
    free(g_asl.voice_buf);
    return 0;
}
