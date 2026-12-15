// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SH1106_MAX_PAGES 8u

typedef struct {
    uint16_t width;
    uint16_t height;
    bool (*write)(void *context, const uint8_t *bytes, size_t length);
    void *context;
} sh1106_t;

typedef struct {
    uint8_t start;
    uint8_t length;
} sh1106_span_t;

bool sh1106_init(const sh1106_t *display);
/* Pass repaint after display initialization or an interrupted transfer. */
void sh1106_stage(const sh1106_t *display, uint8_t *snapshot, const uint8_t *pixels,
                  bool repaint, sh1106_span_t spans[SH1106_MAX_PAGES]);
bool sh1106_render(const sh1106_t *display, const uint8_t *snapshot,
                   const sh1106_span_t spans[SH1106_MAX_PAGES]);
