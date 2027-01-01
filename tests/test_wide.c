/* The non-16:9 resizing (src/runtime_game.c): which render targets widen or narrow, and the stubs that
 * runtime_game_widen puts in front of the engine's create functions, run on stand-ins with the
 * same prologues in an image-sized RWX buffer. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif
#include "../src/runtime_game.c"

int resogun_frame_rate(void) { return 60; }
int resogun_frame_rate_priority(void) { return 0; }
static int collab_option = 1;
int resogun_collab_items(void) { return collab_option; }
void resogun_set_frame_rate(int rate) { (void)rate; }
int resogun_cheats(void) { return 0; }
int resogun_game_held(void) { return 0; }
int resogun_render_height(void) { return 0; }
int resogun_render_4k(void) { return 0; }
void runtime_memory_want_pool(uint64_t mb) { (void)mb; }
int runtime_verbose(void) { return 0; }
/* The clock and the display, as the shot bar's hand-over sees them (shot_bar below). */
static uint64_t bar_now, bar_vblank, bar_ready;
static unsigned bar_late;
static int bar_low_latency, bar_shown, bar_shows, bar_first;
static void bar_pass(uint64_t us);
uint64_t runtime_press_now(void) { return bar_now; }
void runtime_press_early(void) { ++bar_first; }
unsigned long long resogun_gpu_since_vblank_us(void) { return bar_now-bar_vblank; }
unsigned resogun_gpu_late_pictures(void) { return bar_late; }
int resogun_gpu_low_latency(void) { return bar_low_latency; }
static int bar_option;
int resogun_responsive_shot_bar(void) { return bar_option; }
void resogun_gpu_show_at_once(int on) { bar_shown=on; ++bar_shows; }
/* Practice mode and the unlocked save (below). */
static int practice_option, retry_held, notices;
static const char *user_dir = "no-such-folder";
int resogun_practice_mode(void) { return practice_option; }
int runtime_pad_retry(void) { return retry_held; }
void resogun_gpu_notice(const char *text, int milliseconds) { assert(text && milliseconds > 0); ++notices; }
const char *runtime_file_user_dir(void) { return user_dir; }
void compat_sleep_ns(uint64_t ns) { bar_pass(ns/1000); }
void *runtime_low_map(size_t size, int prot) {
    (void)prot;
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#else
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? NULL : p;
#endif
}

/* A stand-in create function: the engine's prologue, then returns `result` (89 c8: ecx, 89 d0:
 * edx) and unwinds as the real epilogue does. */
