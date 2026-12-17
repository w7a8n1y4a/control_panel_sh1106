# control-panel-sh1106

Shows monochrome frames on an SH1106 OLED and publishes optional rotary encoder and button actions.

Parameter | Implementation
-- | --
Type | actor
Platforms | esp8266, esp32, esp32s2, esp32s3, esp32s31, esp32c2, esp32c3, esp32c5, esp32c6, esp32c61
Contract version | v1

## ESP32-S3 Zero wiring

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

```json
{
  "FREQ": {
    "type": "int",
    "min": -1,
    "max": 360000000,
    "default": -1,
    "unit": "Hz",
    "description": "CPU frequency supported by the chip. Use -1 for its automatic frequency.",
    "optional": false,
    "nullable": false
  },
  "FF_ENCODER_ENABLE": {
    "type": "bool",
    "enum": [
      false,
      true
    ],
    "default": true,
    "description": "Enable the rotary encoder and button.",
    "optional": false,
    "nullable": false
  },
  "PIN_SCL": {
    "type": "int",
    "min": -1,
    "max": 63,
    "default": -1,
    "description": "Display I2C SCL GPIO. Use -1 for the platform default.",
    "optional": false,
    "nullable": false
  },
  "PIN_SDA": {
    "type": "int",
    "min": -1,
    "max": 63,
    "default": -1,
    "description": "Display I2C SDA GPIO. Use -1 for the platform default.",
    "optional": false,
    "nullable": false
  },
  "I2C_FREQUENCY": {
    "type": "int",
    "min": -1,
    "max": 400000,
    "default": -1,
    "unit": "Hz",
    "description": "I2C bus frequency from 10000 to 400000 Hz. Use -1 for 400000 Hz.",
    "optional": false,
    "nullable": false
  },
  "I2C_ADDRESS": {
    "type": "string",
    "max_length": 4,
    "default": "0x3c",
    "description": "Seven-bit display address written in hex, normally 0x3c or 0x3d.",
    "optional": false,
    "nullable": false
  },
  "DISPLAY_WIDTH": {
    "type": "int",
    "min": 1,
    "max": 128,
    "default": 128,
    "description": "Width of each incoming frame and the display area in pixels.",
    "optional": false,
    "nullable": false
  },
  "DISPLAY_HEIGHT": {
    "type": "int",
    "min": 16,
    "max": 64,
    "default": 64,
    "description": "Height of each incoming frame and the display area in pixels.",
    "optional": false,
    "nullable": false
  },
  "PIN_BUTTON": {
    "type": "int",
    "min": -1,
    "max": 63,
    "default": -1,
    "description": "Active-low encoder button GPIO. Use -1 for the platform default.",
    "optional": false,
    "nullable": false
  },
  "PIN_ENCODER_CLK": {
    "type": "int",
    "min": -1,
    "max": 63,
    "default": -1,
    "description": "Encoder CLK GPIO. Use -1 for the platform default.",
    "optional": false,
    "nullable": false
  },
  "PIN_ENCODER_DT": {
    "type": "int",
    "min": -1,
    "max": 63,
    "default": -1,
    "description": "Encoder DT GPIO. Use -1 for the platform default.",
    "optional": false,
    "nullable": false
  },
  "BUTTON_DEBOUNCE_TIME": {
    "type": "int",
    "min": 1,
    "max": 1000,
    "default": 20,
    "unit": "ms",
    "description": "Time for a button level to stabilize.",
    "optional": false,
    "nullable": false
  },
  "BUTTON_DOUBLE_CLICK_TIME": {
    "type": "int",
    "min": 1,
    "max": 10000,
    "default": 250,
    "unit": "ms",
    "description": "Time to wait for the second click.",
    "optional": false,
    "nullable": false
  },
  "BUTTON_LONG_PRESS_TIME": {
    "type": "int",
    "min": 1,
    "max": 10000,
    "default": 400,
    "unit": "ms",
    "description": "Time to hold the button for a long press.",
    "optional": false,
    "nullable": false
  },
  "ENCODER_STEPS_PER_DETENT": {
    "type": "int",
    "min": 1,
    "max": 16,
    "default": 4,
    "description": "Quadrature transitions per encoder detent.",
    "optional": false,
    "nullable": false
  },
  "PUC_WIFI_SSID": {
    "type": "string",
    "max_length": 32,
    "example": "<SSID>",
    "description": "Wi-Fi network name.",
    "optional": false,
    "nullable": false
  },
  "PUC_WIFI_PASS": {
    "type": "string",
    "max_length": 64,
    "optional": true,
    "secret": true,
    "example": "<PASSWORD>",
    "description": "Wi-Fi password. Leave empty for an open network.",
    "nullable": false
  }
}
```

## Input

