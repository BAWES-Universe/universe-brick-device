/*
 * The mock's drawing, again: the same colours, shapes and places. Each line is put together in
 * 24-bit colour and dithered into the picture, so any band of lines can be painted on its own.
 */
#include "living.h"

#include <math.h>

#include "land_data.h"
#include "world.h"

#define HORIZON 296
#define PI_F 3.14159265f

typedef struct {
    const uint8_t *runs;
    const land_colour_t *colour;
    uint8_t ncolour;
    struct { uint16_t y0, y1; const uint16_t *row; } day, dark;
} land_t;

static const land_t LAND[LAND_COUNT] = {
    LAND_KUWAIT_PICTURE, LAND_DUBAI_PICTURE, LAND_RIYADH_PICTURE, LAND_CAIRO_PICTURE, LAND_LONDON_PICTURE,
    LAND_PARIS_PICTURE, LAND_NEWYORK_PICTURE, LAND_BEIJING_PICTURE, LAND_TOKYO_PICTURE, LAND_TOWN_PICTURE,
};

/* the colour of the ground under the Brick, as each landmark's drawing has it */
static uint32_t ground_colour(const living_t *s)
{
    static const uint32_t MOUND[LAND_COUNT] = { 0xe2bd83, 0xe6c48c, 0xdda868, 0xe3b369, 0x7fae5a,
                                                0x86ad5b, 0x8aa866, 0x6fa04f, 0x79a65e, 0x7fb25c };
    if (s->land != LAND_TOWN) return MOUND[s->land];
    /* the small town stands wherever it is: grass, sand or a shore */
    return s->ground == GROUND_SAND ? 0xdda868 : s->ground == GROUND_SEA ? 0xe2bd83 : MOUND[LAND_TOWN];
}

/* ---------------------------------------------------------------- colour */

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* from a towards b, t of the way; colours are 0xRRGGBB */
static uint32_t mix(uint32_t a, uint32_t b, float t)
{
    t = clampf(t, 0, 1);
    uint32_t out = 0;
    for (int c = 0; c < 24; c += 8) {
        const int x = (a >> c) & 0xFF, y = (b >> c) & 0xFF;
        out |= (uint32_t)(x + (int)floorf((y - x) * t + .5f)) << c;
    }
    return out;
}

/*
 * In a line's pixels, a mark above the colour: a flat colour lies here. It is rounded to the
 * panel's colours; the sky's and the water's shades are dithered, so they do not band.
 */
#define FLAT 0x01000000u

/* a over 256 of fg over bg */
static inline uint32_t over(uint32_t bg, uint32_t fg, unsigned a)
{
    const uint32_t rb = ((bg & 0xFF00FF) * (256 - a) + (fg & 0xFF00FF) * a) >> 8;
    const uint32_t g = ((bg & 0x00FF00) * (256 - a) + (fg & 0x00FF00) * a) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00) | (bg & FLAT);
}

/* ---------------------------------------------------------------- under the words */

/*
 * The time and the temperature are white words on the sky at the top of the screen, and they are to
 * stand at 4.5 to 1 or better against whatever is painted under them. The top of the sky is deepened
 * until they do; the lower sky is left as it was.
 */
#define WORDS_MOST 12300u   /* the lightest a colour under them may be, by lightness() */
#define DEEP_FULL 98        /* lines down to here are deep all the way */
#define DEEP_END 240        /* and from here down the sky is as it was */

/* how light a colour is, 0 to 65025, taking a channel's light to go as its square: a little more than it does */
static unsigned lightness(uint32_t c)
{
    const unsigned r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    return (54 * r * r + 183 * g * g + 19 * b * b) >> 8;
}

/* the colour, no lighter than `most`: the same hue, turned down */
static uint32_t deepen(uint32_t c, unsigned most)
{
    const unsigned is = lightness(c);
    if (is <= most) return c;
    const unsigned k = (unsigned)(sqrtf((float)most / (float)is) * 256);
    const uint32_t rb = ((c & 0xFF00FF) * k >> 8) & 0xFF00FF, g = ((c & 0x00FF00) * k >> 8) & 0x00FF00;
    return rb | g | (c & FLAT);
}