static void stand_in(unsigned char *at, unsigned char frame, unsigned char result) {
    const unsigned char code[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                                  0x48, 0x83, 0xec, frame, 0x89, result, 0x48, 0x83, 0xc4, frame, 0x5b, 0x41,
                                  0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
    memcpy(at, code, sizeof code);
}

/* A stand-in camera setter: the engine's first 14 bytes, then returns fov + projection m5 as the
 * function sees them (addss xmm0, [rdx+0x14]; ret). */
static void camera_stand_in(unsigned char *at) {
    memcpy(at, camera_head, sizeof camera_head);
    const unsigned char tail[] = {0xf3, 0x0f, 0x58, 0x42, 0x14, 0xc3};
    memcpy(at + sizeof camera_head, tail, sizeof tail);
}
typedef float (ABI *SetCamera)(void *self, const float *view, const float *projection, float fov, float near_z,
                               float far_z, float aspect);
static int close_to(float a, float b) { return fabsf(a - b) < 1e-4f; }

typedef uint32_t (ABI *CreateTarget)(void *self, const char *name, uint32_t format, uint32_t width, uint32_t height, void *options);
typedef uint32_t (ABI *CreateDepth)(void *self, const char *name, uint32_t width, uint32_t height, uint32_t a, void *options);


/* The collab grant: stand-ins for the entitlement update (0xc74f90: its prologue, then returns 7)
 * and the item grant (0xcd0250: its first 13 bytes, then collab_grant_seen), a two-node item tree
 * and a save object. */
static unsigned char *collab_save;
static uint32_t collab_seen[8];
static unsigned collab_seen_count;
static ABI void collab_grant_seen(unsigned char *record, uint32_t owned, uint32_t count) {
    uint32_t id;
    memcpy(&id, record + 4, 4);
    assert(owned == 1 && count == 1 && collab_seen_count < 8);
    collab_seen[collab_seen_count++] = id;
    collab_save[0x3723e8 + (size_t)id * 0x44] = 3;
}
static unsigned char *collab_node(uint32_t id) {
    unsigned char *node = calloc(1, 0xc0);
    assert(node);
    memcpy(node + 0x24, &id, 4);
    return node;
}
static void collab_link(unsigned char *node, int at, unsigned char *to) { memcpy(node + at, &to, sizeof to); }
static void test_collab(void) {
    const size_t size = 0x2c7d000;
    unsigned char *image = runtime_low_map(size, 0);
    assert(image);
    memset(image, 0xcc, size);
    clock_foreign = 1;
    assert(!runtime_game_golf_collab(image)); /* not eboot 1.17 */
    static const unsigned char update[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                                           0x48, 0x81, 0xec, 0xa8, 0x00, 0x00, 0x00,
                                           0xb8, 0x07, 0x00, 0x00, 0x00, 0x48, 0x81, 0xc4, 0xa8, 0x00, 0x00, 0x00,
                                           0x5b, 0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
    memcpy(image + 0xc74f90, update, sizeof update);
    unsigned char grant[64] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                               0x48, 0x83, 0xec, 0x08, 0x48, 0xb8};                  /* sub rsp,8; mov rax, */
    const uint64_t seen = (uint64_t)(uintptr_t)collab_grant_seen;
    memcpy(grant + 19, &seen, 8);
    static const unsigned char grant_tail[] = {0xff, 0xd0, 0x48, 0x83, 0xc4, 0x08, /* call rax; add rsp,8 */
                                               0x5b, 0x41, 0x5c, 0x41, 0x5d, 0x41, 0x5e, 0x41, 0x5f, 0x5d, 0xc3};
    memcpy(grant + 27, grant_tail, sizeof grant_tail);
    memcpy(image + 0xcd0250, grant, sizeof grant);
    const int32_t rel = (int32_t)(0xcd0250 - (0xc7522a + 5));
    image[0xc7522a] = 0xe8;
    memcpy(image + 0xc7522b, &rel, 4);
    collab_option = 2;
    assert(!runtime_game_golf_collab(image)); /* earn: the shop sells them instead */
    collab_option = 0;
    assert(!runtime_game_golf_collab(image)); /* the option off: untouched */
    assert(!memcmp(image + 0xc74f90, update, sizeof update));
    collab_option = 1;
    assert(runtime_game_golf_collab(image));
    /* Tree 3: root b (Jibanyan, 8984) with left child a (Cactuar cap-01, 8929); the header is the nil. */
    unsigned char *trees = calloc(42, 24), *header = collab_node(0), *a = collab_node(8929), *b = collab_node(8984);
    assert(trees);
    header[0x19] = 1;
    collab_link(header, 0, a); collab_link(header, 8, b); collab_link(header, 0x10, b);
    collab_link(a, 0, header); collab_link(a, 8, b); collab_link(a, 0x10, header);
    collab_link(b, 0, a); collab_link(b, 8, header); collab_link(b, 0x10, header);
    collab_link(trees, 3 * 24 + 8, header);
    collab_save = calloc(1, 0x3723e8 + 30000 * 0x44);
    assert(collab_save);
    collab_save[0x3723e8 + 8984 * 0x44] = 0;
    collab_save[0x3723e8 + 8953 * 0x44] = 4; /* owned already: not looked up */
    memcpy(image + 0x2c7cc70, &trees, sizeof trees);
    typedef int (ABI *Update)(void *self);
    memset(image + 0x2c6b648, 0, 8);
    assert(((Update)(void *)(image + 0xc74f90))(NULL) == 7);
    assert(collab_seen_count == 0); /* no save object yet */
    memcpy(image + 0x2c6b648, &collab_save, sizeof collab_save);
    assert(((Update)(void *)(image + 0xc74f90))(NULL) == 7);
    assert(collab_seen_count == 2 && collab_seen[0] == 8929 && collab_seen[1] == 8984);
    assert(((Update)(void *)(image + 0xc74f90))(NULL) == 7); /* both owned now: nothing more */
    assert(collab_seen_count == 2);
}

/* A save with unlock-everything.txt: what the game opens as you play is open, the same values as the
 * game's, once; what was seen already and the parts the game lacks stay as they are. */
static uint16_t half(const unsigned char *at) { uint16_t v; memcpy(&v, at, 2); return v; }
static uint32_t word(const unsigned char *at) { uint32_t v; memcpy(&v, at, 4); return v; }
static void test_unlock(void) {
    unsigned char *trees = calloc(42, 24), *save = calloc(1, 0xfa1000);
    assert(trees && save);
    /* Tree 5: 40 over 12 and 8980 (a part without its texture), 41 below 8980. */
    unsigned char *header = collab_node(0), *root = collab_node(40), *left = collab_node(12), *right = collab_node(8980), *low = collab_node(41);
    header[0x19] = 1;
    collab_link(header, 0, left); collab_link(header, 8, root); collab_link(header, 0x10, right);
    collab_link(root, 0, left); collab_link(root, 8, header); collab_link(root, 0x10, right);
    collab_link(left, 0, header); collab_link(left, 8, root); collab_link(left, 0x10, header);
    collab_link(right, 0, low); collab_link(right, 8, root); collab_link(right, 0x10, header);
    collab_link(low, 0, header); collab_link(low, 8, right); collab_link(low, 0x10, header);
    collab_link(trees, 5 * 24 + 8, header);
#define ITEM(id) save[0x3723e8 + (size_t)(id) * 0x44]
    ITEM(12) = 4; ITEM(40) = 2;
    save[0x6c00 + 0xc2] = 4;                         /* the first course, seen */
    save[0x294839] = 0xff;
    save[0x5da4] = 3; save[0x5dd8] = 2; save[0x5da0] = 2; save[0x5dd4] = 2; /* two rivals beaten */
    save[0x5d9c] = 1; save[0x5dec] = 9;
    golf_unlock(save, trees);
    assert(ITEM(12) == 4 && ITEM(40) == 3 && ITEM(41) == 3 && ITEM(8980) == 0 && ITEM(13) == 0);
    assert(save[0x6c00] == 0 && save[0x6c00 + 0xc2] == 4 && save[0x6c41 + 0xc2] == 3);
    assert(save[0x6c00 + 5 * 0xc2] == 3 && save[0x6c41 + 5 * 0xc2] == 3 && save[0x6c00 + 6 * 0xc2] == 0);
    assert(save[0x7c2b] == 3 && save[0x7c6c] == 3);
    for (int i = 0; i < 7; ++i) assert(save[0x7cad + i * 0x41] == (i == 4 ? 0 : 3));
    for (int i = 0; i < 5; ++i) assert(save[0x7e74 + i * 0x41] == 3);
    float tank; memcpy(&tank, save + 0xfa0fe4, 4);
    assert(tank == 100.0f && save[0x294839] == 0);
    for (int i = 0; i < 6; ++i) assert(word(save + 0x5da4 + i * 4) == 7 && half(save + 0x5dd8 + i * 2) == 3);
    assert(word(save + 0x5da4 + 24) == 0x3ffff && half(save + 0x5dd8 + 12) == 18);
    assert(half(save + 0x5da0) == 36 && save[0x5dd4] == 36 && save[0x5df8] == 6 && !save[0x5d9c] && !save[0x5dec]);
    unsigned char *once = malloc(0xfa1000);
    assert(once);
    memcpy(once, save, 0xfa1000);
    golf_unlock(save, trees);                        /* and nothing the next time */
    assert(!memcmp(once, save, 0xfa1000));
#undef ITEM
    free(once); free(save); free(trees); free(header); free(root); free(left); free(right); free(low);
}

/* Practice mode: the retry asks for shot setup with the redo flag, once, when the ball rests. */
static void test_practice(void) {
    const int foreign = clock_foreign;
    unsigned char *image = calloc(1, 0x2c9d000), *manager = calloc(1, 0x100), *round = calloc(1, 0x600),
                  *rules = calloc(1, 0x2f000), *player = calloc(1, 0x100), *data = calloc(1, 0x100);
    assert(image && manager && round && rules && player && data);
    static const unsigned char redo[] = {0x48,0x8b,0x80,0x90,0,0,0, 0x80,0xb8,0x8c,0x02,0,0,0, 0x0f,0x85,0xbb,0x04,0,0,
                                         0xc6,0x80,0xe6,0x03,0,0,0x01, 0xc6,0x80,0x90,0x03,0,0,0,
                                         0xc7,0x80,0x7c,0x02,0,0,0x03,0,0,0};
    clock_foreign = 1; practice_option = 1;
    assert(!runtime_game_golf_practice(image));      /* not eboot 1.17 */
    memcpy(image + GOLF_REDO, redo, sizeof redo);
    practice_option = 0;
    assert(!runtime_game_golf_practice(image));      /* off, as it comes */
    practice_option = 1;
    assert(runtime_game_golf_practice(image));
    unsigned char *const before = game_image;
    game_image = image;
#define STATE(n) (*(uint32_t *)(round + 0x278) = (n))
#define PRESS() (retry_held = 0, golf_practice_frame(), retry_held = 1, golf_practice_frame(), retry_held = 0, golf_practice_frame())
#define ASKED() (round[0x28c] == 1 && round[0x3e6] == 1 && word(round + 0x27c) == 3)
#define NOTHING() (!round[0x28c] && !round[0x3e6] && !word(round + 0x27c))
#define TAKEN() (round[0x28c] = round[0x3e6] = round[0x27c] = 0)
    PRESS();                                         /* no round: a menu */
    collab_link(image, 0x2c99d30, manager); collab_link(manager, 0x90, round);
    STATE(8); PRESS(); assert(NOTHING());            /* nobody shooting yet */
    collab_link(round, 0x1b0, player); collab_link(player, 0x90, data); collab_link(image, 0x2c9a068, rules);
    uint32_t *mode = (uint32_t *)(rules + 0x2ec48), *kind = (uint32_t *)(data + 0x34);
    *mode = 12;
    STATE(3); PRESS(); STATE(8); golf_practice_frame(); assert(NOTHING()); /* pressed before the shot */
    PRESS(); assert(ASKED()); TAKEN();
    golf_practice_frame(); assert(NOTHING());        /* once */
    STATE(7); PRESS(); assert(NOTHING()); STATE(8); golf_practice_frame(); assert(ASKED()); TAKEN(); /* in the air: waits */
    STATE(7); PRESS(); STATE(12); golf_practice_frame(); STATE(8); golf_practice_frame(); assert(NOTHING());
    round[0x28c] = 1; PRESS(); assert(!round[0x3e6]); round[0x28c] = 0; /* the game's own request comes first */
    golf_practice_frame(); assert(ASKED()); TAKEN();
    *kind = 2; PRESS(); assert(NOTHING()); *kind = 0; /* the computer's shot */
    for (uint32_t online = 14; online <= 25; ++online) {
        *mode = online;
        const int told = notices;
        STATE(8); PRESS(); assert(NOTHING() && notices == told + 1);
        STATE(9); PRESS(); assert(NOTHING());
    }
    *mode = 12; STATE(8); golf_practice_frame(); assert(NOTHING()); /* and nothing kept for later */
#undef STATE
#undef PRESS
#undef ASKED
#undef NOTHING
#undef TAKEN
    game_image = before; golf_practice_on = 0; practice_option = 0; clock_foreign = foreign;
    free(image); free(manager); free(round); free(rules); free(player); free(data);
}

/* The shot bar's hand-over (golf_present_early) with the game's own function played by bar_next: the
 * picture waiting is sent and a vblank passes, then the built one's drawing starts, through `ready` later. */
static unsigned char bar_game[0x18200], bar_pictures[2*0x6f8];
static uint64_t bar_labels[2];
static int bar_drawing;
static void bar_pass(uint64_t us) {
    bar_now+=us;
    if (bar_drawing && bar_now>=bar_ready) { bar_labels[0]=bar_labels[1]=7; bar_drawing=0; }
}
static uint64_t bar_takes;
static ABI void bar_next(unsigned char *game,uint32_t between) {
    int *built=(int *)(game+0x22e4), *drawn=(int *)(game+0x22e8);
    (void)between;
    if (*drawn>=0) { *drawn=-1; bar_vblank+=16667; bar_pass(bar_vblank-bar_now); }
    if (*built>=0) { *drawn=*built; *built=-1; bar_labels[0]=bar_labels[1]=6; bar_drawing=1; bar_ready=bar_now+bar_takes; }
}
/* A swing of `rounds`; returns how many of its pictures were sent in their own round. */
static int bar_swing(int rounds, uint64_t takes) {
    int early=0;
    bar_takes=takes;
    bar_vblank+=300*16667; bar_now=bar_vblank;
    for (int i=0;i<rounds;++i) {
        bar_pass(1500);                              /* the round's own work */
        *(int *)(bar_game+0x22e4)=i&1;
        const int left=*(int *)(bar_game+0x22e8)>=0;
        const uint64_t round=bar_vblank;
        bar_next(bar_game,0);
        golf_present_early(bar_game,left);
        if (*(int *)(bar_game+0x22e8)<0) ++early;
        else assert(bar_now-bar_vblank<=EARLY_LIMIT_US+1500); /* never held on to the next vblank */
        assert(bar_vblank-round<=2*16667);
    }
    return early;
}
static void shot_bar(void) {
    static uint64_t *labels[2]={bar_labels,bar_labels+1};
    unsigned char *pictures=bar_pictures;
    golf_present_next=bar_next;
    memcpy(bar_game+0x23b8,&pictures,sizeof pictures);
    for (int i=0;i<2;++i) {
        memcpy(bar_pictures+i*0x6f8+0x6c0,labels,sizeof labels);
        *(int *)(bar_pictures+i*0x6f8+0x6d0)=*(int *)(bar_pictures+i*0x6f8+0x6d4)=7;
    }
    *(int *)(bar_game+0x22e4)=*(int *)(bar_game+0x22e8)=-1;
    /* Elsewhere the game keeps its own order. */
    *(int *)(bar_game+0x24ec)=30;
    assert(bar_swing(20,2000)==0 && !bar_shows && !bar_first);
    /* The shot bar: every picture in its own round, shown at once, one round a vblank. */
    *(int *)(bar_game+0x24ec)=60;
    uint64_t from=bar_vblank+300*16667;
    assert(bar_swing(159,2000)==159 && bar_shown==1 && bar_shows==1);
    assert((bar_vblank-from)/16667==160);            /* and the one left over from before */
    assert(bar_first==158);
    *(int *)(bar_game+0x24ec)=30;
    assert(bar_swing(5,2000)==0 && bar_shown==0 && bar_shows==2);
    /* A screen another thread shows is left alone. */
    *(int *)(bar_game+0x24ec)=60;
    bar_game[0x181a8]=1;
    assert(bar_swing(20,2000)==0 && bar_shows==2);
    bar_game[0x181a8]=0;
    /* Not ready in time: given up after the first ones, and the next swing not tried. */
    assert(bar_swing(159,14000)==0 && bar_swing(159,2000)==0 && bar_swing(159,2000)==159);
    /* Low latency shows them at once by itself; pictures too late for it end the early ones. */
    bar_low_latency=1;
    assert(bar_swing(159,2000)==159 && bar_shown==0);
    assert(bar_swing(50,2000)==50);
    bar_late+=2;
    bar_takes=2000;
    bar_pass(1500); *(int *)(bar_game+0x22e4)=0; bar_next(bar_game,0); golf_present_early(bar_game,0);
    assert(*(int *)(bar_game+0x22e8)==0);
}

/* settings.ini responsive_shot_bar: off, and on another eboot, the game's code stays as it is. */
static void shot_bar_option(void) {
    static const unsigned char head[20]={0x55,0x48,0x89,0xe5,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x53,
                                         0x48,0x81,0xec,0xc8,0x02,0x00,0x00};
    const int foreign=clock_foreign;
    unsigned char *image=calloc(1,GOLF_PRESENT+64), *site=image+GOLF_PRESENT;
    assert(image);
    memcpy(site,head,sizeof head);
    clock_foreign=1;
    assert(!runtime_game_golf_early(image) && !memcmp(site,head,sizeof head));
    bar_option=1;
    site[4]^=1;
    assert(!runtime_game_golf_early(image) && site[0]==0x55);
    site[4]^=1;
    clock_foreign=0;                                 /* another game */
    assert(!runtime_game_golf_early(image) && !memcmp(site,head,sizeof head));
    clock_foreign=1;
    assert(runtime_game_golf_early(image)==1);
    void *to; memcpy(&to,site+6,sizeof to);
    void *mine; ABI void (*present)(unsigned char *,uint32_t)=golf_present; memcpy(&mine,&present,sizeof mine);
    unsigned char *stub; memcpy(&stub,&golf_present_next,sizeof stub);
    assert(site[0]==0xff && site[1]==0x25 && to==mine && site[14]==0x90 && site[19]==0x90 && !site[20]);
    assert(!memcmp(stub,head,sizeof head) && stub[20]==0xff && stub[21]==0x25); /* the game's own, then back */
    void *back; memcpy(&back,stub+26,sizeof back);
    assert(back==site+sizeof head);
    clock_foreign=foreign; bar_option=0; golf_present_next=NULL; golf_present_round=0;
    free(image);
}

/* The second picture's thread: its refresh count, then the hold, before it goes on; the registers and
 * the stack slot of the replaced bytes as the game has them. */
static int second_order, second_counted, second_held;
int resogun_gpu_wait_lists_read(unsigned milliseconds) {
    assert(milliseconds>=100);
    second_held=++second_order;
    return 1;
}
static ABI int32_t second_count(int32_t handle,uint64_t *status) {
    assert(!((uintptr_t)__builtin_frame_address(0)&15));
    second_counted=++second_order;
    *status=1000u+(unsigned)handle;
    return 0;
}
static void second_send(void) {
    static const unsigned char before[14]={0x55,0x48,0x89,0xe5,0x48,0x81,0xec,0xc0,0x00,0x00,0x00, /* push rbp; mov rbp, rsp; sub rsp, 0xc0 */
                                           0x48,0x89,0xf0},                                        /* mov rax, rsi */
                               code[16]={0x48,0x8d,0x75,0x90,0x48,0x89,0x85,0x60,0xff,0xff,0xff,0xe8,0x65,0xe0,0x12,0x00},
                               after[13]={0x48,0x8b,0x45,0x90,0x48,0x03,0x85,0x60,0xff,0xff,0xff,0xc9,0xc3}; /* the count + what was rax */
    const int foreign=clock_foreign;
    unsigned char *image=runtime_low_map(0x1100000,0), *site=image+GOLF_SECOND_SEND, *stub=image+GOLF_VBLANK_STATUS_STUB;
    assert(image);
    memcpy(site-sizeof before,before,sizeof before); memcpy(site,code,sizeof code); memcpy(site+sizeof code,after,sizeof after);
    ABI int32_t (*count)(int32_t,uint64_t *)=second_count;
    stub[0]=0xff; stub[1]=0x25; memcpy(stub+6,&count,8);        /* the import's jmp */
    uint64_t (ABI *run)(int32_t,uint64_t); unsigned char *entry=site-sizeof before; memcpy(&run,&entry,sizeof entry);
    assert(run(7,50)==1057 && second_counted==1 && !second_held);
    clock_foreign=0;                                             /* another game */
    assert(!runtime_game_golf_second_send(image) && !memcmp(site,code,sizeof code));
    clock_foreign=1;
    site[12]^=1;                                                 /* another eboot */
    assert(!runtime_game_golf_second_send(image) && site[0]==0x48);
    site[12]^=1;
    assert(runtime_game_golf_second_send(image)==1 && !memcmp(site+sizeof code,after,sizeof after));
    second_order=0;
    assert(run(7,50)==1057 && second_counted==1 && second_held==2);
    clock_foreign=foreign;
}

/* The ground maps' checksum: the parts it is made of, and the stub on a stand-in for the course load. */
static void ground_maps(void) {
    unsigned char out[20], text[200];
    Sha1 sum;
    sha1_start(&sum); sha1_add(&sum, "abc", 3); sha1_end(&sum, out);
    assert(!memcmp(out, "\xa9\x99\x3e\x36\x47\x06\x81\x6a\xba\x3e\x25\x71\x78\x50\xc2\x6c\x9c\xd0\xd8\x9d", 20));
    for (size_t i = 0; i < sizeof text; ++i) text[i] = (unsigned char)(i * 7);
    for (size_t size = 0; size <= sizeof text; ++size) { /* in one piece and in three */
        unsigned char whole[20];
        sha1_start(&sum); sha1_add(&sum, text, size); sha1_end(&sum, whole);
        sha1_start(&sum); sha1_add(&sum, text, size / 3); sha1_add(&sum, text + size / 3, size / 2);
        sha1_add(&sum, text + size / 3 + size / 2, size - size / 3 - size / 2); sha1_end(&sum, out);
        assert(!memcmp(out, whole, 20));
    }

    static unsigned char owner[0x60], maps[11][0x48], heights[11][24], classes[11][12], grids[11][20];
    static const int32_t cells[2] = {4, 3};
    Sha1 kinds, levels;
    sha1_start(&kinds); sha1_start(&levels);
    for (int i = 0; i < 11; ++i) {
        const unsigned char *grid = grids[i], *height = heights[i], *kind = classes[i];
        for (int j = 0; j < 24; ++j) heights[i][j] = (unsigned char)(i * 24 + j);
        for (int j = 0; j < 12; ++j) classes[i][j] = (unsigned char)(i + j);
        memcpy(grids[i] + 12, cells, 8);
        if (i == 5) continue; /* the course has no fourth green */
        memcpy(maps[i] + 0x28, &grid, 8); memcpy(maps[i] + 0x30, &height, 8); memcpy(maps[i] + 0x38, &kind, 8);
        sha1_add(&levels, height, 24); sha1_add(&kinds, kind, 12);
    }
    const unsigned char *all = maps[0], *holes = maps[1], *greens = maps[2];
    memcpy(owner + 0x48, &all, 8); memcpy(owner + 0x38, &holes, 8); memcpy(owner + 0x40, &greens, 8);
    unsigned char want[20], level[20], levels_now[20];
    sha1_end(&kinds, want); sha1_end(&levels, level);
    assert(golf_maps_sum(owner, out, levels_now) == 10 && !memcmp(out, want, 20) && !memcmp(levels_now, level, 20));
    classes[7][3] ^= 1; /* one cell */
    assert(golf_maps_sum(owner, out, levels_now) == 10 && memcmp(out, want, 4) && !memcmp(levels_now, level, 20));
    classes[7][3] ^= 1;

    unsigned char *image = runtime_low_map(0xd20000, 0);
    assert(image);
    clock_foreign = 1;
    assert(!runtime_game_golf_ground_maps(image)); /* another program */
    static const unsigned char before[] = {
        0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x54, 0x48, 0x83, 0xec, 0x60, /* its frame */
        0x49, 0x89, 0xff, 0x49, 0x89, 0xf4, 0x89, 0x54, 0x24, 0x5c},            /* r15, r12, [rsp+0x5c] */
        load[] = {0x4c, 0x89, 0xe0, 0xc6, 0x80, 0xc8, 0xbd, 0xff, 0xff, 0x00, 0x49, 0x83, 0x7f, 0x50, 0x00, 0x74, 0x29},
        with[] = {0xb8, 1, 0, 0, 0, 0xeb, 0x27}, without[] = {0xb8, 2, 0, 0, 0}, /* eax: how the je went */
        after[] = {0x48, 0x83, 0xc4, 0x60, 0x41, 0x5c, 0x41, 0x5f, 0x5d, 0xc3};
    unsigned char *site = image + GOLF_MAPS;
    memcpy(site - sizeof before, before, sizeof before);
    memcpy(site, load, sizeof load);
    memcpy(site + 17, with, sizeof with);
    memcpy(site + 17 + 0x29, without, sizeof without);
    memcpy(site + 17 + 0x29 + 5, after, sizeof after);
    assert(runtime_game_golf_ground_maps(image));
    static unsigned char scratch[0x4240];
    ABI int (*run)(unsigned char *, unsigned char *, int);
    unsigned char *entry = site - sizeof before;
    memcpy(&run, &entry, sizeof run);
    scratch[8] = 9;
    char line[96];
    snprintf(line, sizeof line, "Course 7: 10 ground maps, classes %02x%02x%02x%02x, heights %02x%02x%02x%02x", want[0], want[1],
             want[2], want[3], level[0], level[1], level[2], level[3]);
    assert(run(owner, scratch + 0x4240, 7) == 2 && !scratch[8] && !strcmp(golf_maps_line, line));
    owner[0x50] = 1;
    assert(run(owner, scratch + 0x4240, 3) == 1 && !strncmp(golf_maps_line, "Course 3: ", 10));
    clock_foreign = 0;
}

int main(void) {
    second_send();
    ground_maps();
    shot_bar();
    shot_bar_option();
    test_unlock();
    test_practice();
    /* 21:9 at 2560x1080: 5120 at 2160 lines, so x4/3. */
    assert(runtime_game_wide_width("mrt_albedo", 1920, 1080, 5120) == 2560);
    assert(runtime_game_wide_width("mrt_albedo", 1920, 2160, 5120) == 2560); /* checkerboard: half of 5120 */
    assert(runtime_game_wide_width("screen_tmp_b", 3840, 2160, 5120) == 5120);
    assert(runtime_game_wide_width("ssao_occlusion", 960, 540, 5120) == 1280);
    assert(runtime_game_wide_width("menu_overlay", 1920, 1080, 5040) == 2520); /* the pause menu */
    /* Not 16:9 or 8:9, the main menu's cards, or no widening at all. */
    assert(runtime_game_wide_width("bloom_1_2_target", 960, 544, 5120) == 960);
    assert(runtime_game_wide_width("shadow_array", 1024, 1024, 5120) == 1024);
    assert(runtime_game_wide_width("menu_slide_8", 1728, 972, 5120) == 1728);
    assert(runtime_game_wide_width("dummy_depth_xp_bar", 1728, 972, 5120) == 1728);
    assert(runtime_game_wide_width("mrt_albedo", 1920, 1080, 3840) == 1920);
    /* 16:10 at 2160 lines is 3456 pixels; its 1080p target is half. */
    assert(runtime_game_wide_width("mrt_albedo", 1920, 1080, 3456) == 1728);
    assert(runtime_game_wide_width("mrt_albedo", 1920, 2160, 3456) == 1728);
    assert(runtime_game_wide_width(NULL, 1920, 1080, 7680) == 3840); /* 32:9 */
    /* 3440x1440 (5168): widths stay even. */
    assert(runtime_game_wide_width("x", 960, 540, 5168) == 1292);
    /* 4:3 (2880): narrowed by 3/4, the checkerboard to 1440x2160. */
    assert(runtime_game_wide_width("mrt_albedo", 1920, 1080, 2880) == 1440);
    assert(runtime_game_wide_width("mrt_albedo", 1920, 2160, 2880) == 1440);
    assert(runtime_game_wide_width("ssao_occlusion", 960, 540, 2880) == 720);
    assert(runtime_game_wide_width("menu_slide_8", 1728, 972, 2880) == 1728);

    const size_t size = 0xa5d200;
    unsigned char *image = runtime_low_map(size, 0);
    assert(image);
    memset(image, 0xcc, size);
    /* Not eboot 01.10: nothing is touched. */
    assert(!runtime_game_widen(image, 5120));
    const uint32_t table[4] = {1920, 1080, 3840, 2160};
    memcpy(image + 0xa5d120, table, sizeof table);
    stand_in(image + 0x476aa0, 0x28, 0xc8);
    stand_in(image + 0x478840, 0x18, 0xd0);
    stand_in(image + 0x478910, 0x18, 0xd0);
    assert(!runtime_game_widen(image, 5120)); /* the camera setter is missing yet */
    camera_stand_in(image + 0x420bd0);
    assert(runtime_game_widen(image, 5120));
    const uint32_t *sizes = (const uint32_t *)(image + 0xa5d120);
    assert(sizes[0] == 2560 && sizes[1] == 1080 && sizes[2] == 5120 && sizes[3] == 2160);

    const CreateTarget target = (CreateTarget)(image + 0x476aa0);
    const CreateDepth depth = (CreateDepth)(image + 0x478840), depth_ex = (CreateDepth)(image + 0x478910);
    assert(target(NULL, "mrt_albedo", 0xfac00a, 1920, 1080, NULL) == 2560);
    assert(target(NULL, "menu_slide_1", 0xfac00a, 1728, 960, NULL) == 1728);
    assert(depth(NULL, "mrt_z", 1920, 1080, 1, NULL) == 2560);
    assert(depth_ex(NULL, "mrt_z", 1920, 2160, 1, NULL) == 2560);
    assert(depth(NULL, "dummy_depth", 1728, 960, 1, NULL) == 1728);

    /* The main menu's camera at 2560x1080 as the engine builds it (fov pi/4, aspect 64/27): the
     * setter gets the 16:9 vertical scale the same camera has at 1920x1080 (m5 4.02369) and the
     * fov that gives it with the engine's tan(fov/2)/sqrt(1+aspect); the caller's matrix stays. */
    const SetCamera camera = (SetCamera)(image + 0x420bd0);
    const float view[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float menu[16] = {1.86981f, 0, 0, 0, 0, 4.43215f, 0, 0, 0, 0, 1.07143f, 1, 0, 0, -21.42857f, 0};
    const float aspect = 5120.0f / 2160.0f, fov = 0.785398f;
    const float wide_fov = 2.0f * atanf(tanf(fov * 0.5f) * sqrtf((1.0f + aspect) / (1.0f + 16.0f / 9.0f)));
    assert(close_to(camera(NULL, view, menu, fov, 20, 300, aspect), wide_fov + 4.02369f));
    assert(menu[0] == 1.86981f && menu[5] == 4.43215f);
    /* Cameras of other shapes, and orthographic ones (w = 1), are left alone. */
    assert(close_to(camera(NULL, view, menu, fov, 20, 300, 1.0f), fov + 4.43215f));
    float ortho[16] = {1 / aspect, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -1, 1};
    assert(close_to(camera(NULL, view, ortho, 1.5708f, 1, 2, aspect), 1.5708f + 1.0f));

    /* 4:3 on a second image: the same camera at 1440x1080 (aspect 4/3, m5 sqrt(1+a)/tan(fov/2))
     * gets 16:9's horizontal scale instead, so it shows 16:9's width and more above and below:
     * m0 = 4.02369 * 9/16 and m5 = m0 * 4/3. */
    unsigned char *narrow = runtime_low_map(size, 0);
    assert(narrow);
    memset(narrow, 0xcc, size);
    memcpy(narrow + 0xa5d120, table, sizeof table);
    stand_in(narrow + 0x476aa0, 0x28, 0xc8);
    stand_in(narrow + 0x478840, 0x18, 0xd0);
    stand_in(narrow + 0x478910, 0x18, 0xd0);
    camera_stand_in(narrow + 0x420bd0);
    assert(runtime_game_widen(narrow, 2880));
    sizes = (const uint32_t *)(narrow + 0xa5d120);
    assert(sizes[0] == 1440 && sizes[2] == 2880);
    assert(((CreateTarget)(narrow + 0x476aa0))(NULL, "mrt_albedo", 0xfac00a, 1920, 1080, NULL) == 1440);
    assert(((CreateDepth)(narrow + 0x478910))(NULL, "mrt_z", 1920, 2160, 1, NULL) == 1440);
    const float a43 = 4.0f / 3.0f, m5_43 = sqrtf(1.0f + a43) / tanf(fov * 0.5f), m5_out = 4.02369f * 0.75f;
    float menu43[16] = {m5_43 / a43, 0, 0, 0, 0, m5_43, 0, 0, 0, 0, 1.07143f, 1, 0, 0, -21.42857f, 0};
    const float fov43 = 2.0f * atanf(tanf(fov * 0.5f) * m5_43 / m5_out);
    assert(close_to(((SetCamera)(narrow + 0x420bd0))(NULL, view, menu43, fov, 20, 300, a43), fov43 + m5_out));
    /* The screen's orthographic camera (x +-4/3, y +-1) zooms out to 16:9's width: m5 1 -> 0.75. */
    float ortho43[16] = {0.75f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, -1, 1};
    assert(close_to(((SetCamera)(narrow + 0x420bd0))(NULL, view, ortho43, 1.5708f, 1, 2, a43), 1.5708f + 0.75f));
    assert(ortho43[5] == 1.0f);

    /* 16:10 (3456x2160): the game narrows the scene to 1728x1080 and retains 16:9's width. */
    unsigned char *sixteen_ten = runtime_low_map(size, 0);
    assert(sixteen_ten);
    memset(sixteen_ten, 0xcc, size);
    memcpy(sixteen_ten + 0xa5d120, table, sizeof table);
    stand_in(sixteen_ten + 0x476aa0, 0x28, 0xc8);
    stand_in(sixteen_ten + 0x478840, 0x18, 0xd0);
    stand_in(sixteen_ten + 0x478910, 0x18, 0xd0);
    camera_stand_in(sixteen_ten + 0x420bd0);
    assert(runtime_game_widen(sixteen_ten, 3456));
    sizes = (const uint32_t *)(sixteen_ten + 0xa5d120);
    assert(sizes[0] == 1728 && sizes[2] == 3456);
    assert(((CreateTarget)(sixteen_ten + 0x476aa0))(NULL, "mrt_albedo", 0xfac00a, 1920, 1080, NULL) == 1728);
    const float a1610 = 16.0f / 10.0f;
    const float m5_1610 = sqrtf(1.0f + a1610) / tanf(fov * 0.5f);
    float menu1610[16] = {m5_1610 / a1610, 0, 0, 0, 0, m5_1610, 0, 0, 0, 0, 1.07143f, 1, 0, 0, -21.42857f, 0};
    const float scale1610 = fminf(sqrtf((1.0f + 16.0f / 9.0f) / (1.0f + a1610)),
                                  sqrtf((1.0f + 16.0f / 9.0f) / (1.0f + a1610)) * a1610 * 9.0f / 16.0f);
    const float fov1610 = 2.0f * atanf(tanf(fov * 0.5f) / scale1610);
    assert(close_to(((SetCamera)(sixteen_ten + 0x420bd0))(NULL, view, menu1610, fov, 20, 300, a1610),
                    fov1610 + m5_1610 * scale1610));
    test_collab();
    puts("collab: ok");
    puts("wide: ok");
    return 0;
}
