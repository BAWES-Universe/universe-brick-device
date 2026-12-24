/* The setup page and the few addresses behind it, answered only on the Brick's own network. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "setup.h"

/* What the page needs from net.c. Called from the web server's task. */
typedef struct {
    void (*requested)(bool page);
    void (*status)(int *stage, int *fail);
    size_t (*networks)(char *json, size_t room);        /* 0 while the first look is still running */
    bool (*submit)(const wifi_creds_t *creds);          /* false: busy */
    void (*scan)(void);
} setup_page_host_t;

bool setup_page_start(const setup_page_host_t *host);
void setup_page_stop(void);