/* one line of the sky, deepened: the top a little more than where the words end, then easing off */
static uint32_t deep_sky(uint32_t sky, float y)
{
    if (y >= DEEP_END) return sky;
    const float u = clampf((y - DEEP_FULL) / (DEEP_END - DEEP_FULL), 0, 1);
    const unsigned most = (unsigned)(WORDS_MOST * (.78f + .22f * clampf(y / DEEP_FULL, 0, 1)));
    return mix(sky, deepen(sky, most), 1 - u * u * (3 - 2 * u));
}

/*
 * The sun's glow, `near` of it in the words' way, at line y: none of it where the words are, and all
 * of it lower down, easing in between. The sun itself never climbs that high.
 */
static float glow_left(float y, float near)
{
    const float u = clampf((y - DEEP_FULL) / 50, 0, 1);
    return 1 - near * (1 - u * u * (3 - 2 * u));
}

static bool boxes_meet(float x, float y, float w, float h, int x0, int y0, int x1, int y1)
{
    return x + w > x0 && x < x1 && y + h > y0 && y < y1;
}

bool living_under_words(float x, float y, float w, float h)
{
    /* the longest time and the longest temperature, with their shadows */
    return boxes_meet(x, y, w, h, 182, 38, 285, 68) || boxes_meet(x, y, w, h, 210, 76, 265, 98);
}

/* ---------------------------------------------------------------- the sun, the moon, the sky */

static float height_of(const living_t *s) { return s->sun / 1000.0f; }

float living_night(const living_t *s) { return clampf((.14f - height_of(s)) / .42f, 0, 1); }

static bool wet(const living_t *s) { return s->weather != WX_CLEAR && s->weather != WX_CLOUDS; }

/* by the height of the sun: night, first light, low sun, day; top, middle and horizon */
static const struct { float h; uint32_t c[3]; } SKY[5] = {
    { -.34f, { 0x03040d, 0x0c143c, 0x1c2a68 } }, { -.12f, { 0x161542, 0x5a3270, 0xc85f74 } },
    { .03f, { 0x2a2560, 0xb04a72, 0xffb35c } },  { .2f, { 0x3a76bf, 0x93b9d8, 0xffd9a0 } },
    { .42f, { 0x1f7fd6, 0x5db4ee, 0xc4eaff } },
};

static void sky_colours(const living_t *s, uint32_t k[3])
{
    static const float grey[] = { 0, .35f, .78f, .88f, .72f, .8f };
    const float h = height_of(s);
    int i = 0;
    while (i < 3 && h > SKY[i + 1].h) i++;
    const float t = (h - SKY[i].h) / (SKY[i + 1].h - SKY[i].h), lit = clampf((h + .2f) / .5f, 0, 1);
    const bool snow = s->weather == WX_SNOW, storm = s->weather == WX_STORM;
    const uint32_t g[3] = {
        mix(storm ? 0x090b14 : 0x0d1420, 0x5c7384, lit * (storm ? .55f : 1)),
        mix(0x141d2c, snow ? 0xa9bccb : 0x83989f, lit),
        mix(0x22304a, snow ? 0xdfe9f0 : 0xb4c3c4, lit),
    };
    for (int j = 0; j < 3; j++) k[j] = mix(mix(SKY[i].c[j], SKY[i + 1].c[j], t), g[j], grey[s->weather]);
}

/* today's light on one of the drawing's colours (the mock's L.t) */
static uint32_t lit_colour(const living_t *s, const uint32_t k[3], uint32_t c)
{
    const float grey = wet(s) ? .42f : 0;
    c = mix(c, mix(k[2], 0x8b96a0, .3f), grey);
    c = mix(c, mix(k[2], 0x7a3a5c, .4f), clampf(.46f - fabsf(height_of(s) - .04f) * 1.5f, 0, .46f));
    return mix(c, 0x0b1238, living_night(s) * .74f);
}

/* the sun's or the moon's place: the same arc */
static void arc_place(const living_t *s, float *x, float *y)
{
    const float v = s->along / 1000.0f;
    *x = SCREEN_C - 200 * cosf(v * PI_F);
    *y = HORIZON - 6 - 158 * sinf(v * PI_F);
}

