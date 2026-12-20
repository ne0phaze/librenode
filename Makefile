# ============================================================================
# LibreNode — Open-Source Standalone FPGA RF Hotspot Build System
# ============================================================================
CC       ?= cc
ARM_CC   ?= arm-linux-gnueabihf-gcc
VERILATOR ?= verilator
OBJ_DIR  ?= /tmp/obj_librenode
CFLAGS   := -O3 -Wall -Wextra -Werror
GSM_DIR  := sw/third_party/gsm
GSM_SRCS := $(addprefix $(GSM_DIR)/src/, \
	add.c code.c decode.c gsm_create.c gsm_decode.c gsm_destroy.c \
	gsm_encode.c gsm_option.c long_term.c lpc.c preprocess.c rpe.c short_term.c table.c)
GSM_CFLAGS := -O3 -I$(GSM_DIR)/inc -DSASR -DWAV49 -DNeedFunctionPrototypes=1
GSM_HOST_OBJS := $(patsubst $(GSM_DIR)/src/%.c,build/gsm_host/%.o,$(GSM_SRCS))
GSM_ARM_OBJS  := $(patsubst $(GSM_DIR)/src/%.c,build/gsm_arm/%.o,$(GSM_SRCS))
ALLSTAR_HDRS  := sw/allstar_crypto.h sw/allstar_auth.h sw/allstar_config.h sw/allstar_fpga.h sw/allstar_audio_dsp.h sw/allstar_codecs.h sw/allstar_voice_prompts.h sw/allstar_lpc_synth.h sw/allstar_lpc_vocab.h sw/allstar_weather.h sw/echolink_client.h sw/allstar_net.h

.PHONY: all host arm web verify verify-rtl verify-codecs verify-echolink verify-ui verify-http release clean

all: host web

host: sim/librenode_daemon

arm: sw/librenode_daemon_arm

build/gsm_host/%.o: $(GSM_DIR)/src/%.c
	@mkdir -p build/gsm_host
	$(CC) $(GSM_CFLAGS) -c $< -o $@

build/gsm_arm/%.o: $(GSM_DIR)/src/%.c
	@mkdir -p build/gsm_arm
	$(ARM_CC) -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard $(GSM_CFLAGS) -c $< -o $@

sim/librenode_daemon: sw/allstar_daemon.c $(ALLSTAR_HDRS) $(GSM_HOST_OBJS)
	$(CC) $(CFLAGS) -I$(GSM_DIR)/inc sw/allstar_daemon.c $(GSM_HOST_OBJS) -lm -pthread -o $@

sw/librenode_daemon_arm: sw/allstar_daemon.c $(ALLSTAR_HDRS) $(GSM_ARM_OBJS)
	$(ARM_CC) -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -static $(CFLAGS) -I$(GSM_DIR)/inc sw/allstar_daemon.c $(GSM_ARM_OBJS) -lm -pthread -o $@

sim/test_allstar_codecs: sim/test_allstar_codecs.c sw/allstar_codecs.h sw/allstar_crypto.h sw/allstar_audio_dsp.h $(GSM_HOST_OBJS)
	$(CC) $(CFLAGS) -Wno-unused-function -I$(GSM_DIR)/inc sim/test_allstar_codecs.c $(GSM_HOST_OBJS) -lm -o $@

sim/test_echolink: sim/test_echolink.c $(ALLSTAR_HDRS) $(GSM_HOST_OBJS)
	$(CC) $(CFLAGS) -Wno-unused-function -I$(GSM_DIR)/inc sim/test_echolink.c $(GSM_HOST_OBJS) -lm -pthread -o $@

web: web/index.html

web/index.html: web/bundle.py web/icons.jsx web/ui.jsx web/security.jsx web/allstar.jsx web/app.jsx web/styles.css
	python3 web/bundle.py web/index.html

verify-rtl:
	@echo "=== Verilator Full-DSP AllStar NBFM FPGA Verification ==="
	$(VERILATOR) --cc --exe --build -j 0 -Wall -Irtl --Mdir "$(OBJ_DIR)" \
		rtl/allstar_fm_axi.v rtl/allstar_cic_decim.v rtl/allstar_fm_demod.v \
		rtl/allstar_ctcss_dcs.v rtl/allstar_dtmf_hw.v rtl/allstar_tone_cw_gen.v rtl/allstar_fm_mod.v \
		$(CURDIR)/sim/tb_allstar_fm.cpp -o Vallstar_fm
	"$(OBJ_DIR)/Vallstar_fm"

