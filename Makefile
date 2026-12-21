CC_HOST ?= clang
SDK_ROOT ?=
SDK_SYSROOT = $(SDK_ROOT)/usr/arm-obreey-linux-gnueabi/sysroot
CC_ARM = $(SDK_ROOT)/usr/bin/arm-obreey-linux-gnueabi-gcc
CFLAGS_HOST = -std=c99 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -Isrc
CORE = src/dtek.c src/core.c src/json.c src/history.c src/alert_map.c src/ariston.c

ACCOUNTS = src/accounts.c
TAPO = src/tapo.c src/tapo_worker.c src/tpap.c
OPENSSL_PREFIX ?= $(shell if test -d /opt/homebrew/opt/openssl@3; then echo /opt/homebrew/opt/openssl@3; else echo /usr; fi)

.PHONY: test preview native clean package
test: build/preview build/test-tapo build/test-accounts build/test-ecoflow
	./build/test-ecoflow
	PD_PREVIEW_MODE=plan30 PD_PREVIEW_PATH=build/plan-stale-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=plan60 PD_PREVIEW_PATH=build/portrait-plan-stale-preview.svg ./build/preview
	PD_PREVIEW_MODE=kyiv PD_PREVIEW_PATH=build/kyiv-preview.svg ./build/preview
	PD_PREVIEW_MODE=kyiv-copy PD_PREVIEW_PATH=build/kyiv-copy-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=kyiv PD_PREVIEW_PATH=build/portrait-kyiv-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=kyiv-copy PD_PREVIEW_PATH=build/portrait-kyiv-copy-preview.svg ./build/preview
	PD_PREVIEW_MODE=dtek PD_PREVIEW_PATH=build/test-dtek.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=dtek PD_PREVIEW_PATH=build/test-dtek-p.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow-test PD_PREVIEW_PATH=build/test-ef.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=ecoflow-test PD_PREVIEW_PATH=build/test-ef-p.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow-river-test PD_PREVIEW_PATH=build/test-river.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=ecoflow-river-test PD_PREVIEW_PATH=build/test-river-p.svg ./build/preview
	$(CC_HOST) $(CFLAGS_HOST) -Wno-deprecated-declarations -I$(OPENSSL_PREFIX)/include -c src/ecoflow.c -o build/ef-host.o
	./build/test-accounts
	PD_PREVIEW_MODE=quiet-pending PD_PREVIEW_PATH=build/test-quiet-pending.svg ./build/preview
	PD_PREVIEW_MODE=quiet-test PD_PREVIEW_PATH=build/test-quiet.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=quiet-test PD_PREVIEW_PATH=build/test-quiet-p.svg ./build/preview
	PD_PREVIEW_MODE=devices-refresh-test PD_PREVIEW_PATH=build/devices-refresh-test.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=devices-refresh-test PD_PREVIEW_PATH=build/devices-refresh-test-p.svg ./build/preview
	node tests/tapo-mock.js
	PD_PREVIEW_MODE=devices-test PD_PREVIEW_PATH=build/test-devices.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=devices-test PD_PREVIEW_PATH=build/test-devices-p.svg ./build/preview
	mkdir -p build
	PD_PREVIEW_MODE=modes-test PD_PREVIEW_PATH=build/modes-test.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=modes-test PD_PREVIEW_PATH=build/modes-test-p.svg ./build/preview
	PD_PREVIEW_MODE=power-test PD_PREVIEW_PATH=build/power-test.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=power-test PD_PREVIEW_PATH=build/power-test-p.svg ./build/preview
	PD_PREVIEW_MODE=power-renew PD_PREVIEW_PATH=build/renew-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=power-renew PD_PREVIEW_PATH=build/portrait-renew-preview.svg ./build/preview
	PD_PREVIEW_MODE=heater-test PD_PREVIEW_PATH=build/heater-test.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=heater-test PD_PREVIEW_PATH=build/heater-test-p.svg ./build/preview
	PD_PREVIEW_MODE=test-drain PD_PREVIEW_PATH=build/test-drain.svg ./build/preview
	PD_PREVIEW_MODE=test-display PD_PREVIEW_PATH=build/test-display.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=test-display PD_PREVIEW_PATH=build/test-display-p.svg ./build/preview
	PD_PREVIEW_MODE=manual-light PD_PREVIEW_PATH=build/manual-light.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=manual-light PD_PREVIEW_PATH=build/manual-light-p.svg ./build/preview
	PD_PREVIEW_MODE=light-readback PD_PREVIEW_PATH=build/light-readback.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=light-readback PD_PREVIEW_PATH=build/light-readback-p.svg ./build/preview
	PD_PREVIEW_MODE=test-charts PD_PREVIEW_PATH=build/test-charts.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=test-charts PD_PREVIEW_PATH=build/test-charts-p.svg ./build/preview
	PD_PREVIEW_MODE=combinations PD_PREVIEW_PATH=build/combinations.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=combinations PD_PREVIEW_PATH=build/combinations-portrait.svg ./build/preview
	PD_PREVIEW_MODE=restore PD_PREVIEW_PATH=build/restore.svg ./build/preview
	PD_PREVIEW_MODE=options-test PD_PREVIEW_PATH=build/options.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=options-test PD_PREVIEW_PATH=build/options-portrait.svg ./build/preview
	PD_PREVIEW_MODE=test PD_PREVIEW_PATH=build/ui-test.svg ./build/preview
	PD_PREVIEW_MODE=saver-test PD_PREVIEW_PATH=build/check-saver.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=saver-test PD_PREVIEW_PATH=build/check-saver-port.svg ./build/preview
	PD_PREVIEW_MODE=meter PD_PREVIEW_PATH=build/meter.svg ./build/preview
	PD_PREVIEW_MODE=idle PD_PREVIEW_PATH=build/idle.svg ./build/preview
	PD_PREVIEW_MODE=pointer-night PD_PREVIEW_PATH=build/test-dark-pointer.svg ./build/preview
	PD_PREVIEW_MODE=pointer PD_PREVIEW_PATH=build/pointer.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=pointer PD_PREVIEW_PATH=build/pointer-port.svg ./build/preview
	PD_PREVIEW_MODE=wifi PD_PREVIEW_PATH=build/wifi.svg ./build/preview
	PD_PREVIEW_MODE=manual-check PD_PREVIEW_PATH=build/manual-check.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=manual-check PD_PREVIEW_PATH=build/manual-check-p.svg ./build/preview
	PD_PREVIEW_MODE=taps PD_PREVIEW_PATH=build/taps.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=taps PD_PREVIEW_PATH=build/taps-portrait.svg ./build/preview
	$(CC_HOST) $(CFLAGS_HOST) -fsanitize=address,undefined -g tests/test_core.c $(CORE) -lz -o build/test-core
	./build/test-core
	$(CC_HOST) $(CFLAGS_HOST) -I$(OPENSSL_PREFIX)/include -DPD_TEST_TRANSPORT -fsanitize=address,undefined -g tests/test_network.c src/network.c src/ssl_compat.c $(CORE) $(ACCOUNTS) -L$(OPENSSL_PREFIX)/lib -lcrypto -lz -lcurl -lpthread -o build/test-network
	TZ=Europe/Kyiv ./build/test-network
	$(CC_HOST) $(CFLAGS_HOST) -Wno-deprecated-declarations -c src/network.c -o build/network-host.o
	$(CC_HOST) $(CFLAGS_HOST) -c src/ssl_compat.c -o build/ssl-host.o