void living_sky(living_t *s, int64_t utc, const place_t *at)
{
    const int64_t day = utc / 86400;
    /* the day of the year, near enough: the sun is a day out at worst */
    const float doy = (float)fmod((double)day - 10957.0, 365.2425);
    const float hour = (float)(utc - day * 86400) / 3600.0f;
    const float decl = -23.44f * (PI_F / 180) * cosf(2 * PI_F * (doy + 10) / 365.2425f);
    const float b = 2 * PI_F * (doy - 81) / 365;
    const float eot = 9.87f * sinf(2 * b) - 7.53f * cosf(b) - 1.5f * sinf(b);      /* minutes */
    /* hours either side of the sun's highest point, -12 to 12 */
    float from_noon = fmodf(hour + at->lon / 15 + eot / 60 - 12 + 48, 24);
    if (from_noon >= 12) from_noon -= 24;
    const float lat = at->lat * (PI_F / 180);
    const float h = sinf(lat) * sinf(decl) + cosf(lat) * cosf(decl) * cosf(from_noon * (PI_F / 12));
    /* half the day's length; kept off 0 and 12 so both arcs have a length near the poles */
    const float half = clampf(acosf(clampf(-tanf(lat) * tanf(decl), -1, 1)) * (12 / PI_F), .2f, 11.8f);
    float along = (from_noon + half) / (2 * half);
    s->moon = along < -.04f || along > 1.04f;
    if (s->moon) along = fmodf(from_noon - half + 24, 24) / (24 - 2 * half);
    s->sun = (int16_t)floorf(h * 1000 + .5f);
    s->along = (int16_t)floorf(along * 1000 + .5f);
    s->land = at->land;
    s->ground = at->ground;
}

mood_t living_mood(int minute, weather_t weather, int temp, bool awake, uint16_t *wear)
{
    const int h = minute / 60;
    const bool night = h >= 22 || h < 6, rain = weather == WX_RAIN || weather == WX_STORM;
    const bool known = temp != TEMP_UNKNOWN, cold = known && temp <= 12;
    const bool hot = known && temp >= 33 && h >= 8 && h < 18 && !rain && weather != WX_FOG;
    const bool morning = h >= 6 && h < 9;
    uint16_t on = 0;
    mood_t mood;
    if (night) {
        on = WEAR_NIGHTCAP | (cold ? WEAR_SCARF : 0);
        mood = awake ? MOOD_WOKEN : MOOD_SLEEP;
    } else if (weather == WX_STORM) {
        on = WEAR_UMBRELLA;
        mood = MOOD_STORM;
    } else if (rain) {
        on = WEAR_UMBRELLA | (cold ? WEAR_SCARF : 0);
        mood = MOOD_RAIN;
    } else if (weather == WX_SNOW || (known && temp <= 4)) {
        on = WEAR_BEANIE | WEAR_SCARF;
        mood = MOOD_COLD;
    } else if (cold) {
        on = WEAR_SCARF;
        mood = MOOD_COOL;
    } else if (hot) {
        on = WEAR_SHADES;
        mood = MOOD_HOT;
    } else if (morning) {
        on = WEAR_TEA;
        mood = MOOD_MORNING;
    } else {
        mood = h >= 18 ? MOOD_EVENING : MOOD_DAY;
    }
    if (morning && !night && !(on & WEAR_UMBRELLA)) on |= WEAR_TEA;
    *wear = on;
    return mood;
}

/* ---------------------------------------------------------------- shapes, a line at a time */

/*
 * A shape says where it lies along a horizontal line. Four such lines through each row of pixels
 * give its edges their softness, flat ones too.
 */
typedef bool (*span_fn)(const void *shape, float y, float *from, float *to);

typedef struct { float x, y, rx, ry, turn; } oval_t;
typedef struct { float x, y, w, h, r; } pill_t;

static bool oval_span(const void *shape, float y, float *from, float *to)
{
    const oval_t *o = shape;
    const float dy = y - o->y, co = cosf(o->turn), si = sinf(o->turn);
    const float ix = 1 / (o->rx * o->rx), iy = 1 / (o->ry * o->ry);
    /* (u/rx)^2 + (v/ry)^2 = 1 with u = dx co + dy si and v = dy co - dx si, solved for dx */
    const float a = co * co * ix + si * si * iy, b = 2 * dy * co * si * (ix - iy);
    const float c = dy * dy * (si * si * ix + co * co * iy) - 1;
    const float d = b * b - 4 * a * c;
    if (d <= 0) return false;
    const float root = sqrtf(d);
    *from = o->x + (-b - root) / (2 * a);
    *to = o->x + (-b + root) / (2 * a);
    return true;
}

