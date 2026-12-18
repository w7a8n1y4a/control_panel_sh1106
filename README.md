# control-panel-sh1106

Shows monochrome frames on an SH1106 OLED and publishes optional rotary encoder and button actions.

Parameter | Implementation
-- | --
Type | actor
Platforms | esp8266, esp32, esp32s2, esp32s3, esp32s31, esp32c2, esp32c3, esp32c5, esp32c6, esp32c61
Contract version | v1

## Schema

<div align="center"><img align="center" src="https://minio.pepemoss.com/public-data/schema/control_panel_sh1106_esp32s3_zero.png"></div>

## ESP32-C3 Super Mini wiring

<div align="center"><img align="center" src="https://minio.pepemoss.com/public-data/schema/control_panel_sh1106_esp32c3_super_mini.png"></div>

## ESP8266 Wemos D1 Mini wiring

<div align="center"><img align="center" src="https://minio.pepemoss.com/public-data/schema/control_panel_sh1106_esp8266_wemos_d1_mini.png"></div>

## Models

1. [V3 inner capsule](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_insert.stl)
2. [V3 SH1106 display mount](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_panel.stl)
3. [V3 KY-040 encoder mount](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_encoder.stl)
4. [V3 ESP32-S3 Zero mount](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_mc_esp32s3_zero.stl)
5. [V3 ESP32-C3 Super Mini mount](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_mc_esp32с3_super_mini.stl)
6. [V3 Wemos D1 Mini mount](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_mc_wemos_d1_minii.stl)
7. [V3 outer capsule](https://minio.pepemoss.com/public-data/model/control_panel_sh1106/v3/stl/capsule_casing.stl)

## Work algorithm

The panel receives independent PUF2 frames on `frame_stream`. Pixels are page-major with one byte per vertical group of eight pixels. A frame carries its dimensions, sequence, and nominal frame rate. The panel can display the next valid frame immediately after a gap. PUF2 decoding runs on a separate receive path from service commands.

The optional encoder publishes `Right` and `Left` on rotation. Its button publishes `One`, `Double`, or `Long` according to the configured timing. Events use plain UTF-8 text.

To control frame dimensions, GPIO, or input timings after installation, save the environment in Pepeunit and send an environment update. The same release asset is used for firmware updates.

## Installation

1. Create a Control Panel SH1106 Unit in Pepeunit. Under **Version**, select the tag and the release asset named `control-panel-sh1106-CHIP.bin` for the board's chip.
2. Set `PUC_WIFI_SSID` and `PUC_WIFI_PASS` in **Environment variables**. Leave the password empty for an open network. Match the GPIO settings to the wiring. Set `FF_ENCODER_ENABLE=false` for a display without an encoder.
3. Download the firmware and `.env` from **Installation**. Connect the board over USB. Erase its flash, then write both files. [Install esptool](https://docs.espressif.com/projects/esptool/en/latest/esp32/installation.html).

   The erase step deletes all existing data on the board's flash. For ESP32-S31, use esptool 5.3.0 or later. [esptool 5.3.0 release notes](https://github.com/espressif/esptool/releases/tag/v5.3.0).

   ```sh
   esptool --port PORT --after no-reset erase-flash &&
   esptool --port PORT --after no-reset write-flash 0x0 control-panel-sh1106-CHIP.bin &&
   esptool --port PORT write-flash 0x1C000 .env
   ```

   Substitute the board's serial port for `PORT` and the chip name for `CHIP`. On ESP8266 write `.env` at `0x11000`.
4. Check that the Unit comes online. Link a PUF2 frame source to `frame_stream` and match its frame size to the display. Link `encoder_action` to a receiver if an encoder is connected.

A pin value of `-1` selects the GPIO in the table. Pin numbers are GPIO numbers, including on boards whose labels use a different numbering scheme.

| Platform | SCL | SDA | Button | DT | CLK |
| --- | ---: | ---: | ---: | ---: | ---: |
| `esp8266` | 5 | 4 | 12 | 13 | 14 |
| `esp32` | 22 | 21 | 25 | 26 | 27 |
| `esp32s2`, `esp32s3`, `esp32s31` | 9 | 8 | 4 | 5 | 6 |
| `esp32c3` | 2 | 3 | 8 | 9 | 10 |
| `esp32c2`, `esp32c5`, `esp32c6`, `esp32c61` | 7 | 6 | 4 | 5 | 3 |

## Environment

| Name | Type | Default | Description |
| --- | --- | --- | --- |
| `FREQ` | `int` | `-1` | CPU frequency supported by the chip. Use -1 for its automatic frequency. |
| `FF_ENCODER_ENABLE` | `bool` | `true` | Enable the rotary encoder and button. |
| `PIN_SCL` | `int` | `-1` | Display I2C SCL GPIO. Use -1 for the platform default. |
| `PIN_SDA` | `int` | `-1` | Display I2C SDA GPIO. Use -1 for the platform default. |
| `I2C_FREQUENCY` | `int` | `-1` | I2C bus frequency from 10000 to 400000 Hz. Use -1 for 400000 Hz. |
| `I2C_ADDRESS` | `string` | `"0x3c"` | Seven-bit display address written in hex, normally 0x3c or 0x3d. |
| `DISPLAY_WIDTH` | `int` | `128` | Width of each incoming frame and the display area in pixels. |
| `DISPLAY_HEIGHT` | `int` | `64` | Height of each incoming frame and the display area in pixels. |
| `PIN_BUTTON` | `int` | `-1` | Active-low encoder button GPIO. Use -1 for the platform default. |
| `PIN_ENCODER_CLK` | `int` | `-1` | Encoder CLK GPIO. Use -1 for the platform default. |
| `PIN_ENCODER_DT` | `int` | `-1` | Encoder DT GPIO. Use -1 for the platform default. |
| `BUTTON_DEBOUNCE_TIME` | `int` | `20` | Time for a button level to stabilize. |
| `BUTTON_DOUBLE_CLICK_TIME` | `int` | `250` | Time to wait for the second click. |
| `BUTTON_LONG_PRESS_TIME` | `int` | `400` | Time to hold the button for a long press. |
| `ENCODER_STEPS_PER_DETENT` | `int` | `4` | Quadrature transitions per encoder detent. |
| `PUC_WIFI_SSID` | `string` | — | Wi-Fi network name. |
| `PUC_WIFI_PASS` | `string` | — | Wi-Fi password. Leave empty for an open network. |

## Input

| Topic | Type | QoS | Description |
| --- | --- | --- | --- |
| `frame_stream` | `bytes` | `0` | Independent PUF2 monochrome frame, packed or run-length encoded. |
| `update` | `object` | `1` | Update the Unit program to the specified version. |
| `env_update` | `object` | `1` | Download and apply the current .env. |
| `io_topics_update` | `object` | `1` | Download the current io_topics.yml and update subscriptions. |
| `log_sync` | `object` | `1` | Send stored logs through the log Output. |
| `reset` | `object` | `1` | Restart the device or program. |

## Output

| Topic | Type | QoS | Description |
| --- | --- | --- | --- |
| `encoder_action` | `string` | `0` | A short, double, or long press, or one detent of rotation. |
| `state` | `object` | `0` | Report the program version and system state. |
| `log` | `array` | `0` | Send a batch of log entries. |
