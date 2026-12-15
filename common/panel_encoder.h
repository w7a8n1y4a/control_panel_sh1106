// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PANEL_ENCODER_MAX_TURNS 16u
#define PANEL_ENCODER_ACTION_QUEUE (PANEL_ENCODER_MAX_TURNS + 2u)

typedef struct {
    uint16_t debounce_ms;
    uint16_t double_click_ms;
    uint16_t long_press_ms;
    uint16_t steps_per_detent;
} panel_encoder_options_t;

typedef struct {
    uint16_t right;
    uint8_t count;
} panel_encoder_turns_t;

typedef struct {
    panel_encoder_turns_t turns;
    int steps;
    uint8_t phase;
    uint8_t steps_per_detent;
} panel_encoder_rotation_t;

/* Called under the platform GPIO interrupt lock. Keep completed detents in order. */
static inline __attribute__((always_inline))
void panel_encoder_rotation_edge(volatile panel_encoder_rotation_t *rotation, bool clk, bool dt)
{
    const uint8_t next = (uint8_t)((clk << 1) | dt);
    const uint8_t previous = rotation->phase;
    const uint8_t changed = next ^ previous;
    rotation->phase = next;
    if (changed == 3) {
        rotation->steps = 0;
        return;
    }
    if (changed == 0) {
        return;
    }
    const bool equal = previous == 0 || previous == 3;
    const int steps = rotation->steps + ((changed == 2) == equal ? 1 : -1);
    if (steps != rotation->steps_per_detent && steps != -rotation->steps_per_detent) {
        rotation->steps = steps;
        return;
    }
    rotation->steps = 0;
    if (rotation->turns.count < PANEL_ENCODER_MAX_TURNS) {
        rotation->turns.right |= (uint16_t)((steps > 0) << rotation->turns.count);
        ++rotation->turns.count;
    }
}

typedef struct {
    uint32_t raw_since;
    uint32_t pressed_at;
    uint32_t released_at;
    bool raw;
    bool stable;
    bool pressing;
    bool long_sent;
    bool waiting_for_click;
} panel_encoder_t;

void panel_encoder_init(panel_encoder_t *encoder, bool pressed, uint32_t now_ms);
void panel_encoder_poll(panel_encoder_t *encoder, const panel_encoder_options_t *options,
                        panel_encoder_turns_t turns, bool pressed, uint32_t now_ms,
                        void (*emit)(void *context, const char *action), void *context);
