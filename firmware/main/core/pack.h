/*
 * The songs as tools/make_songs.py packs them, read-only. All numbers little-endian.
 *
 *   0   "BRSG"
 *   4   u16 version (1), u16 count
 *   8   u32 size of the whole pack
 *  12   u32 CRC-32 of the table
 *  16   count entries of 64 bytes: char title[48]; u32 offset, length, seconds, CRC-32 of the song
 *       then the MP3 files, in the order of the table
 *
 * Plain C: the bytes come through a function, so the PC tests read from memory.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "player.h"

#define PACK_VERSION 1
#define PACK_HEADER 16
#define PACK_ENTRY 64
#define PACK_TITLE 48
#define PACK_MAX_SONGS 100
#define PACK_LIMIT 0xDD0000u    /* songs keep to this much of the partition; the rest is for later */
#define PACK_CHUNK 4096

/* Reads len bytes at `at`. false if it could not. */
typedef bool (*pack_read_t)(void *ctx, uint32_t at, void *dst, uint32_t len);

typedef struct {
    char title[PACK_TITLE];
    uint32_t at, length, seconds, crc;
} pack_song_t;

typedef struct {
    pack_read_t read;
    void *ctx;
    int count;
    int dropped;                /* entries of the table that were left out as impossible */
    pack_song_t song[PACK_MAX_SONGS];
    uint8_t sound[PACK_MAX_SONGS];  /* passed its check since start-up */
    int now;                    /* the open song */
    uint32_t done, crc;         /* bytes handed out or checked so far */
    uint8_t chunk[PACK_CHUNK];
} pack_t;

/* room is the size of the partition. false means there are no songs (empty, foreign or damaged). */
bool pack_open(pack_t *p, pack_read_t read, void *ctx, uint32_t room);

/* The pack as the player sees it. p must stay. */
library_t pack_library(pack_t *p);

/* CRC-32 as zlib computes it. Start with 0. */
uint32_t pack_crc32(uint32_t crc, const void *data, uint32_t len);
