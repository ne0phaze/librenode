// ============================================================================
// test_echolink.c — End-to-End Loopback Verification for LibreNode EchoLink
// ============================================================================
// Verifies:
//   1. proxylist.jsp HTML parsing (Ready vs Busy + "no -L/-R" link filter)
//   2. EchoLink Directory @@@...+++ parser + Auto Node-# discovery + lookup
//   3. RTCP SDES & BYE compound packet encoding/decoding
//   4. Live loopback EchoLink Proxy (TCP:8100 MD5 challenge-response) +
//      tunneled Directory TCP:5200 ONLINE & "s" station sync +
//      tunneled RTCP SDES handshake + 144-byte 0xC0/PT=3 4-frame GSM audio!
// ============================================================================
#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../sw/allstar_net.h"

typedef struct {
    int      listen_fd;
    uint16_t port;
    int      auth_ok;
    int      saw_online;
    int      saw_list;
    int      saw_sdes;
    int      saw_gsm_audio;
    int      saw_bye;
    volatile int stop;
} MockProxy;

static void mock_send_block(int fd, uint8_t type, uint32_t ip_net, const void* data, uint32_t len) {
    uint8_t hdr[9];
    hdr[0] = type;
    memcpy(hdr + 1, &ip_net, 4);
    hdr[5] = (uint8_t)(len & 0xFF);
    hdr[6] = (uint8_t)((len >> 8) & 0xFF);
    hdr[7] = (uint8_t)((len >> 16) & 0xFF);
    hdr[8] = (uint8_t)((len >> 24) & 0xFF);
    if (write(fd, hdr, 9) != 9) return;
    if (len > 0 && data) { if (write(fd, data, len) != (ssize_t)len) return; }
}

