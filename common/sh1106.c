// SPDX-License-Identifier: AGPL-3.0-only
#include "sh1106.h"

#include <string.h>

#define SH1106_MAX_WIDTH 128
#define SH1106_MAX_HEIGHT 64

static bool valid(const sh1106_t *display)
{
    return display && display->write && display->width > 0 &&
           display->width <= SH1106_MAX_WIDTH && display->height >= 16 &&
           display->height <= SH1106_MAX_HEIGHT;
}

static bool draw(const sh1106_t *display, const uint8_t *pixels,
                 const sh1106_span_t spans[SH1106_MAX_PAGES])
{
    // Co=1 for page and column commands, followed by a stream of pixel data.
    uint8_t page[SH1106_MAX_WIDTH + 7] = {0x80, 0, 0x80, 0, 0x80, 0, 0x40};
    const size_t pages = (display->height + 7u) / 8u;
    for (size_t index = 0; index < pages; ++index) {
        const sh1106_span_t span = spans ? spans[index] : (sh1106_span_t){0, SH1106_MAX_WIDTH};
        if (span.length == 0) {
            continue;
        }
        const uint8_t column = (uint8_t)(span.start + 2u); // Visible pixels start at column 2.
        page[1] = 0xb0u | (uint8_t)index;
        page[3] = column & 0x0fu;
        page[5] = 0x10u | (column >> 4);
        if (pixels) {
            memcpy(page + 7, pixels + index * display->width + span.start, span.length);
        }
        if (!display->write(display->context, page, span.length + 7u)) {
            return false;
        }
    }
    return true;
}

bool sh1106_init(const sh1106_t *display)
{
    if (!valid(display)) {
        return false;
    }
    const uint8_t setup[] = {
        0x00, // Following bytes are commands and their arguments.
        0xae, 0xd5, 0x80, 0xa8, (uint8_t)(display->height - 1), 0xd3, 0x00, 0x40,
        0xad, 0x8b, 0xa0, 0xc0, 0xda, display->height > 32 ? 0x12 : 0x02,
        0x81, 0x80, 0xd9, 0x22, 0xdb, 0x35, 0xa4, 0xa6,
    };
    const uint8_t on[] = {0x00, 0xaf};
    return display->write(display->context, setup, sizeof(setup)) &&
           draw(display, NULL, NULL) && display->write(display->context, on, sizeof(on));
}

void sh1106_stage(const sh1106_t *display, uint8_t *snapshot, const uint8_t *pixels,
                  bool repaint, sh1106_span_t spans[SH1106_MAX_PAGES])
{
    const unsigned pages = (display->height + 7u) / 8u;
    const unsigned width = display->width;
    for (unsigned index = 0; index < pages; ++index) {
        unsigned start = 0, end = width;
        if (!repaint) {
            while (start < end && snapshot[start] == pixels[start]) {
                ++start;
            }
            while (end > start && snapshot[end - 1] == pixels[end - 1]) {
                --end;
            }
        }
        spans[index] = (sh1106_span_t){(uint8_t)start, (uint8_t)(end - start)};
        memcpy(snapshot + start, pixels + start, end - start);
        snapshot += width;
        pixels += width;
    }
}

bool sh1106_render(const sh1106_t *display, const uint8_t *snapshot,
                   const sh1106_span_t spans[SH1106_MAX_PAGES])
{
    return valid(display) && draw(display, snapshot, spans);
}
