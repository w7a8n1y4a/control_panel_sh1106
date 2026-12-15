// SPDX-License-Identifier: AGPL-3.0-only
#include "panel_frame.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    panel_frame_t frame = {0};
    const uint8_t compressed[] = {
        'P', 'U', 'F', '2', 1, 20, 8, 0, 8, 0, 1, 0, 0, 0, 254, 255, 255, 255,
        1, 1, 1, 131, 1, 0x10, 0x20,
    };
    const uint8_t initial[] = {1, 1, 0, 0, 0, 0, 0x10, 0x20};
    assert(panel_frame_receive(&frame, 8, 8, compressed, sizeof(compressed)));
    assert(frame.sequence == UINT32_MAX - 1 && frame.fps == 20);
    assert(memcmp(frame.pixels, initial, sizeof(initial)) == 0);

    uint8_t raw[] = {
        'P', 'U', 'F', '2', 0, 60, 8, 0, 8, 0, 1, 0, 0, 0, 0, 0, 0, 0,
        0, 1, 2, 3, 4, 5, 6, 7,
    };
    assert(panel_frame_receive(&frame, 8, 8, raw, sizeof(raw)));
    assert(frame.sequence == 0 && frame.fps == 60);
    assert(memcmp(frame.pixels, raw + PANEL_FRAME_HEADER_SIZE, 8) == 0);
    assert(!panel_frame_receive(&frame, 8, 8, raw, sizeof(raw)));
    assert(!panel_frame_receive(&frame, 8, 8, compressed, sizeof(compressed)));

    uint8_t bad[sizeof(compressed)];
    memcpy(bad, compressed, sizeof(bad));
    memset(bad + 14, 0, 4);
    bad[14] = 17;
    assert(!panel_frame_receive(&frame, 8, 8, bad, sizeof(bad) - 1));
    assert(frame.sequence == 0);
    assert(memcmp(frame.pixels, raw + PANEL_FRAME_HEADER_SIZE, 8) == 0);
    bad[4] = 2;
    assert(!panel_frame_receive(&frame, 8, 8, bad, sizeof(bad)));
    bad[4] = 1;
    bad[5] = 0;
    assert(!panel_frame_receive(&frame, 8, 8, bad, sizeof(bad)));
    bad[5] = 61;
    assert(!panel_frame_receive(&frame, 8, 8, bad, sizeof(bad)));
    bad[5] = 20;
    assert(panel_frame_receive(&frame, 8, 8, bad, sizeof(bad)));
    assert(frame.sequence == 17 && memcmp(frame.pixels, initial, sizeof(initial)) == 0);

    raw[10] = 2;
    raw[14] = 35;
    assert(panel_frame_receive(&frame, 8, 8, raw, sizeof(raw)));
    assert(frame.stream == 2 && frame.sequence == 35);
    assert(!panel_frame_receive(&frame, 8, 16, raw, sizeof(raw)));

    panel_frame_invalidate(&frame);
    assert(panel_frame_receive(&frame, 8, 8, raw, sizeof(raw)));
    assert(frame.initialized && frame.sequence == 35);

    uint8_t full[PANEL_FRAME_PACKET_MAX] = {
        'P', 'U', 'F', '2', 0, 30, 128, 0, 64, 0, 3, 0, 0, 0, 1, 0, 0, 0,
    };
    for (size_t i = PANEL_FRAME_HEADER_SIZE; i < sizeof(full); ++i) {
        full[i] = (uint8_t)i;
    }
    assert(panel_frame_receive(&frame, 128, 64, full, sizeof(full)));
    assert(memcmp(frame.pixels, full + PANEL_FRAME_HEADER_SIZE, PANEL_FRAME_MAX_BYTES) == 0);
}
