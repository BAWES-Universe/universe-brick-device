/* Ramadan by the Umm al-Qura calendar, 1447 to 1457 (2026 to 2035): the day of its first fast and the
   day of the feast after it, in days since 1970. The moon's sighting can differ by a day. Made with
   the Python package hijridate. */
#pragma once

#include <stdint.h>

static const struct { uint16_t first, eid; } RAMADAN[] = {
    { 20502, 20532 },     /* from 2026-02-18 */
    { 20857, 20886 },     /* from 2027-02-08 */
    { 21211, 21240 },     /* from 2028-01-28 */
    { 21565, 21594 },     /* from 2029-01-16 */
    { 21919, 21949 },     /* from 2030-01-05 */
    { 22274, 22303 },     /* from 2030-12-26 */
    { 22628, 22658 },     /* from 2031-12-15 */
    { 22983, 23012 },     /* from 2032-12-04 */
    { 23337, 23367 },     /* from 2033-11-23 */
    { 23691, 23721 },     /* from 2034-11-12 */
    { 24045, 24075 },     /* from 2035-11-01 */
};