static bool pill_span(const void *shape, float y, float *from, float *to)
{
    const pill_t *p = shape;
    if (y < p->y || y > p->y + p->h) return false;
    const float near = y - p->y < p->y + p->h - y ? y - p->y : p->y + p->h - y;
    const float in = near >= p->r ? 0 : p->r - sqrtf(p->r * p->r - (p->r - near) * (p->r - near));
    *from = p->x + in;
    *to = p->x + p->w - in;
    return *to > *from;
}

static void shape_row(uint32_t *line, int y, const void *shape, span_fn span, uint32_t color, float alpha)
{
    float a[4], b[4], lo = 1e9f, hi = -1e9f, all_lo = -1e9f, all_hi = 1e9f;
    int n = 0;
    for (int k = 0; k < 4; k++) {
        if (!span(shape, y + (k + .5f) / 4, &a[n], &b[n])) continue;
        lo = fminf(lo, a[n]);
        hi = fmaxf(hi, b[n]);
        all_lo = fmaxf(all_lo, a[n]);
        all_hi = fminf(all_hi, b[n]);
        n++;
    }
    if (!n) return;
    const unsigned full = (unsigned)(alpha * 256 + .5f);
    int x = (int)floorf(lo), last = (int)ceilf(hi);
    if (x < 0) x = 0;
    if (last > SCREEN_PX) last = SCREEN_PX;
    for (; x < last; x++) {
        unsigned cover = full;
        if (n < 4 || x < all_lo || x + 1 > all_hi) {
            float sum = 0;
            for (int k = 0; k < n; k++) sum += clampf(fminf(b[k], x + 1.0f) - fmaxf(a[k], (float)x), 0, 1);
            cover = (unsigned)(sum / 4 * alpha * 256 + .5f);
        }
        if (cover >= 256) line[x] = color | FLAT;
        else if (cover) line[x] = over(line[x], color, cover);
    }
}

static void disc_row(uint32_t *line, int y, float cx, float cy, float radius, uint32_t color, float alpha)
{
    if (y + 1 < cy - radius || y > cy + radius) return;
    const oval_t o = { cx, cy, radius, radius, 0 };
    shape_row(line, y, &o, oval_span, color, alpha);
}

static void oval_row(uint32_t *line, int y, float cx, float cy, float rx, float ry, float turn, uint32_t color,
                     float alpha)
{
    const float reach = ry + rx * fabsf(sinf(turn));
    if (y + 1 < cy - reach || y > cy + reach) return;
    const oval_t o = { cx, cy, rx, ry, turn };
    shape_row(line, y, &o, oval_span, color, alpha);
}

static void pill_row(uint32_t *line, int y, float x, float top, float w, float h, float radius, uint32_t color,
                     float alpha)
{
    if (y + 1 < top || y > top + h) return;
    const pill_t p = { x, top, w, h, radius };
    shape_row(line, y, &p, pill_span, color, alpha);
}

static void cloud_row(uint32_t *line, int y, float x, float cy, float s, uint32_t c, uint32_t shade)
{
    if (y < cy - 40 * s || y > cy + 28 * s) return;
    static const int8_t PUFF[4][3] = { { -34, 4, 20 }, { -10, -10, 27 }, { 20, -3, 23 }, { 42, 8, 15 } };
    for (int i = 0; i < 4; i++) disc_row(line, y, x + PUFF[i][0] * s, cy + PUFF[i][1] * s, PUFF[i][2] * s, c, 1);
    pill_row(line, y, x - 54 * s, cy + 4 * s, 112 * s, 20 * s, 10 * s, c, 1);
    pill_row(line, y, x - 46 * s, cy + 15 * s, 96 * s, 9 * s, 4.5f * s, shade, .35f);
}

/* ---------------------------------------------------------------- the landmark */

