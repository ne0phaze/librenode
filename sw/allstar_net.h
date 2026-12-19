// ============================================================================
// allstar_net.h — Standalone Native AllStarLink (IAX2 RFC 5456) & EchoLink
// (RTP/RTCP + Directory) Network Protocol Engine (Zero Asterisk Dependencies!)
// ============================================================================
// Features:
//   - Built-in ITU-T G.711 u-law (PCMU) 8 kSPS codec (exact match w/ FPGA FIFOs)
//   - Built-in RFC 1321 MD5 for IAX2 REGREQ/REGAUTH/AUTHREP challenge-response
//   - AllStarLink UDP :4569 IAX2 full-frame & mini-frame engine:
//       * Periodic registration to register.allstarlink.org (or custom server)
//       * Node IP/port resolution via DNS (_iax._udp.<node>.nodes.allstarlink.org)
//       * Outgoing & incoming call setup (NEW/ACCEPT/ANSWER/ACK/PING/PONG/HANGUP)
//       * Transceive & Monitor-only modes + KEY/UNKEY telemetry
//   - EchoLink UDP :5198 (RTP) / :5199 (RTCP SDES/BYE) + TCP :5200 directory
//   - Up to 8 simultaneous AllStar + EchoLink peer connections w/ audio mixing
// ============================================================================
#ifndef ALLSTAR_NET_H
#define ALLSTAR_NET_H

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "allstar_config.h"
#include "allstar_codecs.h"

#define ASL_MAX_PEERS 8
#define ASL_IAX_TXQ_SIZE 16

typedef struct {
    int      active;
    uint8_t  oseq;
    uint32_t ts;
    uint8_t  ftype;
    uint8_t  sub;
    uint16_t plen;
    uint8_t  payload[384];
    uint32_t sent_ms;
    uint8_t  retries;
} IaxTxFrame;

// RFC 5456 IAX2 Full-Frame VOICE subclass <-> 32-bit AST_FORMAT_* bitmask
// (if bit 7 set, subclass is C-bit compressed: 1U << (sub & 0x7F), e.g. G726 = 0x8B!)
static inline uint32_t iax_decode_sub_fmt(uint8_t sub) {
    if (sub & 0x80U) {
        uint8_t shift = sub & 0x7FU;
        return (shift < 32U) ? (1U << shift) : 0U;
    }
    return (uint32_t)sub;
}

static inline uint8_t iax_encode_sub_fmt(uint32_t fmt) {
    if (fmt > 0U && fmt <= 0x7FU) return (uint8_t)fmt;
    for (uint8_t b = 0; b < 32U; ++b) {
        if (fmt == (1U << b)) return (uint8_t)(0x80U | b);
    }
    return 4U; // ULAW fallback
}

// ----------------------------------------------------------------------------
// Minimal RFC 1321 MD5 (for IAX2 REGAUTH/AUTHREP & EchoLink Proxy challenge)
// ----------------------------------------------------------------------------
static void asl_md5_raw(const uint8_t* data, size_t len, uint8_t dig[16]) {
    static const uint32_t k[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391
    };
    static const uint32_t s[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22,
        5, 9,14,20,5, 9,14,20,5, 9,14,20,5, 9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23,
        6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21
    };
    uint32_t h0 = 0x67452301, h1 = 0xefcdab89, h2 = 0x98badcfe, h3 = 0x10325476;
    size_t new_len = (((len + 8) / 64) + 1) * 64;
    uint8_t* msg = (uint8_t*)calloc(1, new_len);
    if (!msg) { memset(dig, 0, 16); return; }
    memcpy(msg, data, len);
    msg[len] = 0x80;
    uint64_t bits = (uint64_t)len * 8ULL;
    for (int i = 0; i < 8; ++i) msg[new_len - 8 + i] = (uint8_t)(bits >> (8 * i));

    for (size_t off = 0; off < new_len; off += 64) {
        uint32_t w[16];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t)msg[off + i*4] | ((uint32_t)msg[off + i*4 + 1] << 8) |
                   ((uint32_t)msg[off + i*4 + 2] << 16) | ((uint32_t)msg[off + i*4 + 3] << 24);
        }
        uint32_t a = h0, b = h1, c = h2, d = h3;
        for (int i = 0; i < 64; ++i) {
            uint32_t f, g;
            if (i < 16)      { f = (b & c) | ((~b) & d); g = (uint32_t)i; }
            else if (i < 32) { f = (d & b) | ((~d) & c); g = (uint32_t)((5*i + 1) & 15); }
            else if (i < 48) { f = b ^ c ^ d;            g = (uint32_t)((3*i + 5) & 15); }
            else             { f = c ^ (b | (~d));       g = (uint32_t)((7*i) & 15); }
            uint32_t tmp = d;
            d = c; c = b;
            uint32_t x = a + f + k[i] + w[g];
            b = b + ((x << s[i]) | (x >> (32 - s[i])));
            a = tmp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d;
    }
    free(msg);
    for (int i = 0; i < 4; ++i) {
        dig[i]    = (uint8_t)(h0 >> (8*i));
        dig[i+4]  = (uint8_t)(h1 >> (8*i));
        dig[i+8]  = (uint8_t)(h2 >> (8*i));
        dig[i+12] = (uint8_t)(h3 >> (8*i));
    }
}

static void asl_md5_hex(const uint8_t* data, size_t len, char out_hex[33]) {
    uint8_t dig[16];
    asl_md5_raw(data, len, dig);
    static const char* HEX = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) {
        out_hex[i*2]   = HEX[dig[i] >> 4];
        out_hex[i*2+1] = HEX[dig[i] & 0xF];
    }
    out_hex[32] = '\0';
}

#include "echolink_client.h"

// ----------------------------------------------------------------------------
// IAX2 & EchoLink Peer Connection Table + Audio Ring
// ----------------------------------------------------------------------------
typedef enum {
    PEER_NET_ALLSTAR  = 0,
    PEER_NET_ECHOLINK = 1
} PeerNetwork;

typedef struct {
    int                active;
    int                established;  // 1 once ACCEPT/ANSWER received from remote AllStar node
    PeerNetwork        network;
    char               node[24];
    char               callsign[24];
    char               label[48];
    int                monitor_only; // 1 = RX only (do not send RF audio to this peer)
    struct sockaddr_in addr;
    uint16_t           local_callno;
    uint16_t           remote_callno;
    uint8_t            oseq;
    uint8_t            iseq;
    uint32_t           ts_base_ms;
    uint32_t           last_full_voice_ms;
    int                need_full_voice; // Send Full Voice Frame (ftype=2, sub=4) before mini-frames
    int                local_keyed;     // We sent AST_CONTROL_RADIO_KEY (12) to this peer
    int                sent_link_text;  // We sent app_rpt !NEWKEY1! + initial "L ..." link telemetry
    time_t             last_link_tx_at; // Last periodic app_rpt "L ..." linklist keepalive (every 15 s)
    IaxTxFrame         txq[ASL_IAX_TXQ_SIZE]; // Outgoing reliable Full-Frame retransmit queue (RFC 5456)
    uint16_t           rtp_seq;
    uint32_t           rtp_ssrc;
    int                keyed;          // Remote peer currently transmitting audio
    int                remote_ptt;     // Explicit AST_CONTROL_RADIO_KEY (12) / UNKEY (13) state
    int                seen_radio_ctrl;// 1 once remote has sent explicit RADIO_KEY/UNKEY
    uint32_t           speech_hang_until_ms; // 400 ms voice-activity hangover (never drop quiet frames mid-speech!)
    time_t             connected_at;
    time_t             last_rx_at;
    time_t             last_ping_at;
    time_t             last_audio_at;
    int16_t            rx_buf[4096]; // Incoming decoded 8 kSPS PCM jitter buffer (512 ms)
    int                rx_head;
    int                rx_tail;
    uint32_t           codec_fmt;    // Negotiated ASL_FMT_* bitmask (0 = undetected)
    int                codec_mismatch;
    char               codec_warn[96];
    uint32_t           new_sent_ms;  // Timestamp of last outbound IAX2 NEW
    int                new_retries;  // RFC 5456 NEW retransmit counter (0..3)
    uint8_t            calltoken[96];
    uint8_t            calltoken_len;
    // EchoLink 4-frame GSM TX accumulator (4 * 160 = 640 samples = 80 ms per 0xC0/PT=3 packet)
    int16_t            el_tx_pcm[640];
    int                el_tx_cnt;
    time_t             el_last_sdes_tx;
    int                el_sdes_retries;
    int                el_sent_info;
    AslCodecCtx        codec_ctx;
} AllstarPeer;

typedef struct {
    int            iax_sock;
    int            el_rtp_sock;
    int            el_rtcp_sock;
    uint16_t       next_callno;
    int            iax_registered;
    char           iax_reg_status[96];
    time_t         iax_last_reg_try;
    uint16_t       iax_reg_callno;
    uint8_t        iax_reg_oseq;
    int            el_registered;
    char           el_reg_status[128];
    time_t         el_last_reg_try;
    char           last_codec_warn[128];
    char           last_link_alert[160];
    EchoLinkClient el;
    AllstarPeer    peers[ASL_MAX_PEERS];
} AllstarNet;

static uint32_t asl_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL);
}

static int asl_open_udp_nonblock(int port) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) fcntl(s, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_ANY);
    sin.sin_port = htons((uint16_t)port);
    if (bind(s, (struct sockaddr*)&sin, sizeof(sin)) != 0) {
        // Fallback to ephemeral port if privileged/already bound during host sim
        sin.sin_port = 0;
        (void)bind(s, (struct sockaddr*)&sin, sizeof(sin));
    }
    return s;
}

static void allstar_net_apply_config(AllstarNet* net, const AllstarConfig* c) {
    if (!net || !c) return;
    el_client_apply_config(&net->el, c->echolink_enabled, c->echolink_mode,
                           c->echolink_callsign, c->echolink_password,
                           c->echolink_server, c->echolink_location,
                           c->echolink_proxy_host, c->echolink_proxy_port,
                           c->echolink_proxy_password);
}

static void allstar_net_init_ex(AllstarNet* net, const AllstarConfig* c, int sim_mode) {
    memset(net, 0, sizeof(*net));
    net->next_callno = 100;
    net->iax_sock     = asl_open_udp_nonblock(c->allstar_iax_port > 0 ? c->allstar_iax_port : 4569);
    net->el_rtp_sock  = asl_open_udp_nonblock(5198);
    net->el_rtcp_sock = asl_open_udp_nonblock(5199);
    snprintf(net->iax_reg_status, sizeof(net->iax_reg_status), "%s",
             c->allstar_enabled ? "Initializing IAX2 registration..." : "Disabled");
    snprintf(net->el_reg_status, sizeof(net->el_reg_status), "%s",
             c->echolink_enabled ? "Initializing EchoLink..." : "Disabled");
    el_client_init(&net->el, net->el_rtp_sock, net->el_rtcp_sock, sim_mode);
    allstar_net_apply_config(net, c);
    el_client_start(&net->el);
}

static __attribute__((unused)) void allstar_net_init(AllstarNet* net, const AllstarConfig* c) {
    allstar_net_init_ex(net, c, 0);
}

static void allstar_net_close(AllstarNet* net) {
    el_client_stop(&net->el);
    if (net->iax_sock >= 0) close(net->iax_sock);
    if (net->el_rtp_sock >= 0) close(net->el_rtp_sock);
    if (net->el_rtcp_sock >= 0) close(net->el_rtcp_sock);
    net->iax_sock = net->el_rtp_sock = net->el_rtcp_sock = -1;
}

