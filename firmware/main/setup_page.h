/* The setup page and the few addresses behind it, answered only on the Brick's own network. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "setup.h"

/* What the page needs from net.c. Called from the web server's task. */
typedef struct {
    void (*requested)(bool page);
    /* saved: 1 kept, -1 it could not be, 0 not yet; who: whose try it is (wifi_creds_t.who) */
    void (*status)(int *stage, int *fail, int *saved, uint32_t *who);
    size_t (*networks)(char *json, size_t room);        /* 0 while the first look is still running */
    bool (*submit)(const wifi_creds_t *creds);          /* false: busy */
    void (*scan)(void);
    int (*city)(const char *zone);                      /* the city to show as chosen, 0: none */
} setup_page_host_t;

bool setup_page_start(const setup_page_host_t *host);
void setup_page_stop(void);
