.DEFAULT_GOAL := build

TARGET ?= esp32c3
PORT ?= /dev/ttyUSB0
BAUD ?= 460800
ESP32_IMAGE ?= espressif/idf:v6.1.1
ESP8266_IMAGE ?= w7a8n1y4a/esp8266-builder:v3.4
ENV_FILE ?= .env
JOBS ?= 4
SDK_COMMIT := e6c340e64a4cf39359e4ca57647e76322aeed00d
SDK_URL ?= https://git.pepemoss.com/pepe/pepeunit/libs/pepeunit_esp_idf_client.git
LOCAL_SDK := $(abspath ../../../libs/pepeunit_esp_idf_client)
SDK_DIR ?= $(if $(wildcard $(LOCAL_SDK)/include/pu_client.h),$(LOCAL_SDK),$(CURDIR)/.deps/pepeunit_esp_idf_client)
ESP32_TARGETS := esp32 esp32s2 esp32s3 esp32c2 esp32c3 esp32c5 esp32c6 esp32c61 esp32s31
TARGETS := $(ESP32_TARGETS) esp8266

ifeq ($(filter $(TARGET),$(TARGETS)),)
$(error Unsupported TARGET $(TARGET). Choose one of $(TARGETS))
endif

PROJECT := $(CURDIR)/build/$(TARGET)/project
SDK_STAGE := $(PROJECT)/pepeunit_esp_idf_client
SDK_ARCHIVE := $(PROJECT)/pepeunit_esp_idf_client.tar
DIST := $(CURDIR)/dist
HOST_TESTS := $(CURDIR)/build/host-tests
ARTIFACT := control-panel-sh1106-$(TARGET)
DOCKER := docker run --rm --user $(shell id -u):$(shell id -g) --env HOME=/tmp
IDF := $(DOCKER) --mount "type=bind,source=$(PROJECT),target=/project" \
       --mount "type=bind,source=$(SDK_STAGE),target=/opt/pepeunit_esp_idf_client,readonly" \
       --env GIT_CONFIG_COUNT=1 --env GIT_CONFIG_KEY_0=safe.directory \
       --env GIT_CONFIG_VALUE_0=/opt/esp/idf/components/openthread/openthread \
       --workdir /project $(ESP32_IMAGE) idf.py -B /project/out \
       -D IDF_TARGET=$(TARGET) -D PEPEUNIT_CLIENT_DIR=/opt/pepeunit_esp_idf_client
RTOS := $(DOCKER) --platform linux/amd64 \
        --mount "type=bind,source=$(CURDIR),target=/project" \
        --workdir /project/esp8266 $(ESP8266_IMAGE)
MERGE := $(DOCKER) --mount "type=bind,source=$(CURDIR),target=/project,readonly" \
         --mount "type=bind,source=$(abspath $(DIST)),target=/output" \
         --workdir /project $(ESP32_IMAGE) python -m esptool --chip esp8266

.PHONY: sdk build ota release provision targets prepare test

targets:
	@printf '%s\n' $(TARGETS)

test:
	mkdir -p "$(HOST_TESTS)"
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -Icommon tests/panel_frame_test.c common/panel_frame.c -o "$(HOST_TESTS)/frames"
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -Icommon tests/panel_playout_test.c common/panel_frame.c -o "$(HOST_TESTS)/playout"
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror -Icommon tests/panel_driver_test.c common/panel_encoder.c common/sh1106.c -o "$(HOST_TESTS)/driver"
	"$(HOST_TESTS)/frames"
	"$(HOST_TESTS)/playout"
	"$(HOST_TESTS)/driver"

sdk:
	@if [ ! -d "$(SDK_DIR)/.git" ] && [ ! -f "$(SDK_DIR)/.git" ]; then \
	  mkdir -p "$(dir $(SDK_DIR))" && \
	  git clone --no-checkout "$(SDK_URL)" "$(SDK_DIR)"; \
	fi
	@git -C "$(SDK_DIR)" cat-file -e "$(SDK_COMMIT)^{commit}"

ifeq ($(TARGET),esp8266)
ENV_OFFSET := 0x11000
ENV_BYTES := 8192

build:
	$(RTOS) bash -ec 'if [ ! -f sdkconfig ]; then make defconfig; fi; exec make -j$(JOBS)'

release: build
	mkdir -p "$(DIST)"
	$(MERGE) merge-bin -o /output/$(ARTIFACT).bin \
	  0x0 esp8266/build/bootloader/bootloader.bin \
	  0x8000 esp8266/build/partitions.bin \
	  0xF000 esp8266/build/ota_data_initial.bin \
	  0x20000 esp8266/build/control-panel-sh1106-esp8266.bin
else
ENV_OFFSET := 0x1C000
ENV_BYTES := 16384

prepare: sdk
	mkdir -p "$(PROJECT)"
	cp CMakeLists.txt sdkconfig.defaults partitions.csv "$(PROJECT)/"
	cp -R main common "$(PROJECT)/"
	git -C "$(SDK_DIR)" archive --format=tar --output="$(SDK_ARCHIVE)" "$(SDK_COMMIT)" \
	  CMakeLists.txt Kconfig idf_component.yml include src
	rm -rf "$(SDK_STAGE)"
	mkdir -p "$(SDK_STAGE)"
	tar -xf "$(SDK_ARCHIVE)" -C "$(SDK_STAGE)"
	rm -f "$(SDK_ARCHIVE)"
	patch --batch --forward --quiet -p1 -d "$(SDK_STAGE)" < patches/esp-idf-client-merged-ota.patch
	patch --batch --forward --quiet -p1 -d "$(SDK_STAGE)" < patches/esp-idf-client-direct-input.patch

build: prepare
	$(IDF) build

release: prepare
	mkdir -p "$(DIST)"
	$(IDF) build merge-bin -o /project/out/release.bin
	cp "$(PROJECT)/out/release.bin" "$(DIST)/$(ARTIFACT).bin"
endif

ota: release

# Run only for first provisioning or a deliberate full reinstall on a physical board.
provision:
	@test -s "$(ENV_FILE)" || { echo 'Set ENV_FILE to the downloaded Unit .env'; exit 1; }
	@test "$$(wc -c < "$(ENV_FILE)")" -le "$(ENV_BYTES)" || { echo '.env exceeds the staging partition'; exit 1; }
	@test -s "$(DIST)/$(ARTIFACT).bin" || { echo 'Run make release for this TARGET first'; exit 1; }
	$(DOCKER) --device="$(PORT)" --group-add "$$(stat -c %g "$(PORT)")" \
	  --mount "type=bind,source=$(DIST),target=/images,readonly" \
	  --mount "type=bind,source=$(abspath $(ENV_FILE)),target=/provision.env,readonly" \
	  $(ESP32_IMAGE) python -m esptool --chip $(TARGET) --port "$(PORT)" --baud $(BAUD) \
	  --after no-reset write-flash 0x0 "/images/$(ARTIFACT).bin"
	$(DOCKER) --device="$(PORT)" --group-add "$$(stat -c %g "$(PORT)")" \
	  --mount "type=bind,source=$(abspath $(ENV_FILE)),target=/provision.env,readonly" \
	  $(ESP32_IMAGE) python -m esptool --chip $(TARGET) --port "$(PORT)" --baud $(BAUD) \
	  write-flash $(ENV_OFFSET) /provision.env
