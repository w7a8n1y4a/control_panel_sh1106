// SPDX-License-Identifier: AGPL-3.0-only
#include <assert.h>

#include "panel_playout.h"

static void plays_jittered_input_at_nominal_intervals(void)
{
    panel_frame_t frame = {.stream = 1, .fps = 20};
    panel_playout_t playout = {0};
    const uint64_t start = 1000000;
    for (unsigned index = 0; index < 10; ++index) {
        const uint64_t nominal = start + index * 50000u;
        const uint64_t received = index % 2 == 0 ? nominal - 4000u : nominal + 4000u;
        const uint64_t expected = nominal + 4000u;
        assert(panel_playout_wait(&playout, &frame, received, received) == expected - received);
        assert(panel_playout_wait(&playout, &frame, received, expected) == 0);
        panel_playout_start(&playout, &frame, expected);
        assert(playout.next_at == expected + 50000u);
    }

    frame.fps = 60;
    assert(panel_playout_wait(&playout, &frame, 2000000, 2000000) == 5555);
    panel_playout_start(&playout, &frame, 2005555);
    assert(playout.next_at == 2022222);
    panel_playout_start(&playout, &frame, 2100000);
    assert(playout.next_at == 2116667);
}

static bool push(panel_frame_queue_t *queue, panel_input_stats_t *stats, uint8_t stream,
                 uint8_t sequence, uint8_t fps, bool valid)
{
    const uint8_t packet[] = {
        'P', 'U', 'F', '2', 0, fps, 1, 0, 16, 0,
        stream, 0, 0, 0, sequence, 0, 0, 0, sequence, sequence,
    };
    return panel_frame_queue_receive(queue, stats, 1, 16, packet,
                                     sizeof(packet) - !valid, sequence * 50000u);
}

static void keeps_two_frames_and_rejects_against_the_newest(void)
{
    panel_frame_queue_t queue = {0};
    panel_input_stats_t stats = {0};
    assert(push(&queue, &stats, 1, 1, 20, true));
    assert(push(&queue, &stats, 1, 2, 20, true));
    assert(queue.pending == 2 && queue.frames[panel_frame_queue_oldest(&queue)].sequence == 1);
    assert(!push(&queue, &stats, 1, 2, 20, true));
    assert(!push(&queue, &stats, 1, 3, 20, false));
    assert(queue.frames[panel_frame_queue_oldest(&queue)].pixels[0] == 1);
    assert(push(&queue, &stats, 1, 4, 20, true));
    assert(queue.pending == 2 && queue.frames[panel_frame_queue_oldest(&queue)].sequence == 2);
    --queue.pending;
    assert(queue.frames[panel_frame_queue_oldest(&queue)].sequence == 4);
    assert(stats.replaced == 1 && stats.skipped == 1 && stats.rejected == 2);
    assert(push(&queue, &stats, 2, 1, 5, true));
    assert(queue.pending == 1 && queue.frames[panel_frame_queue_oldest(&queue)].stream == 2);
}

int main(void)
{
    plays_jittered_input_at_nominal_intervals();
    keeps_two_frames_and_rejects_against_the_newest();
}