// Helper to append an IAX2 Information Element (IE)
static size_t iax_add_ie(uint8_t* pkt, size_t pos, size_t cap, uint8_t ie, const void* val, uint8_t len) {
    if (pos + 2 + len > cap) return pos;
    pkt[pos++] = ie;
    pkt[pos++] = len;
    if (len > 0) { memcpy(pkt + pos, val, len); pos += len; }
    return pos;
}

static void iax_send_full_ex(AllstarNet* net, const struct sockaddr_in* dst,
                             uint16_t src_call, uint16_t dst_call, uint32_t ts,
                             uint8_t oseq, uint8_t iseq, uint8_t ftype, uint8_t subclass,
                             const uint8_t* payload, size_t plen, int retrans) {
    if (net->iax_sock < 0 || !dst) return;
    uint8_t buf[512];
    if (12 + plen > sizeof(buf)) return;
    buf[0]  = (uint8_t)(0x80 | ((src_call >> 8) & 0x7F));
    buf[1]  = (uint8_t)(src_call & 0xFF);
    buf[2]  = (uint8_t)((retrans ? 0x80 : 0x00) | ((dst_call >> 8) & 0x7F));
    buf[3]  = (uint8_t)(dst_call & 0xFF);
    buf[4]  = (uint8_t)(ts >> 24);
    buf[5]  = (uint8_t)(ts >> 16);
    buf[6]  = (uint8_t)(ts >> 8);
    buf[7]  = (uint8_t)(ts & 0xFF);
    buf[8]  = oseq;
    buf[9]  = iseq;
    buf[10] = ftype;    // 6 = IAX control, 2 = Voice, 4 = Control, 7 = Text
    buf[11] = subclass; // 1=NEW, 2=PING, 3=PONG, 4=ACK, 5=HANGUP, 7=ACCEPT, 11=LAGRQ, 12=LAGRP, 18=VNAK
    if (plen > 0 && payload) memcpy(buf + 12, payload, plen);
    (void)sendto(net->iax_sock, buf, 12 + plen, 0, (const struct sockaddr*)dst, sizeof(*dst));
}

static void iax_send_full(AllstarNet* net, const struct sockaddr_in* dst,
                          uint16_t src_call, uint16_t dst_call, uint32_t ts,
                          uint8_t oseq, uint8_t iseq, uint8_t ftype, uint8_t subclass,
                          const uint8_t* payload, size_t plen) {
    iax_send_full_ex(net, dst, src_call, dst_call, ts, oseq, iseq, ftype, subclass, payload, plen, 0);
}

// Send an RFC 5456 reliable Full Frame on an active AllStar peer and buffer it for ACK / VNAK retransmit
static void iax_peer_send_reliable(AllstarNet* net, AllstarPeer* p, uint32_t ts,
                                   uint8_t ftype, uint8_t subclass,
                                   const uint8_t* payload, size_t plen) {
    if (!net || !p || net->iax_sock < 0) return;
    uint8_t seq = p->oseq++;
    IaxTxFrame* slot = &p->txq[seq % ASL_IAX_TXQ_SIZE];
    slot->active  = 1;
    slot->oseq    = seq;
    slot->ts      = ts;
    slot->ftype   = ftype;
    slot->sub     = subclass;
    slot->plen    = (uint16_t)((plen <= sizeof(slot->payload)) ? plen : sizeof(slot->payload));
    if (slot->plen > 0 && payload) memcpy(slot->payload, payload, slot->plen);
    slot->sent_ms = asl_now_ms();
    slot->retries = 0;
    iax_send_full_ex(net, &p->addr, p->local_callno, p->remote_callno, ts,
                     seq, p->iseq, ftype, subclass,
                     slot->plen ? slot->payload : NULL, slot->plen, 0);
}

// Mark outgoing Full Frames with oseq < rx_iseq as ACKed (mod 256 signed diff)
static void iax_peer_ack_up_to(AllstarPeer* p, uint8_t rx_iseq) {
    for (int k = 0; k < ASL_IAX_TXQ_SIZE; ++k) {
        if (p->txq[k].active && (int8_t)(p->txq[k].oseq - rx_iseq) < 0) {
            p->txq[k].active = 0;
        }
    }
}

// Retransmit all unACKed outgoing Full Frames with oseq >= from_seq (for RFC 5456 VNAK)
static void iax_peer_retransmit_from(AllstarNet* net, AllstarPeer* p, uint8_t from_seq) {
    uint32_t now_ms = asl_now_ms();
    for (int step = 0; step < ASL_IAX_TXQ_SIZE; ++step) {
        uint8_t seq = (uint8_t)(from_seq + (uint8_t)step);
        IaxTxFrame* slot = &p->txq[seq % ASL_IAX_TXQ_SIZE];
        if (!slot->active || slot->oseq != seq) continue;
        slot->sent_ms = now_ms;
        if (slot->retries < 8) slot->retries++;
        iax_send_full_ex(net, &p->addr, p->local_callno, p->remote_callno, slot->ts,
                         slot->oseq, p->iseq, slot->ftype, slot->sub,
                         slot->plen ? slot->payload : NULL, slot->plen, 1);
    }
}

// Build & send app_rpt link list AST_FRAME_TEXT ("L " or "L T<other1>,R<other2>").
// Real app_rpt excludes the target peer itself and resends every ~15-30 s (resets HamVoIP 46 s link watchdog!).
static void iax_peer_send_linklist(AllstarNet* net, AllstarPeer* p) {
    if (!net || !p || !p->established || !p->remote_callno) return;
    char ltxt[256];
    size_t pos = 0;
    ltxt[pos++] = 'L';
    ltxt[pos++] = ' ';
    int count = 0;
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        const AllstarPeer* o = &net->peers[i];
        if (!o->active || !o->established || o == p) continue;
        if (o->network != PEER_NET_ALLSTAR || !o->node[0]) continue;
        if (strcmp(o->node, p->node) == 0) continue;
        char mode = o->monitor_only ? 'R' : 'T';
        int n = snprintf(ltxt + pos, sizeof(ltxt) - pos, "%s%c%s", count ? "," : "", mode, o->node);
        if (n > 0 && pos + (size_t)n < sizeof(ltxt) - 1) {
            pos += (size_t)n;
            count++;
        }
    }
    ltxt[pos] = '\0';
    uint32_t tx_ts = asl_now_ms() - p->ts_base_ms;
    // Match app_rpt.c: AST_FRAME_TEXT datalen = strlen + 1 (includes NUL terminator)
    iax_peer_send_reliable(net, p, tx_ts, 7 /*TEXT*/, 0, (const uint8_t*)ltxt, pos + 1);
    p->last_link_tx_at = time(NULL);
}

// Send app_rpt "!NEWKEY1!" handshake + initial "L ..." link telemetry once call is UP
static void iax_peer_send_app_rpt_hello(AllstarNet* net, AllstarPeer* p) {
    if (!net || !p || p->sent_link_text || !p->remote_callno) return;
    p->sent_link_text = 1;
    uint32_t tx_ts = asl_now_ms() - p->ts_base_ms;
    static const char NEWKEY1[] = "!NEWKEY1!";
    iax_peer_send_reliable(net, p, tx_ts, 7 /*TEXT*/, 0, (const uint8_t*)NEWKEY1, sizeof(NEWKEY1));
    iax_peer_send_linklist(net, p);
}

// Pure-UDP RFC 1035 DNS A-record resolver (zero glibc NSS dependency for -static ARM builds!)
static int asl_dns_query_a(const char* host, const char* ns_ip, struct in_addr* out_ip) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct timeval tv = {0, 600000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t pkt[512];
    memset(pkt, 0, sizeof(pkt));
    uint16_t txid = (uint16_t)(asl_now_ms() ^ 0xA55A);
    pkt[0] = (uint8_t)(txid >> 8); pkt[1] = (uint8_t)(txid & 0xFF);
    pkt[2] = 0x01; pkt[3] = 0x00; // RD=1 standard query
    pkt[4] = 0x00; pkt[5] = 0x01; // QDCOUNT=1
    size_t pos = 12;
    const char* p = host;
    while (*p && pos + 66 < sizeof(pkt)) {
        const char* dot = strchr(p, '.');
        size_t llen = dot ? (size_t)(dot - p) : strlen(p);
        if (llen == 0 || llen > 63) { close(s); return -1; }
        pkt[pos++] = (uint8_t)llen;
        memcpy(pkt + pos, p, llen);
        pos += llen;
        if (!dot) break;
        p = dot + 1;
    }
    pkt[pos++] = 0; // root label
    pkt[pos++] = 0; pkt[pos++] = 1; // QTYPE = A
    pkt[pos++] = 0; pkt[pos++] = 1; // QCLASS = IN

    struct sockaddr_in ns;
    memset(&ns, 0, sizeof(ns));
    ns.sin_family = AF_INET;
    ns.sin_port = htons(53);
    if (inet_pton(AF_INET, ns_ip, &ns.sin_addr) != 1) { close(s); return -1; }

    if (sendto(s, pkt, pos, 0, (struct sockaddr*)&ns, sizeof(ns)) < 0) { close(s); return -1; }
    uint8_t resp[512];
    ssize_t rn = recvfrom(s, resp, sizeof(resp), 0, NULL, NULL);
    close(s);
    if (rn < 12 || resp[0] != pkt[0] || resp[1] != pkt[1]) return -1;
    uint16_t ancount = (uint16_t)((resp[6] << 8) | resp[7]);
    if (ancount == 0) return -1;

    // Skip question section
    size_t off = 12;
    while (off < (size_t)rn && resp[off] != 0) {
        if ((resp[off] & 0xC0) == 0xC0) { off += 2; goto q_done; }
        off += 1 + resp[off];
    }
    off++;
q_done:
    off += 4; // QTYPE + QCLASS

    for (uint16_t a = 0; a < ancount && off + 12 <= (size_t)rn; ++a) {
        if ((resp[off] & 0xC0) == 0xC0) off += 2;
        else {
            while (off < (size_t)rn && resp[off] != 0) off += 1 + resp[off];
            off++;
        }
        if (off + 10 > (size_t)rn) break;
        uint16_t rtype  = (uint16_t)((resp[off] << 8) | resp[off + 1]);
        uint16_t rdlen  = (uint16_t)((resp[off + 8] << 8) | resp[off + 9]);
        off += 10;
        if (off + rdlen > (size_t)rn) break;
        if (rtype == 1 && rdlen == 4) {
            memcpy(&out_ip->s_addr, resp + off, 4);
            return 0;
        }
        off += rdlen;
    }
    return -1;
}

static int asl_get_default_gw(char* out, size_t sz) {
    FILE* f = fopen("/proc/net/route", "r");
    if (!f) return -1;
    char line[256], iface[32];
    unsigned long dest = 0, gw = 0;
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%31s %lx %lx", iface, &dest, &gw) == 3 && dest == 0UL && gw != 0UL) {
            struct in_addr a;
            a.s_addr = (in_addr_t)gw;
            if (inet_ntop(AF_INET, &a, out, (socklen_t)sz)) {
                found = 1;
                break;
            }
        }
    }
    fclose(f);
    return found ? 0 : -1;
}

