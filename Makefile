# ============================================================================
# SDR-AllStar — Standalone FPGA AllStarLink & EchoLink Hotspot Build System
# ============================================================================
CC       ?= cc
ARM_CC   ?= arm-linux-gnueabihf-gcc
VERILATOR ?= verilator
OBJ_DIR  ?= /tmp/obj_sdr_allstar
CFLAGS   := -O3 -Wall -Wextra -Werror
GSM_DIR  := sw/third_party/gsm
GSM_SRCS := $(addprefix $(GSM_DIR)/src/, \
	add.c code.c decode.c gsm_create.c gsm_decode.c gsm_destroy.c \
	gsm_encode.c gsm_option.c long_term.c lpc.c preprocess.c rpe.c short_term.c table.c)
GSM_CFLAGS := -O3 -I$(GSM_DIR)/inc -DSASR -DWAV49 -DNeedFunctionPrototypes=1
GSM_HOST_OBJS := $(patsubst $(GSM_DIR)/src/%.c,build/gsm_host/%.o,$(GSM_SRCS))
GSM_ARM_OBJS  := $(patsubst $(GSM_DIR)/src/%.c,build/gsm_arm/%.o,$(GSM_SRCS))
ALLSTAR_HDRS  := sw/allstar_crypto.h sw/allstar_config.h sw/allstar_fpga.h sw/allstar_audio_dsp.h sw/allstar_codecs.h sw/allstar_net.h

.PHONY: all host arm web verify verify-rtl verify-codecs verify-http release clean

all: host web

host: sim/allstar_daemon

arm: sw/allstar_daemon_arm

build/gsm_host/%.o: $(GSM_DIR)/src/%.c
	@mkdir -p build/gsm_host
	$(CC) $(GSM_CFLAGS) -c $< -o $@

build/gsm_arm/%.o: $(GSM_DIR)/src/%.c
	@mkdir -p build/gsm_arm
	$(ARM_CC) -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard $(GSM_CFLAGS) -c $< -o $@

sim/allstar_daemon: sw/allstar_daemon.c $(ALLSTAR_HDRS) $(GSM_HOST_OBJS)
	$(CC) $(CFLAGS) -I$(GSM_DIR)/inc sw/allstar_daemon.c $(GSM_HOST_OBJS) -lm -pthread -o $@

sw/allstar_daemon_arm: sw/allstar_daemon.c $(ALLSTAR_HDRS) $(GSM_ARM_OBJS)
	$(ARM_CC) -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -static $(CFLAGS) -I$(GSM_DIR)/inc sw/allstar_daemon.c $(GSM_ARM_OBJS) -lm -pthread -o $@

sim/test_allstar_codecs: sim/test_allstar_codecs.c sw/allstar_codecs.h sw/allstar_crypto.h $(GSM_HOST_OBJS)
	$(CC) $(CFLAGS) -I$(GSM_DIR)/inc sim/test_allstar_codecs.c $(GSM_HOST_OBJS) -lm -o $@

web: web/index.html

web/index.html: web/bundle.py web/icons.jsx web/ui.jsx web/allstar.jsx web/app.jsx web/styles.css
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

verify-http: sim/allstar_daemon web/index.html
	@echo "=== Standalone Daemon & Web UI HTTP Smoke Test ==="
	@TMPD=$$(mktemp -d); \
	ALLSTAR_CFG_DIR="$$TMPD" ./sim/allstar_daemon -s -b 127.0.0.1 -w 18089 -H web/index.html >/dev/null 2>&1 & \
	PID=$$!; sleep 0.5; \
	curl -sf http://127.0.0.1:18089/ | grep -q "<title>SDR-AllStar</title>"; \
	curl -sf http://127.0.0.1:18089/api/allstar/status | grep -q '"ok":true'; \
	curl -sf http://127.0.0.1:18089/api/allstar/config | grep -q '"ok":true'; \
	kill $$PID 2>/dev/null || true; wait $$PID 2>/dev/null || true; rm -rf "$$TMPD"; \
	echo "PASS: Standalone HTTP Web UI + JSON API smoke test passed."

verify: verify-rtl verify-codecs verify-http
	@echo "=== ALL SDR-ALLSTAR VERIFICATION CHECKS PASSED ==="

release: arm web
	python3 scripts/build_release.py --out dist

clean:
	rm -rf build dist sim/allstar_daemon sim/test_allstar_codecs sw/allstar_daemon_arm "$(OBJ_DIR)"
