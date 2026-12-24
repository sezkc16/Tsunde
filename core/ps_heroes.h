// ps_heroes.h — hero combo table + scheduler glue (Ling auto sword, Kimmy auto fire, etc).
// Slots: 0 = skill1, 1 = skill2, 2 = ultimate, 3 = basic attack, 4 = recall.
#ifndef PS_HEROES_H
#define PS_HEROES_H

#include "ps_combo.h"

namespace ps {

enum Slot { SLOT_S1 = 0, SLOT_S2 = 1, SLOT_ULT = 2, SLOT_BASIC = 3, SLOT_RECALL = 4 };

enum HeroMode {
    HM_GENERIC = 0,   // one-shot combo, press again to repeat
    HM_AUTO_SWORD,    // Ling: loop sword dash + skill weave while active
    HM_AUTO_FIRE      // Kimmy: hold basic fire + weave skills while target in range
};

struct HeroDef {
    const char* name;
    int id;             // MLBB hero id if known, 0 otherwise
    int mode;
    bool loop;
    int n;
    ComboStep steps[COMBO_MAX_STEPS];
};

static const int HERO_COUNT = 16;

static inline const HeroDef* hero_defs() {
    static const HeroDef defs[HERO_COUNT] = {
        // name        id   mode            loop n  steps {slot, delay_ms, hold_ms}
        {"Ling",        0, HM_AUTO_SWORD,  true,  4, {{SLOT_S2, 90, 30}, {SLOT_S1, 120, 30},
                                                       {SLOT_BASIC, 80, 30}, {SLOT_S1, 140, 30}}},
        {"Kimmy",       0, HM_AUTO_FIRE,   true,  4, {{SLOT_BASIC, 60, 45}, {SLOT_S1, 70, 30},
                                                       {SLOT_BASIC, 60, 45}, {SLOT_S2, 80, 30}}},
        {"Fanny",       0, HM_AUTO_SWORD,  true,  4, {{SLOT_S1, 100, 30}, {SLOT_S2, 90, 30},
                                                       {SLOT_BASIC, 80, 30}, {SLOT_S1, 140, 30}}},
        {"Gusion",      0, HM_GENERIC,     false, 5, {{SLOT_S1, 120, 30}, {SLOT_BASIC, 70, 30},
                                                       {SLOT_BASIC, 70, 30}, {SLOT_S2, 100, 30},
                                                       {SLOT_BASIC, 80, 30}}},
        {"Lancelot",    0, HM_GENERIC,     false, 4, {{SLOT_S2, 110, 30}, {SLOT_BASIC, 80, 30},
                                                       {SLOT_S1, 130, 30}, {SLOT_ULT, 150, 30}}},
        {"Chou",        0, HM_GENERIC,     false, 4, {{SLOT_S1, 110, 30}, {SLOT_S2, 100, 30},
                                                       {SLOT_ULT, 140, 30}, {SLOT_BASIC, 70, 30}}},
        {"Franco",      0, HM_GENERIC,     false, 3, {{SLOT_S1, 150, 30}, {SLOT_ULT, 160, 30},
                                                       {SLOT_S2, 120, 30}}},
        {"Kagura",      0, HM_GENERIC,     false, 4, {{SLOT_S1, 110, 30}, {SLOT_ULT, 140, 30},
                                                       {SLOT_S2, 100, 30}, {SLOT_BASIC, 80, 30}}},
        {"Selena",      0, HM_GENERIC,     false, 4, {{SLOT_S1, 120, 30}, {SLOT_S2, 130, 30},
                                                       {SLOT_ULT, 160, 30}, {SLOT_BASIC, 80, 30}}},
        {"Beatrix",     0, HM_AUTO_FIRE,   true,  3, {{SLOT_BASIC, 55, 45}, {SLOT_BASIC, 55, 45},
                                                       {SLOT_S1, 90, 30}}},
        {"Granger",     0, HM_AUTO_FIRE,   true,  3, {{SLOT_BASIC, 60, 45}, {SLOT_S1, 90, 30},
                                                       {SLOT_ULT, 120, 30}}},
        {"Harith",      0, HM_GENERIC,     false, 4, {{SLOT_S2, 100, 30}, {SLOT_S1, 110, 30},
                                                       {SLOT_ULT, 140, 30}, {SLOT_BASIC, 70, 30}}},
        {"Guinevere",   0, HM_GENERIC,     false, 3, {{SLOT_S1, 120, 30}, {SLOT_ULT, 150, 30},
                                                       {SLOT_S2, 110, 30}}},
        {"Paquito",     0, HM_GENERIC,     false, 4, {{SLOT_S1, 100, 30}, {SLOT_BASIC, 70, 30},
                                                       {SLOT_S2, 100, 30}, {SLOT_ULT, 140, 30}}},
        {"Aamon",       0, HM_GENERIC,     false, 4, {{SLOT_S1, 110, 30}, {SLOT_BASIC, 70, 30},
                                                       {SLOT_S2, 110, 30}, {SLOT_ULT, 150, 30}}},
        {"Generic",     0, HM_GENERIC,     false, 3, {{SLOT_S1, 120, 30}, {SLOT_S2, 120, 30},
                                                       {SLOT_ULT, 150, 30}}},
    };
    return defs;
}

static inline void hero_make_combo(const HeroDef* d, Combo* out) {
    if (!d || !out) return;
    out->n = d->n > COMBO_MAX_STEPS ? COMBO_MAX_STEPS : d->n;
    out->loop = d->loop;
    for (int i = 0; i < COMBO_MAX_STEPS; ++i) {
        if (i < out->n) out->steps[i] = d->steps[i];
        else { out->steps[i].slot = 0; out->steps[i].delay_ms = 0; out->steps[i].hold_ms = 0; }
    }
}

} // namespace ps
#endif
