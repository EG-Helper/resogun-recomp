/* When the shot bar's pictures are sent early and shown at once (src/runtime_early.h). */
#include "../src/runtime_early.h"
#include <assert.h>
#include <stdio.h>

static uint64_t now=5000000;
static unsigned late;

/* A swing of 159 rounds, 5 s after the last; its pictures from `fails` on (0: none) are not ready in time.
 * Returns how many pictures went early. */
static int swing(Early *e, int fails) {
    int early=0;
    now+=5000000;
    for (int i=1;i<=159;++i, now+=16667) {
        const int go=early_round(e,now,late);
        assert(go>=0);
        if (!go) continue;
        if (!fails || i<fails) ++early;
        else assert(early_missed(e)==(i>EARLY_FIRST));
    }
    return early;
}

int main(void) {
    Early e={0};
    /* A PC with the room: every picture, every swing. */
    for (int i=0;i<5;++i) assert(swing(&e,0)==159);
    /* One that never has it: tried again after 1, 2, 4, 8, 16, 16... swings. */
    int tries[8], n=0;
    for (int i=0;n<8;++i) {
        const int skipped=e.skip>0;
        assert(swing(&e,1)==0);
        if (!skipped) tries[n++]=i;
    }
    const int gaps[7]={2,3,5,9,17,17,17};
    for (int i=0;i<7;++i) assert(tries[i+1]-tries[i]==gaps[i]);
    /* The room comes back: early again after the wait, and a whole swing forgets the failures. */
    while (e.skip) assert(swing(&e,0)==0);
    assert(swing(&e,0)==159 && swing(&e,0)==159);
    assert(swing(&e,100)==99 && e.skip==1);
    assert(swing(&e,0)==0 && swing(&e,0)==159);
    /* The first pictures of a swing may miss or come late; from the fifth on they count. */
    now+=5000000;
    for (int i=1;i<=159;++i, now+=16667) {
        if (i<=EARLY_FIRST) ++late;
        assert(early_round(&e,now,late)==1);
        if (i<=EARLY_FIRST) assert(!early_missed(&e));
    }
    /* Pictures the display got too late: one is let go, the second ends it, and that is said once. */
    now+=5000000;
    int said=0, early=0;
    for (int i=0;i<159;++i, now+=16667) {
        if (i==20 || i==50) ++late;
        const int go=early_round(&e,now,late);
        early+=go==1; said+=go==-1;
    }
    assert(early==50 && said==1);
    /* Late pictures between two swings are not the next one's. */
    late+=7;
    assert(swing(&e,0)==0);
    late+=7;
    assert(swing(&e,0)==159);
    /* The late count and the clock may wrap round. */
    late=~0u;
    assert(swing(&e,0)==159);
    late+=1;
    assert(swing(&e,0)==159);
    puts("early pictures ok");
    return 0;
}
