// ============================================================================
// echolink_client.h — Native EchoLink Directory (TCP:5200), EchoLink Proxy
// (TCP:8100 + Auto Public Proxy Discovery), RTCP SDES/BYE (UDP:5199), and
// EchoLink GSM Audio (UDP:5198, 0xC0/PT=3) Engine
// ============================================================================
// Features:
//   - Zero-blocking background worker thread (never stalls 20 ms RF DSP loop)
//   - Three NAT/CGNAT connection modes:
//       * "proxy_auto"   : Auto-discovers Ready public proxies from
//                          http://www.echolink.org/proxylist.jsp (password
//                          PUBLIC, skips "no -L/-R" proxies when callsign is
//                          a -L/-R link, automatic failover)
//       * "proxy_manual" : Connects to a private or chosen EchoLink Proxy
//                          (TCP:8100, MD5 challenge-response authentication)
//       * "direct"       : Direct TCP:5200 + UDP:5198/5199 (port-forwarded)
//   - Full EchoLink Directory TCP:5200 protocol:
//       * ONLINE logon ("l<CALL>\xAC\xAC<PASS>\rONLINE3.38(HH:MM)\r<LOC>\r")
//       * OFFLINE logoff on clean shutdown/disable
//       * Station list fetch ("s") -> parses @@@ ... +++ table (~5,000+ nodes)
//       * Surfaces exact server errors (INCORRECT PASSWORD, NOT VALIDATED, etc.)
//       * Auto-discovers your own EchoLink Node # directly from the directory!
//       * Station lookup by Node # OR Callsign (e.g. "9999" or "*ECHOTEST*")
//   - Full EchoLink Proxy TCP:8100 protocol:
//       * 8-byte ASCII nonce -> "<CALL>\n" + raw 16-byte MD5(UPPER(PW)+nonce)
//       * 9-byte binary framing (type[1] + ip4[4] + le32 len[4])
//       * Tunnels TCP:5200 directory + UDP:5198 audio + UDP:5199 RTCP control
//       * Handles SYSTEM errors (BAD_PASSWORD / ACCESS_DENIED) with auto-retry
// ============================================================================
#ifndef ECHOLINK_CLIENT_H
#define ECHOLINK_CLIENT_H

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

// Forward declarations for pure-UDP RFC 1035 DNS helpers defined in allstar_net.h
static int asl_get_default_gw(char* out, size_t sz);
static int asl_dns_skip_name(const uint8_t* resp, size_t rn, size_t off, size_t* next_off);

// EchoLink Proxy Protocol message types (TCP:8100)
enum {
    ELP_TCP_OPEN    = 1,
    ELP_TCP_DATA    = 2,
    ELP_TCP_CLOSE   = 3,
    ELP_TCP_STATUS  = 4,
    ELP_UDP_DATA    = 5,
    ELP_UDP_CONTROL = 6,
    ELP_SYSTEM      = 7
};

enum {
    ELP_SYS_BAD_PASSWORD  = 1,
    ELP_SYS_ACCESS_DENIED = 2
};

#define EL_MAX_STATIONS   8192
#define EL_MAX_PROXIES    256
#define EL_UDP_Q_CAP      64
#define EL_UDP_PKT_MAX    512

typedef struct {
    char     callsign[24];
    char     location[40];
    uint32_t node_id;
    uint32_t ip_net; // network byte order (sin_addr.s_addr)
} ElStation;

typedef struct {
    char     name[32];
    char     host[64];
    uint16_t port;
    uint32_t ip_net;       // cached resolved IPv4 (network byte order), 0 if unresolved
    int      ready;
    int      allows_link;  // 1 unless comment says "no -L" / "no -R" / "users only"
    int      unrestricted; // 1 if "no restrictions" / "no timeout" / "open to all"
    int      load_used;    // parsed from [used/max], e.g. [11/30]
    int      load_max;
    int      load_pct;     // 0..100
    int      rtt_ms;       // -1 = unprobed, >=0 = verified TCP connect RTT in ms
    int      score;        // lower is better (rtt_ms + congestion penalty)
    time_t   bad_until;    // > now when temporarily blacklisted after failure
    char     fail_reason[32];
    char     comment[80];
} ElProxyInfo;

typedef struct {
    int      is_ctrl; // 0 = UDP 5198 audio/data, 1 = UDP 5199 RTCP control
    uint32_t src_ip;  // network byte order
    uint16_t len;
    uint8_t  data[EL_UDP_PKT_MAX];
} ElUdpPkt;

// Shared EchoLink runtime engine (embedded inside AllstarNet)
typedef struct {
    pthread_mutex_t lock;
    pthread_mutex_t tx_lock;
    pthread_t       tid;
    int             thread_started;
    volatile int    stop;
    volatile int    reconfig_req;
    volatile int    scan_proxies_req;

    // Direct UDP sockets (owned by AllstarNet, referenced here for unified send)
    int             rtp_sock;
    int             rtcp_sock;

    // Snapshot of EchoLink config (updated safely on config reload)
    int             enabled;
    char            mode[24];          // "proxy_auto" | "proxy_manual" | "direct"
    char            callsign[24];
    char            password[128];
    char            server[96];
    char            location[64];
    char            proxy_host[96];
    int             proxy_port;
    char            proxy_password[64];
    int             sim_mode;          // 1 = skip real internet calls unless overridden

    // Live status (read under lock)
    int             registered;
    char            reg_status[128];
    char            discovered_node[24];
    char            server_msg[160];
    int             proxy_connected;
    int             active_proxy_rtt_ms;
    char            active_proxy_name[48];
    char            active_proxy_addr[80];
    int             dir_count;
    int             proxy_scanning;
    time_t          last_dir_ts;

    // Active EchoLink Proxy TCP socket (owned by worker thread for reads; tx_lock for writes)
    int             proxy_fd;
    uint32_t        proxy_fail_idx;
    uint32_t        active_proxy_ip_net;
    uint32_t        last_dir_ip_net;
    char            logged_cs[24];
    char            logged_pw[128];
    char            logged_loc[64];

    // Inbound proxied UDP packet ring queue (worker -> DSP/net poll thread)
    ElUdpPkt        rx_q[EL_UDP_Q_CAP];
    int             rx_q_head;
    int             rx_q_tail;

    // Cached public proxy directory (from proxylist.jsp)
    ElProxyInfo     proxies[EL_MAX_PROXIES];
    int             proxy_cnt;
    time_t          proxy_list_ts;

    // Cached live EchoLink station directory (dynamically allocated)
    ElStation*      stations;
    int             station_cnt;
    int             station_cap;

    // Optional test overrides (loopback unit tests)
    uint16_t        dir_port_override;   // 0 = default 5200
    char            proxy_list_host[96]; // "" = default www.echolink.org
    uint16_t        proxy_list_port;     // 0 = default 80
} EchoLinkClient;

// External MD5 raw & pure-UDP DNS helpers provided by allstar_net.h (zero glibc NSS for -static ARM!)
static void asl_md5_raw(const uint8_t* data, size_t len, uint8_t out_dig[16]);
static int  asl_resolve_host(const char* host, int port, struct sockaddr_in* out);

