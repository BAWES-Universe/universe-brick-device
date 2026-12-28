#include "keep.h"

bool keep_due(keep_t *k, bool changed, bool waits, int64_t now, int64_t calm_since, bool dark)
{
    if (changed) k->changed_us = now;
    if (!waits) {
        k->since_us = 0;
        return false;
    }
    if (!k->since_us) k->since_us = now;
    if (now < k->retry_us) return false;
    if (dark || now - k->since_us >= KEEP_LATEST_US) return true;
    return now - k->changed_us >= KEEP_STILL_US && now - calm_since >= KEEP_CALM_US;
}

void keep_wrote(keep_t *k, bool ok, int64_t now)
{
    k->retry_us = ok ? 0 : now + KEEP_RETRY_US;
    if (ok) k->since_us = 0;
}
