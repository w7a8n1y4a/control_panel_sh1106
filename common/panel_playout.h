// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "panel_frame.h"
#include "sh1106.h"

typedef struct {
    uint64_t next_at;
    uint32_t stream;
    uint8_t fps;
} panel_playout_t;

static inline uint32_t panel_frame_period(const panel_frame_t *frame)
{
    return (1000000u + frame->fps - 1u) / frame->fps;
}

static inline uint32_t panel_playout_wait(panel_playout_t *playout, const panel_frame_t *frame,
                                          uint64_t received_at, uint64_t now)
{
    if (playout->stream != frame->stream || playout->fps != frame->fps) {
        const uint32_t third = panel_frame_period(frame) / 3u;
        playout->stream = frame->stream;
        playout->fps = frame->fps;
        playout->next_at = received_at + (third < 8000u ? third : 8000u);
    }
    return playout->next_at > now ? (uint32_t)(playout->next_at - now) : 0;
}

static inline void panel_playout_start(panel_playout_t *playout,
                                       const panel_frame_t *frame, uint64_t now)
{
    const uint32_t period = panel_frame_period(frame);
    const uint64_t previous = playout->next_at;
    const bool on_schedule = playout->stream == frame->stream && playout->fps == frame->fps &&
        now >= previous && now - previous < period;
    *playout = (panel_playout_t){
        .stream = frame->stream,
        .fps = frame->fps,
        .next_at = (on_schedule ? previous : now) + period,
    };
}

typedef struct {
    unsigned accepted;
    unsigned rejected;
    unsigned replaced;
    unsigned skipped;
    unsigned max_gap_ms;
} panel_input_stats_t;

static inline void panel_input_accepted(panel_input_stats_t *stats, const panel_frame_t *frame,
                                       uint32_t prior_stream, uint32_t prior_sequence,
                                       unsigned replaced, uint32_t gap_ms)
{
    ++stats->accepted;
    stats->replaced += replaced;
    if (prior_stream == frame->stream) {
        const uint32_t distance = frame->sequence - prior_sequence;
        if (distance > 1 && distance < UINT32_C(0x80000000)) {
            stats->skipped += distance - 1;
        }
        if (gap_ms > stats->max_gap_ms) {
            stats->max_gap_ms = gap_ms;
        }
    }
}

/* ESP32 has space for two complete pending images. Decode into the free or oldest slot. */
typedef struct {
    panel_frame_t frames[2];
    uint64_t received_at[2];
    uint8_t newest;
    uint8_t pending;
} panel_frame_queue_t;

static inline unsigned panel_frame_queue_oldest(const panel_frame_queue_t *queue)
{
    return queue->newest ^ (queue->pending == 2);
}

static inline bool panel_frame_queue_receive(panel_frame_queue_t *queue, panel_input_stats_t *stats,
                                             uint16_t width, uint16_t height, const uint8_t *bytes,
                                             size_t length, uint64_t received_at)
{
    const unsigned next = queue->newest ^ 1u;
    const panel_frame_t *prior = &queue->frames[queue->newest];
    panel_frame_t *frame = &queue->frames[next];
    const bool initialized = frame->initialized;
    const uint32_t stream = frame->stream;
    const uint32_t sequence = frame->sequence;
    frame->initialized = prior->initialized;
    frame->stream = prior->stream;
    frame->sequence = prior->sequence;
    if (!panel_frame_receive(frame, width, height, bytes, length)) {
        frame->initialized = initialized;
        frame->stream = stream;
        frame->sequence = sequence;
        ++stats->rejected;
        return false;
    }

    unsigned replaced = queue->pending == 2;
    if (!prior->initialized || prior->stream != frame->stream || prior->fps != frame->fps) {
        replaced = queue->pending;
        queue->pending = 0;
    }
    panel_input_accepted(stats, frame, prior->initialized ? prior->stream : 0, prior->sequence,
                         replaced, (uint32_t)((received_at - queue->received_at[queue->newest]) / 1000u));
    queue->received_at[next] = received_at;
    queue->newest = (uint8_t)next;
    if (queue->pending < 2) {
        ++queue->pending;
    }
    return true;
}

typedef struct {
    unsigned painted;
    unsigned unchanged;
    unsigned failed;
    unsigned max_draw_us;
} panel_output_stats_t;

static inline bool panel_display_changed(const sh1106_span_t spans[SH1106_MAX_PAGES],
                                         uint16_t height)
{
    const unsigned pages = (height + 7u) / 8u;
    for (unsigned page = 0; page < pages; ++page) {
        if (spans[page].length) {
            return true;
        }
    }
    return false;
}