static int mock_read_exact(int fd, void* buf, size_t len) {
    uint8_t* p = (uint8_t*)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, p + off, len - off);
        if (n <= 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static void* mock_proxy_thread(void* arg) {
    MockProxy* mp = (MockProxy*)arg;
    struct timeval tv = {5, 0};
    setsockopt(mp->listen_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    int cfd = accept(mp->listen_fd, NULL, NULL);
    if (cfd < 0) return NULL;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    // 1. Send 8-byte ASCII nonce
    const char nonce[] = "A1B2C3D4";
    if (write(cfd, nonce, 8) != 8) { close(cfd); return NULL; }

    // 2. Read "<CALLSIGN>\n" + 16-byte raw MD5(UPPER("MyProxyPw") + nonce)
    char call[32] = "";
    size_t ci = 0;
    while (ci + 1 < sizeof(call)) {
        char ch = 0;
        if (read(cfd, &ch, 1) != 1) { close(cfd); return NULL; }
        if (ch == '\n') break;
        call[ci++] = ch;
    }
    call[ci] = '\0';
    uint8_t got_dig[16], exp_dig[16];
    if (mock_read_exact(cfd, got_dig, 16) != 0) { close(cfd); return NULL; }
    const char* combo = "MYPROXYPWA1B2C3D4";
    asl_md5_raw((const uint8_t*)combo, strlen(combo), exp_dig);
    if (strcmp(call, "N0TEST-L") == 0 && memcmp(got_dig, exp_dig, 16) == 0) {
        mp->auth_ok = 1;
    } else {
        uint8_t bad = ELP_SYS_BAD_PASSWORD;
        mock_send_block(cfd, ELP_SYSTEM, 0, &bad, 1);
        close(cfd);
        return NULL;
    }

    // 3. Process framed EchoLink Proxy messages
    while (!mp->stop) {
        uint8_t hdr[9];
        if (mock_read_exact(cfd, hdr, 9) != 0) break;
        uint8_t type = hdr[0];
        uint32_t ip_net = 0;
        memcpy(&ip_net, hdr + 1, 4);
        uint32_t mlen = (uint32_t)hdr[5] | ((uint32_t)hdr[6] << 8) |
                        ((uint32_t)hdr[7] << 16) | ((uint32_t)hdr[8] << 24);
        uint8_t pay[1024];
        if (mlen > sizeof(pay)) break;
        if (mlen > 0 && mock_read_exact(cfd, pay, mlen) != 0) break;

        if (type == ELP_TCP_OPEN) {
            uint8_t zero[4] = {0, 0, 0, 0};
            mock_send_block(cfd, ELP_TCP_STATUS, ip_net, zero, 4);
        } else if (type == ELP_TCP_DATA) {
            if (mlen > 10 && pay[0] == 'l' && memmem(pay, mlen, "\xAC\xAC", 2) != NULL &&
                memmem(pay, mlen, "ONLINE3.38(", 11) != NULL) {
                mp->saw_online = 1;
                mock_send_block(cfd, ELP_TCP_DATA, 0, "OK", 2);
                mock_send_block(cfd, ELP_TCP_CLOSE, 0, NULL, 0);
            } else if (mlen == 1 && pay[0] == 's') {
                mp->saw_list = 1;
                const char* slist =
                    "@@@\n2\n"
                    "N0TEST-L\n"
                    "Test Location [1/4]\n"
                    "777888\n"
                    "198.51.100.10\n"
                    "*ECHOTEST*\n"
                    "EchoLink Test Server\n"
                    "9999\n"
                    "198.51.100.99\n"
                    "+++\n";
                mock_send_block(cfd, ELP_TCP_DATA, 0, slist, (uint32_t)strlen(slist));
                mock_send_block(cfd, ELP_TCP_CLOSE, 0, NULL, 0);
            }
        } else if (type == ELP_UDP_CONTROL) {
            int is_sdes = 0, is_bye = 0;
            if (el_parse_rtcp_pkt(pay, (int)mlen, &is_sdes, &is_bye, NULL, 0) == 0) {
                if (is_sdes) {
                    mp->saw_sdes = 1;
                    uint8_t reply[192];
                    int rlen = el_build_sdes_pkt(reply, sizeof(reply), "*ECHOTEST*", "Test Server");
                    mock_send_block(cfd, ELP_UDP_CONTROL, ip_net, reply, (uint32_t)rlen);
                } else if (is_bye) {
                    mp->saw_bye = 1;
                }
            }
        } else if (type == ELP_UDP_DATA) {
            if (mlen == 12 + 4 * 33 && pay[0] == 0xC0 && pay[1] == 0x03) {
                mp->saw_gsm_audio = 1;
                // Echo the 4-frame GSM packet right back to LibreNode!
                mock_send_block(cfd, ELP_UDP_DATA, ip_net, pay, mlen);
            }
        }
    }
    close(cfd);
    return NULL;
}

int main(void) {
    printf("=== LibreNode EchoLink Directory, Proxy & GSM Verification ===\n");

    // 1. Verify proxylist.jsp HTML parser (Ready vs Busy + "no -L" filter + [used/max] load + node_lookup.jsp)
    const char* sample_html =
        "<tr class=\"normal-row\"><td>BUSY1&nbsp;</td><td>198.51.100.1&nbsp;</td><td>8100&nbsp;</td><td>12:00&nbsp;</td><td><font color=\"Red\">Busy&nbsp;</font></td><td>1.2.3&nbsp;</td><td>Busy</td></tr>"
        "<tr class=\"normal-row\"><td>NOLINK&nbsp;</td><td>198.51.100.2&nbsp;</td><td>8100&nbsp;</td><td>12:00&nbsp;</td><td><font color=\"Green\">Ready&nbsp;</font></td><td>1.2.3&nbsp;</td><td>no -L or -R&nbsp;</td></tr>"
        "<tr class=\"normal-row\"><td>GOODPX&nbsp;</td><td>198.51.100.3&nbsp;</td><td>8101&nbsp;</td><td>12:00&nbsp;</td><td><font color=\"Green\">Ready&nbsp;</font></td><td>1.2.3&nbsp;</td><td>Open Proxy [11/30] no restrictions&nbsp;</td></tr>";
    ElProxyInfo px[8];
    int pcnt = el_parse_proxylist_html(sample_html, px, 8);
    assert(pcnt == 2);
    assert(strcmp(px[0].name, "NOLINK") == 0 && px[0].allows_link == 0 && px[0].port == 8100);
    assert(strcmp(px[1].name, "GOODPX") == 0 && px[1].allows_link == 1 && px[1].port == 8101);
    assert(px[1].load_used == 11 && px[1].load_max == 30 && px[1].load_pct == 36 && px[1].unrestricted == 1);
    char lnode[24] = "";
    assert(el_parse_node_lookup_html("<tr><td>*ECHOTEST*</td><td align=\"right\">9999</td></tr>", "*ECHOTEST*", lnode, sizeof(lnode)) == 0);
    assert(strcmp(lnode, "9999") == 0);
    // Verify 60-col space-padded directory error banner collapses cleanly
    const char* err_dir =
        "@@@\n2\n"
        " \nINCORRECT PASSWORD                                       \n0\n127.0.0.1\n"
        " \nPlease check the password and try again.                 \n0\n127.0.0.1\n"
        "+++\n";
    char emsg[160] = "";
    assert(el_parse_station_list(err_dir, "N0TEST-L", NULL, 0, NULL, 0, emsg, sizeof(emsg)) == 0);
    assert(strcmp(emsg, "INCORRECT PASSWORD Please check the password and try again.") == 0);
    printf("[1/4] PASS: proxylist.jsp parser (Ready, no -L/-R, [11/30]), banner collapse & node_lookup.jsp verified.\n");

    // 2. Verify EchoLink RTP v3 (0xC0/0xC1) RTCP SDES / BYE framing
    uint8_t sdes[192], bye[64];
    int slen = el_build_sdes_pkt(sdes, sizeof(sdes), "N0TEST-L", "Bench");
    int blen = el_build_bye_pkt(bye, sizeof(bye));
    int is_sdes = 0, is_bye = 0;
    char parsed_cs[24] = "";
    assert(slen > 32 && (slen % 4) == 0);
    assert(sdes[0] == 0xC0 && sdes[8] == 0xC1); // RTP_VERSION=3 required by EchoLink!
    assert(bye[0] == 0xC0 && bye[8] == 0xC1);
    assert(el_parse_rtcp_pkt(sdes, slen, &is_sdes, &is_bye, parsed_cs, sizeof(parsed_cs)) == 0);
    assert(is_sdes == 1 && is_bye == 0 && strcmp(parsed_cs, "N0TEST-L") == 0);
    assert(el_parse_rtcp_pkt(bye, blen, &is_sdes, &is_bye, NULL, 0) == 0 && is_bye == 1);
    printf("[2/4] PASS: EchoLink RTCP v3 (0xC0/0xC1) RR+SDES (callsign=%s, %d B) & BYE (%d B) verified.\n", parsed_cs, slen, blen);

    // 3. Spin up local loopback Mock EchoLink Proxy + Directory + EchoTest
    MockProxy mp;
    memset(&mp, 0, sizeof(mp));
    mp.listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(mp.listen_fd >= 0);
    int one = 1;
    setsockopt(mp.listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in laddr;
    memset(&laddr, 0, sizeof(laddr));
    laddr.sin_family = AF_INET;
    laddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    laddr.sin_port = 0;
    assert(bind(mp.listen_fd, (struct sockaddr*)&laddr, sizeof(laddr)) == 0);
    assert(listen(mp.listen_fd, 4) == 0);
    socklen_t sl = sizeof(laddr);
    assert(getsockname(mp.listen_fd, (struct sockaddr*)&laddr, &sl) == 0);
    mp.port = ntohs(laddr.sin_port);

    pthread_t mtid;
    assert(pthread_create(&mtid, NULL, mock_proxy_thread, &mp) == 0);

    // Configure AllstarConfig + AllstarNet pointing at our loopback EchoLink Proxy
    AllstarConfig cfg;
    allstar_config_defaults(&cfg);
    cfg.echolink_enabled = 1;
    snprintf(cfg.echolink_mode, sizeof(cfg.echolink_mode), "proxy_manual");
    snprintf(cfg.echolink_callsign, sizeof(cfg.echolink_callsign), "N0TEST-L");
    snprintf(cfg.echolink_password, sizeof(cfg.echolink_password), "SecretPw");
    snprintf(cfg.echolink_server, sizeof(cfg.echolink_server), "127.0.0.1");
    snprintf(cfg.echolink_proxy_host, sizeof(cfg.echolink_proxy_host), "127.0.0.1");
    cfg.echolink_proxy_port = (int)mp.port;
    snprintf(cfg.echolink_proxy_password, sizeof(cfg.echolink_proxy_password), "MyProxyPw");

    AllstarNet net;
    allstar_net_init_ex(&net, &cfg, 0);
    net.el.dir_port_override = 5200; // stays on 127.0.0.1 inside proxy TCP_OPEN

    // Wait up to 4s for Proxy MD5 auth + Directory ONLINE + "s" sync + Auto Node-# discovery
    for (int i = 0; i < 80; ++i) {
        allstar_net_try_register(&net, &cfg);
        if (net.el_registered) break;
        usleep(50000);
    }
    assert(mp.auth_ok == 1);
    assert(mp.saw_online == 1);
    assert(mp.saw_list == 1);
    assert(net.el_registered == 1);
    assert(strcmp(net.el.discovered_node, "777888") == 0);
    printf("[3/4] PASS: Proxy MD5 auth, Directory ONLINE/list sync & auto-discovered Node #%s verified.\n",
           net.el.discovered_node);

    // 4. Connect to EchoLink *ECHOTEST* by node # (9999), verify SDES -> 4-frame 0xC0 GSM audio -> BYE
    char err[128] = "";
    assert(allstar_net_connect(&net, &cfg, PEER_NET_ECHOLINK, "9999", 0, "", err, sizeof(err)) == 0);
    for (int i = 0; i < 40; ++i) {
        allstar_net_poll(&net, &cfg);
        if (net.peers[0].established) break;
        usleep(25000);
    }
    assert(mp.saw_sdes == 1 && net.peers[0].established == 1);

    // Feed 4 x 160 samples (80 ms) of 1 kHz tone -> triggers 144-byte 0xC0/PT=3 GSM packet through Proxy
    int16_t tone[160];
    for (int f = 0; f < 4; ++f) {
        for (int n = 0; n < 160; ++n) {
            tone[n] = (int16_t)(12000.0 * sin(2.0 * 3.1415926535 * 1000.0 * (double)(f * 160 + n) / 8000.0));
        }
        allstar_net_send_audio(&net, tone, 160);
    }
    int rx_got = 0;
    int16_t rx_pcm[384];
    for (int i = 0; i < 40; ++i) {
        allstar_net_poll(&net, &cfg);
        rx_got += allstar_net_mix_rx_audio(&net, rx_pcm, 320);
        if (rx_got >= 640) break;
        usleep(25000);
    }
    assert(mp.saw_gsm_audio == 1);
    assert(rx_got >= 640);
    assert(allstar_net_disconnect(&net, "9999") == 1);
    usleep(100000);
    assert(mp.saw_bye == 1);
    printf("[4/5] PASS: Proxied RTCP SDES handshake, 0xC0/PT=3 4-frame GSM audio (%d PCM smp), & RTCP BYE verified.\n", rx_got);

    // 5. IAX2 RFC 5456 reliability + app_rpt !NEWKEY1! / periodic "L " keepalive + VNAK + stale-call guard
    {
        int psock = socket(AF_INET, SOCK_DGRAM, 0);
        assert(psock >= 0);
        struct timeval tv = {0, 200000};
        setsockopt(psock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        struct sockaddr_in paddr;
        memset(&paddr, 0, sizeof(paddr));
        paddr.sin_family = AF_INET;
        paddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        paddr.sin_port = 0;
        assert(bind(psock, (struct sockaddr*)&paddr, sizeof(paddr)) == 0);
        socklen_t palen = sizeof(paddr);
        assert(getsockname(psock, (struct sockaddr*)&paddr, &palen) == 0);

        struct sockaddr_in laddr;
        socklen_t lalen = sizeof(laddr);
        assert(getsockname(net.iax_sock, (struct sockaddr*)&laddr, &lalen) == 0);
        laddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        AllstarPeer* p = &net.peers[0];
        memset(p, 0, sizeof(*p));
        asl_codec_ctx_init(&p->codec_ctx);
        p->active = 1;
        p->network = PEER_NET_ALLSTAR;
        p->addr = paddr;
        p->local_callno = 200;
        p->oseq = 1; // Simulate NEW(oseq=0) already sent
        p->iseq = 0;
        p->ts_base_ms = asl_now_ms();
        p->connected_at = time(NULL);
        p->last_ping_at = p->connected_at;
        snprintf(p->node, sizeof(p->node), "2462");

        // Helper macro-like packet sender from mock remote peer (src_call=5000) -> net.iax_sock
        uint8_t pkt[64];
        // 5a. Send ACCEPT (oseq=0, iseq=1, dst_call=200, codec=ULAW)
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 0x80 | (5000 >> 8); pkt[1] = 5000 & 0xFF;
        pkt[2] = (200 >> 8) & 0x7F;  pkt[3] = 200 & 0xFF;
        pkt[8] = 0; pkt[9] = 1; pkt[10] = 6; pkt[11] = 7; // ACCEPT
        pkt[12] = 0x09; pkt[13] = 4; pkt[14] = 0; pkt[15] = 0; pkt[16] = 0; pkt[17] = 4;
        assert(sendto(psock, pkt, 18, 0, (struct sockaddr*)&laddr, sizeof(laddr)) == 18);
        allstar_net_poll(&net, &cfg);
        assert(p->established == 1 && p->iseq == 1);

        // Drain ACK for ACCEPT
        uint8_t rx[256];
        ssize_t rn = recvfrom(psock, rx, sizeof(rx), 0, NULL, NULL);
        assert(rn >= 12 && rx[10] == 6 && rx[11] == 4 && rx[9] == 1);

        // 5b. Send ANSWER (oseq=1, iseq=1, dst_call=200) -> must emit ACK, "!NEWKEY1!", and "L "
        pkt[8] = 1; pkt[9] = 1; pkt[10] = 4; pkt[11] = 4; // CONTROL ANSWER
        assert(sendto(psock, pkt, 12, 0, (struct sockaddr*)&laddr, sizeof(laddr)) == 12);
        allstar_net_poll(&net, &cfg);
        assert(p->iseq == 2 && p->sent_link_text == 1);
        int saw_newkey1 = 0, saw_linklist = 0;
        for (int k = 0; k < 4; ++k) {
            rn = recvfrom(psock, rx, sizeof(rx), 0, NULL, NULL);
            if (rn < 12) break;
            if (rx[10] == 7 && rn > 12) {
                if (strcmp((const char*)(rx + 12), "!NEWKEY1!") == 0) saw_newkey1 = 1;
                if (strcmp((const char*)(rx + 12), "L ") == 0) saw_linklist = 1;
            }
        }
        assert(saw_newkey1 == 1 && saw_linklist == 1);

        // 5c. Send duplicate ANSWER (oseq=1) -> must NOT rewind p->iseq (stays 2)
        assert(sendto(psock, pkt, 12, 0, (struct sockaddr*)&laddr, sizeof(laddr)) == 12);
        allstar_net_poll(&net, &cfg);
        assert(p->iseq == 2);
        rn = recvfrom(psock, rx, sizeof(rx), 0, NULL, NULL);
        assert(rn >= 12 && rx[10] == 6 && rx[11] == 4 && rx[9] == 2);

        // 5d. Send VNAK (ftype=6, sub=18, iseq=1) -> must retransmit oseq=1 with R bit (0x80) and NOT bump iseq!
        pkt[8] = 2; pkt[9] = 1; pkt[10] = 6; pkt[11] = 18; // VNAK
        assert(sendto(psock, pkt, 12, 0, (struct sockaddr*)&laddr, sizeof(laddr)) == 12);
        allstar_net_poll(&net, &cfg);
        assert(p->iseq == 2);
        int saw_retrans = 0;
        for (int k = 0; k < 4; ++k) {
            rn = recvfrom(psock, rx, sizeof(rx), 0, NULL, NULL);
            if (rn < 12) break;
            if (rx[10] == 7 && (rx[2] & 0x80) && rx[8] == 1) saw_retrans = 1;
        }
        assert(saw_retrans == 1);

        // 5e. Backdate last_link_tx_at by 16 s -> must emit periodic "L " keepalive!
        p->last_link_tx_at = time(NULL) - 16;
        allstar_net_poll(&net, &cfg);
        rn = recvfrom(psock, rx, sizeof(rx), 0, NULL, NULL);
        assert(rn >= 14 && rx[10] == 7 && strcmp((const char*)(rx + 12), "L ") == 0);

        // 5f. Send stale HANGUP with wrong dst_call (199 != 200) from same IP:port -> must NOT drop active call!
        pkt[2] = (199 >> 8) & 0x7F; pkt[3] = 199 & 0xFF;
        pkt[8] = 2; pkt[9] = 1; pkt[10] = 6; pkt[11] = 5; // HANGUP
        assert(sendto(psock, pkt, 12, 0, (struct sockaddr*)&laddr, sizeof(laddr)) == 12);
        allstar_net_poll(&net, &cfg);
        assert(p->active == 1);

        asl_codec_ctx_destroy(&p->codec_ctx);
        p->active = 0;
        close(psock);
        printf("[5/5] PASS: IAX2 !NEWKEY1! + periodic 15s 'L ' keepalive, duplicate iseq guard, VNAK retransmit & stale-call guard verified.\n");
    }

    mp.stop = 1;
    allstar_net_close(&net);
    pthread_join(mtid, NULL);
    close(mp.listen_fd);
    printf("=== ALL ECHOLINK & IAX2 PROTOCOL TESTS PASSED! ===\n");
    return 0;
}
