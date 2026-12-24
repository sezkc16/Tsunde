// ps_combo.h — hero combo step scheduler (timing is the whole game here).
// A combo is an ordered list of skill slots with a delay AFTER each press.
// The scheduler is tick-driven: caller passes current time in ms, gets the
// next action when its due time arrives. No threads, no sleeps.
#ifndef PS_COMBO_H
#define PS_COMBO_H

#include "ps_math.h"

namespace ps {

static const int COMBO_MAX_STEPS = 8;

struct ComboStep {
    int slot;        // ability slot: 0 = skill1, 1 = skill2, 2 = ultimate, 3 = basic, 4 = recall
    int delay_ms;    // wait after this step before next is due
    int hold_ms;     // how long the press is held (0 = default tap)
};

struct Combo {
    ComboStep steps[COMBO_MAX_STEPS];
    int n;
    bool loop;       // restart after the last step
};

struct ComboState {
    int  cursor;     // next step index
    i64  next_due;   // ms timestamp when next step may fire
    bool running;
    int  completed;  // full sweeps finished
};

static inline void combo_reset(ComboState* s) {
    if (!s) return;
    s->cursor = 0; s->next_due = 0; s->running = false; s->completed = 0;
}

static inline bool combo_start(ComboState* s, const Combo* c, i64 now_ms) {
    if (!s || !c || c->n <= 0) return false;
    s->cursor = 0;
    s->next_due = now_ms;
    s->running = true;
    s->completed = 0;
    return true;
}

static inline void combo_stop(ComboState* s) { if (s) s->running = false; }

// combo_tick: returns true and fills out_step/out_hold when a step is due now.
// Fires at most one step per call; next_due advances by delay_ms after it.
static inline bool combo_tick(ComboState* s, const Combo* c, i64 now_ms,
                              int* out_slot, int* out_hold_ms) {
    if (!s || !c || !s->running || c->n <= 0) return false;
    if (now_ms < s->next_due) return false;
    if (s->cursor >= c->n) {
        if (!c->loop) { s->running = false; return false; }
        s->cursor = 0;
    }
    const ComboStep& st = c->steps[s->cursor];
    if (out_slot) *out_slot = st.slot;
    if (out_hold_ms) *out_hold_ms = st.hold_ms > 0 ? st.hold_ms : 30;
    s->next_due = now_ms + (st.delay_ms > 0 ? st.delay_ms : 1);
    s->cursor++;
    if (s->cursor >= c->n) {
        s->completed++;
        if (!c->loop) s->running = false;
    }
    return true;
}

// combo_interrupt: a stun / death / target loss cancels the remaining steps
// without resetting counters, so the caller can decide to restart.
static inline void combo_interrupt(ComboState* s) { if (s) s->running = false; }

} // namespace ps
#endif