static int asl_resolve_host(const char* host, int port, struct sockaddr_in* out) {
    if (!host || !host[0] || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_port   = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &out->sin_addr) == 1) return 0;

    // 1. Try local default gateway DNS first if /etc/resolv.conf only points to a blocked public DNS,
    //    then /etc/resolv.conf servers, then Quad9 (9.9.9.9), Cloudflare (1.1.1.1), Google (8.8.8.8).
    char gw_ip[32] = "";
    int has_gw = (asl_get_default_gw(gw_ip, sizeof(gw_ip)) == 0);
    if (has_gw && asl_dns_query_a(host, gw_ip, &out->sin_addr) == 0) return 0;

    FILE* f = fopen("/etc/resolv.conf", "r");
    if (f) {
        char line[128], ns[64];
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "nameserver %63s", ns) == 1) {
                if (has_gw && strcmp(ns, gw_ip) == 0) continue;
                if (asl_dns_query_a(host, ns, &out->sin_addr) == 0) { fclose(f); return 0; }
            }
        }
        fclose(f);
    }
    if (asl_dns_query_a(host, "9.9.9.9", &out->sin_addr) == 0) return 0;
    if (asl_dns_query_a(host, "1.1.1.1", &out->sin_addr) == 0) return 0;
    if (asl_dns_query_a(host, "8.8.8.8", &out->sin_addr) == 0) return 0;
    return -1;
}

// Pure-UDP RFC 1035 DNS SRV-record resolver (for _iax._udp.<node>.nodes.allstarlink.org)
static int asl_dns_skip_name(const uint8_t* resp, size_t rn, size_t off, size_t* next_off) {
    int jumped = 0;
    size_t cur = off;
    int guard = 0;
    while (cur < rn && guard++ < 64) {
        uint8_t len = resp[cur];
        if (len == 0) {
            if (!jumped) *next_off = cur + 1;
            return 0;
        }
        if ((len & 0xC0) == 0xC0) {
            if (cur + 1 >= rn) return -1;
            if (!jumped) *next_off = cur + 2;
            cur = (size_t)(((len & 0x3F) << 8) | resp[cur + 1]);
            jumped = 1;
        } else {
            cur += 1 + len;
        }
    }
    return -1;
}

static int asl_dns_read_name(const uint8_t* resp, size_t rn, size_t off, char* out, size_t out_sz) {
    size_t cur = off, opos = 0;
    int guard = 0;
    while (cur < rn && guard++ < 64) {
        uint8_t len = resp[cur];
        if (len == 0) {
            if (opos > 0 && out[opos - 1] == '.') opos--;
            out[opos] = '\0';
            return 0;
        }
        if ((len & 0xC0) == 0xC0) {
            if (cur + 1 >= rn) return -1;
            cur = (size_t)(((len & 0x3F) << 8) | resp[cur + 1]);
        } else {
            cur++;
            if (cur + len > rn || opos + len + 2 >= out_sz) return -1;
            memcpy(out + opos, resp + cur, len);
            opos += len;
            out[opos++] = '.';
            cur += len;
        }
    }
    return -1;
}

static int asl_dns_query_srv(const char* qname, const char* ns_ip, char* out_host, size_t host_sz, int* out_port) {
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct timeval tv = {0, 600000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    uint8_t pkt[512];
    memset(pkt, 0, sizeof(pkt));
    uint16_t txid = (uint16_t)(asl_now_ms() ^ 0x5AA5);
    pkt[0] = (uint8_t)(txid >> 8); pkt[1] = (uint8_t)(txid & 0xFF);
    pkt[2] = 0x01; pkt[3] = 0x00;
    pkt[4] = 0x00; pkt[5] = 0x01;
    size_t pos = 12;
    const char* p = qname;
    while (*p && pos + 66 < sizeof(pkt)) {
        const char* dot = strchr(p, '.');
        size_t llen = dot ? (size_t)(dot - p) : strlen(p);
        if (llen == 0 || llen > 63) { close(s); return -1; }
        pkt[pos++] = (uint8_t)llen;
        memcpy(pkt + pos, p, llen);
        pos += llen;
        if (!dot) break;
        p = dot + 1;
    }
    pkt[pos++] = 0;
    pkt[pos++] = 0; pkt[pos++] = 33; // QTYPE = SRV (33)
    pkt[pos++] = 0; pkt[pos++] = 1;  // QCLASS = IN

    struct sockaddr_in ns;
    memset(&ns, 0, sizeof(ns));
    ns.sin_family = AF_INET;
    ns.sin_port = htons(53);
    if (inet_pton(AF_INET, ns_ip, &ns.sin_addr) != 1) { close(s); return -1; }

    if (sendto(s, pkt, pos, 0, (struct sockaddr*)&ns, sizeof(ns)) < 0) { close(s); return -1; }
    uint8_t resp[512];
    ssize_t rn = recvfrom(s, resp, sizeof(resp), 0, NULL, NULL);
    close(s);
    if (rn < 12 || resp[0] != pkt[0] || resp[1] != pkt[1]) return -1;
    uint16_t ancount = (uint16_t)((resp[6] << 8) | resp[7]);
    if (ancount == 0) return -1;

    size_t off = 12;
    if (asl_dns_skip_name(resp, (size_t)rn, off, &off) != 0) return -1;
    off += 4; // QTYPE + QCLASS

    for (uint16_t a = 0; a < ancount && off + 12 <= (size_t)rn; ++a) {
        if (asl_dns_skip_name(resp, (size_t)rn, off, &off) != 0) break;
        if (off + 10 > (size_t)rn) break;
        uint16_t rtype = (uint16_t)((resp[off] << 8) | resp[off + 1]);
        uint16_t rdlen = (uint16_t)((resp[off + 8] << 8) | resp[off + 9]);
        off += 10;
        if (off + rdlen > (size_t)rn) break;
        if (rtype == 33 && rdlen >= 7) {
            int port = (int)((resp[off + 4] << 8) | resp[off + 5]);
            if (port > 0 && asl_dns_read_name(resp, (size_t)rn, off + 6, out_host, host_sz) == 0 && out_host[0]) {
                *out_port = port;
                return 0;
            }
        }
        off += rdlen;
    }
    return -1;
}

static int asl_resolve_srv(const char* qname, char* out_host, size_t host_sz, int* out_port) {
    char gw_ip[32] = "";
    int has_gw = (asl_get_default_gw(gw_ip, sizeof(gw_ip)) == 0);
    if (has_gw && asl_dns_query_srv(qname, gw_ip, out_host, host_sz, out_port) == 0) return 0;

    FILE* f = fopen("/etc/resolv.conf", "r");
    if (f) {
        char line[128], ns[64];
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "nameserver %63s", ns) == 1) {
                if (has_gw && strcmp(ns, gw_ip) == 0) continue;
                if (asl_dns_query_srv(qname, ns, out_host, host_sz, out_port) == 0) { fclose(f); return 0; }
            }
        }
        fclose(f);
    }
    if (asl_dns_query_srv(qname, "9.9.9.9", out_host, host_sz, out_port) == 0) return 0;
    if (asl_dns_query_srv(qname, "1.1.1.1", out_host, host_sz, out_port) == 0) return 0;
    if (asl_dns_query_srv(qname, "8.8.8.8", out_host, host_sz, out_port) == 0) return 0;
    return -1;
}

// Resolve AllStarLink node IP + exact UDP port via _iax._udp.<node>.nodes.allstarlink.org SRV
static int asl_resolve_allstar_node(const char* node, struct sockaddr_in* out) {
    char srv_q[160], target_host[160] = "";
    int port = 4569;
    snprintf(srv_q, sizeof(srv_q), "_iax._udp.%s.nodes.allstarlink.org", node);
    if (asl_resolve_srv(srv_q, target_host, sizeof(target_host), &port) == 0 && target_host[0]) {
        if (asl_resolve_host(target_host, port, out) == 0) return 0;
    }
    char fqdn[160];
    snprintf(fqdn, sizeof(fqdn), "%s.nodes.allstarlink.org", node);
    return asl_resolve_host(fqdn, port, out);
}

static size_t iax_build_new_ies(uint8_t* ies, size_t cap, const AllstarConfig* c,
                                const char* target_node, const uint8_t* calltoken, uint8_t tok_len) {
    size_t len = 0;
    uint16_t ver_be = htons(2);
    uint32_t cap_be = htonl(ASL_FMT_ALL_SUPPORTED); // SLIN|ULAW|ALAW|G726|G726_AAL2|ADPCM|GSM
    uint32_t fmt_be = htonl(ASL_FMT_SLIN);          // Prefer highest quality (SLIN); fallback via CODEC_PREFS
    len = iax_add_ie(ies, len, cap, 0x0B, &ver_be, 2); // VERSION=2
    len = iax_add_ie(ies, len, cap, 0x01, target_node, (uint8_t)strlen(target_node)); // CALLED_NUMBER
    // Match real Asterisk app_rpt (IAX2/radio@ip:port/node): omit IE 0x05 CALLED_CONTEXT so
    // remote nodes with custom [radio] contexts (e.g. HamVoIP hubs) do not reject with
    // "No authority found", and automatically fall back to their own [radio] default context!
    len = iax_add_ie(ies, len, cap, 0x06, "radio", 5);         // USERNAME="radio"
    if (c->allstar_node[0]) {
        len = iax_add_ie(ies, len, cap, 0x02, c->allstar_node, (uint8_t)strlen(c->allstar_node)); // CALLING_NUMBER
    }
    if (c->allstar_callsign[0]) {
        len = iax_add_ie(ies, len, cap, 0x04, c->allstar_callsign, (uint8_t)strlen(c->allstar_callsign)); // CALLING_NAME
    }
    len = iax_add_ie(ies, len, cap, 0x08, &cap_be, 4); // CAPABILITY (all 7 codecs)
    len = iax_add_ie(ies, len, cap, 0x09, &fmt_be, 4); // FORMAT (highest quality first)
    len = iax_add_ie(ies, len, cap, 0x2D, ASL_IAX_CODEC_PREFS_STR, (uint8_t)strlen(ASL_IAX_CODEC_PREFS_STR)); // CODEC_PREFS (SLIN>ULAW>ALAW>G726>AAL2>ADPCM>GSM)
    // Always include IE 0x36 CALLTOKEN (empty on 1st NEW -> server replies CALLTOKEN sub=40!)
    len = iax_add_ie(ies, len, cap, 0x36, calltoken, tok_len);
    return len;
}

