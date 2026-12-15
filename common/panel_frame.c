// SPDX-License-Identifier: AGPL-3.0-only
#include "panel_frame.h"

#include <string.h>

enum frame_kind {
    RAW_KEY,
    COMPRESSED_KEY,
    COMPRESSED_DELTA,
};

static uint16_t read_u16(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t read_u32(const uint8_t *bytes)
{
    return read_u16(bytes) | (uint32_t)read_u16(bytes + 2) << 16;
}

/* Pass no target to validate expansion before writing into the reference frame. */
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
        if (pixels && consumed) {
            for (size_t i = 0; i < run; ++i) {
                pixels[offset + i] ^= data[literal ? i : 0];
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
    if (width == 0 || width > PANEL_FRAME_MAX_WIDTH ||
        height == 0 || height > PANEL_FRAME_MAX_HEIGHT || packet == NULL ||
        length < PANEL_FRAME_HEADER_SIZE || length > PANEL_FRAME_PACKET_MAX ||
        memcmp(packet, "PUF1", 4) != 0 || packet[5] != 0 ||
        read_u16(packet + 6) != width || read_u16(packet + 8) != height) {
        return false;
    }
    unsigned kind = packet[4];
    uint32_t stream = read_u32(packet + 10);
    uint32_t sequence = read_u32(packet + 14);
    if (stream == 0 || kind > COMPRESSED_DELTA) {
        return false;
    }
    if (kind == COMPRESSED_DELTA &&
        (!frame->initialized || stream != frame->stream || sequence != frame->sequence + 1u)) {
        return false;
    }

    const uint8_t *data = packet + PANEL_FRAME_HEADER_SIZE;
    size_t size = (size_t)width * ((height + 7u) / 8u);
    size_t data_length = length - PANEL_FRAME_HEADER_SIZE;
    if (kind == RAW_KEY) {
        if (data_length != size) {
            return false;
        }
        memcpy(frame->pixels, data, size);
    } else {
        if (!expand(NULL, size, data, data_length)) {
            return false;
        }
        if (kind == COMPRESSED_KEY) {
            memset(frame->pixels, 0, size);
        }
        (void)expand(frame->pixels, size, data, data_length);
    }
    frame->sequence = sequence;
    frame->stream = stream;
    frame->initialized = true;
    return true;
}