build/test-accounts: tests/test_accounts.c tests/inkview.h $(ACCOUNTS) src/account_key.c src/accounts.h $(CORE)
	mkdir -p build
	$(CC_HOST) $(CFLAGS_HOST) -Itests -I$(OPENSSL_PREFIX)/include -fsanitize=address,undefined -g tests/test_accounts.c $(ACCOUNTS) src/account_key.c $(CORE) -L$(OPENSSL_PREFIX)/lib -lcrypto -lz -lpthread -o $@

build/test-tapo: tests/test_tapo.c $(ACCOUNTS) src/accounts.h $(TAPO) src/tpap_http.inc src/tapo.h src/tapo_private.h $(CORE)
	mkdir -p build
	$(CC_HOST) $(CFLAGS_HOST) -I$(OPENSSL_PREFIX)/include -Wno-deprecated-declarations -DPD_TEST_TAPO -fsanitize=address,undefined -g tests/test_tapo.c $(TAPO) $(ACCOUNTS) $(CORE) -L$(OPENSSL_PREFIX)/lib -lcrypto -lz -lcurl -lpthread -o $@

build/test-ecoflow: tests/test_ecoflow.c src/ecoflow.c src/ecoflow.h src/accounts.h $(ACCOUNTS) $(CORE)
	mkdir -p build
	$(CC_HOST) $(CFLAGS_HOST) -I$(OPENSSL_PREFIX)/include -fsanitize=address,undefined -g tests/test_ecoflow.c $(ACCOUNTS) $(CORE) -L$(OPENSSL_PREFIX)/lib -lcrypto -lz -lpthread -o $@