// Send IAX2 REGREQ to register.allstarlink.org
static void allstar_net_try_register(AllstarNet* net, const AllstarConfig* c) {
    time_t now = time(NULL);

    // 1. AllStarLink IAX2 registration (every 60 s)
    if (!c->allstar_enabled || !c->allstar_node[0]) {
        net->iax_registered = 0;
        snprintf(net->iax_reg_status, sizeof(net->iax_reg_status), "%s",
                 c->allstar_enabled ? "Waiting for AllStar Node #" : "Disabled");
    } else if (now - net->iax_last_reg_try >= 60) {
        net->iax_last_reg_try = now;
        const char* srv = c->allstar_reg_server[0] ? c->allstar_reg_server : "register.allstarlink.org";
        struct sockaddr_in dst;
        if (asl_resolve_host(srv, 4569, &dst) == 0) {
            uint8_t ies[128];
            size_t len = 0;
            uint16_t refresh_be = htons(60);
            len = iax_add_ie(ies, len, sizeof(ies), 0x06, c->allstar_node, (uint8_t)strlen(c->allstar_node)); // USERNAME
            len = iax_add_ie(ies, len, sizeof(ies), 0x13, &refresh_be, 2); // REFRESH
            net->iax_reg_callno = net->next_callno++;
            net->iax_reg_oseq   = 0;
            iax_send_full(net, &dst, net->iax_reg_callno, 0, 0, net->iax_reg_oseq++, 0, 6, 13 /*REGREQ*/, ies, len);
            snprintf(net->iax_reg_status, sizeof(net->iax_reg_status), "Registering node %.23s with %.40s...", c->allstar_node, srv);
        } else {
            net->iax_registered = 0;
            snprintf(net->iax_reg_status, sizeof(net->iax_reg_status), "DNS lookup failed for %.60s", srv);
        }
    }

    // 2. Sync live EchoLink registration status from non-blocking EchoLink worker thread
    pthread_mutex_lock(&net->el.lock);
    net->el_registered = net->el.registered;
    snprintf(net->el_reg_status, sizeof(net->el_reg_status), "%.127s", net->el.reg_status);
    pthread_mutex_unlock(&net->el.lock);
}

// Connect to an AllStar or EchoLink node (supports transceive or monitor_only)
static int allstar_net_connect(AllstarNet* net, const AllstarConfig* c,
                               PeerNetwork network, const char* node,
                               int monitor_only, const char* label, char* err, size_t err_sz) {
    if (!node || !node[0]) {
        snprintf(err, err_sz, "Target node number is required");
        return -1;
    }
    // Check if already connected
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        if (net->peers[i].active && net->peers[i].network == network && strcmp(net->peers[i].node, node) == 0) {
            net->peers[i].monitor_only = monitor_only;
            return 0;
        }
    }
    int slot = -1;
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        if (!net->peers[i].active) { slot = i; break; }
    }
    if (slot < 0) {
        snprintf(err, err_sz, "Max simultaneous links (%d) reached", ASL_MAX_PEERS);
        return -1;
    }

    AllstarPeer* p = &net->peers[slot];
    asl_codec_ctx_destroy(&p->codec_ctx);
    memset(p, 0, sizeof(*p));
    asl_codec_ctx_init(&p->codec_ctx);
    net->last_codec_warn[0] = '\0';
    net->last_link_alert[0] = '\0';
    p->active       = 1;
    p->network      = network;
    p->codec_fmt    = (network == PEER_NET_ECHOLINK) ? ASL_FMT_GSM : 0U;
    p->monitor_only = monitor_only ? 1 : 0;
    snprintf(p->node, sizeof(p->node), "%.23s", node);
    snprintf(p->label, sizeof(p->label), "%.47s", (label && label[0]) ? label : node);
    p->local_callno = net->next_callno++;
    p->ts_base_ms   = asl_now_ms();
    p->rtp_ssrc     = (uint32_t)(time(NULL) ^ (slot * 0x9E3779B9U));
    p->connected_at = time(NULL);
    p->last_rx_at   = p->connected_at;

    if (network == PEER_NET_ALLSTAR) {
        // Resolve exact IP & custom UDP port via _iax._udp.<node>.nodes.allstarlink.org SRV
        if (asl_resolve_allstar_node(node, &p->addr) == 0) {
            char ip_s[32] = "";
            inet_ntop(AF_INET, &p->addr.sin_addr, ip_s, sizeof(ip_s));
            fprintf(stderr, "allstar: IAX2 NEW -> node %s (%s:%u, call=%u)\n",
                    node, ip_s, (unsigned)ntohs(p->addr.sin_port), (unsigned)p->local_callno);
            uint8_t ies[320];
            size_t len = iax_build_new_ies(ies, sizeof(ies), c, node, NULL, 0);
            p->need_full_voice = 1;
            p->last_ping_at    = p->connected_at;
            p->new_sent_ms     = asl_now_ms();
            p->new_retries     = 0;
            p->calltoken_len   = 0;
            iax_send_full(net, &p->addr, p->local_callno, 0, 0, p->oseq++, 0, 6, 1 /*NEW*/, ies, len);
        } else {
            p->active = 0;
            snprintf(err, err_sz, "AllStarLink DNS lookup failed for node %s", node);
            return -1;
        }
    } else {
        // Resolve live EchoLink station IP by Node # OR Callsign from directory table
        ElStation st;
        if (el_lookup_station(&net->el, node, &st) != 0) {
            p->active = 0;
            asl_codec_ctx_destroy(&p->codec_ctx);
            if (!net->el_registered) {
                snprintf(err, err_sz, "EchoLink is not online yet (%.80s)", net->el_reg_status);
            } else {
                snprintf(err, err_sz, "EchoLink station '%s' not found online in directory (%d stations)",
                         node, net->el.dir_count);
            }
            return -1;
        }
        p->addr.sin_family = AF_INET;
        p->addr.sin_addr.s_addr = st.ip_net;
        p->addr.sin_port = htons(5198);
        snprintf(p->callsign, sizeof(p->callsign), "%.23s", st.callsign);
        if (st.node_id > 0) snprintf(p->node, sizeof(p->node), "%u", (unsigned)st.node_id);
        if (!label || !label[0] || strcmp(label, node) == 0) {
            snprintf(p->label, sizeof(p->label), "%.23s · %.20s", st.callsign, st.location);
        }
        // Send initial RTCP SDES greeting (UDP 5199 or Proxy UDP_CONTROL)
        uint8_t sdes[192];
        int slen = el_build_sdes_pkt(sdes, sizeof(sdes), c->echolink_callsign, c->echolink_location);
        if (slen > 0) (void)el_send_udp(&net->el, 1, st.ip_net, sdes, (size_t)slen);
        p->el_last_sdes_tx = time(NULL);
        p->el_sdes_retries = 0;
        char ip_s[32] = "";
        inet_ntop(AF_INET, &p->addr.sin_addr, ip_s, sizeof(ip_s));
        fprintf(stderr, "echolink: RTCP SDES -> %s (#%s, %s) via %s\n",
                p->callsign, p->node, ip_s, net->el.proxy_connected ? net->el.active_proxy_addr : "Direct");
    }
    return 0;
}

static int allstar_net_disconnect(AllstarNet* net, const char* node) {
    int removed = 0;
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        if (!net->peers[i].active) continue;
        if (!node || !node[0] || strcmp(node, "all") == 0 ||
            strcmp(net->peers[i].node, node) == 0 ||
            strcasecmp(net->peers[i].callsign, node) == 0) {
            if (net->peers[i].network == PEER_NET_ALLSTAR && net->peers[i].remote_callno) {
                uint32_t ts = asl_now_ms() - net->peers[i].ts_base_ms;
                iax_send_full(net, &net->peers[i].addr, net->peers[i].local_callno,
                              net->peers[i].remote_callno, ts, net->peers[i].oseq++,
                              net->peers[i].iseq, 6, 5 /*HANGUP*/, NULL, 0);
            } else if (net->peers[i].network == PEER_NET_ECHOLINK) {
                uint8_t bye[64];
                int blen = el_build_bye_pkt(bye, sizeof(bye));
                if (blen > 0) (void)el_send_udp(&net->el, 1, net->peers[i].addr.sin_addr.s_addr, bye, (size_t)blen);
            }
            asl_codec_ctx_destroy(&net->peers[i].codec_ctx);
            net->peers[i].active = 0;
            removed++;
        }
    }
    return removed;
}

// Helper: encode & send 640-sample (4 x 20ms GSM 06.10 = 132 B) EchoLink 0xC0/PT=3 voice packet
static void el_flush_tx_gsm_packet(AllstarNet* net, AllstarPeer* p) {
    if (!net || !p || p->el_tx_cnt <= 0) return;
    if (p->el_tx_cnt < 640) {
        memset(p->el_tx_pcm + p->el_tx_cnt, 0, (size_t)(640 - p->el_tx_cnt) * sizeof(int16_t));
    }
    uint8_t pkt[12 + 4 * 33];
    pkt[0] = 0xC0; // EchoLink RTP v3 audio header
    pkt[1] = 0x03; // Payload Type 3 = GSM 06.10
    pkt[2] = (uint8_t)(p->rtp_seq >> 8);
    pkt[3] = (uint8_t)(p->rtp_seq & 0xFF);
    p->rtp_seq++;
    memset(pkt + 4, 0, 8); // time = 0, ssrc = 0 (standard EchoLink QSO framing)
    for (int f = 0; f < 4; ++f) {
        (void)asl_codec_encode(&p->codec_ctx, ASL_FMT_GSM,
                               p->el_tx_pcm + f * 160, 160,
                               pkt + 12 + f * 33, 33);
    }
    (void)el_send_udp(&net->el, 0, p->addr.sin_addr.s_addr, pkt, sizeof(pkt));
    p->el_tx_cnt = 0;
}

// Signal Asterisk app_rpt RADIO_KEY (12) / RADIO_UNKEY (13) and flush EchoLink GSM tail on unkey!
static void allstar_net_set_local_key(AllstarNet* net, int keyed) {
    if (!net) return;
    uint32_t now_ms = asl_now_ms();
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        AllstarPeer* p = &net->peers[i];
        if (!p->active || p->monitor_only || !p->established) continue;
        if (p->network == PEER_NET_ECHOLINK) {
            p->local_keyed = keyed ? 1 : 0;
            if (!keyed && p->el_tx_cnt > 0) {
                el_flush_tx_gsm_packet(net, p);
            }
            continue;
        }
        if (net->iax_sock < 0 || !p->remote_callno) continue;
        if (p->local_keyed == (keyed ? 1 : 0)) continue;
        p->local_keyed = keyed ? 1 : 0;
        uint32_t ts = now_ms - p->ts_base_ms;
        if (keyed) {
            p->need_full_voice = 1; // Always lead each keyup with a Full Voice Frame!
            iax_peer_send_reliable(net, p, ts, 4 /*CONTROL*/, 12 /*AST_CONTROL_RADIO_KEY*/, NULL, 0);
        } else {
            iax_peer_send_reliable(net, p, ts, 4 /*CONTROL*/, 13 /*AST_CONTROL_RADIO_UNKEY*/, NULL, 0);
        }
    }
}

