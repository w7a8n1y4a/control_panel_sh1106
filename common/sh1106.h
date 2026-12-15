// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint16_t width;
    uint16_t height;
    bool (*write)(void *context, const uint8_t *bytes, size_t length);
    void *context;
} sh1106_t;

bool sh1106_init(const sh1106_t *display);
bool sh1106_render(const sh1106_t *display, const uint8_t *pixels, size_t length);