build/preview: src/eco_ui.inc src/ecoflow.h src/tapo_ui.inc src/tapo.h src/ui.c tools/preview.c $(CORE) src/dashboard.h src/ariston.h tests/inkview.h
	mkdir -p build
	$(CC_HOST) $(CFLAGS_HOST) -DPD_SIMULATOR -Itests src/ui.c tools/preview.c $(CORE) -lz -o build/preview

preview: build/preview
	PD_PREVIEW_MODE=ecoflow-river PD_PREVIEW_PATH=build/ecoflow-river-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=ecoflow-river PD_PREVIEW_PATH=build/portrait-ecoflow-river-preview.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow-river-login PD_PREVIEW_PATH=build/ecoflow-river-login-preview.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow-error PD_PREVIEW_PATH=build/ecoflow-error-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=ecoflow-error PD_PREVIEW_PATH=build/portrait-ecoflow-error-preview.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow PD_PREVIEW_PATH=build/ecoflow-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=ecoflow PD_PREVIEW_PATH=build/portrait-ecoflow-preview.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow-setup PD_PREVIEW_PATH=build/ecoflow-setup-preview.svg ./build/preview
	PD_PREVIEW_MODE=ecoflow-confirm PD_PREVIEW_PATH=build/ecoflow-confirm-preview.svg ./build/preview
	PD_PREVIEW_MODE=quiet PD_PREVIEW_PATH=build/quiet-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=quiet PD_PREVIEW_PATH=build/portrait-quiet-preview.svg ./build/preview
	PD_PREVIEW_MODE=devices-confirm PD_PREVIEW_PATH=build/devices-confirm-preview.svg ./build/preview
	PD_PREVIEW_MODE=devices-denied PD_PREVIEW_PATH=build/devices-denied-preview.svg ./build/preview
	PD_PREVIEW_MODE=devices PD_PREVIEW_PATH=build/devices-preview.svg ./build/preview
	PD_PREVIEW_MODE=devices-setup PD_PREVIEW_PATH=build/devices-setup-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=devices PD_PREVIEW_PATH=build/portrait-devices-preview.svg ./build/preview
	PD_PREVIEW_MODE=modes-eco PD_PREVIEW_PATH=build/modes-eco-preview.svg ./build/preview
	PD_PREVIEW_MODE=modes-boost PD_PREVIEW_PATH=build/modes-boost-preview.svg ./build/preview
	PD_PREVIEW_MODE=modes-confirm PD_PREVIEW_PATH=build/modes-confirm-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=modes-eco PD_PREVIEW_PATH=build/portrait-modes-preview.svg ./build/preview
	PD_PREVIEW_MODE=power-off PD_PREVIEW_PATH=build/power-off-preview.svg ./build/preview
	PD_PREVIEW_MODE=power-offline PD_PREVIEW_PATH=build/power-offline-preview.svg ./build/preview
	PD_PREVIEW_MODE=power-confirm PD_PREVIEW_PATH=build/power-confirm-preview.svg ./build/preview
	PD_PREVIEW_MODE=heater-home PD_PREVIEW_PATH=build/heater-home-preview.svg ./build/preview
	PD_PREVIEW_MODE=heater PD_PREVIEW_PATH=build/heater-preview.svg ./build/preview
	PD_PREVIEW_MODE=heater-login PD_PREVIEW_PATH=build/heater-login-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=heater PD_PREVIEW_PATH=build/portrait-heater-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=heater-home PD_PREVIEW_PATH=build/portrait-heater-home-preview.svg ./build/preview
	mkdir -p build
	./build/preview
	PD_PREVIEW_MODE=night PD_PREVIEW_PATH=build/night-preview.svg ./build/preview
	PD_PREVIEW_MODE=light-on PD_PREVIEW_PATH=build/light-on-preview.svg ./build/preview
	PD_PREVIEW_MODE=display PD_PREVIEW_PATH=build/display-preview.svg ./build/preview
	PD_PREVIEW_MODE=charts PD_PREVIEW_PATH=build/charts-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=charts PD_PREVIEW_PATH=build/charts-portrait-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=display PD_PREVIEW_PATH=build/display-portrait-preview.svg ./build/preview
	PD_PREVIEW_MODE=meter PD_PREVIEW_PATH=build/battery-preview.svg ./build/preview
	PD_PREVIEW_MODE=outage PD_PREVIEW_PATH=build/outage-preview.svg ./build/preview
	PD_PREVIEW_MODE=saver-settings PD_PREVIEW_PATH=build/saver-settings-preview.svg ./build/preview
	PD_PREVIEW_MODE=saver-home PD_PREVIEW_PATH=build/saver-home-preview.svg ./build/preview
	@for section in widgets rotation saver; do \
		PD_PREVIEW_MODE=$$section PD_PREVIEW_PATH=build/$$section-preview.svg ./build/preview || exit 1; \
		PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=$$section PD_PREVIEW_PATH=build/portrait-$$section-preview.svg ./build/preview || exit 1; \
	done
	PD_PREVIEW_MODE=settings PD_PREVIEW_PATH=build/settings-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=settings PD_PREVIEW_PATH=build/portrait-settings-preview.svg ./build/preview
	PD_PREVIEW_MODE=air PD_PREVIEW_PATH=build/air-preview.svg ./build/preview
	PD_PREVIEW_MODE=empty PD_PREVIEW_PATH=build/empty-preview.svg ./build/preview
	PD_PREVIEW_MODE=alert-night PD_PREVIEW_PATH=build/alert-night-preview.svg ./build/preview
	PD_PREVIEW_MODE=stale PD_PREVIEW_PATH=build/stale-preview.svg ./build/preview
	PD_PREVIEW_MODE=alert PD_PREVIEW_PATH=build/alert-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=air PD_PREVIEW_PATH=build/portrait-air-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=alert PD_PREVIEW_PATH=build/portrait-alert-preview.svg ./build/preview
	PD_PREVIEW_MODE=info PD_PREVIEW_PATH=build/info-preview.svg ./build/preview
	PD_PREVIEW_MODE=weather PD_PREVIEW_PATH=build/weather-preview.svg ./build/preview
	PD_PREVIEW_MODE=rates PD_PREVIEW_PATH=build/rates-preview.svg ./build/preview
	PD_PREVIEW_MODE=tomorrow PD_PREVIEW_PATH=build/tomorrow-preview.svg ./build/preview
	PD_PREVIEW_MODE=offline PD_PREVIEW_PATH=build/offline-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_PATH=build/portrait-preview.svg ./build/preview
	PD_PREVIEW_PORTRAIT=1 PD_PREVIEW_MODE=tomorrow PD_PREVIEW_PATH=build/portrait-tomorrow-preview.svg ./build/preview