```json
{
  "frame_stream": {
    "type": "bytes",
    "codec": "raw",
    "qos": 0,
    "max_bytes": 1042,
    "description": "Independent PUF2 monochrome frame, packed or run-length encoded.",
    "optional": false,
    "nullable": false
  },
  "update": {
    "type": "object",
    "qos": 1,
    "description": "Update the Unit program to the specified version.",
    "fields": {
      "command": {
        "type": "string",
        "max_bytes": 16,
        "enum": [
          "Update"
        ],
        "optional": false,
        "nullable": false
      },
      "pu_tag_version": {
        "type": "string",
        "max_bytes": 4096,
        "optional": false,
        "nullable": false
      },
      "asset_url": {
        "type": "string",
        "max_bytes": 2048,
        "optional": false,
        "nullable": false
      },
      "asset_name": {
        "type": "string",
        "max_bytes": 4096,
        "optional": false,
        "nullable": false
      }
    },
    "optional": false,
    "nullable": false,
    "extra": false,
    "codec": "json"
  },
  "env_update": {
    "type": "object",
    "qos": 1,
    "description": "Download and apply the current .env.",
    "fields": {
      "command": {
        "type": "string",
        "max_bytes": 16,
        "enum": [
          "EnvUpdate"
        ],
        "optional": false,
        "nullable": false
      }
    },
    "optional": false,
    "nullable": false,
    "extra": false,
    "codec": "json"
  },
  "io_topics_update": {
    "type": "object",
    "qos": 1,
    "description": "Download the current io_topics.yml and update subscriptions.",
    "fields": {
      "command": {
        "type": "string",
        "max_bytes": 16,
        "enum": [
          "IOTopicsUpdate"
        ],
        "optional": false,
        "nullable": false
      }
    },
    "optional": false,
    "nullable": false,
    "extra": false,
    "codec": "json"
  },
  "log_sync": {
    "type": "object",
    "qos": 1,
    "description": "Send stored logs through the log Output.",
    "fields": {
      "command": {
        "type": "string",
        "max_bytes": 16,
        "enum": [
          "LogSync"
        ],
        "optional": false,
        "nullable": false
      }
    },
    "optional": false,
    "nullable": false,
    "extra": false,
    "codec": "json"
  },
  "reset": {
    "type": "object",
    "qos": 1,
    "description": "Restart the device or program.",
    "fields": {
      "command": {
        "type": "string",
        "max_bytes": 16,
        "enum": [
          "Reset"
        ],
        "optional": false,
        "nullable": false
      }
    },
    "optional": false,
    "nullable": false,
    "extra": false,
    "codec": "json"
  }
}
```

## Output

```json
{
  "encoder_action": {
    "type": "string",
    "codec": "utf8",
    "qos": 0,
    "enum": [
      "One",
      "Double",
      "Long",
      "Right",
      "Left"
    ],
    "max_bytes": 6,
    "description": "A short, double, or long press, or one detent of rotation.",
    "examples": {
      "Single click": "One",
      "Double-click": "Double",
      "Long press": "Long",
      "Turn right": "Right",
      "Turn left": "Left"
    },
    "optional": false,
    "nullable": false,
    "routing": "broadcast"
  },
  "state": {
    "type": "object",
    "description": "Report the program version and system state.",
    "fields": {
      "pu_tag_version": {
        "type": "string",
        "max_bytes": 4096,
        "optional": false,
        "nullable": false
      },
      "time": {
        "type": "object",
        "optional": true,
        "fields": {
          "uptime": {
            "type": "int",
            "min": 0,
            "unit": "ms",
            "optional": true,
            "description": "Time elapsed since the Unit client initialized.",
            "nullable": false,
            "max": 9223372036854775807
          },
          "current_datetime": {
            "type": "int",
            "min": 0,
            "unit": "ms",
            "optional": true,
            "description": "Current device time in milliseconds since the Unix epoch.",
            "nullable": false,
            "max": 9223372036854775807
          }
        },
        "nullable": false,
        "extra": false
      },
      "memory": {
        "type": "object",
        "optional": true,
        "fields": {
          "ram_free": {
            "type": "int",
            "min": 0,
            "unit": "By",
            "optional": true,
            "nullable": false,
            "max": 9223372036854775807
          },
          "ram_size": {
            "type": "int",
            "min": 0,
            "unit": "By",
            "optional": true,
            "nullable": false,
            "max": 9223372036854775807
          },
          "flash_free": {
            "type": "int",
            "min": 0,
            "unit": "By",
            "optional": true,
            "nullable": false,
            "max": 9223372036854775807
          },
          "flash_size": {
            "type": "int",
            "min": 0,
            "unit": "By",
            "optional": true,
            "nullable": false,
            "max": 9223372036854775807
          }
        },
        "nullable": false,
        "extra": false
      },
      "network": {
        "type": "object",
        "optional": true,
        "fields": {
          "ip": {
            "type": "string",
            "max_bytes": 45,
            "optional": true,
            "nullable": false
          },
          "netmask": {
            "type": "string",
            "max_bytes": 45,
            "optional": true,
            "nullable": false
          },
          "gateway": {
            "type": "string",
            "max_bytes": 45,
            "optional": true,
            "nullable": false
          }
        },
        "nullable": false,
        "extra": false
      },
      "cpu": {
        "type": "object",
        "optional": true,
        "fields": {
          "frequency": {
            "type": "int",
            "min": 0,
            "unit": "Hz",
            "optional": true,
            "nullable": false,
            "max": 9223372036854775807
          },
          "cores": {
            "type": "int",
            "min": 1,
            "optional": true,
            "description": "Number of logical CPU cores.",
            "nullable": false,
            "max": 9223372036854775807
          }
        },
        "nullable": false,
        "extra": false
      }
    },
    "optional": false,
    "nullable": false,
    "extra": false,
    "codec": "json",
    "qos": 0,
    "routing": "broadcast"
  },
  "log": {
    "type": "array",
    "description": "Send a batch of log entries.",
    "min_items": 1,
    "items": {
      "type": "object",
      "fields": {
        "level": {
          "type": "string",
          "max_bytes": 16,
          "enum": [
            "Debug",
            "Info",
            "Warning",
            "Error",
            "Critical"
          ],
          "optional": false,
          "nullable": false
        },
        "text": {
          "type": "string",
          "max_bytes": 4096,
          "optional": false,
          "nullable": false
        },
        "create_datetime": {
          "type": "string",
          "max_bytes": 64,
          "optional": true,
          "nullable": false
        }
      },
      "optional": false,
      "nullable": false,
      "extra": false
    },
    "optional": false,
    "nullable": false,
    "codec": "json",
    "qos": 0,
    "routing": "broadcast"
  }
}
```
