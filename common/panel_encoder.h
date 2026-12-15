// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t debounce_ms;
    uint16_t double_click_ms;
    uint16_t long_press_ms;
    uint16_t steps_per_detent;
} panel_encoder_options_t;

typedef struct {
    uint32_t raw_since;
    uint32_t pressed_at;
    uint32_t released_at;
    int remaining_steps;
    bool raw;
    bool stable;
    bool pressing;
    bool long_sent;
    bool waiting_for_click;
} panel_encoder_t;

void panel_encoder_init(panel_encoder_t *encoder, bool pressed, uint32_t now_ms);
int panel_encoder_transition(uint8_t *previous, bool clk, bool dt);
void panel_encoder_poll(panel_encoder_t *encoder, const panel_encoder_options_t *options,
                        int steps, bool pressed, uint32_t now_ms,
                        void (*emit)(void *context, const char *action), void *context);
