# THEA1200 Wi-Fi PPP Gateway — convenience wrapper around ESP-IDF's idf.py.
#
# Prerequisite: source the ESP-IDF environment once per shell so idf.py is on PATH:
#     . $HOME/esp/esp-idf/export.sh
#
# Override defaults on the command line, e.g.:  make flash PORT=/dev/ttyACM1
PORT    ?= /dev/ttyACM0
BAUD    ?= 460800
TARGET  ?= esp32s3
PING_IP ?= 1.1.1.1
PYTHON  ?= python3

# Diagnostic overlay: console on UART0 + lwIP PPP debug (readable over the bridge).
DIAG_DEFAULTS := sdkconfig.defaults;sdkconfig.diag

.DEFAULT_GOAL := help

# Fail early with a friendly message if ESP-IDF isn't sourced.
define REQUIRE_IDF
	@command -v idf.py >/dev/null 2>&1 || { \
	  echo "ERROR: idf.py not found. Source ESP-IDF first:"; \
	  echo "       . \$$HOME/esp/esp-idf/export.sh"; exit 1; }
endef

.PHONY: help
help: ## Show this help
	@echo "THEA1200 Wi-Fi PPP Gateway — make targets:"
	@grep -E '^[a-zA-Z_-]+:.*?## .*$$' $(MAKEFILE_LIST) \
	  | awk 'BEGIN{FS=":.*?## "}{printf "  \033[36m%-14s\033[0m %s\n", $$1, $$2}'
	@echo
	@echo "Vars: PORT=$(PORT) BAUD=$(BAUD) TARGET=$(TARGET) PING_IP=$(PING_IP)"

.PHONY: set-target
set-target: ## Set the chip target (default esp32s3)
	$(REQUIRE_IDF)
	idf.py set-target $(TARGET)

# Overlays always reapply cleanly only on a fresh sdkconfig, so each build-type
# target removes it first. Config is driven by the sdkconfig.* files, not by
# manual menuconfig edits (which this will discard).
.PHONY: build
build: ## Build the default (MiamiDX/UART) firmware
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults" reconfigure build

.PHONY: flash
flash: ## Build + flash default (MiamiDX/UART) firmware (app only; keeps NVS/Wi-Fi creds)
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults" reconfigure
	idf.py -p $(PORT) -b $(BAUD) flash

.PHONY: menuconfig
menuconfig: ## Open the ESP-IDF configuration menu
	$(REQUIRE_IDF)
	idf.py menuconfig

.PHONY: monitor
monitor: ## Serial monitor on the diagnostic console (S3 USB-Serial/JTAG port)
	$(REQUIRE_IDF)
	idf.py -p $(MONITOR_PORT) monitor

.PHONY: diag
diag: ## Build + flash the DIAGNOSTIC build (console+PPP debug on UART0 — not for production)
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="$(DIAG_DEFAULTS)" reconfigure build
	idf.py -p $(PORT) -b $(BAUD) flash

.PHONY: roadshow
roadshow: ## Build + flash the Roadshow variant (UART XON/XOFF disabled)
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.roadshow" reconfigure build
	idf.py -p $(PORT) -b $(BAUD) flash

.PHONY: usbcdc
usbcdc: ## Build + flash native-USB-CDC variant (PPP over native USB; console on UART0)
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.usbcdc" reconfigure build
	idf.py -p $(PORT) -b $(BAUD) flash

.PHONY: stopwatch
stopwatch: ## Build + flash for the M5Stack StopWatch (native USB + on-screen status)
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.usbcdc;sdkconfig.stopwatch" reconfigure build
	idf.py -p $(PORT) -b $(BAUD) flash

.PHONY: echo
echo: ## Build + flash the Phase-0 serial echo-test firmware
	$(REQUIRE_IDF)
	rm -f sdkconfig
	idf.py -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.echo" reconfigure build
	idf.py -p $(PORT) -b $(BAUD) flash

.PHONY: provision
provision: ## Flash Wi-Fi creds (and optional PPP_BAUD=..) to NVS from wifi_credentials.csv or SSID=..
	@baudarg=""; [ -n "$(PPP_BAUD)" ] && baudarg="--ppp-baud $(PPP_BAUD)"; \
	if [ -f wifi_credentials.csv ]; then \
	  $(PYTHON) tools/provision.py --port $(PORT) --from-file wifi_credentials.csv $$baudarg; \
	elif [ -n "$(SSID)" ]; then \
	  $(PYTHON) tools/provision.py --port $(PORT) --ssid "$(SSID)" $$baudarg; \
	else \
	  echo "Create wifi_credentials.csv (see .example) or run: make provision SSID=YourNet"; exit 1; \
	fi

.PHONY: probe
probe: ## Verify the PPP server responds (LCP) without pppd
	$(PYTHON) tools/ppp_probe.py $(PORT)

.PHONY: ppp-test
ppp-test: ## Full PPP client test via pppd (needs sudo, normal shell); routes PING_IP over ppp0
	sudo tools/test_ppp.sh $(PORT) $(PING_IP)

.PHONY: serial-test
serial-test: ## Phase-0 host echo test (requires echo-test firmware flashed)
	$(PYTHON) tools/test_serial.py $(PORT)

.PHONY: test
test: ## Run host-only unit tests (no hardware)
	$(PYTHON) tests/test_ppp_framing.py

.PHONY: erase
erase: ## Erase the entire flash (removes firmware AND Wi-Fi creds)
	$(REQUIRE_IDF)
	idf.py -p $(PORT) erase-flash

.PHONY: clean
clean: ## Remove build output
	$(REQUIRE_IDF)
	idf.py fullclean || rm -rf build

.PHONY: distclean
distclean: ## Remove build output, sdkconfig and caches (not credentials)
	rm -rf build .cache managed_components dependencies.lock sdkconfig sdkconfig.old \
	       tools/__pycache__ tests/__pycache__

# Default monitor port = same bridge; override if logs are on the S3 native USB.
MONITOR_PORT ?= $(PORT)