// Broadcast 8 kSPS RF RX PCM audio frame (e.g. 160 samples = 20 ms) to connected transceive peers
static void allstar_net_send_audio(AllstarNet* net, const int16_t* pcm, int nsamples) {
    if (!net || !pcm || nsamples <= 0 || nsamples > 160) return;

    uint32_t now_ms = asl_now_ms();
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        AllstarPeer* p = &net->peers[i];
        if (!p->active || p->monitor_only) continue;
        if (p->addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK)) continue;

        if (p->network == PEER_NET_ALLSTAR && net->iax_sock >= 0) {
            if (!p->established || !p->remote_callno) continue;
            uint32_t fmt = p->codec_fmt;
            if (!asl_codec_is_supported(fmt)) continue; // Do not transmit garbled audio on unknown/unsupported codec
            uint8_t wire[360];
            int wlen = asl_codec_encode(&p->codec_ctx, fmt, pcm, nsamples, wire, (int)sizeof(wire));
            if (wlen <= 0) continue;
            uint32_t ts32 = now_ms - p->ts_base_ms;
            // Ensure app_rpt sees RADIO_KEY before voice frames
            if (!p->local_keyed) {
                p->local_keyed = 1;
                p->need_full_voice = 1;
                iax_peer_send_reliable(net, p, ts32, 4 /*CONTROL*/, 12 /*RADIO_KEY*/, NULL, 0);
            }
            // RFC 5456: First voice frame (and every ~32s before 16-bit ts wraps) MUST be a Full Voice Frame!
            if (p->need_full_voice || (uint32_t)(now_ms - p->last_full_voice_ms) >= 32000U) {
                p->need_full_voice    = 0;
                p->last_full_voice_ms = now_ms;
                iax_peer_send_reliable(net, p, ts32, 2 /*VOICE*/, iax_encode_sub_fmt(fmt), wire, (size_t)wlen);
            } else {
                // IAX2 Mini-Frame: 4-byte header (bit15=0, src_callno[14:0], ts[15:0]) + encoded payload
                uint8_t pkt[4 + 360];
                uint16_t ts16 = (uint16_t)(ts32 & 0xFFFFU);
                pkt[0] = (uint8_t)((p->local_callno >> 8) & 0x7F);
                pkt[1] = (uint8_t)(p->local_callno & 0xFF);
                pkt[2] = (uint8_t)(ts16 >> 8);
                pkt[3] = (uint8_t)(ts16 & 0xFF);
                memcpy(pkt + 4, wire, (size_t)wlen);
                (void)sendto(net->iax_sock, pkt, (size_t)(4 + wlen), 0,
                             (const struct sockaddr*)&p->addr, sizeof(p->addr));
            }
        } else if (p->network == PEER_NET_ECHOLINK) {
            if (!p->established) continue;
            p->local_keyed = 1;
            int off = 0;
            while (off < nsamples) {
                int take = 640 - p->el_tx_cnt;
                if (take > nsamples - off) take = nsamples - off;
                memcpy(p->el_tx_pcm + p->el_tx_cnt, pcm + off, (size_t)take * sizeof(int16_t));
                p->el_tx_cnt += take;
                off += take;
                if (p->el_tx_cnt >= 640) {
                    el_flush_tx_gsm_packet(net, p);
                }
            }
        }
    }
}

static inline void asl_set_link_alert(AllstarNet* net, const char* msg) {
    if (!net) return;
    size_t n = strlen(msg);
    if (n >= sizeof(net->last_link_alert)) n = sizeof(net->last_link_alert) - 1;
    memcpy(net->last_link_alert, msg, n);
    net->last_link_alert[n] = '\0';
}

static inline void asl_set_codec_warn(AllstarNet* net, AllstarPeer* p, const char* msg) {
    if (p) {
        size_t n = strlen(msg);
        if (n >= sizeof(p->codec_warn)) n = sizeof(p->codec_warn) - 1;
        memcpy(p->codec_warn, msg, n);
        p->codec_warn[n] = '\0';
        p->codec_mismatch = 1;
    }
    if (net) {
        size_t n = strlen(msg);
        if (n >= sizeof(net->last_codec_warn)) n = sizeof(net->last_codec_warn) - 1;
        memcpy(net->last_codec_warn, msg, n);
        net->last_codec_warn[n] = '\0';
    }
}

static void peer_push_pcm(AllstarPeer* p, uint32_t fmt, const uint8_t* payload, int n) {
    // Decode any of the 7 supported codecs -> 8 kSPS signed 16-bit PCM.
    // Asterisk app_rpt streams continuous 20 ms silent keepalive frames even when nobody
    // is talking, so gate TX audio strictly on explicit RADIO_KEY or speech energy!
    int16_t tmp[480];
    int cnt = asl_codec_decode(&p->codec_ctx, fmt, payload, n, tmp, 480);
    if (cnt <= 0) return;
    int max_abs = 0;
    for (int i = 0; i < cnt; ++i) {
        int av = tmp[i] < 0 ? -tmp[i] : tmp[i];
        if (av > max_abs) max_abs = av;
    }
    if (p->network == PEER_NET_ALLSTAR) {
        // In app_rpt !NEWKEY1! mode, the remote node does NOT send AST_CONTROL_RADIO_KEY before
        // voice frames — the arrival of voice audio itself signals keyup, and RADIO_UNKEY signals
        // unkey! Latch remote_ptt=1 on any real audio (max_abs >= 64) so quiet word pauses and
        // voter switches are NEVER VOX-chopped, while still ignoring pure digital-zero keepalive
        // silence (max_abs < 64) when unkeyed.
        uint32_t now_ms = asl_now_ms();
        if (max_abs >= 64) {
            p->remote_ptt = 1;
            p->speech_hang_until_ms = now_ms + 2000U;
        } else if (p->remote_ptt && !p->seen_radio_ctrl &&
                   (int32_t)(p->speech_hang_until_ms - now_ms) <= 0) {
            // Fallback for legacy non-app_rpt peers that never send RADIO_UNKEY
            p->remote_ptt = 0;
        }
        if (!p->remote_ptt) return;
    }
    for (int i = 0; i < cnt; ++i) {
        int next_h = (p->rx_head + 1) % 4096;
        if (next_h != p->rx_tail) {
            p->rx_buf[p->rx_head] = tmp[i];
            p->rx_head = next_h;
        }
    }
    p->keyed = 1;
    p->last_audio_at = time(NULL);
}

