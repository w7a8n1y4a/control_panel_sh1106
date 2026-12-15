// SPDX-License-Identifier: AGPL-3.0-only
#include "panel_encoder.h"

void panel_encoder_init(panel_encoder_t *encoder, bool pressed, uint32_t now_ms)
{
    *encoder = (panel_encoder_t){
        .raw = pressed,
        .stable = pressed,
        .raw_since = now_ms,
        .pressed_at = now_ms,
        .pressing = pressed,
    };
}

int panel_encoder_transition(uint8_t *previous, bool clk, bool dt)
{
    static const int8_t delta[] = {
         0, -1,  1,  0,
         1,  0,  0, -1,
        -1,  0,  0,  1,
         0,  1, -1,  0,
    };
    const uint8_t next = (clk << 1) | dt;
    const int step = delta[(*previous & 3u) * 4u + next];
    *previous = next;
    return step;
}

void panel_encoder_poll(panel_encoder_t *encoder, const panel_encoder_options_t *options,
                        int steps, bool pressed, uint32_t now_ms,
                        void (*emit)(void *context, const char *action), void *context)
{
    const int detent = options->steps_per_detent;
    if (detent > 0) {
        encoder->remaining_steps += steps;
        while (encoder->remaining_steps >= detent) {
            encoder->remaining_steps -= detent;
            emit(context, "Right");
        }
        while (encoder->remaining_steps <= -detent) {
            encoder->remaining_steps += detent;
            emit(context, "Left");
        }
    }

    if (encoder->raw != pressed) {
        encoder->raw = pressed;
        encoder->raw_since = now_ms;
    }
    if (encoder->waiting_for_click && now_ms - encoder->released_at >= options->double_click_ms) {
        encoder->waiting_for_click = false;
        emit(context, "One");
    }
    if (encoder->raw != encoder->stable && now_ms - encoder->raw_since >= options->debounce_ms) {
        encoder->stable = encoder->raw;
        if (encoder->stable) {
            encoder->pressing = true;
            encoder->pressed_at = now_ms;
            encoder->long_sent = false;
        } else if (encoder->pressing) {
            encoder->pressing = false;
            if (!encoder->long_sent && now_ms - encoder->pressed_at >= options->long_press_ms) {
                encoder->waiting_for_click = false;
                emit(context, "Long");
            } else if (!encoder->long_sent && encoder->waiting_for_click) {
                encoder->waiting_for_click = false;
                emit(context, "Double");
            } else if (!encoder->long_sent) {
                encoder->waiting_for_click = true;
                encoder->released_at = now_ms;
            }
        }
    }
    if (encoder->pressing && !encoder->long_sent &&
        now_ms - encoder->pressed_at >= options->long_press_ms) {
        encoder->long_sent = true;
        encoder->waiting_for_click = false;
        emit(context, "Long");
    }
}
