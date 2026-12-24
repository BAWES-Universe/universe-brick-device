/*
 * The timing build only: see measure.h.
 *
 * It plays on a Brick of its own, with a drawing of its own, so that nothing the real one remembers
 * can change: the real one waits, untouched, and is put back on the screen at the end. The hands are
 * the same ones the PC's speed test plays (host/hands.h). Nothing is saved while this runs.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "charge.h"
#include "hands.h"
#include "measure.h"
#include "sound.h"

static const char *TAG = "measure";

#define LEAD_US     1500000     /* each screen settles before it is timed */
#define PLAY_US     8000000
#define REPEATS     50

typedef enum { PLAIN, CLOCKED, CHARGING, TILTED, DOZING } kind_t;

/* The volume side of the controls, so that a slider moves: the run holds the light down. */
static void volume_hand(world_t *w, int f) { stroke(w, f, 406, 233, 0, 90, 120, 60); }

/* The setup page's code, and after three seconds its moving "Almost there". */
static void joining_hand(world_t *w, int f)
{
    if (f != 180) return;
    netview_t v = { 0 };
    v.stage = SETUP_CHECKING;
    world_set_net(w, &v);
}

static const struct { const char *name; view_t view; hand_t hand; kind_t kind; bool song; } SCREEN[] = {
    { "home untouched", VIEW_HOME, NULL, CLOCKED, false }, { "home dozing", VIEW_HOME, NULL, DOZING, false },
    { "home", VIEW_HOME, home_hand, PLAIN, true }, { "app menu", VIEW_APPS, menu_hand, PLAIN, true },
    { "balance", VIEW_BALANCE, NULL, TILTED, true }, { "draw", VIEW_DRAW, draw_hand, PLAIN, true },
    { "music", VIEW_MUSIC, music_hand, PLAIN, true }, { "calculator", VIEW_CALC, calc_hand, PLAIN, true },
    { "focus", VIEW_FOCUS, focus_hand, PLAIN, true }, { "spinner", VIEW_SPINNER, spin_hand, PLAIN, true },
    { "spin slow", VIEW_SPINNER, spin_slow_hand, PLAIN, true }, { "spin change", VIEW_SPINNER, spin_change_hand, PLAIN, true },
    { "spin fast", VIEW_SPINNER, spin_fast_hand, PLAIN, true },
    { "flappy", VIEW_FLAPPY, flappy_hand, PLAIN, true }, { "bubbles", VIEW_BUBBLES, bubble_hand, PLAIN, true },
    { "controls", VIEW_CONTROLS, volume_hand, PLAIN, true }, { "home clock", VIEW_HOME, clock_hand, CLOCKED, true },
    { "wifi setup", VIEW_SETUP, joining_hand, PLAIN, true }, { "charging", VIEW_HOME, charging_hand, CHARGING, true },
    { "tickled", VIEW_HOME, tickle_hand, PLAIN, true }, { "stroked", VIEW_HOME, stroke_hand, PLAIN, true },
    { "poked", VIEW_HOME, poke_hand, PLAIN, true }, { "thrown", VIEW_HOME, throw_hand, PLAIN, true },
    { "shaken", VIEW_HOME, shake_hand, PLAIN, true },
};
#define SCREENS ((int)(sizeof SCREEN / sizeof SCREEN[0]))

typedef struct {
    uint32_t frames, worst_us, pieces, areas;
    int64_t moving_us, list_us, paint_us, pack_us, wait_us, pixels;
} tally_t;

static struct {
    screen_t *screen;
    world_t *real;
    void (*note)(const char *line);      /* the normal program's own lines, kept quiet for the run */
    uint8_t *ink;
    bool running, playing;
    int at, hand_frame, real_track;
    int64_t screen_began, last;
    tally_t tally;
    /* the slowest frame of the screen, taken apart */
    struct { frame_cost_t cost; uint32_t gap_us, at_ms; int areas; } worst;
    struct { int64_t ticks, pixels; } kind[32];     /* what each kind of thing cost to paint */
} s;

static world_t s_bench;     /* in the same kind of memory as the real one */

bool measure_running(void) { return s.running; }

/* Timing, and still on the screen being timed: a hand can lead away from it. */
static bool counting(void) { return s.playing && s_bench.view == SCREEN[s.at].view; }

/* ------------------------------------------------------------ what each painter costs */

uint32_t render_ticks(void) { return esp_cpu_get_cycle_count(); }

void render_stat(int kind, uint32_t ticks, int pixels)
{
    if (!s.playing || kind < 0 || kind > 31) return;
    s.kind[kind].ticks += ticks;
    s.kind[kind].pixels += pixels;
}

