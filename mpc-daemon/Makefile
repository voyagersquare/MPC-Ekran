HOST_CC ?= gcc
ARM64_CC ?= aarch64-linux-gnu-gcc

CFLAGS_COMMON := -O2 -Wall -Wextra -std=gnu11 -pthread -fvisibility=hidden
SRCS_CORE := src/capture.c src/png_enc.c src/surface_hook.c src/server.c

BUILD := build
DIST := ../dist

.PHONY: all arm64 host test sd-zip clean

all: arm64 host sd-zip

src/web_ui.h: web/index.html
	python3 -c 'import sys; data=open("web/index.html","rb").read(); \
	out=open("src/web_ui.h","w"); \
	out.write("#ifndef MPC_EKRAN_WEB_UI_H\n#define MPC_EKRAN_WEB_UI_H\nstatic const char WEB_UI_HTML[] = {\n"); \
	[out.write(",".join(str(b) for b in data[i:i+20])+",\n") for i in range(0,len(data),20)]; \
	out.write("0};\n#endif\n")'

$(BUILD):
	mkdir -p $(BUILD)

arm64: src/web_ui.h $(BUILD)
	$(ARM64_CC) $(CFLAGS_COMMON) -DMPC_EKRAN_PRELOAD -shared -fPIC \
		$(SRCS_CORE) src/main_preload.c -o $(BUILD)/libmpc_ekran.so -ldl -pthread
	$(ARM64_CC) $(CFLAGS_COMMON) \
		$(SRCS_CORE) src/main_standalone.c -o $(BUILD)/mpc-ekran-standalone -ldl -pthread
	aarch64-linux-gnu-strip $(BUILD)/libmpc_ekran.so $(BUILD)/mpc-ekran-standalone

host: src/web_ui.h $(BUILD)
	$(HOST_CC) $(CFLAGS_COMMON) \
		$(SRCS_CORE) src/main_standalone.c -o $(BUILD)/mpc-ekran-host -ldl -pthread
	$(HOST_CC) $(CFLAGS_COMMON) -DMPC_EKRAN_PRELOAD -shared -fPIC \
		$(SRCS_CORE) src/main_preload.c -o $(BUILD)/libmpc_ekran_host.so -ldl -pthread

sd-zip: arm64
	mkdir -p $(DIST) $(BUILD)/sd-stage/mpc-ekran
	cp sd-card/autorun.sh $(BUILD)/sd-stage/autorun.sh
	cp sd-card/mpc-ekran/boot-worker.sh $(BUILD)/sd-stage/mpc-ekran/boot-worker.sh
	cp $(BUILD)/libmpc_ekran.so $(BUILD)/sd-stage/mpc-ekran/libmpc_ekran.so
	cp $(BUILD)/mpc-ekran-standalone $(BUILD)/sd-stage/mpc-ekran/mpc-ekran-standalone
	chmod 755 $(BUILD)/sd-stage/autorun.sh $(BUILD)/sd-stage/mpc-ekran/boot-worker.sh \
		$(BUILD)/sd-stage/mpc-ekran/libmpc_ekran.so $(BUILD)/sd-stage/mpc-ekran/mpc-ekran-standalone
	(cd $(BUILD)/sd-stage && sha256sum autorun.sh mpc-ekran/boot-worker.sh mpc-ekran/libmpc_ekran.so mpc-ekran/mpc-ekran-standalone > mpc-ekran/SHA256SUMS)
	rm -f $(DIST)/mpc-ekran-sd-card.zip
	(cd $(BUILD)/sd-stage && zip -rq ../../../dist/mpc-ekran-sd-card.zip autorun.sh mpc-ekran)

clean:
	rm -rf $(BUILD) src/web_ui.h
