/* Times the screen code by instructions run: the list and the strips, apart. Not the slow memory's
   waits, which the emulator does not have: the board's own log is the measure, this finds where. */
#include <stdio.h>
#include <string.h>

#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

#include "hands.h"
#include "render.h"
#include "sound.h"
#include "world.h"

static render_t r;
static world_t w;
static uint16_t *strip;

/* what each kind of thing costs, in microseconds (the paint numbers of render.h) */
static uint32_t ticks_of[32], px_of[32];
uint32_t render_ticks(void) { return (uint32_t)esp_timer_get_time(); }
void render_stat(int kind, uint32_t ticks, int pixels) { ticks_of[kind & 31] += ticks, px_of[kind & 31] += pixels; }
static void kinds(const char *what, int frame_no)
{
    printf("BENCH %s frame %d kinds:", what, frame_no);
    for (int k = 0; k < 32; k++)
        if (ticks_of[k] > 100) printf(" %d=%luus(%lu)", k, (unsigned long)ticks_of[k], (unsigned long)px_of[k]);
    printf("\n");
}

typedef struct { int64_t list, paint, pack, px; } cost_t;

static cost_t frame(void)
{
    cost_t c = { 0 };
    int64_t t = esp_timer_get_time();
    render_frame(&r, &w);
    c.list = esp_timer_get_time() - t;
    for (int i = 0; i < r.nrects; i++) {
        const rect_t a = r.rects[i];
        for (int y = a.y0; y <= a.y1; y += STRIP_LINES) {
            const int h = a.y1 - y + 1 < STRIP_LINES ? a.y1 - y + 1 : STRIP_LINES;
            const rect_t p = { a.x0, (int16_t)y, a.x1, (int16_t)(y + h - 1) };
            t = esp_timer_get_time();
            render_strip(&r, p, strip);
            const int64_t u = esp_timer_get_time();
            strip_pack(strip, p.x0, p.x1 - p.x0 + 1, h);
            c.paint += u - t;
            c.pack += esp_timer_get_time() - u;
            c.px += (int64_t)(p.x1 - p.x0 + 1) * h;
        }
    }
    return c;
}

static void run(const char *what, hand_t hand, int frames, int each)
{
    cost_t sum = { 0 }, worst = { 0 };
    int worst_at = 0;
    for (int f = 0; f < frames; f++) {
        if (hand) hand(&w, f);
        world_step(&w, 1.0f / 60);
        memset(ticks_of, 0, sizeof ticks_of), memset(px_of, 0, sizeof px_of);
        const cost_t c = frame();
        if (f == 0 || f == 5) kinds(what, f + 1);
        sum.list += c.list, sum.paint += c.paint, sum.pack += c.pack, sum.px += c.px;
        if (c.list + c.paint + c.pack > worst.list + worst.paint + worst.pack) worst = c, worst_at = f + 1;
        if (f < each) printf("BENCH %s frame %d: list %lld paint %lld pack %lld us, %lld px\n", what, f + 1, c.list, c.paint, c.pack, c.px);
    }
    printf("BENCH %s: average list %lld paint %lld pack %lld us, %lld px; worst frame %d: list %lld paint %lld pack %lld\n",
           what, sum.list / frames, sum.paint / frames, sum.pack / frames, sum.px / frames, worst_at, worst.list, worst.paint, worst.pack);
}

static void settle(hand_t hand, int frames)
{
    for (int f = 0; f < frames; f++) {
        if (hand) hand(&w, f);
        world_step(&w, 1.0f / 60);
        frame();
    }
}

static void wake_hand(world_t *to, int f)
{
    if (f == 0) tap_at(to, 233, 404);
}

static void ring(void)
{
    world_go(&w, VIEW_APPS, 233, 440);
    settle(NULL, 60);
}

void app_main(void)
{
    const size_t size = SCREEN_PX * SCREEN_PX * sizeof(uint16_t);
    uint16_t *bg = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);
    uint8_t *ink = heap_caps_calloc(INK_PX, INK_PX, MALLOC_CAP_SPIRAM);
    strip = heap_caps_aligned_alloc(16, SCREEN_PX * STRIP_LINES * sizeof *strip, MALLOC_CAP_INTERNAL);
    world_init(&w, 0, 5);
    world_set_ink(&w, ink);
    render_init(&r, NULL, bg);
    r.home = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);
    r.spare = heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM);
    settle(NULL, 30);

    /* each app opened from the ring, as a finger does it */
    ring();
    world_go(&w, VIEW_DRAW, 233, 120);
    run("draw open", NULL, 24, 6);
    run("drawing", draw_hand, 240, 3);
    settle(NULL, 30);
    run("drawing woken", wake_hand, 240, 6);

    ring();
    world_go(&w, VIEW_DRAW, 233, 120);
    run("draw again, with a drawing", NULL, 24, 6);
    ring();
    world_go(&w, VIEW_BALANCE, 340, 233);
    run("balance open", NULL, 24, 6);
    ring();
    world_go(&w, VIEW_FLAPPY, 233, 346);
    run("flappy open", NULL, 24, 6);
    run("flappy", flappy_hand, 240, 0);
    printf("BENCH done\n");
}
