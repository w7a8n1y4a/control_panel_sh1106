// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

typedef struct {
    int scl;
    int sda;
    int button;
    int dt;
    int clk;
} panel_pins_t;

#define PANEL_PINS_ESP8266 ((panel_pins_t){5, 4, 12, 13, 14})
#define PANEL_PINS_ESP32 ((panel_pins_t){22, 21, 25, 26, 27})
#define PANEL_PINS_ESP32S ((panel_pins_t){9, 8, 4, 5, 6})
#define PANEL_PINS_ESP32C3 ((panel_pins_t){2, 3, 8, 9, 10})
#define PANEL_PINS_ESP32C ((panel_pins_t){7, 6, 4, 5, 3})