verify-codecs: sim/test_allstar_codecs
	./sim/test_allstar_codecs

verify-echolink: sim/test_echolink
	./sim/test_echolink

verify-ui: web
	@echo "=== LibreNode Multi-Viewport UI Layout & Alignment Verification ==="
	node scripts/verify_ui_layout.mjs

verify-http: sim/librenode_daemon web/index.html
	@echo "=== LibreNode Daemon, Web UI & Security/Auth/HTTPS Smoke Test ==="
	@set -e; TMPD=$$(mktemp -d); \
	LIBRENODE_CFG_DIR="$$TMPD" ./sim/librenode_daemon -s -b 127.0.0.1 -w 18089 -T 18091 -H web/index.html >/dev/null 2>&1 & \
	PID=$$!; trap 'kill $$PID 2>/dev/null || true; wait $$PID 2>/dev/null || true; rm -rf "$$TMPD"' EXIT; \
	sleep 0.5; \
	curl -sf http://127.0.0.1:18089/ | grep -q "<title>LibreNode</title>"; \
	curl -sf http://127.0.0.1:18089/allstar_rf | grep -q "<title>LibreNode</title>"; \
	curl -sf http://127.0.0.1:18089/announcements | grep -q "<title>LibreNode</title>"; \
	curl -sf http://127.0.0.1:18089/network | grep -q "<title>LibreNode</title>"; \
	curl -sf http://127.0.0.1:18089/api/allstar/status | grep -q '"tunable_if":true'; \
	curl -sf http://127.0.0.1:18089/api/allstar/config | grep -q '"announce_ip_on_dhcp":true'; \
	curl -sf http://127.0.0.1:18089/api/auth/status | grep -q '"is_https":false'; \
	curl -sf http://127.0.0.1:18091/api/auth/status | grep -q '"is_https":true'; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -H 'CF-Connecting-IP: 203.0.113.42' http://127.0.0.1:18089/api/allstar/status)" = "403"; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Origin: https://evil.example' -d '{}' http://127.0.0.1:18089/api/auth/config)" = "403"; \
	curl -sf -X POST -H 'Content-Type: application/json' \
		-d '{"enabled":true,"username":"admin","new_password":"StrongPass9!"}' \
		http://127.0.0.1:18089/api/auth/config | grep -q '"enabled":true'; \
	for ep in /api/allstar/status /api/allstar/config /api/allstar/weather /api/allstar/wifi /api/admin/network /api/admin/https /api/admin/ntp /api/admin/access_log /api/auth/users; do \
		test "$$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:18089$$ep")" = "401"; \
	done; \
	for ep in /api/allstar/config /api/allstar/connect /api/allstar/disconnect /api/allstar/dtmf /api/allstar/cw_id /api/allstar/test_carrier /api/allstar/announce_ip /api/allstar/announce_time /api/allstar/announce_weather /api/allstar/wifi /api/admin/network /api/admin/https /api/admin/ntp; do \
		test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{}' "http://127.0.0.1:18089$$ep")" = "401"; \
	done; \
	curl -sD - -o /dev/null http://127.0.0.1:18089/ | grep -qi 'Content-Security-Policy:'; \
	curl -sD - -o /dev/null http://127.0.0.1:18089/ | grep -qi 'X-Frame-Options: DENY'; \
	LOGIN_HDR="$$TMPD/login.hdr"; \
	TOK=$$(curl -sf -D "$$LOGIN_HDR" -X POST -H 'Content-Type: application/json' \
		-d '{"username":"admin","password":"StrongPass9!"}' \
		http://127.0.0.1:18091/api/auth/login | python3 -c 'import sys,json; print(json.load(sys.stdin)["token"])'); \
	grep -qi 'Set-Cookie: librenode_auth=.*HttpOnly.*Secure' "$$LOGIN_HDR"; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' "http://127.0.0.1:18091/api/allstar/status?token=$$TOK")" = "401"; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' -d '{"wx_custom_url":"http://127.0.0.1:8091/api/allstar/status"}' http://127.0.0.1:18091/api/allstar/config)" = "400"; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' -d '{"wx_custom_url":"file:///etc/passwd"}' http://127.0.0.1:18091/api/allstar/config)" = "400"; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' -d '{"allstar_reg_server":"bad;id"}' http://127.0.0.1:18091/api/allstar/config)" = "400"; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"echolink_location":"<script>alert(1)</script>Home","cw_id_text":"de n0call;rm"}' \
		http://127.0.0.1:18091/api/allstar/config | grep -q '"echolink_location":"scriptalert(1)/scriptHome"'; \
	curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/allstar/status | grep -q '"ok":true'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"rx_if_khz":-288,"tx_if_khz":384,"if_split_en":true,"announce_ip_on_dhcp":false}' \
		http://127.0.0.1:18091/api/allstar/config | grep -q '"rx_if_khz":-288.0'; \
	curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/allstar/status | grep -q '"tx_if_khz":384.0'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"digits":"*82"}' http://127.0.0.1:18091/api/allstar/dtmf | grep -q 'IP (\*82)'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{}' http://127.0.0.1:18091/api/allstar/announce_ip | grep -q '(TalkiePCM)'; \
	curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/admin/network | grep -q '"ip_voice_engine":"tmc0281"'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"eth_mode":"static","static_ip":"198.51.100.55","static_netmask":"255.255.255.0","static_gateway":"198.51.100.1","hostname":"librenode-test","dhcp_fallback_en":false,"announce_ip_on_dhcp":true,"ip_voice_engine":"voice"}' \
		http://127.0.0.1:18091/api/admin/network | grep -q '"ip_voice_engine":"voice"'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{}' http://127.0.0.1:18091/api/allstar/announce_ip | grep -q '(Natural Voice)'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"time_voice_engine":"voice","wx_voice_engine":"tmc0281","parrot_feedback_en":false,"parrot_voice_engine":"voice","voice_speed_pct":120,"voice_word_gap_ms":40,"time_announce_en":true,"time_announce_mode":"half_hourly","time_tz_offset_min":-420,"wx_announce_en":true,"wx_source":"nws_metar","wx_station":"KSEA"}' \
		http://127.0.0.1:18091/api/allstar/config | grep -q '"parrot_feedback_en":false'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"parrot_feedback_en":true,"parrot_voice_engine":"voice"}' \
		http://127.0.0.1:18091/api/allstar/config | grep -q '"parrot_voice_engine":"voice"'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{}' http://127.0.0.1:18091/api/allstar/weather/refresh | grep -q '"valid":true'; \
	curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/allstar/weather | grep -q '"station":"KSEA"'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"include_weather":true}' http://127.0.0.1:18091/api/allstar/announce_time | grep -q '(Natural Voice) + WX'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{}' http://127.0.0.1:18091/api/allstar/announce_weather | grep -q '(TalkiePCM)'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"digits":"*83"}' http://127.0.0.1:18091/api/allstar/dtmf | grep -q 'Weather (\*83)'; \
	grep -q 'DHCP_FALLBACK=0' "$$TMPD/dhcp_fallback.conf"; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' -d '{"eth_mode":"static","static_ip":"not-an-ip","static_netmask":"255.255.255.0"}' http://127.0.0.1:18091/api/admin/network)" = "400"; \
	curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/admin/https | grep -q '"ok":true'; \
	curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/admin/ntp | grep -q '"pool.ntp.org"'; \
	curl -sf -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' \
		-d '{"servers":"198.51.100.10\ntime.cloudflare.com"}' \
		http://127.0.0.1:18091/api/admin/ntp | grep -q '"time.cloudflare.com"'; \
	test "$$(curl -s -o /dev/null -w '%{http_code}' -X POST -H "Authorization: Bearer $$TOK" -H 'Content-Type: application/json' -d '{"servers":"pool.ntp.org;id"}' http://127.0.0.1:18091/api/admin/ntp)" = "400"; \
	LOGJ=$$(curl -sf -H "Authorization: Bearer $$TOK" http://127.0.0.1:18091/api/admin/access_log); \
	echo "$$LOGJ" | grep -q '"LOGIN_OK"'; \
	echo "$$LOGJ" | grep -q '"NTP_CONFIG"'; \
	echo "$$LOGJ" | grep -q '"REMOTE_LOCKED"'; \
	echo "$$LOGJ" | grep -q '"CSRF_BLOCKED"'; \
	echo "PASS: LibreNode HTTP Web UI, Auth/RBAC, CSRF, Remote Lockout, HTTPS & Audit Log smoke test passed."

verify: verify-rtl verify-codecs verify-echolink verify-ui verify-http
	@echo "=== ALL LIBRENODE VERIFICATION CHECKS PASSED ==="

release: arm web
	python3 scripts/build_release.py --out dist

clean:
	rm -rf build dist sim/librenode_daemon sim/allstar_daemon sim/test_allstar_codecs sim/test_echolink sw/librenode_daemon_arm sw/allstar_daemon_arm "$(OBJ_DIR)"
