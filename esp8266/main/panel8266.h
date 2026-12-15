// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "panel_encoder.h"
#include "panel_frame.h"
#include "panel_pins.h"

typedef struct {
    panel_pins_t pins;
    panel_encoder_options_t encoder;
    unsigned cpu_hz;
    unsigned i2c_hz;
    uint16_t width;
    uint16_t height;
    uint8_t address;
    bool encoder_enabled;
} panel8266_settings_t;

esp_err_t panel8266_start(const panel8266_settings_t *initial, TaskHandle_t publisher);
void panel8266_configure(const panel8266_settings_t *next);
void panel8266_connect(void);
void panel8266_disconnect(void);
void panel8266_receive(const uint8_t *packet, size_t length);
const char *panel8266_next_action(void);
