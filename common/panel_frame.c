// SPDX-License-Identifier: AGPL-3.0-only
#include "panel_frame.h"

#include <string.h>

enum frame_kind {
    RAW_FRAME,
    RLE_FRAME,
};

static uint16_t read_u16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t read_u32(const uint8_t *bytes)
{
    return read_u16(bytes) | (uint32_t)read_u16(bytes + 2) << 16;
}

/* Validate the entire image before replacing any pixels. */
static bool expand(uint8_t *pixels, size_t size, const uint8_t *data, size_t length)
{
    size_t offset = 0;
    while (length != 0) {
        uint8_t command = *data++;
        --length;
        bool literal = command < 128;
        bool repeated = command >= 192;
        size_t run = literal ? command + 1 : (command & 63) + 1 + repeated;
        size_t consumed = literal ? run : repeated;
        if (run > size - offset || consumed > length) {
            return false;
        }
        if (pixels) {
            if (literal) {
                memcpy(pixels + offset, data, run);
            } else {
                memset(pixels + offset, repeated ? data[0] : 0, run);
            }
        }
        data += consumed;
        length -= consumed;
        offset += run;
    }
    return offset == size;
}

void panel_frame_invalidate(panel_frame_t *frame)
{
    frame->initialized = false;
}

bool panel_frame_receive(panel_frame_t *frame, uint16_t width, uint16_t height,
                         const uint8_t *packet, size_t length)
{
    if (frame == NULL || width == 0 || width > PANEL_FRAME_MAX_WIDTH ||
        height == 0 || height > PANEL_FRAME_MAX_HEIGHT || packet == NULL ||
        length < PANEL_FRAME_HEADER_SIZE || length > PANEL_FRAME_PACKET_MAX ||
        memcmp(packet, "PUF2", 4) != 0 || packet[5] == 0 || packet[5] > PANEL_FRAME_MAX_FPS ||
        read_u16(packet + 6) != width || read_u16(packet + 8) != height) {
        return false;
    }
    unsigned kind = packet[4];
    uint32_t stream = read_u32(packet + 10);
    uint32_t sequence = read_u32(packet + 14);
    if (stream == 0 || kind > RLE_FRAME) {
        return false;
    }
    uint32_t ahead = sequence - frame->sequence;
    if (frame->initialized && stream == frame->stream &&
        (ahead == 0 || ahead > UINT32_MAX / 2u)) {
        return false;
    }

    const uint8_t *data = packet + PANEL_FRAME_HEADER_SIZE;
    size_t size = (size_t)width * ((height + 7u) / 8u);
    size_t data_length = length - PANEL_FRAME_HEADER_SIZE;
    if (kind == RAW_FRAME) {
        if (data_length != size) {
            return false;
        }
        memcpy(frame->pixels, data, size);
    } else {
        if (!expand(NULL, size, data, data_length)) {
            return false;
        }
        (void)expand(frame->pixels, size, data, data_length);
    }
    frame->sequence = sequence;
    frame->stream = stream;
    frame->fps = packet[5];
    frame->initialized = true;
    return true;
}
