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
