/* The shot bar's pictures, sent to the display a round early and shown as soon as they are drawn
 * (runtime_game.c, golf_present): each of the two only while the pictures are ready in time. A swing in which
 * they are not goes on without it, and so do the next one, two, four... up to sixteen swings, so a PC
 * without the room for it stays as it was but for a try now and then. The first pictures of a swing are not
 * held against it: they still wait for the slower ones before them, and the marker does not move yet. */
#pragma once
#include <stdint.h>

enum { EARLY_LIMIT_US=12000,   /* a picture whose commands are not through this long after the vblank is not sent early */
       EARLY_LATE=2,           /* pictures shown late in a swing before it gives up */
       EARLY_SWING_US=100000,  /* a longer break than this between two rounds: another swing */
       EARLY_FIRST=4,          /* rounds a swing takes to settle; the marker moves from the eighth */
       EARLY_WHOLE=60,         /* rounds without giving up that show the PC has the room */
       EARLY_SKIP_MOST=16 };

typedef struct {
    uint64_t last;     /* when the last round was */
    unsigned late;     /* the display's count of late pictures when the swing had settled */
    int rounds, on;    /* of this swing */
    int skip, back;    /* swings still to leave alone; how many after the next failure */
} Early;

static inline void early_failed(Early *e) {
    e->on=0;
    e->back=e->back ? e->back*2 : 1;
    if (e->back>EARLY_SKIP_MOST) e->back=EARLY_SKIP_MOST;
    e->skip=e->back;
}

/* Each round of a swing, at `now`; `late` counts the pictures that missed their refresh since the start.
 * 1: do it; 0: leave it; -1: leave it from here on, given up just now. */
static inline int early_round(Early *e, uint64_t now, unsigned late) {
    if (!e->last || now-e->last>EARLY_SWING_US) {
        if (e->on && e->rounds>=EARLY_WHOLE) e->back=0;
        e->on=!e->skip;
        if (e->skip) --e->skip;
        e->rounds=0;
    }
    e->last=now;
    if (++e->rounds<=EARLY_FIRST) e->late=late;
    if (!e->on) return 0;
    if (late-e->late<EARLY_LATE) return 1;
    early_failed(e);
    return -1;
}

/* This round's picture was not ready in time: 1 when that ends it for the swing. */
static inline int early_missed(Early *e) {
    if (e->rounds<=EARLY_FIRST) return 0;
    early_failed(e);
    return 1;
}
