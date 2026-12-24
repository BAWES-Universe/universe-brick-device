#include "charge.h"

bool charge_look(charge_t *c, bool ok, uint8_t reg00, uint8_t reg01, uint8_t percent)
{
    uint8_t flags = 0;
    if (ok) {
        if (reg00 & 0x20) flags |= CHARGE_CABLE;
        if (reg00 & 0x08) flags |= CHARGE_BATTERY;
        /* bits 6:5 of 0x01: 01 charging, 10 discharging; bits 2:0: the step, 4 is done */
        if ((flags & CHARGE_CABLE) && (flags & CHARGE_BATTERY)) {
            if ((reg01 & 0x07) == 4) flags |= CHARGE_FULL;
            else if ((reg01 >> 5) == 1) flags |= CHARGE_CHARGING;
        }
    }
    const bool changed = !c->known || (flags != c->flags && flags == c->pending);
    c->pending = flags;
    if (changed) {
        c->known = true;
        c->flags = flags;
    }
    /* the level goes with the bits that count: a single odd reading does not move it */
    if (flags == c->flags) c->percent = (flags & CHARGE_BATTERY) && percent <= 100 ? (int8_t)percent : -1;
    return changed;
}
