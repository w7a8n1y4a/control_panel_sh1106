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

void panel_encoder_poll(panel_encoder_t *encoder, const panel_encoder_options_t *options,
                        panel_encoder_turns_t turns, bool pressed, uint32_t now_ms,
                        void (*emit)(void *context, const char *action), void *context)
{
    for (uint8_t i = 0; i < turns.count; ++i) {
        emit(context, (turns.right & (1u << i)) ? "Right" : "Left");
    }

    if (encoder->raw != pressed) {
        encoder->raw = pressed;
        encoder->raw_since = now_ms;
    }
    if (encoder->raw != encoder->stable && now_ms - encoder->raw_since >= options->debounce_ms) {
        encoder->stable = encoder->raw;
        if (encoder->stable) {
            if (encoder->waiting_for_click &&
                encoder->raw_since - encoder->released_at >= options->double_click_ms) {
                encoder->waiting_for_click = false;
                emit(context, "One");
            }
            encoder->pressing = true;
            encoder->pressed_at = encoder->raw_since;
            encoder->long_sent = false;
        } else if (encoder->pressing) {
            encoder->pressing = false;
            if (!encoder->long_sent &&
                encoder->raw_since - encoder->pressed_at >= options->long_press_ms) {
                if (encoder->waiting_for_click) {
                    emit(context, "One");
                }
                encoder->waiting_for_click = false;
                emit(context, "Long");
            } else if (!encoder->long_sent && encoder->waiting_for_click) {
                encoder->waiting_for_click = false;
                emit(context, "Double");
            } else if (!encoder->long_sent) {
                encoder->waiting_for_click = true;
                encoder->released_at = encoder->raw_since;
            }
        }
    }
    if (encoder->pressing && encoder->raw && !encoder->long_sent &&
        now_ms - encoder->pressed_at >= options->long_press_ms) {
        encoder->long_sent = true;
        if (encoder->waiting_for_click) {
            emit(context, "One");
        }
        encoder->waiting_for_click = false;
        emit(context, "Long");
    }
    const bool next_press = encoder->pressing ||
        (encoder->raw && encoder->raw_since - encoder->released_at < options->double_click_ms);
    if (encoder->waiting_for_click && !next_press &&
        now_ms - encoder->released_at >= options->double_click_ms) {
        encoder->waiting_for_click = false;
        emit(context, "One");
    }
}