/* The five dearest painters of a screen, a frame: time, and the pixels of the boxes asked for. */
static void say_painters(int i)
{
    static const char *const NAME[32] = {
        "rect", "line", "ellipse", "ring", "brick", "wall", "cloud", "pill", "word", "wipe", "arc", "glyph", "sprite",
        "triangle", "drawing", "spinner", "blur", "bars", "qr", "netglyph", "ghost", "sticker", "ripple", "hub",
        [RENDER_STAT_STILL] = "still",
    };
    if (!s.tally.frames) return;
    char line[200];
    int at = 0;
    for (int n = 0; n < 5; n++) {
        int best = -1;
        for (int k = 0; k < 32; k++)
            if (s.kind[k].ticks > 0 && (best < 0 || s.kind[k].ticks > s.kind[best].ticks)) best = k;
        if (best < 0) break;
        at += snprintf(line + at, sizeof line - (size_t)at, "%s%s %.1f ms %d px", n ? ", " : "",
                       NAME[best] ? NAME[best] : "?",
                       (double)((float)s.kind[best].ticks / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ / 1000 / (float)s.tally.frames),
                       (int)(s.kind[best].pixels / s.tally.frames));
        s.kind[best].ticks = 0;
        if (at >= (int)sizeof line - 40) break;
    }
    ESP_LOGI(TAG, "%02d %s painters: %s", i + 1, SCREEN[i].name, line);
}

/* ------------------------------------------------------------ the parts of sending, one at a time */

#define WINDOW_W 400
#define WINDOW_LINES 32

/* The same pixels as one window, as four and as sixteen: what a window costs by itself. */
static int64_t windows(esp_lcd_panel_handle_t panel, const uint16_t *buf, int count)
{
    const int x = 34, lines = WINDOW_LINES / count;     /* the panel takes windows from even columns only */
    int64_t t = 0;
    for (int i = -1; i < REPEATS; i++) {
        /* the first round is not timed: it starts with the wire idle */
        if (i == 0) t = esp_timer_get_time();
        for (int k = 0; k < count; k++) {
            const int y = 7 * 30 + k * lines;
            if (esp_lcd_panel_draw_bitmap(panel, x, y, x + WINDOW_W, y + lines, buf + (size_t)k * lines * WINDOW_W) != ESP_OK)
                return -1;
        }
    }
    return (esp_timer_get_time() - t) / REPEATS;
}

static void time_the_parts(esp_lcd_panel_handle_t panel, const uint16_t *picture)
{
    const size_t strip = SCREEN_PX * STRIP_LINES, bytes = strip * sizeof *picture;
    uint16_t *buf = heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!buf) {
        ESP_LOGW(TAG, "no memory for the strip test");
        return;
    }
    const int blocks = SCREEN_PX / STRIP_LINES;     /* a different block each time, so none waits in the cache */

    int64_t t = esp_timer_get_time();
    for (int i = 0; i < REPEATS; i++) memcpy(buf, picture + (size_t)(i % blocks) * strip, bytes);
    const int64_t copy = (esp_timer_get_time() - t) / REPEATS;

    t = esp_timer_get_time();
    for (int i = 0; i < REPEATS; i++) strip_pack(buf, 0, SCREEN_PX, STRIP_LINES);
    const int64_t pack = (esp_timer_get_time() - t) / REPEATS;

    /* the still picture's own lines, to where they are */
    memcpy(buf, picture + (size_t)(7 * 30) * SCREEN_PX, bytes);
    strip_pack(buf, 34, WINDOW_W, STRIP_LINES);
    memcpy(buf + WINDOW_W * STRIP_LINES, buf, (size_t)WINDOW_W * (WINDOW_LINES - STRIP_LINES) * sizeof *buf);
    const int64_t one = windows(panel, buf, 1), four = windows(panel, buf, 4), sixteen = windows(panel, buf, 16);
    vTaskDelay(pdMS_TO_TICKS(50));      /* the last one is out before its memory goes */
    free(buf);

    ESP_LOGI(TAG, "parts, us per 30 lines of the screen: copy from slow memory %d, pack and turn %d", (int)copy, (int)pack);
    ESP_LOGI(TAG, "parts, us for %d pixels: in 1 window %d, in 4 windows %d, in 16 windows %d; each more window %d",
             WINDOW_W * WINDOW_LINES, (int)one, (int)four, (int)sixteen, (int)((sixteen - one) / 15));
}

/* ------------------------------------------------------------ the run */