/* one line of a layer, over what is there, in the colours given, all of it as solid as `alpha` */
static void layer_row(uint32_t *line, int y, const uint8_t *runs, const uint16_t *row, int y0, int y1,
                      const uint32_t *color, unsigned alpha)
{
    if (y < y0 || y > y1) return;
    const uint8_t *p = runs + row[y - y0], *end = runs + row[y - y0 + 1];
    for (int x = 0; p < end; p += 2) {
        const int n = p[1] + 1, solid = p[0] & 7;
        if (solid) {
            const uint32_t c = color[p[0] >> 3];
            const unsigned a = solid * alpha / 7;
            if (a >= 256)
                for (int i = 0; i < n; i++) line[x + i] = c | FLAT;
            else
                for (int i = 0; i < n; i++) line[x + i] = over(line[x + i], c, a);
        }
        x += n;
    }
}

static bool layer_has(const uint8_t *runs, const uint16_t *row, int y0, int y1, int x, int y)
{
    if (y < y0 || y > y1) return false;
    const uint8_t *p = runs + row[y - y0], *end = runs + row[y - y0 + 1];
    for (int at = 0; p < end; p += 2) {
        at += p[1] + 1;
        if (x < at) return (p[0] & 7) != 0;
    }
    return false;
}

bool living_covered(const living_t *s, int x, int y)
{
    const land_t *land = &LAND[s->land];
    if (layer_has(land->runs, land->day.row, land->day.y0, land->day.y1, x, y)) return true;
    if (!s->moon) return false;
    float mx, my;
    arc_place(s, &mx, &my);
    return (x - mx) * (x - mx) + (y - my) * (y - my) < 34 * 34;
}

/* ---------------------------------------------------------------- the picture */

