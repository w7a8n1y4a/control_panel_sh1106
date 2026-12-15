// SPDX-License-Identifier: AGPL-3.0-only
#include "panel_frame.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    panel_frame_t frame = {0};
    /* Eight columns, one page: two repeated bytes, four zero bytes, two literals. */
    const uint8_t key[] = {
        'P', 'U', 'F', '1', 1, 0, 8, 0, 8, 0, 1, 0, 0, 0, 254, 255, 255, 255,
        192, 0x01, 131, 1, 0x10, 0x20,
    };
    const uint8_t initial[] = {1, 1, 0, 0, 0, 0, 0x10, 0x20};
    uint8_t delta[] = {
        'P', 'U', 'F', '1', 2, 0, 8, 0, 8, 0, 1, 0, 0, 0, 255, 255, 255, 255,
        128, 0, 0x80, 133,
    };
    assert(!panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    assert(panel_frame_receive(&frame, 8, 8, key, sizeof(key)));
    assert(memcmp(frame.pixels, initial, sizeof(initial)) == 0);
    assert(!panel_frame_receive(&frame, 8, 8, delta, sizeof(delta) - 1));
    assert(frame.sequence == UINT32_MAX - 1);
    assert(memcmp(frame.pixels, initial, sizeof(initial)) == 0);
    assert(panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    assert(frame.pixels[1] == 0x81);
    assert(!panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));

    memset(delta + 14, 0, 4);
    assert(panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    assert(memcmp(frame.pixels, initial, sizeof(initial)) == 0);
    delta[14] = 2;
    assert(!panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    delta[14] = 1;
    delta[10] = 2;
    assert(!panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    delta[10] = 1;
    panel_frame_invalidate(&frame);
    assert(!panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    assert(!panel_frame_receive(&frame, 8, 16, key, sizeof(key)));
    assert(panel_frame_receive(&frame, 8, 8, key, sizeof(key)));

    const uint8_t raw[] = {
        'P', 'U', 'F', '1', 0, 0, 8, 0, 8, 0, 2, 0, 0, 0, 0, 0, 0, 0,
        0, 1, 2, 3, 4, 5, 6, 7,
    };
    assert(panel_frame_receive(&frame, 8, 8, raw, sizeof(raw)));
    assert(frame.stream == 2 && memcmp(frame.pixels, raw + 18, 8) == 0);

    /* Exact packets from the Rust frame encoder's interoperability fixture. */
    const uint8_t rust_key[] = {
        'P', 'U', 'F', '1', 1, 0, 8, 0, 8, 0, 1, 0, 0, 0, 254, 255, 255, 255,
        1, 1, 1, 131, 1, 0x10, 0x20,
    };
    const uint8_t rust_wrapped[] = {
        'P', 'U', 'F', '1', 2, 0, 8, 0, 8, 0, 1, 0, 0, 0, 0, 0, 0, 0,
        129, 0, 4, 132,
    };
    delta[14] = 255;
    memset(delta + 15, 255, 3);
    assert(panel_frame_receive(&frame, 8, 8, rust_key, sizeof(rust_key)));
    assert(panel_frame_receive(&frame, 8, 8, delta, sizeof(delta)));
    assert(panel_frame_receive(&frame, 8, 8, rust_wrapped, sizeof(rust_wrapped)));
    assert(frame.sequence == 0 && frame.pixels[1] == 0x81 && frame.pixels[2] == 4);
}
