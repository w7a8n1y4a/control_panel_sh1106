// SPDX-License-Identifier: AGPL-3.0-only
#include <assert.h>
#include <string.h>

#include "panel_encoder.h"
#include "sh1106.h"

typedef struct {
    uint8_t pages[SH1106_MAX_PAGES][128];
    size_t transfers;
    size_t pixel_bytes;
} display_fixture_t;

static bool record_write(void *context, const uint8_t *bytes, size_t length)
{
    display_fixture_t *fixture = context;
    ++fixture->transfers;
    if (bytes[0] == 0x80) {
        const uint8_t page = bytes[1] & 0x0f;
        const int column = ((bytes[5] & 0x0f) << 4 | bytes[3]) - 2;
        assert(page < SH1106_MAX_PAGES && column >= 0 && length > 7);
        assert((size_t)column + length - 7 <= sizeof(fixture->pages[page]));
        memcpy(fixture->pages[page] + column, bytes + 7, length - 7);
        fixture->pixel_bytes += length - 7;
    }
    return true;
}

static void changed_display_columns(void)
{
    display_fixture_t fixture;
    memset(&fixture, 0xFF, sizeof(fixture));
    fixture.transfers = fixture.pixel_bytes = 0;
    const sh1106_t display = {128, 64, record_write, &fixture};
    uint8_t snapshot[1024];
    uint8_t frame[1024] = {0};
    sh1106_span_t spans[SH1106_MAX_PAGES];
    assert(sh1106_init(&display) && fixture.transfers == 10 && fixture.pixel_bytes == 1024);
    assert(memcmp(fixture.pages, frame, sizeof(frame)) == 0);

    sh1106_stage(&display, snapshot, frame, true, spans);
    assert(sh1106_render(&display, snapshot, spans));
    assert(fixture.transfers == 18 && fixture.pixel_bytes == 2048);
    sh1106_stage(&display, snapshot, frame, false, spans);
    assert(sh1106_render(&display, snapshot, spans) && fixture.transfers == 18);

    frame[2 * 128 + 14] = 0x80;
    frame[2 * 128 + 17] = 0x02;
    frame[7 * 128 + 127] = 0x08;
    sh1106_stage(&display, snapshot, frame, false, spans);
    assert(sh1106_render(&display, snapshot, spans));
    assert(fixture.transfers == 20 && fixture.pixel_bytes == 2053);
    assert(memcmp(fixture.pages, frame, sizeof(frame)) == 0);

    assert(sh1106_init(&display));
    sh1106_stage(&display, snapshot, frame, true, spans);
    assert(sh1106_render(&display, snapshot, spans));
    assert(memcmp(fixture.pages, frame, sizeof(frame)) == 0);
}

typedef struct {
    const char *events[16];
    size_t count;
} encoder_fixture_t;

static void record_action(void *context, const char *action)
{
    encoder_fixture_t *fixture = context;
    assert(fixture->count < sizeof(fixture->events) / sizeof(fixture->events[0]));
    fixture->events[fixture->count++] = action;
}

static const panel_encoder_options_t timings = {20, 250, 400, 4};

static void sample(encoder_fixture_t *fixture, panel_encoder_t *encoder, bool pressed, uint32_t at)
{
    panel_encoder_poll(encoder, &timings, (panel_encoder_turns_t){0},
                       pressed, at, record_action, fixture);
}

static void rotations_keep_order(void)
{
    panel_encoder_rotation_t rotation = {.steps_per_detent = 4};
    const uint8_t phases[] = {2, 3, 1, 0, 1, 3, 2, 0};
    for (size_t i = 0; i < sizeof(phases); ++i) {
        panel_encoder_rotation_edge(&rotation, phases[i] & 2, phases[i] & 1);
    }
    assert(rotation.turns.count == 2 && rotation.turns.right == 1);
    panel_encoder_rotation_edge(&rotation, true, false);
    assert(rotation.steps == 1);
    panel_encoder_rotation_edge(&rotation, false, true);
    assert(rotation.steps == 0 && rotation.turns.count == 2);

    encoder_fixture_t fixture = {0};
    panel_encoder_t encoder;
    panel_encoder_init(&encoder, false, 0);
    panel_encoder_poll(&encoder, &timings, rotation.turns, false, 0, record_action, &fixture);
    assert(fixture.count == 2 && strcmp(fixture.events[0], "Right") == 0 &&
           strcmp(fixture.events[1], "Left") == 0);
}

static void clicks_keep_their_timing(void)
{
    encoder_fixture_t fixture = {0};
    panel_encoder_t encoder;
    panel_encoder_init(&encoder, false, 0);
    sample(&fixture, &encoder, true, 10);
    sample(&fixture, &encoder, false, 15);
    sample(&fixture, &encoder, true, 20);
    sample(&fixture, &encoder, true, 40);
    sample(&fixture, &encoder, false, 100);
    sample(&fixture, &encoder, false, 120);
    sample(&fixture, &encoder, true, 340);
    sample(&fixture, &encoder, true, 360);
    assert(fixture.count == 0);
    sample(&fixture, &encoder, false, 400);
    sample(&fixture, &encoder, false, 420);
    assert(fixture.count == 1 && strcmp(fixture.events[0], "Double") == 0);

    sample(&fixture, &encoder, true, 500);
    sample(&fixture, &encoder, true, 520);
    sample(&fixture, &encoder, false, 895);
    sample(&fixture, &encoder, false, 901);
    sample(&fixture, &encoder, false, 915);
    assert(fixture.count == 1);
    sample(&fixture, &encoder, false, 1145);
    assert(fixture.count == 2 && strcmp(fixture.events[1], "One") == 0);

    panel_encoder_init(&encoder, false, UINT32_MAX - 100);
    sample(&fixture, &encoder, true, UINT32_MAX - 50);
    sample(&fixture, &encoder, true, UINT32_MAX - 30);
    sample(&fixture, &encoder, true, 349);
    sample(&fixture, &encoder, false, 400);
    sample(&fixture, &encoder, false, 420);
    assert(fixture.count == 3 && strcmp(fixture.events[2], "Long") == 0);
}

int main(void)
{
    changed_display_columns();
    rotations_keep_order();
    clicks_keep_their_timing();
}