static void set_up(int i)
{
    world_t *w = &s_bench;
    world_init(w, SCENE_SUNSET, 0, 5);
    if (s.ink) memset(s.ink, 0, INK_PX * INK_PX);
    world_set_ink(w, s.ink);
    w->app.ctl.bright = MEASURE_BRIGHT;
    if (SCREEN[i].song && !music_playing()) music_play(0);
    sound_set_volume(0);
    if (SCREEN[i].view != VIEW_HOME) world_go(w, SCREEN[i].view, 233, SCREEN[i].view == VIEW_APPS ? 440 : 233);
    net_state(w, SCREEN[i].view, SCREEN[i].kind == CLOCKED || SCREEN[i].kind == DOZING);
    if (SCREEN[i].kind == DOZING) world_doze(w);
    /* already turning while it settles, so that its first timed frame is like the rest */
    if (SCREEN[i].hand == spin_slow_hand || SCREEN[i].hand == spin_change_hand || SCREEN[i].hand == spin_fast_hand)
        SCREEN[i].hand(w, 0);
    render_reset(s.screen->render);
    s.playing = false;
    s.screen_began = esp_timer_get_time();
}

static void say_line(int i)
{
    const tally_t *y = &s.tally;
    if (!y->frames || !y->moving_us) {
        ESP_LOGI(TAG, "%02d %s: nothing changed", i + 1, SCREEN[i].name);
        return;
    }
    const float n = (float)y->frames * 1000;
    const float list = (float)y->list_us / n, paint = (float)y->paint_us / n, pack = (float)y->pack_us / n;
    ESP_LOGI(TAG, "%02d %s: %.1f fps, worst %u ms, draw %.1f ms = list %.1f + paint %.1f + turn %.1f, waits %.1f ms, "
                  "sent %.1f%% in %.1f areas (%.1f pieces), %u frames",
             i + 1, SCREEN[i].name, (double)((float)y->frames * 1e6f / (float)y->moving_us),
             (unsigned)((y->worst_us + 500) / 1000), (double)(list + paint + pack), (double)list, (double)paint,
             (double)pack, (double)((float)y->wait_us / n),
             (double)(100.0f * (float)y->pixels / (float)y->frames / (SCREEN_PX * SCREEN_PX)),
             (double)((float)y->areas / (float)y->frames), (double)((float)y->pieces / (float)y->frames),
             (unsigned)y->frames);
}

/* What the slowest frame held: a whole new picture shows in what was sent; time in none of the parts
   is time the frame waited for its turn. */
static void say_worst(int i)
{
    const frame_cost_t *c = &s.worst.cost;
    if (!s.tally.frames) return;
    const uint32_t parts = c->list_us + c->paint_us + c->pack_us + c->wait_us;
    ESP_LOGI(TAG, "%02d %s worst frame: %.1f ms at %u ms: list %.1f, paint %.1f, turn %.1f, waits %.1f, elsewhere %.1f; "
                  "sent %.1f%% in %d areas",
             i + 1, SCREEN[i].name, (double)s.worst.gap_us / 1000, (unsigned)s.worst.at_ms, (double)c->list_us / 1000,
             (double)c->paint_us / 1000, (double)c->pack_us / 1000, (double)c->wait_us / 1000,
             (double)(s.worst.gap_us > parts ? s.worst.gap_us - parts : 0) / 1000,
             (double)(100.0f * (float)c->pixels / (SCREEN_PX * SCREEN_PX)), s.worst.areas);
}

