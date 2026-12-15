// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PANEL_FRAME_MAX_WIDTH 128
#define PANEL_FRAME_MAX_HEIGHT 64
#define PANEL_FRAME_MAX_BYTES (PANEL_FRAME_MAX_WIDTH * PANEL_FRAME_MAX_HEIGHT / 8)
#define PANEL_FRAME_HEADER_SIZE 18
#define PANEL_FRAME_PACKET_MAX (PANEL_FRAME_HEADER_SIZE + PANEL_FRAME_MAX_BYTES)
#define PANEL_FRAME_MAX_FPS 60

typedef struct {
    uint8_t pixels[PANEL_FRAME_MAX_BYTES];
    uint32_t stream;
    uint32_t sequence;
    uint8_t fps;
    bool initialized;
} panel_frame_t;

void panel_frame_invalidate(panel_frame_t *frame);
/* Accept any newer complete image, including after a sequence gap. */
bool panel_frame_receive(panel_frame_t *frame, uint16_t width, uint16_t height,
                         const uint8_t *packet, size_t length);
