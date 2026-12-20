// ============================================================================
// allstar_weather.h — Live Weather Fetcher (METAR / Open-Meteo / wttr / Custom)
// ============================================================================
// Uses zero-shell fork/execvp("/usr/bin/curl", ...) to fetch live weather from:
//   1. nws_metar  — AviationWeather.gov METAR JSON (4-letter ICAO, zero key)
//   2. open_meteo — Open-Meteo current weather JSON (lat/lon, zero key)
//   3. wttr       — wttr.in JSON (city / ZIP / airport name, zero key)
//   4. custom_url — User-supplied HTTP/HTTPS JSON or METAR endpoint
// ============================================================================
#ifndef ALLSTAR_WEATHER_H
#define ALLSTAR_WEATHER_H

#include <ctype.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "allstar_config.h"

typedef struct {
    int    valid;
    time_t fetched_ts;
    char   source_used[24];
    char   station[48];
    double temp_f;
    double temp_c;
    int    humidity_pct;   // -1 if unavailable
    double wind_mph;
    double wind_gust_mph;
    int    wind_deg;       // -1 if calm/variable
    char   sky[24];        // clear | scattered | broken | overcast | ""
    char   precip[24];     // rain | showers | drizzle | snow | sleet | freezing | thunderstorm | fog | mist | haze | smoke | ""
    char   summary[160];
    char   error[128];
} AslWeatherData;

// Strict URL validator: requires http:// or https://, printable ASCII with no shell/HTML chars,
// and blocks SSRF targets (loopback, 0.0.0.0, cloud metadata 169.254.0.0/16, IPv6 ::1/fe80::).
static int asl_wx_url_is_safe(const char* url) {
    if (!url || !url[0]) return 0;
    const char* host_start = NULL;
    if (strncmp(url, "https://", 8) == 0) host_start = url + 8;
    else if (strncmp(url, "http://", 7) == 0) host_start = url + 7;
    else return 0;

    size_t ulen = strlen(url);
    if (ulen > 191) return 0;
    for (size_t i = 0; i < ulen; ++i) {
        unsigned char c = (unsigned char)url[i];
        if (c < 0x21 || c > 0x7E) return 0;
        if (c == '"' || c == '\'' || c == '<' || c == '>' || c == '`' || c == '\\' || c == '|' || c == ';') return 0;
    }
    // Extract hostname (reject embedded credentials user:pass@host)
    const char* p = host_start;
    char host[128] = "";
    size_t hi = 0;
    if (*p == '[') {
        p++;
        while (*p && *p != ']' && *p != '/' && hi + 1 < sizeof(host)) host[hi++] = (char)tolower((unsigned char)*p++);
        if (*p != ']') return 0;
    } else {
        while (*p && *p != '/' && *p != ':' && *p != '?' && *p != '#' && hi + 1 < sizeof(host)) {
            if (*p == '@') return 0; // disallow userinfo@host SSRF tricks
            host[hi++] = (char)tolower((unsigned char)*p++);
        }
    }
    host[hi] = '\0';
    if (hi < 2) return 0;
    // Scan authority portion before first '/' for '@'
    for (const char* q = host_start; *q && *q != '/'; ++q) {
        if (*q == '@') return 0;
    }
    if (strcmp(host, "localhost") == 0 || strstr(host, ".localhost") != NULL ||
        strcmp(host, "::1") == 0 || strncmp(host, "fe80:", 5) == 0 ||
        strncmp(host, "::ffff:127.", 11) == 0 || strncmp(host, "::ffff:169.254.", 15) == 0) {
        return 0;
    }
    unsigned a = 0, b = 0, c = 0, d = 0;
    char extra = 0;
    if (sscanf(host, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) == 4) {
        if (a > 255 || b > 255 || c > 255 || d > 255) return 0;
        if (a == 127 || a == 0) return 0;                  // loopback / unspecified
        if (a == 169 && b == 254) return 0;                // link-local / cloud metadata
    }
    return 1;
}