/* Puts the real Brick back, as it was. */
static void finish(void)
{
    const int64_t began = esp_timer_get_time();
    music_pause();
    if (s.real_track == 0 && music_count() > 1) music_select(1);    /* back to the song's beginning */
    music_select(s.real_track);
    sound_set_volume(s.real->app.ctl.volume / 100.0f);
    sound_set_quiet(s.real->app.ctl.quiet);
    s.screen->world = s.real;
    s.screen->board.note = s.note;
    s.screen->visit = (visit_t){ 0 };
    render_reset(s.screen->render);
    s.playing = false;
    s.running = false;
    /* this runs inside a frame, with the screen's lock held: the main program may find it busy once */
    ESP_LOGI(TAG, "handing the screen back took %d ms", (int)((esp_timer_get_time() - began) / 1000));
    ESP_LOGI(TAG, "done: %d screens. Internal memory free %u, lowest %u", SCREENS,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

/* What the previous frame did: it is over by the time the next one asks for its inputs. */
static void count_frame(int64_t t)
{
    const frame_cost_t *c = &s.screen->cost;
    if (!counting() || !c->pieces) return;
    const uint32_t gap = (uint32_t)(t - s.last);
    s.tally.frames++;
    s.tally.moving_us += gap;
    if (gap > s.tally.worst_us) {
        s.tally.worst_us = gap;
        s.worst.cost = *c;
        s.worst.gap_us = gap;
        s.worst.at_ms = (uint32_t)((t - s.screen_began - LEAD_US) / 1000);
        s.worst.areas = s.screen->render->nrects;
    }
    s.tally.list_us += c->list_us;
    s.tally.paint_us += c->paint_us;
    s.tally.pack_us += c->pack_us;
    s.tally.wait_us += c->wait_us;
    s.tally.pieces += c->pieces;
    s.tally.pixels += c->pixels;
    s.tally.areas += (uint32_t)s.screen->render->nrects;
}

void measure_input(screen_in_t *in)
{
    if (!s.running) return;
    const int64_t t = esp_timer_get_time();
    count_frame(t);
    s.last = t;

    if (s.at < 0) {             /* the first frame */
        s.at = 0;
        set_up(0);
    } else if (!s.playing && t - s.screen_began >= LEAD_US) {
        s.playing = true;
        s.hand_frame = 0;
        s.tally = (tally_t){ 0 };
        memset(s.kind, 0, sizeof s.kind);
    } else if (s.playing && t - s.screen_began >= LEAD_US + PLAY_US) {
        say_line(s.at);
        say_painters(s.at);
        say_worst(s.at);
        if (++s.at == SCREENS) {
            finish();
            return;
        }
        set_up(s.at);
    }

    const kind_t kind = SCREEN[s.at].kind;
    in->shaken = false;
    in->moved = true;       /* stays awake, whatever the board feels */
    in->button = in->power_button = false;
    in->tilt_x = in->tilt_y = 0;
    in->gravity_x = in->gravity_y = 0;
    in->face_z = 1;
    in->in_hand = false;
    in->has_battery = true;
    in->battery = kind == CHARGING ? 57 : 80;
    in->charge = kind == CHARGING ? CHARGE_CABLE | CHARGE_BATTERY | CHARGE_CHARGING : CHARGE_BATTERY;

    if (s.playing) {
        /* The hands go by the clock, sixty steps a second, not by the frames drawn: a slow build
           and a fast one then play the same thing. */
        const int to = (int)((t - s.screen_began - LEAD_US) * 60 / 1000000);
        if (kind == TILTED) {       /* the speed test's tilting hand, given as the board gives it */
            in->gravity_x = .12f * sinf(to * .04f);
            in->gravity_y = .08f * sinf(to * .027f);
            in->face_z = sqrtf(1 - in->gravity_x * in->gravity_x - in->gravity_y * in->gravity_y);
            in->in_hand = true;
        }
        const double now = s_bench.now;
        for (; s.hand_frame <= to; s.hand_frame++) {
            const int f = s.hand_frame;
            s_bench.now = now - (to - f) / 60.0;    /* a finger's speed comes from when it was where */
            /* led away (the menu opens an app): back again, so that there is something to time */
            if (f % 150 == 140 && s_bench.view != SCREEN[s.at].view)
                world_go(&s_bench, SCREEN[s.at].view, 233, SCREEN[s.at].view == VIEW_APPS ? 440 : 233);
            if (SCREEN[s.at].hand) SCREEN[s.at].hand(&s_bench, f);
        }
        s_bench.now = now;
    }
    /* a hand on the controls turns things up: they stay as this run needs them */
    s_bench.app.ctl.bright = MEASURE_BRIGHT;
    sound_set_volume(0);
}

void measure_start(screen_t *screen, esp_lcd_panel_handle_t panel)
{
    ESP_LOGW(TAG, "THIS IS THE TIMING BUILD, not the Brick's normal program. It plays by itself for about %d minutes.",
             (int)((int64_t)SCREENS * (LEAD_US + PLAY_US) / 60000000) + 1);
#if CONFIG_ESP32S3_INSTRUCTION_CACHE_32KB
    ESP_LOGI(TAG, "instruction cache 32 KB, the drawing and packing loops in internal memory");
#else
    ESP_LOGI(TAG, "instruction cache 16 KB, loops where the normal program has them");
#endif
    time_the_parts(panel, screen->render->bg);

    s.screen = screen;
    s.real = screen->world;
    s.real_track = music_track();
    s.ink = heap_caps_calloc(INK_PX, INK_PX, MALLOC_CAP_SPIRAM);
    s.at = -1;
    s.running = true;
    screen->world = &s_bench;
    s.note = screen->board.note;
    screen->board.note = NULL;      /* its "left ..." lines would sit among these and read like results */
    world_init(&s_bench, SCENE_SUNSET, 0, 5);
    world_set_ink(&s_bench, s.ink);
    s_bench.app.ctl.bright = MEASURE_BRIGHT;
    sound_set_volume(0);
}
