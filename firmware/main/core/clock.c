#include "clock.h"

#include <stdio.h>
#include <string.h>

#include "zones.h"

/* Days from 1970-01-01 to a date of the civil calendar (Howard Hinnant's method). */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;
    const int doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

static int year_of(int64_t days)
{
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const int doe = (int)(days - era * 146097);
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int mp = (5 * doy + 2) / 153;
    return (int)(yoe + era * 400) + (mp >= 10);
}

static int month_days(int y, int m)
{
    static const uint8_t n[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : n[m - 1];
}

/* The moment of a change in this year, as UTC; before_min is the offset in force until then. */
static int64_t change_utc(const clock_change_t *c, int year, int before_min)
{
    const int64_t first = days_from_civil(year, c->month, 1);
    const int first_dow = (int)(((first % 7) + 11) % 7);       /* 1970-01-01 was a Thursday */
    int day = 1 + (c->dow - first_dow + 7) % 7 + (c->week - 1) * 7;
    while (day > month_days(year, c->month)) day -= 7;
    return (first + day - 1) * 86400 + (int64_t)c->minute * 60 - (int64_t)before_min * 60;
}

int clock_offset_min(const clock_rule_t *r, int64_t utc)
{
    for (int i = r->ex_first; i < r->ex_first + r->ex_n; i++)
        if (utc >= ZONE_EXCEPTIONS[i].from && utc < ZONE_EXCEPTIONS[i].until) return ZONE_EXCEPTIONS[i].offset_min;
    if (!r->has_dst) return r->std_min;
    const int64_t local = utc + (int64_t)r->std_min * 60;
    const int year = year_of(local >= 0 ? local / 86400 : (local - 86399) / 86400);
    const int64_t start = change_utc(&r->start, year, r->std_min);
    const int64_t end = change_utc(&r->end, year, r->dst_min);
    /* south of the equator summer runs over the new year, so the end comes first */
    const bool summer = start < end ? utc >= start && utc < end : utc >= start || utc < end;
    return summer ? r->dst_min : r->std_min;
}

bool clock_find_zone(const char *name, clock_rule_t *rule)
{
    if (!name) return false;
    int lo = 0, hi = ZONE_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const int cmp = strcmp(name, ZONES[mid].name);
        if (!cmp) {
            *rule = ZONE_RULES[ZONES[mid].rule];
            return true;
        }
        if (cmp < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return false;
}

clock_rule_t clock_fixed_zone(int offset_min)
{
    if (offset_min < -14 * 60 || offset_min > 14 * 60) offset_min = 0;
    return (clock_rule_t){ .std_min = (int16_t)offset_min, .dst_min = (int16_t)offset_min };
}

clock_rule_t clock_rule_for(const char *name, int offset_min)
{
    clock_rule_t rule;
    return clock_find_zone(name, &rule) ? rule : clock_fixed_zone(offset_min);
}

void clock_text(const clock_rule_t *rule, int64_t utc, char *out, size_t room)
{
    const int64_t local = utc + (int64_t)clock_offset_min(rule, utc) * 60;
    const int in_day = (int)(((local % 86400) + 86400) % 86400);
    const int hour = in_day / 3600 % 12;
    snprintf(out, room, "%d:%02d", hour ? hour : 12, in_day / 60 % 60);
}