static int asl_wx_curl_get(const char* url, char* out, size_t out_sz) {
    if (!url || !url[0] || !out || out_sz < 16) return -1;
    out[0] = '\0';
    if (!asl_wx_url_is_safe(url)) return -1;
    const char* curl_bin = (access("/usr/bin/curl", X_OK) == 0) ? "/usr/bin/curl" : "curl";
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, STDERR_FILENO); close(dn); }
        close(pfd[1]);
        for (int fd = 3; fd < 256; ++fd) close(fd);
        char ubuf[320];
        snprintf(ubuf, sizeof(ubuf), "%.319s", url);
        char* argv[] = {
            (char*)curl_bin, (char*)"-fsSL", (char*)"--max-time", (char*)"8",
            (char*)"--max-redirs", (char*)"2",
            (char*)"--proto", (char*)"=http,https",
            (char*)"--proto-redir", (char*)"=http,https",
            (char*)"-A", (char*)"LibreNode/1.1", (char*)"--", ubuf, NULL
        };
        execvp(curl_bin, argv);
        _exit(127);
    }
    close(pfd[1]);
    size_t pos = 0;
    ssize_t r;
    while ((r = read(pfd[0], out + pos, out_sz - 1 - pos)) > 0) {
        pos += (size_t)r;
        if (pos + 1 >= out_sz) break;
    }
    out[pos] = '\0';
    close(pfd[0]);
    int st = 0;
    (void)waitpid(pid, &st, 0);
    return (WIFEXITED(st) && WEXITSTATUS(st) == 0 && pos > 2) ? 0 : -1;
}

