#include "weather.h"

#include <string.h>

/* Digits from *p, at most 12 of them; false when there are none. */
static bool number(const char **p, const char *end, int64_t *out)
{
    const char *at = *p;
    int64_t n = 0;
    while (at < end && at - *p < 12 && *at >= '0' && *at <= '9') n = n * 10 + (*at++ - '0');
    if (at == *p) return false;
    *p = at;
    *out = n;
    return true;
}

static bool sign(const char **p, const char *end, char c)
{
    if (*p >= end || **p != c) return false;
    ++*p;
    return true;
}

/* The end of the line that starts at p, without its line ending. */
static const char *line_end(const char *p, const char *end, const char **next)
{
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    *next = nl ? nl + 1 : end;
    const char *e = nl ? nl : end;
    return e > p && e[-1] == '\r' ? e - 1 : e;
}

uint32_t weather_wait_ms(uint32_t random)
{
    return WEATHER_EVERY_MS + random % WEATHER_SPREAD_MS;
}

int64_t weather_made(const char *sheet, size_t len)
{
    static const char HEAD[] = "brick-weather 1 ";
    if (!sheet || len < sizeof HEAD - 1 || len > WEATHER_SHEET_MAX || memcmp(sheet, HEAD, sizeof HEAD - 1)) return 0;
    const char *next, *end = line_end(sheet, sheet + len, &next), *p = sheet + sizeof HEAD - 1;
    int64_t made = 0;
    return number(&p, end, &made) && p == end ? made : 0;
}

bool weather_read(const char *sheet, size_t len, int city, int64_t utc, weather_t *sky, int8_t *temp)
{
    static const char *const WORD[] = {
        [WX_CLEAR] = "clear", [WX_CLOUDS] = "clouds", [WX_RAIN] = "rain",
        [WX_STORM] = "storm", [WX_SNOW] = "snow", [WX_FOG] = "fog",
    };
    const int64_t made = weather_made(sheet, len);
    /* a little ahead of this clock is fine; far ahead means one of the two is wrong */
    if (!made || city <= 0 || utc - made > WEATHER_OLD_S || made - utc > 60 * 60) return false;
    const char *end = sheet + len, *next;
    line_end(sheet, end, &next);
    while (next < end) {
        const char *p = next, *e = line_end(p, end, &next);
        int64_t n = 0, degrees = 0;
        if (!number(&p, e, &n) || n != city || !sign(&p, e, ' ')) continue;
        const bool below = sign(&p, e, '-');
        if (!number(&p, e, &degrees) || degrees > 99 || !sign(&p, e, ' ')) continue;
        for (int i = 0; i < (int)(sizeof WORD / sizeof *WORD); i++)
            if (strlen(WORD[i]) == (size_t)(e - p) && !memcmp(p, WORD[i], (size_t)(e - p))) {
                *sky = (weather_t)i;
                *temp = (int8_t)(below ? -degrees : degrees);
                return true;
            }
    }
    return false;
}