native:
	test -x "$(CC_ARM)" || (echo 'Set SDK_ROOT to the absolute path of SDK_6.3.0/SDK-A13 (5.19 branch)'; exit 1)
	mkdir -p dist/pocketdash
	LD_LIBRARY_PATH="$(SDK_ROOT)/usr/lib$${LD_LIBRARY_PATH:+:$$LD_LIBRARY_PATH}" \
		"$(CC_ARM)" --sysroot="$(SDK_SYSROOT)" -std=gnu99 -mcpu=cortex-a8 -march=armv7-a -mfpu=neon -mfloat-abi=softfp \
		-O2 -Wall -Wextra -Werror -Wno-deprecated-declarations -DPD_LEGACY_OPENSSL \
		-I"$(SDK_SYSROOT)/usr/local/include" -I"$(SDK_SYSROOT)/usr/include/freetype2" -Isrc \
		src/ui.c src/network.c src/ssl_compat.c $(CORE) $(TAPO) src/ecoflow.c $(ACCOUNTS) src/account_key.c -L"$(SDK_SYSROOT)/usr/local/lib" \
		-o dist/PocketDash.app -linkview -lcurl -lssl -lcrypto -lpthread -lm -lrt -lz
	cp config/config.example.json dist/pocketdash/config.json
	chmod +x dist/PocketDash.app

package: native
	cp /etc/ssl/certs/ca-certificates.crt dist/pocketdash/cacert.pem
	python3 tools/package.py

clean:
	rm -rf build dist
