#include "nap.h"

void nap_power(nap_t *n, bool ok, bool cable)
{
    if (!ok || cable) n->sure = 0;
    else if (n->sure < NAP_SURE_READS) n->sure++;
}

bool nap_may(const nap_t *n, const nap_in_t *in)
{
    return n->sure >= NAP_SURE_READS && in->dark && !in->usb_host && !in->song && !in->sound && !in->talk
           && in->up_ms >= NAP_AFTER_START_MS;
}

uint32_t nap_beat_wait(uint32_t now_ms, uint32_t phase_ms, uint32_t period_ms)
{
    /* the phase is taken down to less than a period first, so that nothing wraps near the start */
    const uint32_t past = (now_ms % period_ms + period_ms - phase_ms % period_ms) % period_ms;
    const uint32_t wait = period_ms - past;
    return wait < NAP_BEAT_LEAST_MS ? wait + period_ms : wait;
}