static void el_str_upper(const char* src, char* dst, size_t sz) {
    if (!dst || sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    for (; src[i] && i + 1 < sz; ++i) dst[i] = (char)toupper((unsigned char)src[i]);
    dst[i] = '\0';
}

static void el_trim_str(char* s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    char* p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static int el_resolve_ipv4(const char* host, uint16_t port, struct sockaddr_in* out) {
    return asl_resolve_host(host, (int)port, out);
}

static int el_tcp_connect_timeout(const struct sockaddr_in* dst, int timeout_ms) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int rc = connect(fd, (const struct sockaddr*)dst, sizeof(*dst));
    if (rc < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    if (rc < 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv;
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        int sr = select(fd + 1, NULL, &wfds, NULL, &tv);
        if (sr <= 0) {
            close(fd);
            return -1;
        }
        int err = 0;
        socklen_t elen = sizeof(err);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) != 0 || err != 0) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static int el_tcp_write_all(int fd, const void* buf, size_t len, int timeout_ms) {
    const uint8_t* p = (const uint8_t*)buf;
    size_t off = 0;
    while (off < len) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
        int sr = select(fd + 1, NULL, &wfds, NULL, &tv);
        if (sr <= 0) return -1;
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
        if (n <= 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static ssize_t el_tcp_read_exact(int fd, void* buf, size_t len, int timeout_ms) {
    uint8_t* p = (uint8_t*)buf;
    size_t off = 0;
    while (off < len) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
        int sr = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (sr <= 0) return (sr == 0) ? 0 : -1;
        ssize_t n = recv(fd, p + off, len - off, 0);
        if (n == 0) return (ssize_t)off;
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return (ssize_t)off;
}

// ----------------------------------------------------------------------------
// EchoLink RTCP SDES / BYE builders (EchoLink RTP v3 = 0xC0/0xC1 wire format!)
// ----------------------------------------------------------------------------
static int el_build_sdes_pkt(uint8_t* out, size_t cap, const char* callsign, const char* location) {
    if (!out || cap < 160) return 0;
    char cs[24] = "NOCALL", loc[40] = "LibreNode";
    if (callsign && callsign[0]) el_str_upper(callsign, cs, sizeof(cs));
    if (location && location[0]) snprintf(loc, sizeof(loc), "%.31s", location);

    // 1. 8-byte null RTCP Receiver Report (RTP_VERSION=3 -> 0xC0, PT=201 RR, len=1)
    uint8_t* p = out;
    *p++ = 0xC0; *p++ = 201; *p++ = 0x00; *p++ = 0x01;
    *p++ = 0x00; *p++ = 0x00; *p++ = 0x00; *p++ = 0x00;

    // 2. RTCP SDES header (V=3, SC=1 -> 0xC1, PT=202)
    uint8_t* sdes = p;
    sdes[0] = 0xC1; // V=3, P=0, SC=1 (exact EchoLink / SpeakFreely format)
    sdes[1] = 202;  // RTCP_SDES
    sdes[2] = 0; sdes[3] = 0; // filled below
    sdes[4] = 0; sdes[5] = 0; sdes[6] = 0; sdes[7] = 0; // SSRC=0
    uint8_t* ap = sdes + 8;

    // CNAME (1) = "CALLSIGN"
    *ap++ = 1; *ap++ = 8; memcpy(ap, "CALLSIGN", 8); ap += 8;

    // NAME (2) = "%-15s%s" (callsign padded to 15 chars + location/name)
    char name_buf[96];
    int nlen = snprintf(name_buf, sizeof(name_buf), "%-15s%s", cs, loc);
    if (nlen > 80) nlen = 80;
    *ap++ = 2; *ap++ = (uint8_t)nlen; memcpy(ap, name_buf, (size_t)nlen); ap += nlen;

    // EMAIL (3) = "CALLSIGN"
    *ap++ = 3; *ap++ = 8; memcpy(ap, "CALLSIGN", 8); ap += 8;

    // PHONE (4) = local HH:MM
    time_t now = time(NULL);
    struct tm tmv;
    char hhmm[8] = "00:00";
    if (localtime_r(&now, &tmv)) strftime(hhmm, sizeof(hhmm), "%H:%M", &tmv);
    *ap++ = 4; *ap++ = 5; memcpy(ap, hhmm, 5); ap += 5;

    // END (0) + NUL + 4-byte padding (exact rtpacket.cpp format)
    *ap++ = 0;
    *ap++ = 0;
    while ((ap - sdes) & 3) *ap++ = 0;

    uint16_t words = (uint16_t)(((ap - sdes) / 4) - 1);
    sdes[2] = (uint8_t)(words >> 8);
    sdes[3] = (uint8_t)(words & 0xFF);
    return (int)(ap - out);
}

static int el_build_bye_pkt(uint8_t* out, size_t cap) {
    if (!out || cap < 32) return 0;
    uint8_t* p = out;
    // 8-byte null RR (RTP_VERSION=3 -> 0xC0)
    *p++ = 0xC0; *p++ = 201; *p++ = 0x00; *p++ = 0x01;
    *p++ = 0x00; *p++ = 0x00; *p++ = 0x00; *p++ = 0x00;
    // RTCP BYE (V=3, SC=1 -> 0xC1, PT=203)
    uint8_t* bye = p;
    bye[0] = 0xC1; bye[1] = 203; bye[2] = 0; bye[3] = 0;
    bye[4] = 0; bye[5] = 0; bye[6] = 0; bye[7] = 0;
    uint8_t* ap = bye + 8;
    *ap++ = 7; memcpy(ap, "jan2002", 7); ap += 7;
    while ((ap - bye) & 3) *ap++ = 0;
    uint16_t words = (uint16_t)(((ap - bye) / 4) - 1);
    bye[2] = (uint8_t)(words >> 8);
    bye[3] = (uint8_t)(words & 0xFF);
    return (int)(ap - out);
}

// Identify RTCP SDES (202) or BYE (203) in compound RTCP packet (accepts EchoLink V=3, V=2, V=1)
static int el_parse_rtcp_pkt(const uint8_t* buf, int len, int* out_is_sdes, int* out_is_bye,
                             char* out_call, size_t call_sz) {
    if (out_is_sdes) *out_is_sdes = 0;
    if (out_is_bye)  *out_is_bye  = 0;
    if (out_call && call_sz > 0) out_call[0] = '\0';
    if (!buf || len < 8) return -1;
    int off = 0;
    while (off + 4 <= len) {
        int ver = (buf[off] >> 6) & 3;
        if (ver != 3 && ver != 2 && ver != 1) break;
        uint8_t pt = buf[off + 1];
        int plen = (((int)buf[off + 2] << 8) | buf[off + 3]) * 4 + 4;
        if (plen < 4 || off + plen > len) break;
        if (pt == 202 /*SDES*/) {
            if (out_is_sdes) *out_is_sdes = 1;
            int ioff = off + 8; // skip header + SSRC
            int iend = off + plen;
            while (ioff + 2 <= iend) {
                uint8_t itype = buf[ioff++];
                if (itype == 0) break;
                uint8_t ilen = buf[ioff++];
                if (ioff + ilen > iend) break;
                if (itype == 2 /*NAME*/ && out_call && call_sz > 1 && ilen > 0) {
                    size_t o = 0;
                    for (uint8_t k = 0; k < ilen && o + 1 < call_sz; ++k) {
                        char ch = (char)buf[ioff + k];
                        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') break;
                        if (isalnum((unsigned char)ch) || ch == '-' || ch == '*') out_call[o++] = (char)toupper((unsigned char)ch);
                    }
                    out_call[o] = '\0';
                }
                ioff += ilen;
            }
        } else if (pt == 203 /*BYE*/) {
            if (out_is_bye) *out_is_bye = 1;
        }
        off += plen;
    }
    return 0;
}

// ----------------------------------------------------------------------------
// EchoLink Proxy Protocol (TCP:8100) helpers
// ----------------------------------------------------------------------------
static int el_proxy_send_block(EchoLinkClient* el, uint8_t type, uint32_t ip_net,
                               const void* data, uint32_t len) {
    if (!el) return -1;
    pthread_mutex_lock(&el->tx_lock);
    int fd = el->proxy_fd;
    if (fd < 0) {
        pthread_mutex_unlock(&el->tx_lock);
        return -1;
    }
    uint8_t hdr[9];
    hdr[0] = type;
    memcpy(hdr + 1, &ip_net, 4);
    hdr[5] = (uint8_t)(len & 0xFF);
    hdr[6] = (uint8_t)((len >> 8) & 0xFF);
    hdr[7] = (uint8_t)((len >> 16) & 0xFF);
    hdr[8] = (uint8_t)((len >> 24) & 0xFF);
    int rc = el_tcp_write_all(fd, hdr, 9, 2500);
    if (rc == 0 && len > 0 && data) {
        rc = el_tcp_write_all(fd, data, len, 2500);
    }
    pthread_mutex_unlock(&el->tx_lock);
    return rc;
}

static void el_push_rx_udp(EchoLinkClient* el, int is_ctrl, uint32_t src_ip,
                           const uint8_t* data, uint32_t len) {
    if (!el || !data || len == 0 || len > EL_UDP_PKT_MAX) return;
    pthread_mutex_lock(&el->lock);
    int nxt = (el->rx_q_head + 1) % EL_UDP_Q_CAP;
    if (nxt != el->rx_q_tail) {
        ElUdpPkt* q = &el->rx_q[el->rx_q_head];
        q->is_ctrl = is_ctrl;
        q->src_ip  = src_ip;
        q->len     = (uint16_t)len;
        memcpy(q->data, data, len);
        el->rx_q_head = nxt;
    }
    pthread_mutex_unlock(&el->lock);
}

static int el_pop_rx_udp(EchoLinkClient* el, ElUdpPkt* out) {
    if (!el || !out) return 0;
    pthread_mutex_lock(&el->lock);
    if (el->rx_q_head == el->rx_q_tail) {
        pthread_mutex_unlock(&el->lock);
        return 0;
    }
    *out = el->rx_q[el->rx_q_tail];
    el->rx_q_tail = (el->rx_q_tail + 1) % EL_UDP_Q_CAP;
    pthread_mutex_unlock(&el->lock);
    return 1;
}

// Unified UDP send (routes through Proxy TCP:8100 when proxy_connected, else direct UDP 5198/5199)
static int el_send_udp(EchoLinkClient* el, int is_ctrl, uint32_t dst_ip_net,
                       const void* data, size_t len) {
    if (!el || !data || len == 0 || dst_ip_net == 0 || dst_ip_net == htonl(INADDR_LOOPBACK)) return -1;
    if (el->proxy_connected && el->proxy_fd >= 0) {
        return el_proxy_send_block(el, is_ctrl ? ELP_UDP_CONTROL : ELP_UDP_DATA,
                                   dst_ip_net, data, (uint32_t)len);
    }
    int s = is_ctrl ? el->rtcp_sock : el->rtp_sock;
    if (s < 0) return -1;
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = dst_ip_net;
    dst.sin_port = htons(is_ctrl ? 5199 : 5198);
    ssize_t n = sendto(s, data, len, 0, (const struct sockaddr*)&dst, sizeof(dst));
    return (n > 0) ? 0 : -1;
}

// Parse HTML rows from http://www.echolink.org/proxylist.jsp into ElProxyInfo array
static int el_parse_proxylist_html(const char* html, ElProxyInfo* out, int max_out) {
    if (!html || !out || max_out <= 0) return 0;
    int cnt = 0;
    const char* p = html;
    while (cnt < max_out && (p = strstr(p, "normal-row")) != NULL) {
        const char* tr_end = strstr(p, "</tr>");
        if (!tr_end) tr_end = strstr(p, "<tr");
        const char* cur = p;
        char cols[7][96];
        memset(cols, 0, sizeof(cols));
        int ci = 0;
        while (ci < 7) {
            const char* td = strstr(cur, "<td");
            if (!td || (tr_end && td >= tr_end)) break;
            const char* gt = strchr(td, '>');
            if (!gt) break;
            gt++;
            const char* close_td = strstr(gt, "</td>");
            if (!close_td) break;
            // Strip nested HTML tags (e.g. <font color="Green">Ready&nbsp;</font>) and &nbsp;
            size_t o = 0;
            int in_tag = 0;
            for (const char* q = gt; q < close_td && o + 1 < sizeof(cols[ci]); ++q) {
                if (*q == '<') { in_tag = 1; continue; }
                if (*q == '>') { in_tag = 0; continue; }
                if (in_tag) continue;
                if (*q == '&' && strncmp(q, "&nbsp;", 6) == 0) { q += 5; continue; }
                if (*q == '\r' || *q == '\n' || *q == '\t') cols[ci][o++] = ' ';
                else cols[ci][o++] = *q;
            }
            cols[ci][o] = '\0';
            el_trim_str(cols[ci]);
            ci++;
            cur = close_td + 5;
        }
        p += 10;
        if (ci >= 5 && cols[1][0] && strcasecmp(cols[4], "Ready") == 0) {
            int port = atoi(cols[2]);
            if (port <= 0 || port > 65535) port = 8100;
            ElProxyInfo* pi = &out[cnt];
            memset(pi, 0, sizeof(*pi));
            snprintf(pi->name, sizeof(pi->name), "%.31s", cols[0]);
            snprintf(pi->host, sizeof(pi->host), "%.63s", cols[1]);
            pi->port  = (uint16_t)port;
            pi->ready = 1;
            pi->rtt_ms = -1;
            pi->score  = 99999;
            snprintf(pi->comment, sizeof(pi->comment), "%.79s", cols[6]);
            // Parse optional slot congestion like "[11/30]" from comment
            const char* lb = strchr(pi->comment, '[');
            if (lb) {
                int u = 0, m = 0;
                if (sscanf(lb, "[%d/%d]", &u, &m) == 2 && m > 0 && u >= 0 && u <= m) {
                    pi->load_used = u;
                    pi->load_max  = m;
                    pi->load_pct  = (u * 100) / m;
                }
            }
            if (strcasestr(pi->comment, "no restriction") ||
                strcasestr(pi->comment, "no timeout") ||
                strcasestr(pi->comment, "open to all")) {
                pi->unrestricted = 1;
            }
            // Detect proxies that disallow -L / -R sysop link callsigns
            pi->allows_link = 1;
            if (strcasestr(pi->comment, "no -l") || strcasestr(pi->comment, "no -r") ||
                strcasestr(pi->comment, "no link") || strcasestr(pi->comment, "no sysop") ||
                strcasestr(pi->comment, "users only") || strcasestr(pi->comment, "single user")) {
                pi->allows_link = 0;
            }
            cnt++;
        }
    }
    return cnt;
}

static uint64_t el_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

// Parse EchoLink node_lookup.jsp HTML response ("<tr><td>CALLSIGN</td><td align=\"right\">123456</td></tr>")
static int el_parse_node_lookup_html(const char* html, const char* callsign, char* out_node, size_t out_sz) {
    if (out_node && out_sz > 0) out_node[0] = '\0';
    if (!html || !callsign || !callsign[0] || !out_node || out_sz < 4) return -1;
    char cs_up[24];
    el_str_upper(callsign, cs_up, sizeof(cs_up));
    char pat[40];
    snprintf(pat, sizeof(pat), "<td>%s</td>", cs_up);
    const char* p = strcasestr(html, pat);
    if (!p) return -1;
    p += strlen(pat);
    const char* td = strcasestr(p, "<td");
    if (!td) return -1;
    const char* gt = strchr(td, '>');
    if (!gt) return -1;
    gt++;
    size_t o = 0;
    while (*gt && *gt != '<' && o + 1 < out_sz) {
        if (isdigit((unsigned char)*gt)) out_node[o++] = *gt;
        gt++;
    }
    out_node[o] = '\0';
    return (o > 0) ? 0 : -1;
}

// Fast HTTP node number lookup fallback via http://www.echolink.org/validation/node_lookup.jsp
static int el_lookup_own_node_http(EchoLinkClient* el, const char* callsign, char* out_node, size_t out_sz) {
    if (out_node && out_sz > 0) out_node[0] = '\0';
    if (!el || !callsign || !callsign[0] || el->dir_port_override != 0) return -1;
    const char* host = el->proxy_list_host[0] ? el->proxy_list_host : "www.echolink.org";
    uint16_t port = el->proxy_list_port ? el->proxy_list_port : 80;
    struct sockaddr_in dst;
    if (el_resolve_ipv4(host, port, &dst) != 0) return -1;
    int fd = el_tcp_connect_timeout(&dst, 3000);
    if (fd < 0) return -1;
    char body[64], req[320];
    int bl = snprintf(body, sizeof(body), "call=%.23s", callsign);
    int rl = snprintf(req, sizeof(req),
                      "POST /validation/node_lookup.jsp HTTP/1.0\r\n"
                      "Host: %s\r\n"
                      "User-Agent: LibreNode/1.0\r\n"
                      "Content-Type: application/x-www-form-urlencoded\r\n"
                      "Content-Length: %d\r\n"
                      "Connection: close\r\n\r\n%s",
                      host, bl, body);
    if (el_tcp_write_all(fd, req, (size_t)rl, 2500) != 0) { close(fd); return -1; }
    char html[16384];
    size_t got = 0;
    while (got + 1 < sizeof(html)) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = {2, 500000};
        if (select(fd + 1, &rfds, NULL, NULL, &tv) <= 0) break;
        ssize_t n = recv(fd, html + got, sizeof(html) - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    html[got] = '\0';
    return el_parse_node_lookup_html(html, callsign, out_node, out_sz);
}

// Parallel pure-UDP RFC 1035 batch A-record resolver (resolves up to 32 proxy DNS hostnames in ~50-250 ms)
static void el_dns_batch_resolve(ElProxyInfo* list, const int* pick, int npick) {
    if (!list || !pick || npick <= 0) return;
    int need = 0;
    for (int k = 0; k < npick; ++k) {
        struct in_addr ina;
        if (inet_pton(AF_INET, list[pick[k]].host, &ina) == 1) {
            list[pick[k]].ip_net = ina.s_addr;
        } else if (list[pick[k]].ip_net == 0) {
            need++;
        }
    }
    if (!need) return;

    // Gather up to 3 DNS servers (default gateway + /etc/resolv.conf + Quad9 9.9.9.9 / Cloudflare 1.1.1.1 fallback)
    char ns_list[3][40];
    int n_ns = 0;
    char gw_ip[32] = "";
    if (asl_get_default_gw(gw_ip, sizeof(gw_ip)) == 0 && gw_ip[0]) {
        snprintf(ns_list[n_ns++], sizeof(ns_list[0]), "%.39s", gw_ip);
    }
    FILE* f = fopen("/etc/resolv.conf", "r");
    if (f) {
        char line[128], ns[40];
        while (n_ns < 2 && fgets(line, sizeof(line), f)) {
            if (sscanf(line, "nameserver %39s", ns) == 1) {
                int dup = 0;
                for (int j = 0; j < n_ns; ++j) if (strcmp(ns_list[j], ns) == 0) dup = 1;
                if (!dup) snprintf(ns_list[n_ns++], sizeof(ns_list[0]), "%.39s", ns);
            }
        }
        fclose(f);
    }
    const char* pub_ns[2] = { "9.9.9.9", "1.1.1.1" };
    for (int p = 0; p < 2 && n_ns < 3; ++p) {
        int dup = 0;
        for (int j = 0; j < n_ns; ++j) if (strcmp(ns_list[j], pub_ns[p]) == 0) dup = 1;
        if (!dup) snprintf(ns_list[n_ns++], sizeof(ns_list[0]), "%s", pub_ns[p]);
    }

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return;
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(s, F_SETFL, fl | O_NONBLOCK);

    for (int k = 0; k < npick; ++k) {
        if (list[pick[k]].ip_net != 0) continue;
        const char* host = list[pick[k]].host;
        uint8_t q[256];
        memset(q, 0, sizeof(q));
        uint16_t tid = (uint16_t)(0x4C00U | (unsigned)(k & 0xFF));
        q[0] = (uint8_t)(tid >> 8); q[1] = (uint8_t)(tid & 0xFF);
        q[2] = 0x01; q[5] = 0x01; // RD=1, QDCOUNT=1
        size_t pos = 12;
        const char* p = host;
        int valid = 1;
        while (*p && pos + 66 < sizeof(q)) {
            const char* dot = strchr(p, '.');
            size_t len = dot ? (size_t)(dot - p) : strlen(p);
            if (len == 0 || len > 63) { valid = 0; break; }
            q[pos++] = (uint8_t)len;
            memcpy(q + pos, p, len);
            pos += len;
            if (!dot) break;
            p = dot + 1;
        }
        if (!valid || pos + 6 > sizeof(q)) continue;
        q[pos++] = 0x00;
        q[pos++] = 0x00; q[pos++] = 0x01; // QTYPE=A
        q[pos++] = 0x00; q[pos++] = 0x01; // QCLASS=IN

        for (int j = 0; j < n_ns; ++j) {
            struct sockaddr_in d;
            memset(&d, 0, sizeof(d));
            d.sin_family = AF_INET;
            d.sin_port = htons(53);
            if (inet_pton(AF_INET, ns_list[j], &d.sin_addr) == 1) {
                (void)sendto(s, q, pos, 0, (const struct sockaddr*)&d, sizeof(d));
            }
        }
    }

    uint64_t t0 = el_mono_ms();
    int resolved = 0;
    while (resolved < need && (el_mono_ms() - t0) < 400ULL) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        struct timeval tv = {0, 40000};
        int sr = select(s + 1, &rfds, NULL, NULL, &tv);
        if (sr <= 0) continue;
        for (int burst = 0; burst < 32; ++burst) {
            uint8_t resp[512];
            ssize_t rn = recv(s, resp, sizeof(resp), 0);
            if (rn < 12) break;
            uint16_t rid = (uint16_t)(((uint16_t)resp[0] << 8) | resp[1]);
            if ((rid & 0xFF00U) != 0x4C00U) continue;
            int k = (int)(rid & 0xFFU);
            if (k < 0 || k >= npick || list[pick[k]].ip_net != 0) continue;
            uint16_t qd = (uint16_t)(((uint16_t)resp[4] << 8) | resp[5]);
            uint16_t an = (uint16_t)(((uint16_t)resp[6] << 8) | resp[7]);
            size_t off = 12;
            for (uint16_t qn = 0; qn < qd && off < (size_t)rn; ++qn) {
                if (asl_dns_skip_name(resp, (size_t)rn, off, &off) != 0 || off + 4 > (size_t)rn) { an = 0; break; }
                off += 4;
            }
            for (uint16_t ai = 0; ai < an && off + 12 <= (size_t)rn; ++ai) {
                if (asl_dns_skip_name(resp, (size_t)rn, off, &off) != 0 || off + 10 > (size_t)rn) break;
                uint16_t rtype = (uint16_t)(((uint16_t)resp[off] << 8) | resp[off + 1]);
                uint16_t rdlen = (uint16_t)(((uint16_t)resp[off + 8] << 8) | resp[off + 9]);
                off += 10;
                if (off + rdlen > (size_t)rn) break;
                if (rtype == 1 && rdlen == 4) {
                    memcpy(&list[pick[k]].ip_net, resp + off, 4);
                    resolved++;
                    break;
                }
                off += rdlen;
            }
        }
    }
    close(s);
}

// Extract operator prefix from proxy name (e.g. "WX5FWD-249" -> "WX5FWD", "PI9NOZ #136" -> "PI9NOZ")
static void el_proxy_operator(const char* name, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!name) return;
    size_t j = 0;
    for (size_t i = 0; name[i] && j + 1 < out_sz; ++i) {
        char c = name[i];
        if (c == ' ' || c == '-' || c == '#' || c == '_') break;
        out[j++] = (char)toupper((unsigned char)c);
    }
    out[j] = '\0';
}

// Parallel non-blocking DNS + TCP RTT + 8-byte nonce interrogation across diverse Ready proxies!
// Picks lowest-ping, least-congested, dedicated (single-user) verified-live proxies in ~1.0-1.4s total.
static void el_probe_and_rank_proxies(ElProxyInfo* list, int cnt, int is_link) {
    if (!list || cnt <= 0) return;
    // Select up to 32 diverse candidates: prefer dedicated single-user Ready proxies (load_max==0)
    // over shared multi-slot proxies (load_max>1), capped at 2 per operator & 2 per /24 subnet to span regions!
    int pick[32];
    int npick = 0;
    char ops[32][16];
    int op_cnt[32];
    int nop = 0;
    uint32_t subnets[32];
    int sub_cnt[32];
    int nsub = 0;
    for (int pass = 0; pass < 3 && npick < 32; ++pass) {
        for (int i = 0; i < cnt && npick < 32; ++i) {
            if (!list[i].ready) continue;
            int is_multi = (list[i].load_max > 1) ? 1 : 0;
            if (pass == 0 && (is_multi || (is_link && !list[i].allows_link))) continue;
            if (pass == 1 && (!is_multi || (is_link && !list[i].allows_link))) continue;
            if (pass == 2 && (!is_link || list[i].allows_link)) continue;
            char op[16];
            el_proxy_operator(list[i].name, op, sizeof(op));
            int dup = 0;
            for (int k = 0; k < nop; ++k) {
                if (op[0] && strcmp(ops[k], op) == 0 && op_cnt[k] >= 2) { dup = 1; break; }
            }
            struct in_addr ina;
            uint32_t s24 = 0;
            if (inet_pton(AF_INET, list[i].host, &ina) == 1) s24 = ina.s_addr & 0x00FFFFFFU;
            for (int k = 0; k < nsub && !dup; ++k) {
                if (s24 != 0 && subnets[k] == s24 && sub_cnt[k] >= 2) { dup = 1; break; }
            }
            if (dup) continue;
            int found_o = 0;
            for (int k = 0; k < nop; ++k) {
                if (op[0] && strcmp(ops[k], op) == 0) { op_cnt[k]++; found_o = 1; break; }
            }
            if (!found_o && op[0] && nop < 32) { snprintf(ops[nop], sizeof(ops[nop]), "%s", op); op_cnt[nop] = 1; nop++; }
            int found_s = 0;
            for (int k = 0; k < nsub; ++k) {
                if (s24 != 0 && subnets[k] == s24) { sub_cnt[k]++; found_s = 1; break; }
            }
            if (!found_s && s24 != 0 && nsub < 32) { subnets[nsub] = s24; sub_cnt[nsub] = 1; nsub++; }
            pick[npick++] = i;
        }
    }
    if (npick == 0) return;

    // Resolve all DNS-hostname proxies in parallel (~50-250 ms) before firing parallel TCP connects!
    el_dns_batch_resolve(list, pick, npick);

    int fds[32];
    int state[32]; // 0=connecting, 1=waiting_nonce, 2=done, -1=failed
    uint64_t t0[32];
    int tcp_rtt[32]; // true network TCP SYN-ACK RTT (excludes proxy's 500ms anti-flood nonce sleep!)
    uint8_t nbuf[32][8];
    int ngot[32];
    uint64_t start_ms = el_mono_ms();

    for (int k = 0; k < npick; ++k) {
        fds[k] = -1;
        state[k] = -1;
        ngot[k] = 0;
        tcp_rtt[k] = -1;
        t0[k] = start_ms;
        if (list[pick[k]].ip_net == 0) continue;
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family      = AF_INET;
        dst.sin_addr.s_addr = list[pick[k]].ip_net;
        dst.sin_port        = htons(list[pick[k]].port);
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) continue;
        int fl = fcntl(fd, F_GETFL, 0);
        if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int rc = connect(fd, (const struct sockaddr*)&dst, sizeof(dst));
        if (rc == 0) {
            fds[k] = fd; state[k] = 1; t0[k] = el_mono_ms(); tcp_rtt[k] = 1;
        } else if (errno == EINPROGRESS) {
            fds[k] = fd; state[k] = 0; t0[k] = el_mono_ms();
        } else {
            close(fd);
        }
    }

    // Pump all sockets in parallel (<= 1400 ms max, early exit once >=6 verified & >=2 fast <120ms!)
    int verified_cnt = 0;
    int fast_cnt = 0;
    while (el_mono_ms() - start_ms < 1400ULL) {
        if ((el_mono_ms() - start_ms) >= 700ULL && verified_cnt >= 6 && fast_cnt >= 2) break;
        fd_set rfds, wfds;
        FD_ZERO(&rfds);
        FD_ZERO(&wfds);
        int maxfd = -1, active = 0;
        for (int k = 0; k < npick; ++k) {
            if (fds[k] < 0) continue;
            active++;
            if (state[k] == 0) FD_SET(fds[k], &wfds);
            else if (state[k] == 1) FD_SET(fds[k], &rfds);
            if (fds[k] > maxfd) maxfd = fds[k];
        }
        if (!active) break;
        struct timeval tv = {0, 50000};
        int sr = select(maxfd + 1, &rfds, &wfds, NULL, &tv);
        if (sr <= 0) continue;
        uint64_t now_ms = el_mono_ms();
        for (int k = 0; k < npick; ++k) {
            if (fds[k] < 0) continue;
            if (state[k] == 0 && FD_ISSET(fds[k], &wfds)) {
                int err = 0; socklen_t elen = sizeof(err);
                if (getsockopt(fds[k], SOL_SOCKET, SO_ERROR, &err, &elen) == 0 && err == 0) {
                    int r = (int)(now_ms - t0[k]);
                    tcp_rtt[k] = (r < 1) ? 1 : r;
                    state[k] = 1;
                } else {
                    close(fds[k]); fds[k] = -1; state[k] = -1;
                }
            } else if (state[k] == 1 && FD_ISSET(fds[k], &rfds)) {
                ssize_t n = recv(fds[k], nbuf[k] + ngot[k], (size_t)(8 - ngot[k]), 0);
                if (n <= 0) {
                    close(fds[k]); fds[k] = -1; state[k] = -1;
                } else {
                    ngot[k] += (int)n;
                    if (ngot[k] >= 8) {
                        int ok_ascii = 1;
                        for (int b = 0; b < 8; ++b) {
                            if (nbuf[k][b] < 0x20 || nbuf[k][b] > 0x7E) ok_ascii = 0;
                        }
                        if (ok_ascii) {
                            int rtt = (tcp_rtt[k] > 0) ? tcp_rtt[k] : (int)(now_ms - t0[k]);
                            if (rtt < 1) rtt = 1;
                            list[pick[k]].rtt_ms = rtt;
                            verified_cnt++;
                            if (rtt < 120) fast_cnt++;
                        }
                        close(fds[k]); fds[k] = -1; state[k] = 2;
                    }
                }
            }
        }
    }
    time_t now_p = time(NULL);
    for (int k = 0; k < npick; ++k) {
        if (fds[k] >= 0) close(fds[k]);
        // Only mark explicitly failed/closed proxies as Unreachable (not ones still waiting on early exit)
        if (list[pick[k]].rtt_ms < 0 && state[k] == -1) {
            list[pick[k]].bad_until = now_p + 600;
            snprintf(list[pick[k]].fail_reason, sizeof(list[pick[k]].fail_reason),
                     list[pick[k]].ip_net == 0 ? "DNS failed" : "Unreachable");
        }
    }

    // Compute composite score: lowest ping + dedicated proxy preference + least congestion
    for (int i = 0; i < cnt; ++i) {
        int base = (list[i].rtt_ms >= 0) ? list[i].rtt_ms : (list[i].bad_until > now_p ? 9000 : 5000);
        int pen  = list[i].load_pct * 2;
        if (list[i].load_max > 1) pen += 500; // Prefer dedicated 1:1 proxies over shared-IP multi-slot proxies
        if (is_link && !list[i].allows_link) pen += 2000;
        if (list[i].unrestricted) pen -= 10;
        list[i].score = base + pen;
    }
    // Insertion sort by score ascending (fast for <=256 items)
    for (int i = 1; i < cnt; ++i) {
        ElProxyInfo key = list[i];
        int j = i - 1;
        while (j >= 0 && list[j].score > key.score) {
            list[j + 1] = list[j];
            j--;
        }
        list[j + 1] = key;
    }
}

// Mark a proxy as temporarily inaccessible/failed so Auto Public Proxy rotates cleanly past it
static void el_mark_proxy_bad(EchoLinkClient* el, const char* host, uint16_t port, const char* reason, int cooldown_sec) {
    if (!el || !host || !host[0]) return;
    time_t until = time(NULL) + (cooldown_sec > 0 ? cooldown_sec : 600);
    pthread_mutex_lock(&el->lock);
    for (int i = 0; i < el->proxy_cnt; ++i) {
        if (strcmp(el->proxies[i].host, host) == 0 && (port == 0 || el->proxies[i].port == port)) {
            el->proxies[i].bad_until = until;
            el->proxies[i].score = 9500;
            snprintf(el->proxies[i].fail_reason, sizeof(el->proxies[i].fail_reason), "%.31s", reason ? reason : "Failed");
        }
    }
    pthread_mutex_unlock(&el->lock);
}

static int el_fetch_public_proxies(EchoLinkClient* el, int is_link) {
    uint64_t t_fetch0 = el_mono_ms();
    const char* host = el->proxy_list_host[0] ? el->proxy_list_host : "www.echolink.org";
    uint16_t port = el->proxy_list_port ? el->proxy_list_port : 80;
    struct sockaddr_in dst;
    if (el_resolve_ipv4(host, port, &dst) != 0) return -1;
    int fd = el_tcp_connect_timeout(&dst, 4000);
    if (fd < 0) return -1;
    char req[256];
    int rl = snprintf(req, sizeof(req),
                      "GET /proxylist.jsp HTTP/1.0\r\n"
                      "Host: %s\r\n"
                      "User-Agent: LibreNode/1.0\r\n"
                      "Connection: close\r\n\r\n", host);
    if (el_tcp_write_all(fd, req, (size_t)rl, 3000) != 0) { close(fd); return -1; }

    size_t cap = 512 * 1024;
    char* html = (char*)malloc(cap);
    if (!html) { close(fd); return -1; }
    size_t got = 0;
    while (got + 1 < cap) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = {4, 0};
        int sr = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (sr <= 0) break;
        ssize_t n = recv(fd, html + got, cap - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    html[got] = '\0';

    ElProxyInfo* tmp = (ElProxyInfo*)calloc(EL_MAX_PROXIES, sizeof(ElProxyInfo));
    if (!tmp) { free(html); return -1; }
    int n = el_parse_proxylist_html(html, tmp, EL_MAX_PROXIES);
    free(html);
    if (n > 0) {
        el_probe_and_rank_proxies(tmp, n, is_link);
        int nver = 0;
        for (int i = 0; i < n; ++i) if (tmp[i].rtt_ms > 0) nver++;
        pthread_mutex_lock(&el->lock);
        memcpy(el->proxies, tmp, (size_t)n * sizeof(ElProxyInfo));
        el->proxy_cnt = n;
        el->proxy_list_ts = time(NULL);
        pthread_mutex_unlock(&el->lock);
        fprintf(stderr, "echolink: probed %d Ready public proxies (%d verified in %ums; best: %s %s:%u rtt=%dms load=%d%%)\n",
                n, nver, (unsigned)(el_mono_ms() - t_fetch0),
                tmp[0].name, tmp[0].host, (unsigned)tmp[0].port, tmp[0].rtt_ms, tmp[0].load_pct);
    }
    free(tmp);
    return n;
}

// Close Proxy TCP socket safely
static void el_proxy_close(EchoLinkClient* el) {
    pthread_mutex_lock(&el->tx_lock);
    if (el->proxy_fd >= 0) {
        close(el->proxy_fd);
        el->proxy_fd = -1;
    }
    pthread_mutex_unlock(&el->tx_lock);
    pthread_mutex_lock(&el->lock);
    el->proxy_connected = 0;
    el->active_proxy_rtt_ms = -1;
    el->active_proxy_ip_net = 0;
    el->active_proxy_name[0] = '\0';
    el->active_proxy_addr[0] = '\0';
    pthread_mutex_unlock(&el->lock);
}

// Connect + authenticate to a single EchoLink Proxy (TCP:8100)
// Returns 0 on success, -1 on connect/timeout, -2 on BAD_PASSWORD, -3 on ACCESS_DENIED
static int el_proxy_connect_one(EchoLinkClient* el, const char* host, uint16_t port,
                                const char* name, const char* callsign, const char* password) {
    el_proxy_close(el);
    struct sockaddr_in dst;
    if (el_resolve_ipv4(host, port, &dst) != 0) return -1;
    uint64_t t_conn0 = el_mono_ms();
    int fd = el_tcp_connect_timeout(&dst, 2500);
    if (fd < 0) return -1;
    int conn_rtt = (int)(el_mono_ms() - t_conn0);
    if (conn_rtt < 1) conn_rtt = 1;

    // 1. Receive 8-byte ASCII nonce challenge from proxy server
    uint8_t nonce[8];
    if (el_tcp_read_exact(fd, nonce, 8, 2500) != 8) {
        close(fd);
        return -1;
    }

    // 2. Compute raw 16-byte MD5(UPPERCASE(password) + 8-byte nonce)
    char pw_up[80], cs_up[24];
    el_str_upper((password && password[0]) ? password : "PUBLIC", pw_up, sizeof(pw_up));
    el_str_upper(callsign, cs_up, sizeof(cs_up));
    size_t pw_len = strlen(pw_up);
    uint8_t md_in[96];
    memcpy(md_in, pw_up, pw_len);
    memcpy(md_in + pw_len, nonce, 8);
    uint8_t dig[16];
    asl_md5_raw(md_in, pw_len + 8, dig);

    // 3. Send "<CALLSIGN>\n" + raw 16-byte MD5 digest
    uint8_t auth_msg[64];
    size_t cs_len = strlen(cs_up);
    memcpy(auth_msg, cs_up, cs_len);
    auth_msg[cs_len] = '\n';
    memcpy(auth_msg + cs_len + 1, dig, 16);
    if (el_tcp_write_all(fd, auth_msg, cs_len + 1 + 16, 3000) != 0) {
        close(fd);
        return -1;
    }

    // 4. Briefly check (200 ms) if proxy immediately sends SYSTEM BAD_PASSWORD / ACCESS_DENIED
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = {0, 200000};
    if (select(fd + 1, &rfds, NULL, NULL, &tv) > 0) {
        uint8_t hdr[9];
        ssize_t hn = el_tcp_read_exact(fd, hdr, 9, 500);
        if (hn <= 0) {
            close(fd);
            return -1;
        }
        uint32_t mlen = (uint32_t)hdr[5] | ((uint32_t)hdr[6] << 8) |
                        ((uint32_t)hdr[7] << 16) | ((uint32_t)hdr[8] << 24);
        uint8_t pay[64] = {0};
        if (mlen > 0 && mlen <= sizeof(pay)) {
            (void)el_tcp_read_exact(fd, pay, mlen, 500);
        }
        if (hdr[0] == ELP_SYSTEM) {
            close(fd);
            if (pay[0] == ELP_SYS_BAD_PASSWORD) return -2;
            return -3;
        }
    }

    pthread_mutex_lock(&el->tx_lock);
    el->proxy_fd = fd;
    pthread_mutex_unlock(&el->tx_lock);
    pthread_mutex_lock(&el->lock);
    el->proxy_connected = 1;
    el->active_proxy_rtt_ms = conn_rtt;
    el->active_proxy_ip_net = dst.sin_addr.s_addr;
    snprintf(el->active_proxy_name, sizeof(el->active_proxy_name), "%.47s", (name && name[0]) ? name : host);
    snprintf(el->active_proxy_addr, sizeof(el->active_proxy_addr), "%.63s:%u", host, (unsigned)port);
    pthread_mutex_unlock(&el->lock);
    fprintf(stderr, "echolink: connected to proxy %s (%s:%u, rtt=%dms)\n", el->active_proxy_name, host, (unsigned)port, conn_rtt);
    return 0;
}

// Drain a single framed message from proxy_fd; routes UDP directly to rx_q and returns
// TCP/SYSTEM messages to caller. Returns >0 (msg type), 0 (timeout), or -1 (closed/error).
static int el_proxy_read_one(EchoLinkClient* el, int timeout_ms,
                             uint8_t* out_buf, size_t out_cap, uint32_t* out_len, int* out_sys_code) {
    if (out_len) *out_len = 0;
    if (out_sys_code) *out_sys_code = 0;
    int fd = el->proxy_fd;
    if (fd < 0) return -1;

    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(fd, &rfds);
    struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
    int sr = select(fd + 1, &rfds, NULL, NULL, &tv);
    if (sr == 0) return 0;
    if (sr < 0) return (errno == EINTR) ? 0 : -1;

    uint8_t hdr[9];
    ssize_t hn = el_tcp_read_exact(fd, hdr, 9, 2500);
    if (hn != 9) return -1;

    uint8_t  mtype = hdr[0];
    uint32_t ip_net = 0;
    memcpy(&ip_net, hdr + 1, 4);
    uint32_t mlen = (uint32_t)hdr[5] | ((uint32_t)hdr[6] << 8) |
                    ((uint32_t)hdr[7] << 16) | ((uint32_t)hdr[8] << 24);
    if (mlen > 262144U) return -1;

    uint8_t* tmp = NULL;
    uint8_t  stk[1024];
    uint8_t* pay = stk;
    if (mlen > sizeof(stk)) {
        tmp = (uint8_t*)malloc(mlen);
        if (!tmp) return -1;
        pay = tmp;
    }
    if (mlen > 0) {
        if (el_tcp_read_exact(fd, pay, mlen, 4000) != (ssize_t)mlen) {
            free(tmp);
            return -1;
        }
    }

    if (mtype == ELP_UDP_DATA || mtype == ELP_UDP_CONTROL) {
        el_push_rx_udp(el, (mtype == ELP_UDP_CONTROL) ? 1 : 0, ip_net, pay, mlen);
    } else if (mtype == ELP_SYSTEM) {
        if (out_sys_code && mlen >= 1) *out_sys_code = pay[0];
    } else if (out_buf && out_cap > 0 && mlen > 0) {
        uint32_t cp = (mlen < (uint32_t)out_cap) ? mlen : (uint32_t)out_cap;
        memcpy(out_buf, pay, cp);
        if (out_len) *out_len = cp;
    }
    free(tmp);
    return (int)mtype;
}

// Perform a single EchoLink Directory TCP:5200 request (either direct OR tunneled via Proxy)
// Returns response bytes read (>=0) or -1 on error, -2 on proxy BAD_PASSWORD, -3 on ACCESS_DENIED.
static ssize_t el_dir_transaction(EchoLinkClient* el, uint32_t dir_ip_net, uint16_t dir_port,
                                  const char* req_data, size_t req_len,
                                  char* resp_buf, size_t resp_cap, int wait_eof) {
    if (!resp_buf || resp_cap < 4) return -1;
    resp_buf[0] = '\0';
    size_t got = 0;

    if (el->proxy_connected && el->proxy_fd >= 0) {
        // 1. ELP_TCP_OPEN(dir_ip)
        if (el_proxy_send_block(el, ELP_TCP_OPEN, dir_ip_net, NULL, 0) != 0) return -1;
        // 2. Wait for ELP_TCP_STATUS (while still forwarding any live UDP audio!)
        time_t deadline = time(NULL) + 6;
        int opened = 0;
        while (time(NULL) <= deadline && !el->stop) {
            uint8_t sbuf[16];
            uint32_t slen = 0;
            int sc = 0;
            int mt = el_proxy_read_one(el, 500, sbuf, sizeof(sbuf), &slen, &sc);
            if (mt < 0) return -1;
            if (mt == 0) continue;
            if (mt == ELP_SYSTEM) return (sc == ELP_SYS_BAD_PASSWORD) ? -2 : -3;
            if (mt == ELP_TCP_STATUS) {
                if (slen >= 4 && sbuf[0] == 0 && sbuf[1] == 0 && sbuf[2] == 0 && sbuf[3] == 0) {
                    opened = 1;
                    break;
                }
                return -1;
            }
            if (mt == ELP_TCP_CLOSE) return -1;
        }
        if (!opened) return -1;

        // 3. Send directory command via ELP_TCP_DATA
        if (el_proxy_send_block(el, ELP_TCP_DATA, 0, req_data, (uint32_t)req_len) != 0) return -1;

        // 4. Collect ELP_TCP_DATA until proxy sends ELP_TCP_CLOSE (so no stale CLOSE leaks into next TCP_OPEN!)
        deadline = time(NULL) + (wait_eof ? 18 : 6);
        int peer_closed = 0;
        int got_done = 0;
        while (time(NULL) <= deadline && !el->stop) {
            uint32_t chunk_len = 0;
            int sc = 0;
            size_t avail = (resp_cap - 1 > got) ? (resp_cap - 1 - got) : 0;
            int mt = el_proxy_read_one(el, got_done ? 1200 : 500, (uint8_t*)(resp_buf + got), avail, &chunk_len, &sc);
            if (mt < 0) return -1;
            if (mt == 0) {
                if (got_done) break;
                continue;
            }
            if (mt == ELP_SYSTEM) return (sc == ELP_SYS_BAD_PASSWORD) ? -2 : -3;
            if (mt == ELP_TCP_DATA) {
                got += chunk_len;
                resp_buf[got] = '\0';
                if (!wait_eof && got >= 2) got_done = 1;
                if (wait_eof && got >= 4 && strstr(resp_buf + (got > 16 ? got - 16 : 0), "+++") != NULL) got_done = 1;
            } else if (mt == ELP_TCP_CLOSE) {
                peer_closed = 1;
                break;
            }
        }
        if (!peer_closed) {
            (void)el_proxy_send_block(el, ELP_TCP_CLOSE, 0, NULL, 0);
            // Per EchoLink Proxy spec, drain proxy's TCP_CLOSE ack so it doesn't abort next TCP_OPEN
            uint8_t tmp_d[32];
            uint32_t tmp_l = 0;
            int tmp_s = 0;
            for (int k = 0; k < 4; ++k) {
                int mt = el_proxy_read_one(el, 350, tmp_d, sizeof(tmp_d), &tmp_l, &tmp_s);
                if (mt <= 0 || mt == ELP_TCP_CLOSE || mt == ELP_SYSTEM) break;
            }
        }
        return (ssize_t)got;
    }

    // Direct TCP:5200 connection
    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = dir_ip_net;
    dst.sin_port = htons(dir_port);
    int fd = el_tcp_connect_timeout(&dst, 4500);
    if (fd < 0) return -1;
    if (el_tcp_write_all(fd, req_data, req_len, 3500) != 0) { close(fd); return -1; }

    time_t deadline = time(NULL) + (wait_eof ? 15 : 6);
    while (got + 1 < resp_cap && time(NULL) <= deadline && !el->stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv = {0, 500000};
        int sr = select(fd + 1, &rfds, NULL, NULL, &tv);
        if (sr < 0) { if (errno == EINTR) continue; break; }
        if (sr == 0) continue;
        ssize_t n = recv(fd, resp_buf + got, resp_cap - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n;
        resp_buf[got] = '\0';
        if (!wait_eof && got >= 2) break;
        if (wait_eof && got >= 4 && strstr(resp_buf + (got > 16 ? got - 16 : 0), "+++") != NULL) break;
    }
    close(fd);
    return (ssize_t)got;
}

// Parse EchoLink station list ("@@@\n<count>\n(<call>\n<data>\n<id>\n<ip>\n)*+++")
// Auto-discovers own node number matching my_callsign!
static int el_parse_station_list(const char* raw, const char* my_callsign,
                                 ElStation* out, int max_out,
                                 char* out_my_node, size_t my_node_sz,
                                 char* out_srv_msg, size_t msg_sz) {
    if (out_my_node && my_node_sz > 0) out_my_node[0] = '\0';
    if (out_srv_msg && msg_sz > 0) out_srv_msg[0] = '\0';
    if (!raw || strncmp(raw, "@@@\n", 4) != 0) return -1;

    const char* p = raw + 4;
    const char* nl = strchr(p, '\n');
    if (!nl) return -1;
    p = nl + 1; // skip total count line

    int cnt = 0;
    size_t msg_pos = 0;
    while (*p && strncmp(p, "+++", 3) != 0) {
        char lines[4][96];
        int ok = 1;
        for (int k = 0; k < 4; ++k) {
            const char* e = strchr(p, '\n');
            if (!e) { ok = 0; break; }
            size_t l = (size_t)(e - p);
            if (l > 0 && p[l - 1] == '\r') l--;
            if (l >= sizeof(lines[k])) l = sizeof(lines[k]) - 1;
            memcpy(lines[k], p, l);
            lines[k][l] = '\0';
            p = e + 1;
        }
        if (!ok) break;
        if (strcmp(lines[0], ".") == 0) continue;
        if (strcmp(lines[0], " ") == 0) {
            // Directory server message / banner / error line (collapse EchoLink's 60-col space padding!)
            if (out_srv_msg && msg_pos + 2 < msg_sz && lines[1][0]) {
                char clean[96];
                size_t co = 0;
                int prev_sp = 1;
                for (size_t k = 0; lines[1][k] && co + 1 < sizeof(clean); ++k) {
                    char ch = lines[1][k];
                    if (ch == ' ' || ch == '\t') {
                        if (!prev_sp) clean[co++] = ' ';
                        prev_sp = 1;
                    } else {
                        clean[co++] = ch;
                        prev_sp = 0;
                    }
                }
                while (co > 0 && clean[co - 1] == ' ') co--;
                clean[co] = '\0';
                if (clean[0]) {
                    int w = snprintf(out_srv_msg + msg_pos, msg_sz - msg_pos, "%s%s",
                                     msg_pos ? " " : "", clean);
                    if (w > 0) msg_pos += (size_t)w;
                }
            }
            continue;
        }
        uint32_t nid = (uint32_t)strtoul(lines[2], NULL, 10);
        struct in_addr ina;
        if (inet_pton(AF_INET, lines[3], &ina) != 1) continue;

        if (my_callsign && my_callsign[0] && nid > 0 && strcasecmp(lines[0], my_callsign) == 0) {
            if (out_my_node && my_node_sz > 0) {
                snprintf(out_my_node, my_node_sz, "%u", (unsigned)nid);
            }
        }
        if (out && cnt < max_out) {
            snprintf(out[cnt].callsign, sizeof(out[cnt].callsign), "%.23s", lines[0]);
            snprintf(out[cnt].location, sizeof(out[cnt].location), "%.39s", lines[1]);
            out[cnt].node_id = nid;
            out[cnt].ip_net  = ina.s_addr;
            cnt++;
        }
    }
    return cnt;
}

// Perform full EchoLink Directory logon + station list sync + auto node-# discovery
static int el_sync_directory(EchoLinkClient* el) {
    char cs_up[24], pw[128], srv[96], loc[64], mode[24];
    pthread_mutex_lock(&el->lock);
    el_str_upper(el->callsign, cs_up, sizeof(cs_up));
    snprintf(pw, sizeof(pw), "%s", el->password);
    snprintf(srv, sizeof(srv), "%s", el->server[0] ? el->server : "servers.echolink.org");
    snprintf(loc, sizeof(loc), "%.27s", el->location[0] ? el->location : "LibreNode Hotspot");
    snprintf(mode, sizeof(mode), "%s", el->mode);
    uint16_t dport = el->dir_port_override ? el->dir_port_override : 5200;
    pthread_mutex_unlock(&el->lock);

    // Build list of directory hosts to try (configured server first, then official fallbacks)
    const char* hosts[6];
    int nhosts = 0;
    hosts[nhosts++] = srv;
    if (el->dir_port_override == 0) {
        const char* fb[] = { "servers.echolink.org", "naeast.echolink.org", "nawest.echolink.org", "nasouth.echolink.org", "eu.echolink.org" };
        for (int i = 0; i < 5 && nhosts < 6; ++i) {
            if (strcasecmp(fb[i], srv) != 0) hosts[nhosts++] = fb[i];
        }
    }

    struct sockaddr_in dir_sin;
    int resolved = 0;
    const char* used_host = srv;
    for (int i = 0; i < nhosts; ++i) {
        if (el_resolve_ipv4(hosts[i], dport, &dir_sin) == 0) {
            resolved = 1;
            used_host = hosts[i];
            break;
        }
    }
    if (!resolved) {
        pthread_mutex_lock(&el->lock);
        el->registered = 0;
        snprintf(el->reg_status, sizeof(el->reg_status), "DNS lookup failed for %.56s", srv);
        pthread_mutex_unlock(&el->lock);
        return -1;
    }

    // 1. ONLINE logon: "l<CALL>\xAC\xAC<PASS>\rONLINE3.38(HH:MM)\r<LOC>\r"
    time_t now = time(NULL);
    struct tm tmv;
    char hhmm[8] = "00:00";
    if (localtime_r(&now, &tmv)) strftime(hhmm, sizeof(hhmm), "%H:%M", &tmv);
    char logon_cmd[256];
    int llen = snprintf(logon_cmd, sizeof(logon_cmd),
                        "l%s\xAC\xAC%s\rONLINE3.38(%s)\r%s\r",
                        cs_up, pw, hhmm, loc);
    char ok_resp[256];
    ssize_t rn = el_dir_transaction(el, dir_sin.sin_addr.s_addr, dport,
                                    logon_cmd, (size_t)llen, ok_resp, sizeof(ok_resp), 0);
    if (rn == -2 || rn == -3) return (int)rn;
    if (rn < 2 || strncmp(ok_resp, "OK", 2) != 0) {
        pthread_mutex_lock(&el->lock);
        el->registered = 0;
        if (rn > 0) {
            el_trim_str(ok_resp);
            snprintf(el->reg_status, sizeof(el->reg_status), "Directory rejected: %.80s", ok_resp);
        } else {
            snprintf(el->reg_status, sizeof(el->reg_status), "Directory timeout (%.48s:%u)", used_host, (unsigned)dport);
        }
        pthread_mutex_unlock(&el->lock);
        return -1;
    }

    // 2. Fetch live station list ("s") to verify login, build lookup table & auto-discover our own Node #!
    if (el->dir_port_override == 0) usleep(300000); // give EchoLink directory cluster time to commit ONLINE logon
    size_t list_cap = 768 * 1024;
    char* list_buf = (char*)malloc(list_cap);
    if (!list_buf) return -1;
    ElStation* stns = (ElStation*)calloc(EL_MAX_STATIONS, sizeof(ElStation));
    if (!stns) { free(list_buf); return -1; }

    char my_node[24] = "", srv_msg[160] = "", occupant_cs[24] = "";
    int scnt = -1;
    ssize_t ln = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0) usleep(700000);
        ln = el_dir_transaction(el, dir_sin.sin_addr.s_addr, dport,
                                "s", 1, list_buf, list_cap, 1);
        if (ln <= 0) break;
        my_node[0] = '\0'; srv_msg[0] = '\0'; occupant_cs[0] = '\0';
        scnt = el_parse_station_list(list_buf, cs_up, stns, EL_MAX_STATIONS,
                                     my_node, sizeof(my_node), srv_msg, sizeof(srv_msg));
        if (scnt > 0 && my_node[0]) break; // confirmed our callsign is live in the directory!
        if (srv_msg[0] && (strcasestr(srv_msg, "INCORRECT PASSWORD") ||
                           strcasestr(srv_msg, "NOT VALIDATED") ||
                           strcasestr(srv_msg, "ACCESS DENIED") ||
                           strcasestr(srv_msg, "INVALID CALLSIGN") ||
                           strcasestr(srv_msg, "BLOCKED"))) {
            break;
        }
        // If stations came back without our callsign, check if another callsign holds our proxy IP
        if (scnt > 0 && !my_node[0] && el->proxy_connected && el->active_proxy_ip_net != 0) {
            for (int si = 0; si < scnt; ++si) {
                if (stns[si].ip_net == el->active_proxy_ip_net && strcasecmp(stns[si].callsign, cs_up) != 0) {
                    snprintf(occupant_cs, sizeof(occupant_cs), "%.23s", stns[si].callsign);
                    break;
                }
            }
            if (occupant_cs[0]) break;
        }
        fprintf(stderr, "echolink: station list attempt %d returned %d stns (self=%s, %zd B, msg='%.80s')\n",
                attempt + 1, scnt, my_node[0] ? my_node : "missing", ln, srv_msg);
    }
    free(list_buf);

    if (ln <= 0) {
        free(stns);
        pthread_mutex_lock(&el->lock);
        el->registered = 0;
        snprintf(el->reg_status, sizeof(el->reg_status), "Station list fetch failed (%.48s)", used_host);
        pthread_mutex_unlock(&el->lock);
        return (ln == -2 || ln == -3) ? (int)ln : -1;
    }

    if (scnt < 0) {
        free(stns);
        pthread_mutex_lock(&el->lock);
        el->registered = 0;
        snprintf(el->reg_status, sizeof(el->reg_status), "Invalid EchoLink directory response");
        pthread_mutex_unlock(&el->lock);
        return -1;
    }

    // Check for EchoLink authentication / validation errors reported inside the directory banner
    int auth_err = 0;
    if (srv_msg[0] && (strcasestr(srv_msg, "INCORRECT PASSWORD") ||
                       strcasestr(srv_msg, "NOT VALIDATED") ||
                       strcasestr(srv_msg, "ACCESS DENIED") ||
                       strcasestr(srv_msg, "INVALID CALLSIGN") ||
                       strcasestr(srv_msg, "BLOCKED"))) {
        auth_err = 1;
    }

    if (!auth_err && scnt == 0) {
        free(stns);
        int not_logged = (srv_msg[0] && strcasestr(srv_msg, "NOT LOGGED IN") != NULL);
        pthread_mutex_lock(&el->lock);
        el->registered = 0;
        if (srv_msg[0]) {
            snprintf(el->server_msg, sizeof(el->server_msg), "%.159s", srv_msg);
            snprintf(el->reg_status, sizeof(el->reg_status), "%.112s", srv_msg);
        } else {
            snprintf(el->reg_status, sizeof(el->reg_status), "Directory returned 0 stations — rotating proxy...");
        }
        pthread_mutex_unlock(&el->lock);
        return not_logged ? -4 : -1;
    }

    // Guard against false "Online" when a previous/other callsign is still logged in at the same proxy IP!
    if (!auth_err && scnt > 0 && !my_node[0] && el->dir_port_override == 0) {
        free(stns);
        pthread_mutex_lock(&el->lock);
        el->registered = 0;
        if (occupant_cs[0]) {
            snprintf(el->reg_status, sizeof(el->reg_status),
                     "%.20s not in dir (proxy IP held by %.20s) — rotating...", cs_up, occupant_cs);
            fprintf(stderr, "echolink: %s not in directory (%d stns; proxy IP currently held by %s)\n",
                    cs_up, scnt, occupant_cs);
            pthread_mutex_unlock(&el->lock);
            return -5;
        }
        snprintf(el->reg_status, sizeof(el->reg_status),
                 "%.20s not accepted in directory — check password/validation", cs_up);
        fprintf(stderr, "echolink: %s not found in directory (%d stns) — login not accepted\n", cs_up, scnt);
        pthread_mutex_unlock(&el->lock);
        return -4;
    }

    // If newly logged-in callsign node # wasn't in snapshot (e.g. loopback test override), look up via node_lookup.jsp
    if (!auth_err && !my_node[0]) {
        (void)el_lookup_own_node_http(el, cs_up, my_node, sizeof(my_node));
    }

    pthread_mutex_lock(&el->lock);
    if (auth_err) {
        free(stns);
        el->registered = 0;
        snprintf(el->server_msg, sizeof(el->server_msg), "%.159s", srv_msg);
        snprintf(el->reg_status, sizeof(el->reg_status), "%.120s", srv_msg);
    } else {
        free(el->stations);
        el->stations    = stns;
        el->station_cnt = scnt;
        el->station_cap = EL_MAX_STATIONS;
        el->dir_count   = scnt;
        el->last_dir_ts = time(NULL);
        el->registered  = 1;
        el->last_dir_ip_net = dir_sin.sin_addr.s_addr;
        snprintf(el->logged_cs,  sizeof(el->logged_cs),  "%s", cs_up);
        snprintf(el->logged_pw,  sizeof(el->logged_pw),  "%s", pw);
        snprintf(el->logged_loc, sizeof(el->logged_loc), "%s", loc);
        snprintf(el->server_msg, sizeof(el->server_msg), "%.159s", srv_msg);
        if (my_node[0]) snprintf(el->discovered_node, sizeof(el->discovered_node), "%s", my_node);
        char via[64];
        if (el->proxy_connected) {
            if (el->active_proxy_rtt_ms > 0) snprintf(via, sizeof(via), "Proxy %.28s (%dms)", el->active_proxy_name, el->active_proxy_rtt_ms);
            else snprintf(via, sizeof(via), "Proxy %.36s", el->active_proxy_addr);
        } else {
            snprintf(via, sizeof(via), "Direct");
        }
        if (el->discovered_node[0]) {
            snprintf(el->reg_status, sizeof(el->reg_status), "Online %.20s (#%.12s) · %d stns · %.44s",
                     cs_up, el->discovered_node, scnt, via);
        } else {
            snprintf(el->reg_status, sizeof(el->reg_status), "Online %.20s · %d stns · %.52s",
                     cs_up, scnt, via);
        }
    }
    pthread_mutex_unlock(&el->lock);
    fprintf(stderr, "echolink: directory sync -> %s\n", el->reg_status);
    return auth_err ? -4 : 0;
}

// Cleanly send OFF-V3.40 logout to EchoLink directory before switching callsigns or disconnecting proxy
static void el_send_offline(EchoLinkClient* el) {
    if (!el) return;
    char lcs[24] = "", lpw[128] = "", lloc[64] = "";
    uint32_t dip = 0;
    uint16_t dport = 5200;
    pthread_mutex_lock(&el->lock);
    if (el->registered && el->logged_cs[0] && el->last_dir_ip_net != 0) {
        snprintf(lcs, sizeof(lcs), "%s", el->logged_cs);
        snprintf(lpw, sizeof(lpw), "%s", el->logged_pw);
        snprintf(lloc, sizeof(lloc), "%s", el->logged_loc[0] ? el->logged_loc : "LibreNode");
        dip = el->last_dir_ip_net;
        dport = el->dir_port_override ? el->dir_port_override : 5200;
    }
    el->logged_cs[0] = '\0';
    el->registered = 0;
    pthread_mutex_unlock(&el->lock);
    if (!lcs[0] || !dip) return;
    char cmd[256], resp[64];
    int n = snprintf(cmd, sizeof(cmd), "l%s\xAC\xAC%s\rOFF-V3.40\r%s\r", lcs, lpw, lloc);
    if (n > 0) {
        (void)el_dir_transaction(el, dip, dport, cmd, (size_t)n, resp, sizeof(resp), 0);
        fprintf(stderr, "echolink: sent OFFLINE (OFF-V3.40) for %s\n", lcs);
    }
}

// Look up an EchoLink station by numeric Node # OR Callsign (e.g. "9999" or "*ECHOTEST*")
static int el_lookup_station(EchoLinkClient* el, const char* query, ElStation* out) {
    if (!el || !query || !query[0] || !out) return -1;
    int all_digits = 1;
    for (const char* q = query; *q; ++q) {
        if (!isdigit((unsigned char)*q)) { all_digits = 0; break; }
    }
    uint32_t qid = all_digits ? (uint32_t)strtoul(query, NULL, 10) : 0U;

    pthread_mutex_lock(&el->lock);
    int found = -1;
    for (int i = 0; i < el->station_cnt; ++i) {
        if ((all_digits && qid > 0 && el->stations[i].node_id == qid) ||
            strcasecmp(el->stations[i].callsign, query) == 0) {
            *out = el->stations[i];
            found = 0;
            break;
        }
    }
    pthread_mutex_unlock(&el->lock);
    return found;
}

// Background EchoLink worker thread: manages Proxy connection, Directory sync & Proxy UDP demux
static void* el_worker_thread(void* arg) {
    EchoLinkClient* el = (EchoLinkClient*)arg;
    time_t last_sync = 0;
    time_t last_retry = 0;
    time_t last_man_err_log = 0;
    int    consec_auth_fails = 0;
    char   cur_px_host[64] = "";
    uint16_t cur_px_port = 0;

    while (!el->stop) {
        int en = 0, sim = 0, reconf = 0, want_scan = 0;
        char mode[24], cs[24], pw[128], phost[96], ppw[64];
        int pport = 8100;

        pthread_mutex_lock(&el->lock);
        en        = el->enabled;
        sim       = el->sim_mode;
        reconf    = el->reconfig_req;
        want_scan = el->scan_proxies_req;
        el->reconfig_req = 0;
        el->scan_proxies_req = 0;
        snprintf(mode, sizeof(mode), "%s", el->mode[0] ? el->mode : "proxy_auto");
        snprintf(cs, sizeof(cs), "%s", el->callsign);
        snprintf(pw, sizeof(pw), "%s", el->password);
        snprintf(phost, sizeof(phost), "%s", el->proxy_host);
        pport = el->proxy_port > 0 ? el->proxy_port : 8100;
        snprintf(ppw, sizeof(ppw), "%s", el->proxy_password);
        pthread_mutex_unlock(&el->lock);

        if (want_scan && (!sim || el->proxy_list_port != 0)) {
            int is_link_s = 0;
            size_t cls = strlen(cs);
            if (cls >= 2 && cs[cls - 2] == '-' && (toupper((unsigned char)cs[cls - 1]) == 'L' || toupper((unsigned char)cs[cls - 1]) == 'R')) is_link_s = 1;
            pthread_mutex_lock(&el->lock);
            el->proxy_scanning = 1;
            pthread_mutex_unlock(&el->lock);
            (void)el_fetch_public_proxies(el, is_link_s);
            pthread_mutex_lock(&el->lock);
            el->proxy_scanning = 0;
            pthread_mutex_unlock(&el->lock);
        }

        if (reconf) {
            el_send_offline(el);
            el_proxy_close(el);
            last_sync = 0;
            last_retry = 0;
            consec_auth_fails = 0;
            cur_px_host[0] = '\0';
            cur_px_port = 0;
        }

        if (!en) {
            if (el->registered) el_send_offline(el);
            if (el->proxy_fd >= 0) el_proxy_close(el);
            pthread_mutex_lock(&el->lock);
            el->registered = 0;
            snprintf(el->reg_status, sizeof(el->reg_status), "Disabled");
            pthread_mutex_unlock(&el->lock);
            usleep(250000);
            continue;
        }

        if (!cs[0]) {
            pthread_mutex_lock(&el->lock);
            el->registered = 0;
            snprintf(el->reg_status, sizeof(el->reg_status), "Waiting for EchoLink Callsign");
            pthread_mutex_unlock(&el->lock);
            usleep(250000);
            continue;
        }
        if (!pw[0]) {
            pthread_mutex_lock(&el->lock);
            el->registered = 0;
            snprintf(el->reg_status, sizeof(el->reg_status), "EchoLink password not configured");
            pthread_mutex_unlock(&el->lock);
            usleep(250000);
            continue;
        }
        if (sim && el->dir_port_override == 0) {
            pthread_mutex_lock(&el->lock);
            el->registered = 0;
            snprintf(el->reg_status, sizeof(el->reg_status), "Sim mode (%s · %.23s)", mode, cs);
            pthread_mutex_unlock(&el->lock);
            usleep(250000);
            continue;
        }

        time_t now = time(NULL);
        int want_proxy = (strcmp(mode, "proxy_auto") == 0 || strcmp(mode, "proxy_manual") == 0);

        // 1. Ensure EchoLink Proxy TCP:8100 is connected when in proxy_auto or proxy_manual mode
        if (want_proxy && el->proxy_fd < 0) {
            if (now - last_retry < 5) {
                usleep(200000);
                continue;
            }
            last_retry = now;
            if (strcmp(mode, "proxy_manual") == 0) {
                if (!phost[0]) {
                    pthread_mutex_lock(&el->lock);
                    el->registered = 0;
                    snprintf(el->reg_status, sizeof(el->reg_status), "Manual Proxy selected — enter Proxy Host");
                    pthread_mutex_unlock(&el->lock);
                    continue;
                }
                pthread_mutex_lock(&el->lock);
                snprintf(el->reg_status, sizeof(el->reg_status), "Connecting to Proxy %.48s:%d...", phost, pport);
                pthread_mutex_unlock(&el->lock);
                int prc = el_proxy_connect_one(el, phost, (uint16_t)pport, phost, cs, ppw);
                if (prc != 0) {
                    pthread_mutex_lock(&el->lock);
                    el->registered = 0;
                    if (prc == -2) snprintf(el->reg_status, sizeof(el->reg_status), "Proxy rejected password (%.40s:%d)", phost, pport);
                    else if (prc == -3) snprintf(el->reg_status, sizeof(el->reg_status), "Proxy access denied for %.23s", cs);
                    else snprintf(el->reg_status, sizeof(el->reg_status), "Proxy connect failed (%.48s:%d)", phost, pport);
                    pthread_mutex_unlock(&el->lock);
                    el_mark_proxy_bad(el, phost, (uint16_t)pport,
                                      (prc == -2) ? "Bad proxy pw" : (prc == -3 ? "Access denied" : "Unreachable"), 600);
                    if (now - last_man_err_log >= 60) {
                        fprintf(stderr, "echolink: manual proxy %s:%d failed (%s)\n", phost, pport, el->reg_status);
                        last_man_err_log = now;
                    }
                    continue;
                }
                snprintf(cur_px_host, sizeof(cur_px_host), "%.63s", phost);
                cur_px_port = (uint16_t)pport;
                last_man_err_log = 0;
            } else {
                int is_link = 0;
                size_t cl = strlen(cs);
                if (cl >= 2 && cs[cl - 2] == '-' && (toupper((unsigned char)cs[cl - 1]) == 'L' || toupper((unsigned char)cs[cl - 1]) == 'R')) {
                    is_link = 1;
                }
                // Auto Public Proxy mode: fetch proxylist.jsp + parallel RTT ping interrogation (refresh every 10 min)
                if (el->proxy_cnt == 0 || (now - el->proxy_list_ts) > 600) {
                    pthread_mutex_lock(&el->lock);
                    el->proxy_scanning = 1;
                    snprintf(el->reg_status, sizeof(el->reg_status), "Scanning lowest-ping public EchoLink proxies...");
                    pthread_mutex_unlock(&el->lock);
                    (void)el_fetch_public_proxies(el, is_link);
                    pthread_mutex_lock(&el->lock);
                    el->proxy_scanning = 0;
                    pthread_mutex_unlock(&el->lock);
                }
                ElProxyInfo* cands = (ElProxyInfo*)calloc(EL_MAX_PROXIES, sizeof(ElProxyInfo));
                int ncand = 0;
                if (cands) {
                    pthread_mutex_lock(&el->lock);
                    for (int i = 0; i < el->proxy_cnt && ncand < EL_MAX_PROXIES; ++i) {
                        if (!el->proxies[i].ready) continue;
                        if (el->proxies[i].bad_until > now) continue;
                        cands[ncand++] = el->proxies[i];
                    }
                    pthread_mutex_unlock(&el->lock);
                }

                if (ncand == 0) {
                    free(cands);
                    pthread_mutex_lock(&el->lock);
                    el->registered = 0;
                    snprintf(el->reg_status, sizeof(el->reg_status), "No accessible public proxies — re-scanning...");
                    el->proxy_list_ts = 0;
                    pthread_mutex_unlock(&el->lock);
                    continue;
                }
                int connected = 0;
                int tries = (ncand < 10) ? ncand : 10;
                for (int t = 0; t < tries && !el->stop; ++t) {
                    int idx = t;
                    pthread_mutex_lock(&el->lock);
                    if (cands[idx].rtt_ms > 0) {
                        snprintf(el->reg_status, sizeof(el->reg_status), "Connecting %.24s (%dms, %.40s:%u)...",
                                 cands[idx].name, cands[idx].rtt_ms, cands[idx].host, (unsigned)cands[idx].port);
                    } else {
                        snprintf(el->reg_status, sizeof(el->reg_status), "Connecting proxy %.24s (%.40s:%u)...",
                                 cands[idx].name, cands[idx].host, (unsigned)cands[idx].port);
                    }
                    pthread_mutex_unlock(&el->lock);
                    int prc = el_proxy_connect_one(el, cands[idx].host, cands[idx].port,
                                                   cands[idx].name, cs, "PUBLIC");
                    if (prc == 0) {
                        snprintf(cur_px_host, sizeof(cur_px_host), "%.63s", cands[idx].host);
                        cur_px_port = cands[idx].port;
                        connected = 1;
                        break;
                    }
                    el_mark_proxy_bad(el, cands[idx].host, cands[idx].port,
                                      (prc == -2) ? "Bad proxy pw" : (prc == -3 ? "Access denied" : "Unreachable"), 600);
                }
                free(cands);
                if (!connected) {
                    el->proxy_fail_idx++;
                    pthread_mutex_lock(&el->lock);
                    el->registered = 0;
                    snprintf(el->reg_status, sizeof(el->reg_status), "Public proxy connect failed — retrying...");
                    pthread_mutex_unlock(&el->lock);
                    continue;
                }
            }
            last_sync = 0; // trigger immediate directory logon through newly connected proxy!
        }

        // 2. Periodic Directory logon + station list refresh (every 300 s, or 30 s retry on error)
        int sync_interval = el->registered ? 300 : 30;
        if (last_sync == 0 || (now - last_sync) >= sync_interval) {
            last_sync = now;
            int src = el_sync_directory(el);
            if (src == 0) {
                consec_auth_fails = 0;
            } else if (src == -2 || src == -3) {
                el_mark_proxy_bad(el, cur_px_host, cur_px_port, (src == -2) ? "Bad proxy pw" : "Access denied", 900);
                el_proxy_close(el);
                last_retry = 0;
                pthread_mutex_lock(&el->lock);
                el->registered = 0;
                snprintf(el->reg_status, sizeof(el->reg_status),
                         (src == -2) ? "Proxy rejected password — rotating..." : "Proxy access denied — rotating...");
                pthread_mutex_unlock(&el->lock);
                continue;
            } else if (src == -5 && strcmp(mode, "proxy_auto") == 0) {
                // Proxy IP is currently held by another EchoLink callsign — blacklist & rotate immediately
                el_mark_proxy_bad(el, cur_px_host, cur_px_port, "IP occupied", 600);
                el_proxy_close(el);
                last_retry = 0;
                last_sync = 0;
                continue;
            } else if (src == -4 && strcmp(mode, "proxy_auto") == 0) {
                // Auto-recovery on directory auth/login rejection:
                // test across up to 3 distinct proxies before pausing so we don't spin through 30 proxies!
                consec_auth_fails++;
                el_mark_proxy_bad(el, cur_px_host, cur_px_port, "Dir auth failed", 600);
                fprintf(stderr, "echolink: directory login rejected for %s via %s:%u (attempt %d/3)\n",
                        cs, cur_px_host, (unsigned)cur_px_port, consec_auth_fails);
                el_proxy_close(el);
                if (consec_auth_fails < 3) {
                    last_retry = 0;
                    last_sync = 0;
                    pthread_mutex_lock(&el->lock);
                    snprintf(el->reg_status, sizeof(el->reg_status),
                             "Proxy %.28s rejected %.16s — trying next proxy (%d/3)...", cur_px_host, cs, consec_auth_fails);
                    pthread_mutex_unlock(&el->lock);
                    continue;
                } else {
                    last_retry = now + 295; // pause 5 min before retrying unless user saves new settings / reconnects
                    consec_auth_fails = 0;
                    pthread_mutex_lock(&el->lock);
                    snprintf(el->reg_status, sizeof(el->reg_status),
                             "%.16s login rejected across 3 proxies — verify EchoLink password/callsign", cs);
                    pthread_mutex_unlock(&el->lock);
                }
            } else if (src == -1 && want_proxy) {
                el_mark_proxy_bad(el, cur_px_host, cur_px_port, "Dir failed", 600);
                fprintf(stderr, "echolink: directory sync failed via %s:%u (%s) — closing proxy\n",
                        cur_px_host, (unsigned)cur_px_port, el->reg_status);
                el_proxy_close(el);
                if (strcmp(mode, "proxy_auto") == 0) last_retry = 0;
                continue;
            }
        }

        // 3. Pump incoming proxied UDP audio/control packets (100 ms non-blocking poll)
        if (el->proxy_fd >= 0) {
            uint8_t discard[64];
            uint32_t dlen = 0;
            int sc = 0;
            int mt = el_proxy_read_one(el, 100, discard, sizeof(discard), &dlen, &sc);
            if (mt < 0 || mt == ELP_SYSTEM) {
                fprintf(stderr, "echolink: proxy disconnected (mt=%d sys=%d) — reconnecting\n", mt, sc);
                el_proxy_close(el);
                last_retry = 0;
            }
        } else {
            usleep(100000);
        }
    }

    el_proxy_close(el);
    return NULL;
}

static void el_client_init(EchoLinkClient* el, int rtp_sock, int rtcp_sock, int sim_mode) {
    memset(el, 0, sizeof(*el));
    pthread_mutex_init(&el->lock, NULL);
    pthread_mutex_init(&el->tx_lock, NULL);
    el->rtp_sock  = rtp_sock;
    el->rtcp_sock = rtcp_sock;
    el->proxy_fd  = -1;
    el->sim_mode  = sim_mode;
    snprintf(el->mode, sizeof(el->mode), "proxy_auto");
    snprintf(el->reg_status, sizeof(el->reg_status), "Disabled");
}

static void el_client_apply_config(EchoLinkClient* el, int enabled, const char* mode,
                                   const char* callsign, const char* password,
                                   const char* server, const char* location,
                                   const char* proxy_host, int proxy_port,
                                   const char* proxy_password) {
    if (!el) return;
    pthread_mutex_lock(&el->lock);
    int changed = (el->enabled != enabled) ||
                  (strcmp(el->mode, mode ? mode : "proxy_auto") != 0) ||
                  (strcasecmp(el->callsign, callsign ? callsign : "") != 0) ||
                  (strcmp(el->password, password ? password : "") != 0) ||
                  (strcmp(el->server, server ? server : "") != 0) ||
                  (strcmp(el->proxy_host, proxy_host ? proxy_host : "") != 0) ||
                  (el->proxy_port != (proxy_port > 0 ? proxy_port : 8100)) ||
                  (strcmp(el->proxy_password, proxy_password ? proxy_password : "") != 0);
    el->enabled = enabled ? 1 : 0;
    snprintf(el->mode, sizeof(el->mode), "%.23s", (mode && mode[0]) ? mode : "proxy_auto");
    snprintf(el->callsign, sizeof(el->callsign), "%.23s", callsign ? callsign : "");
    snprintf(el->password, sizeof(el->password), "%.127s", password ? password : "");
    snprintf(el->server, sizeof(el->server), "%.95s", (server && server[0]) ? server : "servers.echolink.org");
    snprintf(el->location, sizeof(el->location), "%.63s", location ? location : "");
    snprintf(el->proxy_host, sizeof(el->proxy_host), "%.95s", proxy_host ? proxy_host : "");
    el->proxy_port = (proxy_port > 0 && proxy_port <= 65535) ? proxy_port : 8100;
    snprintf(el->proxy_password, sizeof(el->proxy_password), "%.63s", proxy_password ? proxy_password : "");
    if (changed) {
        el->reconfig_req = 1;
        el->discovered_node[0] = '\0';
    }
    pthread_mutex_unlock(&el->lock);
}

static void el_client_start(EchoLinkClient* el) {
    if (!el || el->thread_started) return;
    el->stop = 0;
    if (pthread_create(&el->tid, NULL, el_worker_thread, el) == 0) {
        el->thread_started = 1;
    }
}

static void el_client_stop(EchoLinkClient* el) {
    if (!el) return;
    el->stop = 1;
    if (el->thread_started) {
        pthread_join(el->tid, NULL);
        el->thread_started = 0;
    }
    el_proxy_close(el);
    pthread_mutex_lock(&el->lock);
    free(el->stations);
    el->stations = NULL;
    el->station_cnt = 0;
    el->station_cap = 0;
    pthread_mutex_unlock(&el->lock);
}

static void el_client_force_reconnect(EchoLinkClient* el) {
    if (!el) return;
    pthread_mutex_lock(&el->lock);
    el->reconfig_req = 1;
    el->proxy_fail_idx++;
    pthread_mutex_unlock(&el->lock);
}

static void el_client_trigger_proxy_scan(EchoLinkClient* el) {
    if (!el) return;
    pthread_mutex_lock(&el->lock);
    el->scan_proxies_req = 1;
    pthread_mutex_unlock(&el->lock);
}

#endif // ECHOLINK_CLIENT_H