void living_paint(const living_t *s, uint16_t *dst, int y0, int y1)
{
    const land_t *land = &LAND[s->land];
    const float h = height_of(s), night = living_night(s);
    const bool rain = s->weather == WX_RAIN || s->weather == WX_STORM, snow = s->weather == WX_SNOW;
    uint32_t k[3], day[32], dark[32];
    sky_colours(s, k);
    for (int i = 0; i < land->ncolour; i++) {
        const land_colour_t *c = &land->colour[i];
        const uint32_t plain = (uint32_t)c->r << 16 | (uint32_t)c->g << 8 | c->b;
        day[i] = c->lit ? lit_colour(s, k, plain) : plain;
        dark[i] = plain;
    }
    const unsigned lamps = night < .25f ? 0 : (unsigned)(clampf(night * 1.3f - .2f, 0, 1) * 256);

    float ax, ay;
    arc_place(s, &ax, &ay);
    const uint32_t sun = mix(0xff9a4a, 0xfff3b8, h * 2.2f);
    const float lit = 1 - night;
    const uint32_t cloud = mix(mix(k[2], 0xffffff, .55f * lit), 0x2a3358, night * .7f);
    const uint32_t shade = mix(k[0], 0x1a2040, .25f);

    const uint32_t ground = ground_colour(s);
    const uint32_t land_colour = lit_colour(s, k, snow ? 0xdfe9f2 : mix(ground, 0xffffff, .18f));
    const uint32_t mound = lit_colour(s, k, snow ? 0xf6fafc : ground);
    const uint32_t mound_edge = mix(mound, 0x1a1030, .32f);
    const uint32_t sea_top = mix(k[2], 0x2b7fa8, .42f), sea_bottom = mix(k[0], 0x0d3a5c, .5f);
    const uint32_t ripple = mix(k[2], 0xffffff, .5f), puddle = mix(k[2], 0xffffff, .3f);

    static const uint8_t bayer[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    uint32_t line[SCREEN_PX];
    for (int y = y0; y <= y1; y++) {
        const float cy = y + .5f;
        if (y < HORIZON) {
            const float t = cy / (HORIZON + 10);
            const uint32_t sky = deep_sky(t < .5f ? mix(k[0], k[1], t * 2) : mix(k[1], k[2], t * 2 - 1), cy);
            for (int x = 0; x < SCREEN_PX; x++) line[x] = sky;
            if (!s->moon) {
                if (!wet(s)) {
                    const float glow = .16f * glow_left(cy, clampf((160 - fabsf(ax - SCREEN_C)) / 40, 0, 1));
                    disc_row(line, y, ax, ay, 70, sun, glow);
                    disc_row(line, y, ax, ay, 52, sun, glow);
                    disc_row(line, y, ax, ay, 34, sun, 1);
                } else if (s->weather != WX_STORM) {
                    disc_row(line, y, ax, ay, 34, 0xffffff, .3f);
                }
            } else if (!wet(s) || snow) {
                disc_row(line, y, ax, ay, 29, 0xf3ecd2, 1);
                if (s->crescent) {
                    disc_row(line, y, ax + 13, ay - 7, 26, sky, 1);      /* the bite is sky again */
                    for (int x = 0; x < SCREEN_PX; x++)                   /* and dithered like it */
                        if (line[x] == (sky | FLAT)) line[x] = sky;
                } else {
                    disc_row(line, y, ax - 9, ay - 6, 6, 0xddd3b4, 1);
                    disc_row(line, y, ax + 9, ay + 8, 4.5f, 0xddd3b4, 1);
                    disc_row(line, y, ax + 6, ay - 12, 3.5f, 0xddd3b4, 1);
                }
            }
            if (s->weather == WX_CLOUDS) {
                static const struct { int16_t x, y; float s; } C[4] = { { 20, 110, 1 }, { 372, 104, .85f },
                                                                        { 360, 168, 1.1f }, { 154, 172, .7f } };
                for (int i = 0; i < 4; i++) cloud_row(line, y, C[i].x, C[i].y, C[i].s, cloud, shade);
            } else if (rain || snow) {
                static const struct { int16_t x, y; float s; } C[5] = { { 60, 62, 1.7f }, { 210, 40, 1.9f },
                    { 372, 66, 1.8f }, { 130, 104, 1.1f }, { 318, 112, 1.2f } };
                /* these fill the top of the sky, words and all: deep enough for them from edge to edge */
                const uint32_t c = deepen(mix(cloud, shade, s->weather == WX_STORM ? .75f : .35f), WORDS_MOST);
                for (int i = 0; i < 5; i++) cloud_row(line, y, C[i].x, C[i].y, C[i].s, c, shade);
            }
            layer_row(line, y, land->runs, land->day.row, land->day.y0, land->day.y1, day, 256);
            if (lamps) layer_row(line, y, land->runs, land->dark.row, land->dark.y0, land->dark.y1, dark, lamps);
            if (s->weather == WX_FOG)
                for (int i = 0; i < 4; i++) oval_row(line, y, SCREEN_C, 150 + i * 46, 300, 30, 0, k[2], .42f);
        } else if (s->ground == GROUND_SEA) {
            const uint32_t sea = mix(sea_top, sea_bottom, (cy - HORIZON) / (SCREEN_PX - HORIZON));
            for (int x = 0; x < SCREEN_PX; x++) line[x] = sea;
            for (int i = 0; i < 16; i++)
                pill_row(line, y, (i * 83) % SCREEN_PX - 20, HORIZON + 5 + i * 5, 34 + (i * 17) % 40, 2.5f, 0,
                         ripple, .28f);
        } else {
            for (int x = 0; x < SCREEN_PX; x++) line[x] = land_colour | FLAT;
        }
        oval_row(line, y, 210, 455, 330, 146, -.03f, mound_edge, 1);
        oval_row(line, y, 214, 463, 330, 146, -.03f, mound, 1);
        if (rain) {
            oval_row(line, y, 120, 384, 46, 46 * .17f, 0, puddle, .35f);
            oval_row(line, y, 330, 372, 38, 38 * .17f, 0, puddle, .35f);
            oval_row(line, y, 250, 420, 60, 60 * .17f, 0, puddle, .35f);
        }
        if (s->weather == WX_FOG && y >= HORIZON)      /* the last bank of it reaches below the horizon */
            oval_row(line, y, SCREEN_C, 288, 300, 30, 0, k[2], .2f);

        uint16_t *to = dst + y * SCREEN_PX;
        for (int x = 0; x < SCREEN_PX; x++) {
            const unsigned t = line[x] & FLAT ? 128 : bayer[y & 3][x & 3] * 16u + 8;
            const unsigned r = (((line[x] >> 16) & 0xFF) * 31 * 256 / 255 + t) >> 8;
            const unsigned g = (((line[x] >> 8) & 0xFF) * 63 * 256 / 255 + t) >> 8;
            const unsigned b = ((line[x] & 0xFF) * 31 * 256 / 255 + t) >> 8;
            to[x] = (uint16_t)(r << 11 | g << 5 | b);
        }
    }
}