static const char* asl_wx_compass_short(int deg) {
    if (deg < 0) return "Calm";
    static const char* DIRS[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    int idx = ((deg + 22) % 360) / 45;
    return DIRS[idx & 7];
}

static void asl_wx_decode_wmo(int code, char* sky, size_t ssz, char* precip, size_t psz) {
    sky[0] = '\0';
    precip[0] = '\0';
    if (code == 0) snprintf(sky, ssz, "clear");
    else if (code == 1 || code == 2) snprintf(sky, ssz, "scattered");
    else if (code == 3) snprintf(sky, ssz, "overcast");
    else if (code == 45 || code == 48) snprintf(precip, psz, "fog");
    else if (code >= 51 && code <= 55) snprintf(precip, psz, "drizzle");
    else if (code == 56 || code == 57 || code == 66 || code == 67) snprintf(precip, psz, "freezing");
    else if (code >= 61 && code <= 65) snprintf(precip, psz, "rain");
    else if ((code >= 71 && code <= 77) || code == 85 || code == 86) snprintf(precip, psz, "snow");
    else if (code >= 80 && code <= 82) snprintf(precip, psz, "showers");
    else if (code >= 95 && code <= 99) snprintf(precip, psz, "thunderstorm");
}

static void asl_wx_decode_metar_cond(const char* cover, const char* wxstr,
                                     char* sky, size_t ssz, char* precip, size_t psz) {
    sky[0] = '\0';
    precip[0] = '\0';
    if (cover && cover[0]) {
        if (strcasecmp(cover, "CLR") == 0 || strcasecmp(cover, "SKC") == 0 || strcasecmp(cover, "CAVOK") == 0)
            snprintf(sky, ssz, "clear");
        else if (strcasecmp(cover, "FEW") == 0 || strcasecmp(cover, "SCT") == 0)
            snprintf(sky, ssz, "scattered");
        else if (strcasecmp(cover, "BKN") == 0)
            snprintf(sky, ssz, "broken");
        else if (strcasecmp(cover, "OVC") == 0 || strcasecmp(cover, "OVX") == 0)
            snprintf(sky, ssz, "overcast");
    }
    if (wxstr && wxstr[0]) {
        if (strstr(wxstr, "TS")) snprintf(precip, psz, "thunderstorm");
        else if (strstr(wxstr, "FZ")) snprintf(precip, psz, "freezing");
        else if (strstr(wxstr, "SH")) snprintf(precip, psz, "showers");
        else if (strstr(wxstr, "RA")) snprintf(precip, psz, "rain");
        else if (strstr(wxstr, "DZ")) snprintf(precip, psz, "drizzle");
        else if (strstr(wxstr, "SN")) snprintf(precip, psz, "snow");
        else if (strstr(wxstr, "PL") || strstr(wxstr, "PE")) snprintf(precip, psz, "sleet");
        else if (strstr(wxstr, "GR") || strstr(wxstr, "GS")) snprintf(precip, psz, "hail");
        else if (strstr(wxstr, "FG")) snprintf(precip, psz, "fog");
        else if (strstr(wxstr, "BR")) snprintf(precip, psz, "mist");
        else if (strstr(wxstr, "HZ")) snprintf(precip, psz, "haze");
        else if (strstr(wxstr, "FU")) snprintf(precip, psz, "smoke");
    }
}

static void asl_wx_build_summary(AslWeatherData* w, int metric) {
    char cond[64] = "";
    if (w->sky[0] && w->precip[0]) snprintf(cond, sizeof(cond), "%s %s", w->sky, w->precip);
    else if (w->precip[0]) snprintf(cond, sizeof(cond), "%s", w->precip);
    else if (w->sky[0]) snprintf(cond, sizeof(cond), "%s", w->sky);
    else snprintf(cond, sizeof(cond), "fair");
    if (cond[0]) cond[0] = (char)toupper((unsigned char)cond[0]);

    double temp = metric ? w->temp_c : w->temp_f;
    const char* tu = metric ? "C" : "F";
    double wspd = metric ? (w->wind_mph * 1.60934) : w->wind_mph;
    const char* wu = metric ? "km/h" : "mph";

    if (w->wind_mph >= 1.5 && w->wind_deg >= 0) {
        if (w->humidity_pct >= 0) {
            snprintf(w->summary, sizeof(w->summary), "%s · %.0f°%s · Wind %s %.0f %s · RH %d%%",
                     cond, temp, tu, asl_wx_compass_short(w->wind_deg), wspd, wu, w->humidity_pct);
        } else {
            snprintf(w->summary, sizeof(w->summary), "%s · %.0f°%s · Wind %s %.0f %s",
                     cond, temp, tu, asl_wx_compass_short(w->wind_deg), wspd, wu);
        }
    } else if (w->humidity_pct >= 0) {
        snprintf(w->summary, sizeof(w->summary), "%s · %.0f°%s · Wind Calm · RH %d%%",
                 cond, temp, tu, w->humidity_pct);
    } else {
        snprintf(w->summary, sizeof(w->summary), "%s · %.0f°%s · Wind Calm", cond, temp, tu);
    }
}

static int asl_wx_jnum_or_str(const char* json, const char* key, double* out) {
    if (asl_jdouble(json, key, out) == 0) return 0;
    char s[32] = "";
    if (asl_jstr(json, key, s, sizeof(s)) == 0 && s[0]) {
        char* endp = NULL;
        double v = strtod(s, &endp);
        if (endp && endp != s) { *out = v; return 0; }
    }
    return -1;
}

static int asl_wx_fetch(const AllstarConfig* cfg, int sim_mode, AslWeatherData* out) {
    memset(out, 0, sizeof(*out));
    out->humidity_pct = -1;
    out->wind_deg     = -1;

    const char* src = (cfg->wx_source[0]) ? cfg->wx_source : "nws_metar";
    snprintf(out->source_used, sizeof(out->source_used), "%.23s", src);

    if (sim_mode && strcmp(src, "custom_url") != 0) {
        out->valid = 1;
        out->fetched_ts = time(NULL);
        snprintf(out->station, sizeof(out->station), "%.47s",
                 cfg->wx_station[0] ? cfg->wx_station : "KSEA");
        out->temp_f = 52.0;
        out->temp_c = 11.1;
        out->humidity_pct = 82;
        out->wind_mph = 12.0;
        out->wind_gust_mph = 19.0;
        out->wind_deg = 225;
        snprintf(out->sky, sizeof(out->sky), "overcast");
        snprintf(out->precip, sizeof(out->precip), "rain");
        asl_wx_build_summary(out, cfg->wx_metric);
        return 0;
    }

    char url[320] = "";
    if (strcmp(src, "nws_metar") == 0) {
        char icao[16] = "";
        size_t j = 0;
        for (size_t i = 0; cfg->wx_station[i] && j < 8; ++i) {
            if (isalnum((unsigned char)cfg->wx_station[i])) {
                icao[j++] = (char)toupper((unsigned char)cfg->wx_station[i]);
            }
        }
        icao[j] = '\0';
        if (j < 3) snprintf(icao, sizeof(icao), "KSEA");
        snprintf(out->station, sizeof(out->station), "%s", icao);
        snprintf(url, sizeof(url), "https://aviationweather.gov/api/data/metar?ids=%s&format=json", icao);
    } else if (strcmp(src, "open_meteo") == 0) {
        snprintf(out->station, sizeof(out->station), "%.2f,%.2f", cfg->wx_lat, cfg->wx_lon);
        snprintf(url, sizeof(url),
                 "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                 "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m,wind_direction_10m,wind_gusts_10m"
                 "&temperature_unit=celsius&wind_speed_unit=mph",
                 cfg->wx_lat, cfg->wx_lon);
    } else if (strcmp(src, "wttr") == 0) {
        char loc[64] = "";
        size_t j = 0;
        for (size_t i = 0; cfg->wx_station[i] && j + 1 < sizeof(loc); ++i) {
            char c = cfg->wx_station[i];
            if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == ',') loc[j++] = c;
            else if (c == ' ') loc[j++] = '+';
        }
        loc[j] = '\0';
        if (!loc[0]) snprintf(loc, sizeof(loc), "Seattle");
        snprintf(out->station, sizeof(out->station), "%.47s", loc);
        snprintf(url, sizeof(url), "https://wttr.in/%s?format=j1", loc);
    } else if (strcmp(src, "custom_url") == 0) {
        if (!asl_wx_url_is_safe(cfg->wx_custom_url)) {
            snprintf(out->error, sizeof(out->error), "Custom weather URL must be a safe public http:// or https:// endpoint");
            return -1;
        }
        snprintf(out->station, sizeof(out->station), "Custom URL");
        snprintf(url, sizeof(url), "%.319s", cfg->wx_custom_url);
    } else {
        snprintf(out->error, sizeof(out->error), "Unknown weather source '%s'", src);
        return -1;
    }

    char* body = (char*)malloc(32768);
    if (!body) {
        snprintf(out->error, sizeof(out->error), "Out of memory");
        return -1;
    }
    if (asl_wx_curl_get(url, body, 32768) != 0) {
        free(body);
        snprintf(out->error, sizeof(out->error), "Failed to fetch weather from %s", src);
        return -1;
    }

    int parsed = 0;
    if (strcmp(src, "nws_metar") == 0) {
        double tc = 0, dp = 0, wdir = -1, wspd_kt = 0, wgst_kt = 0;
        if (asl_jdouble(body, "temp", &tc) == 0) {
            out->temp_c = tc;
            out->temp_f = tc * 9.0 / 5.0 + 32.0;
            parsed = 1;
            if (asl_jdouble(body, "dewp", &dp) == 0) {
                double rh = 100.0 * exp((17.625 * dp) / (243.04 + dp) - (17.625 * tc) / (243.04 + tc));
                if (rh < 0.0) rh = 0.0;
                if (rh > 100.0) rh = 100.0;
                out->humidity_pct = (int)llround(rh);
            }
            if (asl_jdouble(body, "wdir", &wdir) == 0) out->wind_deg = (int)llround(wdir);
            if (asl_jdouble(body, "wspd", &wspd_kt) == 0) out->wind_mph = wspd_kt * 1.15078;
            if (asl_jdouble(body, "wgst", &wgst_kt) == 0) out->wind_gust_mph = wgst_kt * 1.15078;
            char cover[16] = "", wxs[32] = "";
            (void)asl_jstr(body, "cover", cover, sizeof(cover));
            (void)asl_jstr(body, "wxString", wxs, sizeof(wxs));
            asl_wx_decode_metar_cond(cover, wxs, out->sky, sizeof(out->sky), out->precip, sizeof(out->precip));
        }
    } else if (strcmp(src, "open_meteo") == 0) {
        const char* cur = strstr(body, "\"current\"");
        const char* p = cur ? cur : body;
        double tc = 0, rh = -1, wspd = 0, wdir = -1, wgst = 0, wmo = -1;
        if (asl_jdouble(p, "temperature_2m", &tc) == 0) {
            out->temp_c = tc;
            out->temp_f = tc * 9.0 / 5.0 + 32.0;
            parsed = 1;
            if (asl_jdouble(p, "relative_humidity_2m", &rh) == 0) out->humidity_pct = (int)llround(rh);
            if (asl_jdouble(p, "wind_speed_10m", &wspd) == 0) out->wind_mph = wspd;
            if (asl_jdouble(p, "wind_direction_10m", &wdir) == 0) out->wind_deg = (int)llround(wdir);
            if (asl_jdouble(p, "wind_gusts_10m", &wgst) == 0) out->wind_gust_mph = wgst;
            if (asl_jdouble(p, "weather_code", &wmo) == 0) {
                asl_wx_decode_wmo((int)llround(wmo), out->sky, sizeof(out->sky), out->precip, sizeof(out->precip));
            }
        }
    } else if (strcmp(src, "wttr") == 0) {
        const char* cur = strstr(body, "\"current_condition\"");
        const char* p = cur ? cur : body;
        double tf = 0, tc = 0, rh = -1, wspd = 0, wdir = -1, wcode = -1;
        if (asl_wx_jnum_or_str(p, "temp_F", &tf) == 0) {
            out->temp_f = tf;
            out->temp_c = (asl_wx_jnum_or_str(p, "temp_C", &tc) == 0) ? tc : ((tf - 32.0) * 5.0 / 9.0);
            parsed = 1;
        } else if (asl_wx_jnum_or_str(p, "temp_C", &tc) == 0) {
            out->temp_c = tc;
            out->temp_f = tc * 9.0 / 5.0 + 32.0;
            parsed = 1;
        }
        if (parsed) {
            if (asl_wx_jnum_or_str(p, "humidity", &rh) == 0) out->humidity_pct = (int)llround(rh);
            if (asl_wx_jnum_or_str(p, "windspeedMiles", &wspd) == 0) out->wind_mph = wspd;
            if (asl_wx_jnum_or_str(p, "winddirDegree", &wdir) == 0) out->wind_deg = (int)llround(wdir);
            if (asl_wx_jnum_or_str(p, "weatherCode", &wcode) == 0) {
                int wc = (int)llround(wcode);
                if (wc == 113) snprintf(out->sky, sizeof(out->sky), "clear");
                else if (wc == 116) snprintf(out->sky, sizeof(out->sky), "scattered");
                else if (wc == 119 || wc == 122) snprintf(out->sky, sizeof(out->sky), "overcast");
                else if (wc == 143 || wc == 248 || wc == 260) snprintf(out->precip, sizeof(out->precip), "fog");
                else if (wc == 200 || wc >= 386) snprintf(out->precip, sizeof(out->precip), "thunderstorm");
                else if (wc == 179 || wc == 227 || wc == 230 || (wc >= 323 && wc <= 338) || wc == 368 || wc == 371) snprintf(out->precip, sizeof(out->precip), "snow");
                else if (wc >= 263 && wc <= 284) snprintf(out->precip, sizeof(out->precip), "drizzle");
                else if (wc >= 293 && wc <= 314) snprintf(out->precip, sizeof(out->precip), "rain");
                else if (wc >= 353 && wc <= 359) snprintf(out->precip, sizeof(out->precip), "showers");
            }
        }
    } else {
        // Flexible custom JSON parser (supports temp_f / temp_c / temp / temperature + wind / humidity / sky / precip)
        double v = 0;
        if (asl_wx_jnum_or_str(body, "temp_f", &v) == 0) {
            out->temp_f = v; out->temp_c = (v - 32.0) * 5.0 / 9.0; parsed = 1;
        } else if (asl_wx_jnum_or_str(body, "temp_c", &v) == 0 ||
                   asl_wx_jnum_or_str(body, "temp", &v) == 0 ||
                   asl_wx_jnum_or_str(body, "temperature", &v) == 0 ||
                   asl_wx_jnum_or_str(body, "temperature_2m", &v) == 0) {
            out->temp_c = v; out->temp_f = v * 9.0 / 5.0 + 32.0; parsed = 1;
        }
        if (parsed) {
            if (asl_wx_jnum_or_str(body, "humidity", &v) == 0 || asl_wx_jnum_or_str(body, "humidity_pct", &v) == 0)
                out->humidity_pct = (int)llround(v);
            if (asl_wx_jnum_or_str(body, "wind_mph", &v) == 0 || asl_wx_jnum_or_str(body, "wind_speed", &v) == 0)
                out->wind_mph = v;
            else if (asl_wx_jnum_or_str(body, "wspd", &v) == 0)
                out->wind_mph = v * 1.15078;
            if (asl_wx_jnum_or_str(body, "wind_gust_mph", &v) == 0) out->wind_gust_mph = v;
            if (asl_wx_jnum_or_str(body, "wind_deg", &v) == 0 || asl_wx_jnum_or_str(body, "wdir", &v) == 0)
                out->wind_deg = (int)llround(v);
            char cover[24] = "", wxs[32] = "";
            if (asl_jstr(body, "sky", out->sky, sizeof(out->sky)) != 0) (void)asl_jstr(body, "cover", cover, sizeof(cover));
            if (asl_jstr(body, "precip", out->precip, sizeof(out->precip)) != 0 &&
                asl_jstr(body, "condition", out->precip, sizeof(out->precip)) != 0) {
                (void)asl_jstr(body, "wxString", wxs, sizeof(wxs));
            }
            if (!out->sky[0] && !out->precip[0] && (cover[0] || wxs[0])) {
                asl_wx_decode_metar_cond(cover, wxs, out->sky, sizeof(out->sky), out->precip, sizeof(out->precip));
            }
        }
    }

    free(body);
    if (!parsed) {
        snprintf(out->error, sizeof(out->error), "Could not parse temperature from %s response", src);
        return -1;
    }
    out->valid = 1;
    out->fetched_ts = time(NULL);
    asl_wx_build_summary(out, cfg->wx_metric);
    return 0;
}

#endif // ALLSTAR_WEATHER_H