// Poll non-blocking IAX2 & EchoLink UDP sockets
static void allstar_net_poll(AllstarNet* net, const AllstarConfig* c) {
    uint8_t buf[1024];
    struct sockaddr_in src;
    socklen_t slen;
    time_t now = time(NULL);

    // 1. Drain IAX2 UDP packets
    while (net->iax_sock >= 0) {
        slen = sizeof(src);
        ssize_t n = recvfrom(net->iax_sock, buf, sizeof(buf), 0, (struct sockaddr*)&src, &slen);
        if (n < 4) break;
        int is_full = (buf[0] & 0x80) ? 1 : 0;
        uint16_t src_call = (uint16_t)(((buf[0] & 0x7F) << 8) | buf[1]);

        if (!is_full) {
            // IAX2 Mini-Frame voice packet (decoded with peer's negotiated codec)
            for (int i = 0; i < ASL_MAX_PEERS; ++i) {
                AllstarPeer* p = &net->peers[i];
                if (p->active && p->network == PEER_NET_ALLSTAR &&
                    p->addr.sin_addr.s_addr == src.sin_addr.s_addr &&
                    (p->remote_callno == 0 || p->remote_callno == src_call)) {
                    p->remote_callno = src_call;
                    p->last_rx_at = now;
                    if (asl_codec_is_supported(p->codec_fmt)) {
                        peer_push_pcm(p, p->codec_fmt, buf + 4, (int)(n - 4));
                    } else if (!p->codec_warn[0]) {
                        char wmsg[96];
                        snprintf(wmsg, sizeof(wmsg), "Node %.23s sent audio before a supported codec was detected", p->node);
                        asl_set_codec_warn(net, p, wmsg);
                    }
                    break;
                }
            }
            continue;
        }

        if (n < 12) continue;
        uint16_t dst_call = (uint16_t)(((buf[2] & 0x7F) << 8) | buf[3]);
        uint32_t ts = ((uint32_t)buf[4] << 24) | ((uint32_t)buf[5] << 16) | ((uint32_t)buf[6] << 8) | buf[7];
        uint8_t  oseq = buf[8];
        uint8_t  rx_iseq = buf[9];
        uint8_t  ftype = buf[10];
        uint8_t  sub   = buf[11];

        if (ftype == 6 && sub == 14 /*REGAUTH*/ && dst_call == net->iax_reg_callno) {
            // Extract CHALLENGE IE (0x0F) and reply with MD5(challenge + password) REGREQ
            char chal[64] = "";
            for (ssize_t off = 12; off + 2 <= n; ) {
                uint8_t ie = buf[off], ilen = buf[off + 1];
                if (off + 2 + ilen > n) break;
                if (ie == 0x0F && ilen < sizeof(chal)) {
                    memcpy(chal, buf + off + 2, ilen);
                    chal[ilen] = '\0';
                }
                off += 2 + ilen;
            }
            char combo[200], md5hex[33];
            snprintf(combo, sizeof(combo), "%s%s", chal, c->allstar_password);
            asl_md5_hex((const uint8_t*)combo, strlen(combo), md5hex);
            uint8_t ies[160];
            size_t len = 0;
            uint16_t refresh_be = htons(60);
            len = iax_add_ie(ies, len, sizeof(ies), 0x06, c->allstar_node, (uint8_t)strlen(c->allstar_node));
            len = iax_add_ie(ies, len, sizeof(ies), 0x10, md5hex, 32); // MD5_RESULT
            len = iax_add_ie(ies, len, sizeof(ies), 0x13, &refresh_be, 2);
            iax_send_full(net, &src, net->iax_reg_callno, src_call, ts + 10, net->iax_reg_oseq++, (uint8_t)(oseq + 1), 6, 13, ies, len);
        } else if (ftype == 6 && sub == 15 /*REGACK*/ && dst_call == net->iax_reg_callno) {
            net->iax_registered = 1;
            snprintf(net->iax_reg_status, sizeof(net->iax_reg_status), "Registered (AllStar Node %s)", c->allstar_node);
            iax_send_full(net, &src, net->iax_reg_callno, src_call, ts, net->iax_reg_oseq, (uint8_t)(oseq + 1), 6, 4 /*ACK*/, NULL, 0);
        } else if (ftype == 6 && sub == 16 /*REGREJ*/ && dst_call == net->iax_reg_callno) {
            net->iax_registered = 0;
            snprintf(net->iax_reg_status, sizeof(net->iax_reg_status), "Registration rejected (check Node # / password)");
        } else {
            // Match active peer for CALLTOKEN/ACCEPT/AUTHREQ/REJECT/ANSWER/KEY/UNKEY/PING/LAGRQ/VNAK/HANGUP/TEXT/VOICE.
            // Strict dst_call match prevents a delayed/retransmitted HANGUP from a previous call to the same node
            // from tearing down a freshly opened call on the same IP:port!
            int matched = 0;
            for (int i = 0; i < ASL_MAX_PEERS; ++i) {
                AllstarPeer* p = &net->peers[i];
                if (!p->active || p->network != PEER_NET_ALLSTAR) continue;
                int match_calltoken = (!p->established && dst_call == 0 && ftype == 6 && sub == 40 &&
                                       p->addr.sin_addr.s_addr == src.sin_addr.s_addr &&
                                       p->addr.sin_port == src.sin_port);
                if (dst_call == p->local_callno || match_calltoken) {
                    matched = 1;
                    p->last_rx_at = now;

                    // Handle IAX2 CALLTOKEN (sub=40): extract IE 0x36 and resend NEW with oseq=0, dc=0!
                    if (ftype == 6 && sub == 40 /*CALLTOKEN*/) {
                        uint8_t tok[96]; uint8_t tok_len = 0;
                        for (ssize_t off = 12; off + 2 <= n; ) {
                            uint8_t ie = buf[off], ilen = buf[off + 1];
                            if (off + 2 + ilen > n) break;
                            if (ie == 0x36 && ilen <= sizeof(tok)) {
                                memcpy(tok, buf + off + 2, ilen);
                                tok_len = ilen;
                            }
                            off += 2 + ilen;
                        }
                        if (tok_len > 0) {
                            memcpy(p->calltoken, tok, tok_len);
                            p->calltoken_len = tok_len;
                            p->oseq = 0;
                            p->iseq = 0;
                            p->remote_callno = 0;
                            memset(p->txq, 0, sizeof(p->txq));
                            p->new_sent_ms = asl_now_ms();
                            p->new_retries = 0;
                            uint8_t ies[360];
                            size_t len = iax_build_new_ies(ies, sizeof(ies), c, p->node, tok, tok_len);
                            iax_send_full(net, &p->addr, p->local_callno, 0, 0, p->oseq++, 0, 6, 1 /*NEW*/, ies, len);
                            fprintf(stderr, "allstar: IAX2 CALLTOKEN (%u B) -> resending NEW to node %s\n",
                                    (unsigned)tok_len, p->node);
                        }
                        break;
                    }

                    // Normal call-associated full frame: update remote_callno & ACK our queued outgoing frames
                    p->remote_callno = src_call;
                    iax_peer_ack_up_to(p, rx_iseq);

                    // RFC 5456 §7.1: ACK(4), INVAL(10), VNAK(18), TXCNT(25), TXACC(26) do NOT consume iseq and are NOT ACKed
                    int no_seq = (ftype == 6 && (sub == 4 || sub == 10 || sub == 18 || sub == 25 || sub == 26));
                    if (ftype == 6 && sub == 18 /*VNAK*/) {
                        fprintf(stderr, "allstar: IAX2 VNAK from node %s (peer wants oseq=%u, our oseq=%u) -> retransmitting\n",
                                p->node, (unsigned)rx_iseq, (unsigned)p->oseq);
                        iax_peer_retransmit_from(net, p, rx_iseq);
                        break;
                    }
                    if (no_seq) {
                        break;
                    }

                    // Strict RFC 5456 sequence check: never rewind iseq on retransmitted duplicates,
                    // and send VNAK on out-of-order gaps so the peer retransmits the missing frame!
                    int8_t seq_diff = (int8_t)(oseq - p->iseq);
                    if (seq_diff < 0) {
                        // Retransmitted / duplicate full frame: re-ACK with our current iseq & skip re-processing
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                        break;
                    }
                    if (seq_diff > 0) {
                        // Missing earlier full frame: request retransmit via VNAK without advancing iseq
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 18 /*VNAK*/, NULL, 0);
                        break;
                    }
                    p->iseq = (uint8_t)(p->iseq + 1);

                    if (ftype == 6 && sub == 7 /*ACCEPT*/) {
                        uint32_t acc_fmt = 0, acc_cap = 0;
                        for (ssize_t off = 12; off + 2 <= n; ) {
                            uint8_t ie = buf[off], ilen = buf[off + 1];
                            if (off + 2 + ilen > n) break;
                            if (ie == 0x09 && ilen == 4) {
                                acc_fmt = ((uint32_t)buf[off+2] << 24) | ((uint32_t)buf[off+3] << 16) |
                                          ((uint32_t)buf[off+4] << 8)  | (uint32_t)buf[off+5];
                            } else if (ie == 0x08 && ilen == 4) {
                                acc_cap = ((uint32_t)buf[off+2] << 24) | ((uint32_t)buf[off+3] << 16) |
                                          ((uint32_t)buf[off+4] << 8)  | (uint32_t)buf[off+5];
                            }
                            off += 2 + ilen;
                        }
                        p->established = 1;
                        p->last_link_tx_at = now;
                        net->last_link_alert[0] = '\0';
                        if (asl_codec_is_supported(acc_fmt)) {
                            p->codec_fmt = acc_fmt;
                            p->codec_mismatch = 0;
                            p->codec_warn[0] = '\0';
                            net->last_codec_warn[0] = '\0';
                        } else if (acc_fmt == 0 && acc_cap != 0) {
                            uint32_t picked = asl_codec_pick_best(acc_cap);
                            if (picked) {
                                p->codec_fmt = picked;
                                p->codec_mismatch = 0;
                                p->codec_warn[0] = '\0';
                            } else {
                                p->codec_fmt = 0;
                                char wmsg[96];
                                snprintf(wmsg, sizeof(wmsg), "Codec not supported by node %.23s (cap 0x%04X)", p->node, acc_cap);
                                asl_set_codec_warn(net, p, wmsg);
                            }
                        } else if (acc_fmt != 0) {
                            p->codec_fmt = 0;
                            char wmsg[96];
                            snprintf(wmsg, sizeof(wmsg), "Unsupported codec (0x%04X) negotiated by node %.23s", acc_fmt, p->node);
                            asl_set_codec_warn(net, p, wmsg);
                        }
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                        fprintf(stderr, "allstar: IAX2 ACCEPT from node %s (rcall=%u, codec=%s %d kbps, raw=0x%04X)\n",
                                p->node, (unsigned)src_call, asl_codec_name(p->codec_fmt), asl_codec_kbps(p->codec_fmt), acc_fmt);
                    } else if (ftype == 6 && sub == 8 /*AUTHREQ*/) {
                        // MD5 AUTHREP if peer asks for challenge-response
                        char chal[64] = "";
                        uint16_t ameth = 0;
                        for (ssize_t off = 12; off + 2 <= n; ) {
                            uint8_t ie = buf[off], ilen = buf[off + 1];
                            if (off + 2 + ilen > n) break;
                            if (ie == 0x0F && ilen < sizeof(chal)) { memcpy(chal, buf + off + 2, ilen); chal[ilen] = '\0'; }
                            if (ie == 0x0E && ilen == 2) { ameth = (uint16_t)((buf[off+2] << 8) | buf[off+3]); }
                            off += 2 + ilen;
                        }
                        fprintf(stderr, "allstar: IAX2 AUTHREQ from node %s (methods=0x%04X)\n", p->node, (unsigned)ameth);
                        char combo[200], md5hex[33];
                        snprintf(combo, sizeof(combo), "%s%s", chal, c->allstar_password);
                        asl_md5_hex((const uint8_t*)combo, strlen(combo), md5hex);
                        uint8_t ies[64];
                        size_t len = iax_add_ie(ies, 0, sizeof(ies), 0x10, md5hex, 32);
                        iax_peer_send_reliable(net, p, ts + 10, 6, 9 /*AUTHREP*/, ies, len);
                    } else if (ftype == 6 && sub == 6 /*REJECT*/) {
                        char cause[64] = "rejected";
                        uint8_t causecode = 0;
                        for (ssize_t off = 12; off + 2 <= n; ) {
                            uint8_t ie = buf[off], ilen = buf[off + 1];
                            if (off + 2 + ilen > n) break;
                            if (ie == 0x16 && ilen < sizeof(cause)) { memcpy(cause, buf + off + 2, ilen); cause[ilen] = '\0'; }
                            if (ie == 0x2A && ilen == 1) { causecode = buf[off + 2]; }
                            off += 2 + ilen;
                        }
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                        fprintf(stderr, "allstar: IAX2 REJECT from node %s (%s, code=%u)\n", p->node, cause, (unsigned)causecode);
                        if (strstr(cause, "codec") || strstr(cause, "Codec") || strstr(cause, "format") || strstr(cause, "compat")) {
                            char wmsg[128];
                            snprintf(wmsg, sizeof(wmsg), "Node %.23s rejected call: no common audio codec detected (%.50s)", p->node, cause);
                            asl_set_codec_warn(net, NULL, wmsg);
                        } else {
                            char amsg[160];
                            snprintf(amsg, sizeof(amsg), "Node %.23s rejected connection: %.60s (code %u)", p->node, cause, (unsigned)causecode);
                            asl_set_link_alert(net, amsg);
                        }
                        asl_codec_ctx_destroy(&p->codec_ctx);
                        p->active = 0;
                    } else if (ftype == 6 && sub == 2 /*PING*/) {
                        iax_peer_send_reliable(net, p, ts, 6, 3 /*PONG*/, NULL, 0);
                    } else if (ftype == 6 && sub == 11 /*LAGRQ*/) {
                        iax_peer_send_reliable(net, p, ts, 6, 12 /*LAGRP*/, NULL, 0);
                    } else if (ftype == 6 && sub == 5 /*HANGUP*/) {
                        char cause[64] = "";
                        uint8_t causecode = 0;
                        for (ssize_t off = 12; off + 2 <= n; ) {
                            uint8_t ie = buf[off], ilen = buf[off + 1];
                            if (off + 2 + ilen > n) break;
                            if (ie == 0x16 && ilen < sizeof(cause)) { memcpy(cause, buf + off + 2, ilen); cause[ilen] = '\0'; }
                            if (ie == 0x2A && ilen == 1) { causecode = buf[off + 2]; }
                            off += 2 + ilen;
                        }
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                        fprintf(stderr, "allstar: IAX2 HANGUP from node %s (%s, code=%u, dur=%lds, oseq=%u, iseq=%u)\n",
                                p->node, cause[0] ? cause : "normal", (unsigned)causecode,
                                (long)(now - p->connected_at), (unsigned)p->oseq, (unsigned)p->iseq);
                        asl_codec_ctx_destroy(&p->codec_ctx);
                        p->active = 0;
                    } else if (ftype == 4 /*CONTROL*/) {
                        // ACK every Asterisk CONTROL frame (ANSWER, RINGING, RADIO_KEY, RADIO_UNKEY, STOP_SOUNDS)!
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                        if (sub == 4 /*AST_CONTROL_ANSWER*/) {
                            p->established = 1;
                            fprintf(stderr, "allstar: IAX2 ANSWER from node %s — link LIVE!\n", p->node);
                            iax_peer_send_app_rpt_hello(net, p);
                        } else if (sub == 12 /*AST_CONTROL_RADIO_KEY*/) {
                            p->seen_radio_ctrl = 1;
                            p->remote_ptt = 1;
                            p->keyed = 1;
                            p->last_audio_at = now;
                            fprintf(stderr, "allstar: remote RADIO_KEY from node %s\n", p->node);
                        } else if (sub == 13 /*AST_CONTROL_RADIO_UNKEY*/) {
                            p->seen_radio_ctrl = 1;
                            p->remote_ptt = 0;
                            p->speech_hang_until_ms = 0; // Stop accepting trailing keepalive silence while buffered speech finishes!
                            p->keyed = 0;
                            fprintf(stderr, "allstar: remote RADIO_UNKEY from node %s\n", p->node);
                        }
                    } else if (ftype == 7 /*TEXT*/) {
                        // ACK app_rpt TEXT telemetry ("!NEWKEY1!", "!NEWKEY!", "L ...", "!!DISCONNECT!!", etc.)
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                        if (n > 12) {
                            char tmsg[128];
                            size_t tl = (size_t)(n - 12);
                            if (tl >= sizeof(tmsg)) tl = sizeof(tmsg) - 1;
                            memcpy(tmsg, buf + 12, tl);
                            tmsg[tl] = '\0';
                            if (strcmp(tmsg, "!NEWKEY!") == 0) {
                                static const char NEWKEY[] = "!NEWKEY!";
                                uint32_t tx_ts = asl_now_ms() - p->ts_base_ms;
                                iax_peer_send_reliable(net, p, tx_ts, 7 /*TEXT*/, 0, (const uint8_t*)NEWKEY, sizeof(NEWKEY));
                            } else if (strcmp(tmsg, "!!DISCONNECT!!") == 0) {
                                fprintf(stderr, "allstar: remote TEXT !!DISCONNECT!! from node %s\n", p->node);
                            }
                        }
                    } else if (ftype == 2 /*VOICE*/ && n > 12) {
                        uint32_t vfmt = iax_decode_sub_fmt(sub);
                        p->established = 1;
                        if (asl_codec_is_supported(vfmt)) {
                            if (p->codec_fmt != vfmt) {
                                fprintf(stderr, "allstar: active codec for node %s -> %s (%d kbps)\n",
                                        p->node, asl_codec_name(vfmt), asl_codec_kbps(vfmt));
                            }
                            p->codec_fmt = vfmt;
                            p->codec_mismatch = 0;
                            p->codec_warn[0] = '\0';
                            net->last_codec_warn[0] = '\0';
                            peer_push_pcm(p, vfmt, buf + 12, (int)(n - 12));
                        } else {
                            char wmsg[96];
                            snprintf(wmsg, sizeof(wmsg), "Unsupported voice codec (0x%04X) received from node %.23s", vfmt, p->node);
                            asl_set_codec_warn(net, p, wmsg);
                        }
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                    } else {
                        // ACK any other unknown reliable full frame so Asterisk never drops the call on retransmit!
                        iax_send_full(net, &src, p->local_callno, src_call, ts, p->oseq, p->iseq, 6, 4 /*ACK*/, NULL, 0);
                    }
                    break;
                }
            }
            if (!matched && ftype == 6 && sub == 1 /*INBOUND NEW*/) {
                char called_num[32] = "", calling_num[32] = "", calling_name[48] = "";
                uint32_t caller_cap = 0, caller_fmt = 0;
                for (ssize_t off = 12; off + 2 <= n; ) {
                    uint8_t ie = buf[off], ilen = buf[off + 1];
                    if (off + 2 + ilen > n) break;
                    if (ie == 0x01 && ilen < sizeof(called_num))   { memcpy(called_num,   buf + off + 2, ilen); called_num[ilen]   = '\0'; }
                    if (ie == 0x02 && ilen < sizeof(calling_num))  { memcpy(calling_num,  buf + off + 2, ilen); calling_num[ilen]  = '\0'; }
                    if (ie == 0x04 && ilen < sizeof(calling_name)) { memcpy(calling_name, buf + off + 2, ilen); calling_name[ilen] = '\0'; }
                    if (ie == 0x08 && ilen == 4) {
                        caller_cap = ((uint32_t)buf[off+2] << 24) | ((uint32_t)buf[off+3] << 16) |
                                     ((uint32_t)buf[off+4] << 8)  | (uint32_t)buf[off+5];
                    }
                    if (ie == 0x09 && ilen == 4) {
                        caller_fmt = ((uint32_t)buf[off+2] << 24) | ((uint32_t)buf[off+3] << 16) |
                                     ((uint32_t)buf[off+4] << 8)  | (uint32_t)buf[off+5];
                    }
                    off += 2 + ilen;
                }
                uint32_t offered_mask = caller_cap | caller_fmt;
                if (offered_mask == 0U) offered_mask = ASL_FMT_ULAW;
                uint32_t chosen_fmt = asl_codec_pick_best(offered_mask);
                char ip_s[32] = "";
                inet_ntop(AF_INET, &src.sin_addr, ip_s, sizeof(ip_s));
                if (!c->allstar_enabled || !c->allstar_allow_inbound) {
                    const char* cause = "Inbound connections disabled";
                    uint8_t ies[64];
                    size_t len = iax_add_ie(ies, 0, sizeof(ies), 0x16, cause, (uint8_t)strlen(cause));
                    iax_send_full(net, &src, 1, src_call, ts, 0, (uint8_t)(oseq + 1), 6, 6 /*REJECT*/, ies, len);
                    fprintf(stderr, "allstar: INBOUND IAX2 NEW from %s (%s:%u) -> REJECTED (inbound disabled)\n",
                            calling_num[0] ? calling_num : "unknown", ip_s, (unsigned)ntohs(src.sin_port));
                } else if (c->allstar_node[0] && called_num[0] && strcmp(called_num, c->allstar_node) != 0) {
                    const char* cause = "Unknown node";
                    uint8_t ies[64];
                    size_t len = iax_add_ie(ies, 0, sizeof(ies), 0x16, cause, (uint8_t)strlen(cause));
                    iax_send_full(net, &src, 1, src_call, ts, 0, (uint8_t)(oseq + 1), 6, 6 /*REJECT*/, ies, len);
                    fprintf(stderr, "allstar: INBOUND IAX2 NEW for '%s' from %s (%s) -> REJECTED (node mismatch)\n",
                            called_num, calling_num[0] ? calling_num : "unknown", ip_s);
                } else if (chosen_fmt == 0U) {
                    const char* cause = "Unable to negotiate codec";
                    uint8_t ies[64];
                    size_t len = iax_add_ie(ies, 0, sizeof(ies), 0x16, cause, (uint8_t)strlen(cause));
                    iax_send_full(net, &src, 1, src_call, ts, 0, (uint8_t)(oseq + 1), 6, 6 /*REJECT*/, ies, len);
                    snprintf(net->last_codec_warn, sizeof(net->last_codec_warn),
                             "Inbound node %s offered no supported codec (cap=0x%04X)",
                             calling_num[0] ? calling_num : ip_s, offered_mask);
                    fprintf(stderr, "allstar: %s -> REJECTED\n", net->last_codec_warn);
                } else {
                    int slot = -1;
                    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
                        if (!net->peers[i].active) { slot = i; break; }
                    }
                    if (slot < 0) {
                        const char* cause = "Node busy";
                        uint8_t ies[64];
                        size_t len = iax_add_ie(ies, 0, sizeof(ies), 0x16, cause, (uint8_t)strlen(cause));
                        iax_send_full(net, &src, 1, src_call, ts, 0, (uint8_t)(oseq + 1), 6, 6 /*REJECT*/, ies, len);
                        fprintf(stderr, "allstar: INBOUND IAX2 NEW from %s (%s) -> REJECTED (max peers)\n",
                                calling_num[0] ? calling_num : "unknown", ip_s);
                    } else {
                        AllstarPeer* p = &net->peers[slot];
                        asl_codec_ctx_destroy(&p->codec_ctx);
                        memset(p, 0, sizeof(*p));
                        asl_codec_ctx_init(&p->codec_ctx);
                        net->last_codec_warn[0] = '\0';
                        p->active        = 1;
                        p->network       = PEER_NET_ALLSTAR;
                        p->monitor_only  = 0;
                        p->established   = 1;
                        p->codec_fmt     = chosen_fmt;
                        p->addr          = src;
                        p->local_callno  = net->next_callno++;
                        if (net->next_callno > 16000) net->next_callno = 100;
                        p->remote_callno = src_call;
                        p->oseq          = 0;
                        p->iseq          = (uint8_t)(oseq + 1);
                        p->ts_base_ms    = asl_now_ms();
                        p->connected_at  = now;
                        p->last_rx_at    = now;
                        p->last_ping_at  = now;
                        const char* cnode = calling_num[0] ? calling_num : ip_s;
                        snprintf(p->node, sizeof(p->node), "%.23s", cnode);
                        if (calling_name[0]) snprintf(p->label, sizeof(p->label), "%.40s (in)", calling_name);
                        else                 snprintf(p->label, sizeof(p->label), "Inbound %.32s", cnode);

                        // 1. IAX2 ACCEPT with highest-quality negotiated codec (SLIN > ULAW > ALAW > G726 > AAL2 > ADPCM > GSM)
                        uint8_t ies[32];
                        uint32_t fmt_be = htonl(chosen_fmt);
                        size_t len = iax_add_ie(ies, 0, sizeof(ies), 0x09, &fmt_be, 4);
                        iax_peer_send_reliable(net, p, 10, 6, 7 /*ACCEPT*/, ies, len);
                        // 2. IAX2 CONTROL ANSWER (4)
                        iax_peer_send_reliable(net, p, 20, 4, 4 /*ANSWER*/, NULL, 0);
                        // 3. app_rpt "!NEWKEY1!" handshake + initial "L ..." link telemetry
                        iax_peer_send_app_rpt_hello(net, p);
                        fprintf(stderr, "allstar: INBOUND IAX2 NEW from node %s (%s:%u) -> ACCEPTED (%s %d kbps, lcall=%u rcall=%u)\n",
                                p->node, ip_s, (unsigned)ntohs(src.sin_port),
                                asl_codec_name(chosen_fmt), asl_codec_kbps(chosen_fmt),
                                (unsigned)p->local_callno, (unsigned)src_call);
                    }
                }
            }
        }
    }

    // Periodic RFC 5456 NEW retransmission / connect timeout + 20s keepalive PING + undetected-codec warning
    uint32_t now_ms = asl_now_ms();
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        AllstarPeer* p = &net->peers[i];
        if (!p->active || p->network != PEER_NET_ALLSTAR) continue;
        if (!p->established) {
            if ((uint32_t)(now_ms - p->new_sent_ms) >= 1500U) {
                char ip_s[32] = "";
                inet_ntop(AF_INET, &p->addr.sin_addr, ip_s, sizeof(ip_s));
                unsigned port = (unsigned)ntohs(p->addr.sin_port);
                if (p->new_retries < 3) {
                    p->new_retries++;
                    p->new_sent_ms = now_ms;
                    uint8_t ies[360];
                    size_t len = iax_build_new_ies(ies, sizeof(ies), c, p->node,
                                                   p->calltoken_len ? p->calltoken : NULL, p->calltoken_len);
                    iax_send_full(net, &p->addr, p->local_callno, 0, 0, 0 /*oseq=0 retransmit*/, 0, 6, 1 /*NEW*/, ies, len);
                    fprintf(stderr, "allstar: IAX2 NEW retry %d/3 -> node %s (%s:%u, call=%u)\n",
                            p->new_retries, p->node, ip_s, port, (unsigned)p->local_callno);
                } else {
                    char amsg[160];
                    snprintf(amsg, sizeof(amsg),
                             "No response from node %.23s (%s:%u) — timed out (offline, firewalled, or unreachable)",
                             p->node, ip_s, port);
                    asl_set_link_alert(net, amsg);
                    fprintf(stderr, "allstar: IAX2 TIMEOUT -> node %s (%s:%u) after 4 attempts\n", p->node, ip_s, port);
                    asl_codec_ctx_destroy(&p->codec_ctx);
                    p->active = 0;
                }
            }
            continue;
        }
        if (p->established && !asl_codec_is_supported(p->codec_fmt) && !p->codec_warn[0] && (now - p->connected_at) >= 3) {
            char wmsg[96];
            snprintf(wmsg, sizeof(wmsg), "No audio codec detected from node %.23s", p->node);
            asl_set_codec_warn(net, p, wmsg);
        }
        if (!p->established || !p->remote_callno) continue;

        // Retransmit any unACKed reliable outgoing Full Frames (RFC 5456 backoff: 1s, 2s, 4s, 4s)
        for (int k = 0; k < ASL_IAX_TXQ_SIZE; ++k) {
            IaxTxFrame* f = &p->txq[k];
            if (!f->active) continue;
            uint32_t wait_ms = (f->retries == 0) ? 1000U : (f->retries == 1 ? 2000U : 4000U);
            if ((uint32_t)(now_ms - f->sent_ms) >= wait_ms) {
                if (f->retries < 4) {
                    f->retries++;
                    f->sent_ms = now_ms;
                    iax_send_full_ex(net, &p->addr, p->local_callno, p->remote_callno, f->ts,
                                     f->oseq, p->iseq, f->ftype, f->sub,
                                     f->plen ? f->payload : NULL, f->plen, 1);
                } else {
                    f->active = 0;
                }
            }
        }

        // Send app_rpt "!NEWKEY1!" + periodic "L ..." link telemetry every 15 s
        // (satisfies HamVoIP / app_rpt 46-second "No link messages" watchdog!)
        if (!p->sent_link_text && (now - p->connected_at) >= 2) {
            iax_peer_send_app_rpt_hello(net, p);
        } else if (p->sent_link_text && (now - p->last_link_tx_at) >= 15) {
            iax_peer_send_linklist(net, p);
        }

        if (now - p->last_ping_at >= 20) {
            p->last_ping_at = now;
            iax_peer_send_reliable(net, p, now_ms - p->ts_base_ms, 6, 2 /*PING*/, NULL, 0);
        }
    }

    // 2. Unified EchoLink RTP (5198) + RTCP SDES/BYE (5199) handler (Direct UDP + Proxied TCP:8100)
    // Helper inline lambda-style loop over both direct UDP sockets and proxied rx_q:
    for (int src_mode = 0; src_mode < 3; ++src_mode) {
        for (;;) {
            uint32_t sip = 0;
            int is_ctrl = 0;
            int pkt_len = 0;
            if (src_mode == 0) {
                if (net->el_rtp_sock < 0) break;
                slen = sizeof(src);
                ssize_t n = recvfrom(net->el_rtp_sock, buf, sizeof(buf), 0, (struct sockaddr*)&src, &slen);
                if (n <= 0) break;
                sip = src.sin_addr.s_addr; is_ctrl = 0; pkt_len = (int)n;
            } else if (src_mode == 1) {
                if (net->el_rtcp_sock < 0) break;
                slen = sizeof(src);
                ssize_t n = recvfrom(net->el_rtcp_sock, buf, sizeof(buf), 0, (struct sockaddr*)&src, &slen);
                if (n <= 0) break;
                sip = src.sin_addr.s_addr; is_ctrl = 1; pkt_len = (int)n;
            } else {
                ElUdpPkt qpkt;
                if (!el_pop_rx_udp(&net->el, &qpkt)) break;
                sip = qpkt.src_ip; is_ctrl = qpkt.is_ctrl; pkt_len = (int)qpkt.len;
                memcpy(buf, qpkt.data, (size_t)pkt_len);
            }

            if (is_ctrl) {
                int is_sdes = 0, is_bye = 0;
                char rcall[24] = "";
                if (el_parse_rtcp_pkt(buf, pkt_len, &is_sdes, &is_bye, rcall, sizeof(rcall)) != 0) continue;
                AllstarPeer* mp = NULL;
                for (int i = 0; i < ASL_MAX_PEERS; ++i) {
                    if (net->peers[i].active && net->peers[i].network == PEER_NET_ECHOLINK &&
                        net->peers[i].addr.sin_addr.s_addr == sip) {
                        mp = &net->peers[i];
                        break;
                    }
                }
                if (is_bye && mp) {
                    fprintf(stderr, "echolink: RTCP BYE from %s (#%s) — disconnected\n", mp->callsign, mp->node);
                    asl_codec_ctx_destroy(&mp->codec_ctx);
                    mp->active = 0;
                } else if (is_sdes) {
                    if (mp) {
                        int was_est = mp->established;
                        mp->established = 1;
                        mp->last_rx_at  = now;
                        if (rcall[0]) snprintf(mp->callsign, sizeof(mp->callsign), "%.23s", rcall);
                        if (!was_est) {
                            net->last_link_alert[0] = '\0';
                            fprintf(stderr, "echolink: RTCP SDES from %s (#%s) — QSO LIVE!\n", mp->callsign, mp->node);
                        }
                        if (!mp->el_sent_info) {
                            mp->el_sent_info = 1;
                            char info[128];
                            int ilen = snprintf(info, sizeof(info), "oNDATA\rLibreNode %s\r%s\r",
                                                c->echolink_callsign, c->echolink_location);
                            (void)el_send_udp(&net->el, 0, sip, info, (size_t)(ilen + 1));
                        }
                    } else if (c->echolink_enabled && c->echolink_allow_inbound) {
                        // Accept inbound EchoLink SDES only if sender IP is verified in live directory
                        ElStation st_in;
                        int verified = 0;
                        pthread_mutex_lock(&net->el.lock);
                        for (int k = 0; k < net->el.station_cnt; ++k) {
                            if (net->el.stations[k].ip_net == sip) {
                                st_in = net->el.stations[k];
                                verified = 1;
                                break;
                            }
                        }
                        pthread_mutex_unlock(&net->el.lock);
                        int slot = -1;
                        if (verified) {
                            for (int i = 0; i < ASL_MAX_PEERS; ++i) {
                                if (!net->peers[i].active) { slot = i; break; }
                            }
                        }
                        if (verified && slot >= 0) {
                            AllstarPeer* np = &net->peers[slot];
                            asl_codec_ctx_destroy(&np->codec_ctx);
                            memset(np, 0, sizeof(*np));
                            asl_codec_ctx_init(&np->codec_ctx);
                            np->active      = 1;
                            np->established = 1;
                            np->network     = PEER_NET_ECHOLINK;
                            np->codec_fmt   = ASL_FMT_GSM;
                            np->addr.sin_family = AF_INET;
                            np->addr.sin_addr.s_addr = sip;
                            np->addr.sin_port = htons(5198);
                            np->connected_at = now;
                            np->last_rx_at   = now;
                            np->el_last_sdes_tx = now;
                            const char* in_cs = rcall[0] ? rcall : st_in.callsign;
                            snprintf(np->callsign, sizeof(np->callsign), "%.23s", in_cs);
                            snprintf(np->node, sizeof(np->node), "%u", (unsigned)st_in.node_id);
                            snprintf(np->label, sizeof(np->label), "%.23s (in)", in_cs);
                            uint8_t sdes[192];
                            int slen = el_build_sdes_pkt(sdes, sizeof(sdes), c->echolink_callsign, c->echolink_location);
                            if (slen > 0) (void)el_send_udp(&net->el, 1, sip, sdes, (size_t)slen);
                            fprintf(stderr, "echolink: INBOUND QSO accepted from %s (#%s)\n", np->callsign, np->node);
                        }
                    }
                }
            } else if (pkt_len > 12) {
                // UDP 5198 Audio packet (0xC0 PT=3 GSM 4-frame, or 0x80 PT=0 PCMU fallback)
                for (int i = 0; i < ASL_MAX_PEERS; ++i) {
                    AllstarPeer* p = &net->peers[i];
                    if (p->active && p->network == PEER_NET_ECHOLINK && p->addr.sin_addr.s_addr == sip) {
                        p->last_rx_at = now;
                        if (buf[0] == 0xC0 && (buf[1] & 0x7F) == 3) {
                            p->established = 1;
                            p->codec_fmt   = ASL_FMT_GSM;
                            for (int off = 12; off + 33 <= pkt_len; off += 33) {
                                peer_push_pcm(p, ASL_FMT_GSM, buf + off, 33);
                            }
                        } else if ((buf[0] & 0xC0) == 0x80 && (buf[1] & 0x7F) == 0) {
                            p->established = 1;
                            p->codec_fmt   = ASL_FMT_ULAW;
                            peer_push_pcm(p, ASL_FMT_ULAW, buf + 12, pkt_len - 12);
                        }
                        break;
                    }
                }
            }
        }
    }

    // Periodic EchoLink RTCP SDES connect retry (2s x 5 = 10s timeout) & 10s keepalive + 35s RX timeout
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        AllstarPeer* p = &net->peers[i];
        if (!p->active || p->network != PEER_NET_ECHOLINK) continue;
        if (!p->established) {
            if (now - p->el_last_sdes_tx >= 2) {
                if (p->el_sdes_retries < 4) {
                    p->el_sdes_retries++;
                    p->el_last_sdes_tx = now;
                    uint8_t sdes[192];
                    int slen = el_build_sdes_pkt(sdes, sizeof(sdes), c->echolink_callsign, c->echolink_location);
                    if (slen > 0) (void)el_send_udp(&net->el, 1, p->addr.sin_addr.s_addr, sdes, (size_t)slen);
                } else {
                    char amsg[160];
                    snprintf(amsg, sizeof(amsg),
                             "EchoLink %.23s (#%.15s) did not respond — try Rotate Proxy or Auto Public Proxy if behind NAT/CGNAT",
                             p->callsign, p->node);
                    fprintf(stderr, "echolink: RTCP SDES TIMEOUT -> %s (#%s) after 5 attempts\n", p->callsign, p->node);
                    asl_set_link_alert(net, amsg);
                    asl_codec_ctx_destroy(&p->codec_ctx);
                    p->active = 0;
                }
            }
        } else {
            if (now - p->el_last_sdes_tx >= 10) {
                p->el_last_sdes_tx = now;
                uint8_t sdes[192];
                int slen = el_build_sdes_pkt(sdes, sizeof(sdes), c->echolink_callsign, c->echolink_location);
                if (slen > 0) (void)el_send_udp(&net->el, 1, p->addr.sin_addr.s_addr, sdes, (size_t)slen);
            }
            if (now - p->last_rx_at >= 45) {
                fprintf(stderr, "echolink: %s (#%s) timed out (45s no RTCP keepalive)\n", p->callsign, p->node);
                asl_codec_ctx_destroy(&p->codec_ctx);
                p->active = 0;
            }
        }
    }

    // Drop stale peer keyed flags after 1 s of silence
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        if (net->peers[i].active && net->peers[i].keyed && (now - net->peers[i].last_audio_at) >= 1) {
            net->peers[i].keyed = 0;
        }
    }
}

