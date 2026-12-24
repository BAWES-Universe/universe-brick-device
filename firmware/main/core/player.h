/*
 * Turns the chosen song into samples for the mixer (core/sound.c): decodes, mixes to mono, changes the
 * rate if needed, moves on at the end and skips what cannot be played. Plain C, run by one task of its
 * own (or by the PC tests). Where the bytes come from is the library's business: flash now, the network
 * later.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int count;
    void *ctx;
    const char *(*title)(void *ctx, int i);
    void (*open)(void *ctx, int i);             /* start this song from its beginning */
    int (*check)(void *ctx);                    /* 1 ready to read, 0 call again, -1 unusable */
    int (*read)(void *ctx, void *dst, int cap); /* the next bytes; 0 at the end, -1 on failure */
} library_t;

typedef struct player player_t;

typedef enum {
    PLAYER_IDLE,        /* nothing to do for now: sleep a little */
    PLAYER_CHECKING,    /* did a piece of a song's check */
    PLAYER_READING,     /* did something else: call again */
    PLAYER_DECODED,     /* decoded one frame: call again */
} player_work_t;

/* told about each song that is skipped, once */
typedef void (*player_log_t)(int song, const char *why);

/* Bytes of memory the player needs (it takes no more, ever). */
size_t player_size(void);

/* mem: player_size() bytes, aligned as from malloc. rate: the mixer's output rate. */
player_t *player_init(void *mem, const library_t *lib, int rate, player_log_t log);

/* One small piece of work. */
player_work_t player_step(player_t *p);
