#ifndef UIM_MOTION_QUEUE_H
#define UIM_MOTION_QUEUE_H
/* uim_motion_queue.h — fixed-capacity sequence/timeline motion base.
 *
 * One queue plays steps in order: optional delay, then one eased tween from
 * `from` to `to`. A step may target a caller-chosen channel (card lift, reveal
 * scale, arrow tip, ...). Caller advances time; no clock/global/allocation.
 */
#include "uim_anim.h"
#include "uim_types.h"

#include <math.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UIM_MOTION_MAX_STEPS 32u

typedef struct uim_MotionStep {
    float delay;      /* seconds before this step starts, >= 0 */
    float duration;   /* seconds, >= 0 */
    float from;
    float to;
    int channel;      /* caller-defined channel id */
    uim_Easing easing;
    bool reverse_on_complete; /* ping-pong once when this step ends (caller reads flag) */
} uim_MotionStep;

typedef struct uim_MotionQueue {
    uim_MotionStep steps[UIM_MOTION_MAX_STEPS];
    size_t count;
    size_t cursor;        /* current step; == count when finished */
    float elapsed;        /* time spent in current step including delay */
    float values[8];      /* latest value per channel 0..7; channels outside are ignored */
    bool finished;
} uim_MotionQueue;

static inline uim_Result uim_motion_queue_init(uim_MotionQueue *q) {
    size_t i;
    if (!q) return uim_ERR_ARGUMENT;
    q->count = 0u;
    q->cursor = 0u;
    q->elapsed = 0.0f;
    q->finished = true;
    for (i = 0u; i < 8u; ++i) q->values[i] = 0.0f;
    return uim_OK;
}

static inline uim_Result uim_motion_queue_add(uim_MotionQueue *q, float delay, float duration,
                                              float from, float to, int channel,
                                              uim_Easing easing) {
    uim_MotionStep *s;
    if (!q || !isfinite(delay) || !isfinite(duration) || !isfinite(from) ||
        !isfinite(to) || delay < 0.0f || duration < 0.0f ||
        (unsigned)easing >= (unsigned)uim_EASE_COUNT)
        return uim_ERR_ARGUMENT;
    if (q->count >= UIM_MOTION_MAX_STEPS) return uim_ERR_BUFFER;
    s = &q->steps[q->count++];
    s->delay = delay;
    s->duration = duration;
    s->from = from;
    s->to = to;
    s->channel = channel;
    s->easing = easing;
    s->reverse_on_complete = false;
    if (q->count == 1u) {
        q->cursor = 0u;
        q->elapsed = 0.0f;
        q->finished = false;
        if (channel >= 0 && channel < 8) q->values[channel] = from;
    }
    return uim_OK;
}

static inline uim_Result uim_motion_queue_start(uim_MotionQueue *q) {
    if (!q) return uim_ERR_ARGUMENT;
    q->cursor = 0u;
    q->elapsed = 0.0f;
    q->finished = q->count == 0u;
    if (!q->finished) {
        int ch = q->steps[0].channel;
        if (ch >= 0 && ch < 8) q->values[ch] = q->steps[0].from;
    }
    return uim_OK;
}

static inline uim_Result uim_motion_queue_clear(uim_MotionQueue *q) {
    if (!q) return uim_ERR_ARGUMENT;
    return uim_motion_queue_init(q);
}

/* Advance by dt seconds; completes as many queued steps as fit in dt. */
static inline uim_Result uim_motion_queue_tick(uim_MotionQueue *q, float dt,
                                               bool *out_step_completed) {
    float remaining_dt;
    if (out_step_completed) *out_step_completed = false;
    if (!q || !isfinite(dt) || dt < 0.0f) return uim_ERR_ARGUMENT;
    if (q->finished) return uim_OK;
    remaining_dt = dt;
    while (!q->finished && q->cursor < q->count) {
        uim_MotionStep *s = &q->steps[q->cursor];
        float local, remain;
        if (q->elapsed < s->delay) {
            float need = s->delay - q->elapsed;
            if (remaining_dt < need) {
                q->elapsed += remaining_dt;
                break;
            }
            remaining_dt -= need;
            q->elapsed = s->delay;
        }
        local = q->elapsed - s->delay;
        if (local < 0.0f) local = 0.0f;
        remain = s->duration - local;
        if (remain < 0.0f) remain = 0.0f;
        if (remaining_dt < remain) {
            float t = s->duration > 0.0f ? (local + remaining_dt) / s->duration : 1.0f;
            float v = s->from + (s->to - s->from) * uim_ease(s->easing, t);
            if (s->channel >= 0 && s->channel < 8) q->values[s->channel] = v;
            q->elapsed += remaining_dt;
            break;
        }
        remaining_dt -= remain;
        if (s->channel >= 0 && s->channel < 8) q->values[s->channel] = s->to;
        if (out_step_completed) *out_step_completed = true;
        ++q->cursor;
        q->elapsed = 0.0f;
        if (q->cursor >= q->count) {
            q->finished = true;
            break;
        }
        {
            int next_ch = q->steps[q->cursor].channel;
            if (next_ch >= 0 && next_ch < 8)
                q->values[next_ch] = q->steps[q->cursor].from;
        }
    }
    return uim_OK;
}

static inline float uim_motion_queue_value(const uim_MotionQueue *q, int channel) {
    if (!q || channel < 0 || channel >= 8) return 0.0f;
    return q->values[channel];
}

static inline bool uim_motion_queue_finished(const uim_MotionQueue *q) {
    return !q || q->finished;
}

#ifdef __cplusplus
}
#endif
#endif /* UIM_MOTION_QUEUE_H */