// Return maximum queued incoming PCM samples across active peers (for jitter-buffer prefill)
static int allstar_net_rx_avail(const AllstarNet* net) {
    int max_avail = 0;
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        const AllstarPeer* p = &net->peers[i];
        if (!p->active) continue;
        int avail = (p->rx_head - p->rx_tail + 4096) % 4096;
        if (avail > max_avail) max_avail = avail;
    }
    return max_avail;
}

// Mix up to nsamples of incoming peer audio into dst; returns actual sample count (0 if none)
static int allstar_net_mix_rx_audio(AllstarNet* net, int16_t* dst, int nsamples) {
    int32_t acc[384];
    if (nsamples <= 0) return 0;
    if (nsamples > 384) nsamples = 384;
    memset(acc, 0, sizeof(int32_t) * (size_t)nsamples);
    int max_take = 0;
    for (int i = 0; i < ASL_MAX_PEERS; ++i) {
        AllstarPeer* p = &net->peers[i];
        if (!p->active) continue;
        int avail = (p->rx_head - p->rx_tail + 4096) % 4096;
        if (avail <= 0) continue;
        int take = (avail < nsamples) ? avail : nsamples;
        if (take > max_take) max_take = take;
        for (int k = 0; k < take; ++k) {
            acc[k] += (int32_t)p->rx_buf[p->rx_tail];
            p->rx_tail = (p->rx_tail + 1) % 4096;
        }
    }
    if (max_take <= 0) return 0;
    for (int k = 0; k < max_take; ++k) {
        int32_t v = acc[k];
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        dst[k] = (int16_t)v;
    }
    return max_take;
}

#endif // ALLSTAR_NET_H
