/* Miyoo Mini Plus backend: CPU sprite renderer, no SDL and no GPU.
 * Draw calls are recorded, then both cores render the frame in horizontal
 * bands straight after each other and copy each band to the hidden page of
 * /dev/fb0 (the panel is mounted upside down; VS_ROTATE=0 turns that off).
 * Buttons: /dev/input/event0. Sound: /dev/dsp (Onion's libpadsp.so). On a
 * PC only the headless test runs work: no window, input or sound. */
#define _GNU_SOURCE
#include "core/vs_platform.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#ifdef __linux__
#include <fcntl.h>
#include <errno.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <signal.h>
#include <sys/soundcard.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

struct vs_texture { uint32_t *px; int w, h, owned; uint32_t *tinted; uint32_t tint; };

static uint32_t *g_fb;
static int g_w, g_h;

/* ---- timing ---- */
/* Totals per kind of scene, for the report in log.txt. */
#define SCENES 6
static const char *const scene_name[SCENES] = { "menus", "under 50 enemies", "50-99 enemies", "100-199 enemies", "200-299 enemies", "300+ enemies" };
typedef struct { int n, slow; double tick, prep, draw, wait, worst; int hist[101]; } scene_stats;   /* hist: total drawing time in ms */
static scene_stats g_stats[SCENES];
static int g_scene, g_warm;
void vs_plat_scene(int e) { g_scene = e < 0 ? 0 : e < 50 ? 1 : e < 100 ? 2 : e < 200 ? 3 : e < 300 ? 4 : 5; }
static double g_begin, g_last_end;
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

/* ---- screen ---- */
static int g_live;
static volatile sig_atomic_t g_quit;
#ifdef __linux__
static int g_fd = -1, g_pages = 1, g_page, g_rotate = 1, g_input = -1;
static uint8_t *g_map;
static size_t g_map_len;
static struct fb_var_screeninfo g_vi;
static struct fb_fix_screeninfo g_fi;
static void on_signal(int n) { (void)n; g_quit = 1; }
static void screen_open(void) {
    const char *r = getenv("VS_ROTATE");
    if (r && *r == '0') g_rotate = 0;
    g_fd = open("/dev/fb0", O_RDWR);
    if (g_fd < 0) { vs_plat_log("screen: no /dev/fb0"); return; }
    if (ioctl(g_fd, FBIOGET_VSCREENINFO, &g_vi) || ioctl(g_fd, FBIOGET_FSCREENINFO, &g_fi)) { close(g_fd); g_fd = -1; return; }
    vs_plat_log("screen: %ux%u (virtual %u), %u bpp, stride %u", g_vi.xres, g_vi.yres, g_vi.yres_virtual, g_vi.bits_per_pixel, g_fi.line_length);
    if (g_vi.bits_per_pixel != 32) { close(g_fd); g_fd = -1; return; }
    g_map_len = (size_t)g_fi.line_length * g_vi.yres_virtual;
    if (g_fi.smem_len && g_map_len > g_fi.smem_len) g_map_len = g_fi.smem_len;
    g_map = mmap(NULL, g_map_len, PROT_READ | PROT_WRITE, MAP_SHARED, g_fd, 0);
    if (g_map == MAP_FAILED) { g_map = NULL; close(g_fd); g_fd = -1; return; }
    if ((size_t)g_fi.line_length * g_vi.yres * 2 <= g_map_len) g_pages = 2;
    memset(g_map, 0, (size_t)g_fi.line_length * g_vi.yres * g_pages);
}
/* Copies rows [y0, y1) of the frame to the hidden page. */
static void screen_copy(int y0, int y1) {
    if (!g_map) return;
    const int xr = (int)g_vi.xres, yr = (int)g_vi.yres, w = g_w < xr ? g_w : xr, ox = (xr - w) / 2, oy = yr > g_h ? (yr - g_h) / 2 : 0;
    for (int y = y0; y < y1 && y + oy < yr; y++) {
        int ty = g_rotate ? yr - 1 - (y + oy) : y + oy;
        uint32_t *restrict d = (uint32_t *)(g_map + (size_t)(g_page * yr + ty) * g_fi.line_length) + ox;
        const uint32_t *restrict src = g_fb + (size_t)y * g_w;
        if (g_rotate) for (int x = 0; x < w; x++) d[x] = src[w - 1 - x] | 0xff000000u;
        else for (int x = 0; x < w; x++) d[x] = src[x] | 0xff000000u;
    }
}
static void screen_flip(void) {   /* waits for the display refresh */
    if (!g_map) return;
    g_vi.yoffset = (uint32_t)g_page * g_vi.yres;
    ioctl(g_fd, FBIOPAN_DISPLAY, &g_vi);
    if (g_pages > 1) g_page ^= 1;
}
static void screen_close(void) {
    if (g_map) { memset(g_map, 0, (size_t)g_fi.line_length * g_vi.yres * g_pages); g_vi.yoffset = 0; ioctl(g_fd, FBIOPAN_DISPLAY, &g_vi); munmap(g_map, g_map_len); }
    if (g_fd >= 0) close(g_fd);
    if (g_input >= 0) close(g_input);
}
static void input_open(void) {
    g_input = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (g_input < 0) vs_plat_log("input: cannot open /dev/input/event0");
    signal(SIGTERM, on_signal); signal(SIGINT, on_signal);
}
#else
static void screen_open(void) {}
static void screen_copy(int y0, int y1) { (void)y0; (void)y1; }
static void screen_flip(void) {}
static void screen_close(void) {}
static void input_open(void) {}
#endif

/* ---- two-core band renderer ---- */
#define BANDS 12
#define MAX_CMDS 20000
enum { CMD_CLEAR, CMD_TILED, CMD_SPRITE, CMD_COPY, CMD_BACKDROP };
typedef struct { int16_t kind, y0, y1; int sx, sy; uint32_t rgb; const uint32_t *px; vs_sprite s; } cmd;
static cmd *g_cmd;
static int g_cmds, g_threads;
static pthread_t g_worker;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_go = PTHREAD_COND_INITIALIZER, g_done = PTHREAD_COND_INITIALIZER;
static int g_job, g_finished, g_stop;
static atomic_int g_band;
static uint8_t g_covered[2048];          /* rows that solid map tiles hide completely: the ground there is not drawn */
static int g_run_x, g_run_y0, g_run_y1;   /* the row of tiles being followed for that */
static uint32_t *g_back, *g_back_dim;     /* the scaled menu picture, and a darkened copy */
static vs_sprite g_back_key;
static uint32_t g_back_dim_key;
static void draw_sprite(const vs_sprite *s, int c0, int c1, int copy);
static void draw_tiled(const cmd *c, int c0, int c1);

static void run_bands(void) {
    for (int b; (b = atomic_fetch_add(&g_band, 1)) < BANDS;) {
        int c0 = g_h * b / BANDS, c1 = g_h * (b + 1) / BANDS;
        for (int i = 0; i < g_cmds; i++) {
            const cmd *c = &g_cmd[i];
            if (c->y1 <= c0 || c->y0 >= c1) continue;
            if (c->kind == CMD_SPRITE || c->kind == CMD_COPY) draw_sprite(&c->s, c0, c1, c->kind == CMD_COPY);
            else if (c->kind == CMD_BACKDROP) memcpy(g_fb + (size_t)c0 * g_w, c->px + (size_t)c0 * g_w, (size_t)(c1 - c0) * g_w * 4);
            else if (c->kind == CMD_TILED) draw_tiled(c, c0, c1);
            else for (int y = c0; y < c1; y++) if (!g_covered[y]) for (uint32_t *d = g_fb + (size_t)y * g_w, *e = d + g_w; d < e; d++) *d = c->rgb;
        }
        screen_copy(c0, c1);
    }
}
static void *worker(void *arg) {
    (void)arg;
    int seen = 0;
    for (;;) {
        pthread_mutex_lock(&g_mu);
        while (g_job == seen && !g_stop) pthread_cond_wait(&g_go, &g_mu);
        if (g_stop) { pthread_mutex_unlock(&g_mu); return NULL; }
        seen = g_job;
        pthread_mutex_unlock(&g_mu);
        run_bands();
        pthread_mutex_lock(&g_mu);
        g_finished = seen;
        pthread_cond_signal(&g_done);
        pthread_mutex_unlock(&g_mu);
    }
}
static void render_all(void) {
    if (!g_cmds) return;
    atomic_store(&g_band, 0);
    if (g_threads) { pthread_mutex_lock(&g_mu); g_job++; pthread_cond_signal(&g_go); pthread_mutex_unlock(&g_mu); }
    run_bands();
    if (g_threads) { pthread_mutex_lock(&g_mu); while (g_finished != g_job) pthread_cond_wait(&g_done, &g_mu); pthread_mutex_unlock(&g_mu); }
    g_cmds = 0;
}

int vs_plat_init(const vs_plat_config *cfg) {
    g_w = cfg->logical_w; g_h = cfg->logical_h; g_live = !cfg->headless;
    g_fb = calloc((size_t)g_w * g_h, 4);
    g_cmd = malloc(sizeof *g_cmd * MAX_CMDS);
    if (!g_fb || !g_cmd) return -1;
    screen_open();
    if (g_live) input_open();
    const char *one = getenv("VS_ONE_CORE");
    g_threads = !one && pthread_create(&g_worker, NULL, worker, NULL) == 0;
    return 0;
}

static void report(void) {
    vs_plat_log("speed: milliseconds per frame. setup + pixels = drawing; wait = waiting for the screen; slow = frames over 20 ms");
    for (int k = 0; k < SCENES; k++) {
        const scene_stats *t = &g_stats[k];
        if (!t->n) continue;
        const double n = t->n, all = t->tick + t->prep + t->draw + t->wait;
        int p95 = 0, seen = 0;
        while (p95 < 100 && (seen += t->hist[p95]) < n * 0.95) p95++;
        vs_plat_log("%-17s %6d frames  %5.1f fps  logic %5.2f  setup %5.2f  pixels %5.2f (95%% of drawing under %d)  wait %5.2f  slow %.1f%%  worst %.0f",
                    scene_name[k], t->n, 1000 * n / (all > 0 ? all : 1), t->tick / n, t->prep / n, t->draw / n, p95 + 1, t->wait / n, 100 * t->slow / n, t->worst);
    }
}
void vs_plat_shutdown(void) {
    if (g_threads) { pthread_mutex_lock(&g_mu); g_stop = 1; pthread_cond_signal(&g_go); pthread_mutex_unlock(&g_mu); pthread_join(g_worker, NULL); g_threads = 0; }
    report();
#ifdef __linux__
    FILE *f = fopen("/proc/self/status", "r");
    char line[128];
    while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "VmHWM", 5)) { line[strcspn(line, "\n")] = 0; vs_plat_log("memory peak: %s", line); }
    if (f) fclose(f);
#endif
    screen_close();
    free(g_fb); free(g_cmd); free(g_back); free(g_back_dim);
    g_back = g_back_dim = NULL;
}

/* ---- textures ---- */
/* Is a texture rectangle solid (1), empty (2) or mixed (0)? Scanned once, then remembered. */
static struct { const vs_texture *tex; int16_t x, y, w, h; int kind; } g_rect[1024];
static void rect_forget(void) { memset(g_rect, 0, sizeof g_rect); }
static int rect_kind(const vs_texture *t, int x, int y, int w, int h) {
    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > t->w || y + h > t->h) return 0;
    uint32_t k = ((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)w * 83492791u ^ (uint32_t)h * 2654435761u ^ (uint32_t)((uintptr_t)t >> 4)) * 2654435761u >> 22;
    if (g_rect[k].tex == t && g_rect[k].x == x && g_rect[k].y == y && g_rect[k].w == w && g_rect[k].h == h) return g_rect[k].kind;
    int opaque = 1, empty = 1;
    for (int j = 0; j < h && (opaque || empty); j++) for (int i = 0; i < w; i++) { uint32_t a = t->px[(size_t)(y + j) * t->w + x + i] >> 24; opaque &= a == 255; empty &= a == 0; }
    g_rect[k].tex = t; g_rect[k].x = (int16_t)x; g_rect[k].y = (int16_t)y; g_rect[k].w = (int16_t)w; g_rect[k].h = (int16_t)h;
    return g_rect[k].kind = opaque ? 1 : empty ? 2 : 0;
}
vs_texture *vs_plat_texture_create(uint32_t w, uint32_t h, const uint8_t *p) {
    vs_texture *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->px = malloc((size_t)w * h * 4);
    if (!t->px) { free(t); return NULL; }
    for (size_t i = 0; i < (size_t)w * h; i++, p += 4) t->px[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    t->w = (int)w; t->h = (int)h;
    return t;
}
void vs_plat_texture_destroy(vs_texture *t) { if (t) { render_all();   /* it may still be queued */ rect_forget(); if (g_back_key.tex == t) g_back_key.tex = NULL; free(t->px); free(t->tinted); free(t); } }

/* ---- pixels ---- */
static inline uint32_t mul_tint(uint32_t c, uint32_t tint) {
    uint32_t r = ((c >> 16 & 255) * ((tint >> 16 & 255) + 1)) >> 8, g = ((c >> 8 & 255) * ((tint >> 8 & 255) + 1)) >> 8, b = ((c & 255) * ((tint & 255) + 1)) >> 8;
    return (c & 0xff000000u) | r << 16 | g << 8 | b;
}
static inline uint32_t blend(uint32_t d, uint32_t s, uint32_t a) {
    a += a >> 7;   /* 0..256 */
    uint32_t rb = d & 0xff00ff, g = d & 0x00ff00;
    rb += (((s & 0xff00ff) - rb) * a) >> 8;
    g += (((s & 0x00ff00) - g) * a) >> 8;
    return (rb & 0xff00ff) | (g & 0x00ff00);
}
static inline uint32_t add_sat(uint32_t d, uint32_t s, uint32_t a) {
    a += a >> 7;
    uint32_t rb = (d & 0xff00ff) + (((s & 0xff00ff) * a >> 8) & 0xff00ff), g = (d & 0x00ff00) + (((s & 0x00ff00) * a >> 8) & 0x00ff00);
    uint32_t o = rb & 0x1000100; rb |= o - (o >> 8);
    o = g & 0x10000; g |= o - (o >> 8);
    return (rb & 0xff00ff) | (g & 0x00ff00);
}

void vs_plat_begin_frame(uint32_t rgb) {
    g_begin = now_ms();
    g_cmds = 0;
    memset(g_covered, 0, sizeof g_covered);
    g_run_x = -1;
    cmd *c = &g_cmd[g_cmds++];
    c->kind = CMD_CLEAR; c->y0 = 0; c->y1 = (int16_t)g_h; c->rgb = rgb;
}

#define ONE 65536
/* Limits [*lo,*hi) to the steps where 0 <= p + d*i < max (16.16). */
static void clip_axis(int64_t p, int64_t d, int64_t max, int *lo, int *hi) {
    if (d == 0) { if (p < 0 || p >= max) *hi = *lo; return; }
    int64_t a, b;
    if (d > 0) { a = p >= 0 ? 0 : (-p + d - 1) / d; b = p >= max ? 0 : (max - p + d - 1) / d; }
    else { a = p < max ? 0 : (p - max) / -d + 1; b = p < 0 ? 0 : p / -d + 1; }
    if (a > *lo) *lo = a > *hi ? *hi : (int)a;
    if (b < *hi) *hi = b < *lo ? *lo : (int)b;
}
static int sane(float v) { return v > -1e5f && v < 1e5f; }

/* Solid tiles side by side from the left edge to the right one hide everything drawn before them. */
static void follow_tiles(const vs_sprite *s) {
    const float fx = s->dx - 0.5f, fy = s->dy - 0.5f;
    /* where rounding could go either way, a tile may lose an edge pixel: don't count on it */
    if (fabsf(fx - floorf(fx + 0.5f)) < 0.02f || fabsf(fy - floorf(fy + 0.5f)) < 0.02f) { g_run_x = -1; return; }
    const int x0 = (int)ceilf(fx), y0 = (int)ceilf(fy), x1 = x0 + s->sw, y1 = y0 + s->sh;
    if (g_run_x < 0 || y0 != g_run_y0 || y1 != g_run_y1 || x0 > g_run_x) {
        if (x0 > 0) { g_run_x = -1; return; }
        g_run_y0 = y0; g_run_y1 = y1; g_run_x = x1;
    } else if (x1 > g_run_x) g_run_x = x1;
    if (g_run_x >= g_w) for (int y = y0 < 0 ? 0 : y0; y < y1 && y < g_h; y++) g_covered[y] = 1;
}
/* A picture over the whole screen is scaled once and kept. Between frames g_fb is free to draw it in. */
static int backdrop(const vs_sprite *s) {
    const vs_sprite *k = &g_back_key;
    if (rect_kind(s->tex, s->sx, s->sy, s->sw, s->sh) != 1) return 0;
    if (!g_back && !(g_back = malloc((size_t)g_w * g_h * 4))) return 0;
    if (k->tex != s->tex || k->sx != s->sx || k->sy != s->sy || k->sw != s->sw || k->sh != s->sh) {
        memset(g_fb, 0, (size_t)g_w * g_h * 4);
        draw_sprite(s, 0, g_h, 0);
        memcpy(g_back, g_fb, (size_t)g_w * g_h * 4);
        g_back_key = *s;
        g_back_dim_key = 0;
    }
    g_cmd[0].kind = CMD_BACKDROP; g_cmd[0].px = g_back;
    return 1;
}
static int backdrop_dim(const vs_sprite *s) {
    if (s->sx < 0 || s->sy < 0 || s->sx >= s->tex->w || s->sy >= s->tex->h || s->tex->px[(size_t)s->sy * s->tex->w + s->sx] != 0xffffffffu) return 0;
    const uint32_t key = (uint32_t)s->alpha << 24 | (s->tint & 0xffffff);   /* never 0: alpha is not */
    if (!g_back_dim && !(g_back_dim = malloc((size_t)g_w * g_h * 4))) return 0;
    if (g_back_dim_key != key) {
        memcpy(g_fb, g_back, (size_t)g_w * g_h * 4);
        draw_sprite(s, 0, g_h, 0);
        memcpy(g_back_dim, g_fb, (size_t)g_w * g_h * 4);
        g_back_dim_key = key;
    }
    g_cmd[0].px = g_back_dim;
    return 1;
}

/* Records a sprite; only the rows it can touch are kept for band culling. */
void vs_plat_draw(const vs_sprite *s) {
    if (!s->tex || !s->alpha || !sane(s->dx) || !sane(s->dy) || g_cmds >= MAX_CMDS) return;
    float dw = s->sw * s->scale_x, dh = s->sh * s->scale_y, cx = s->dx + dw * 0.5f, cy = s->dy + dh * 0.5f;
    if (!sane(dw) || !sane(dh)) return;
    float hy = s->angle_deg != 0 ? 0.5f * (fabsf(dw) + fabsf(dh)) : 0.5f * dh, hx = s->angle_deg != 0 ? hy : 0.5f * dw;
    if (cx + hx <= 0 || cy + hy <= 0 || cx - hx >= g_w || cy - hy >= g_h) return;
    float a = cy - hy - 1, b = cy + hy + 1;
    int kind = CMD_SPRITE;
    if (s->angle_deg == 0 && !s->flip && s->blend == VS_BLEND_ALPHA) {
        const uint32_t tint = s->tint & 0xffffff;
        const int plain = s->alpha == 255 && tint == 0xffffff, full = s->dx == 0 && s->dy == 0 && fabsf(dw - g_w) < 0.01f && fabsf(dh - g_h) < 0.01f;
        if (plain && s->scale_x == 1 && s->scale_y == 1) {   /* map tiles, mostly */
            int k = rect_kind(s->tex, s->sx, s->sy, s->sw, s->sh);
            if (k == 2) return;
            if (k == 1) { kind = CMD_COPY; follow_tiles(s); }
        } else if (plain && full && g_cmds == 1 && g_cmd[0].kind == CMD_CLEAR && !g_cmd[0].rgb && backdrop(s)) return;
        else if (full && s->sw == 1 && s->sh == 1 && g_cmds == 1 && g_cmd[0].kind == CMD_BACKDROP && g_cmd[0].px == g_back && backdrop_dim(s)) return;
    }
    cmd *c = &g_cmd[g_cmds++];
    c->kind = (int16_t)kind; c->s = *s;
    c->y0 = (int16_t)(a < 0 ? 0 : a); c->y1 = (int16_t)(b > g_h ? g_h : b + 1);
}

/* Four pixels at a time (NEON on the Miyoo, SSE on a PC), with the same sums as the one-pixel versions above. */
typedef uint32_t v4 __attribute__((vector_size(16)));
typedef uint32_t v4u __attribute__((vector_size(16), aligned(4), may_alias));
static inline v4 blend4(v4 d, v4 s, v4 a) {
    a += a >> 7;
    v4 rb = d & 0xff00ff, g = d & 0x00ff00;
    rb += (((s & 0xff00ff) - rb) * a) >> 8;
    g += (((s & 0x00ff00) - g) * a) >> 8;
    return (rb & 0xff00ff) | (g & 0x00ff00);
}
static inline v4 add_sat4(v4 d, v4 s, v4 a) {
    a += a >> 7;
    v4 rb = (d & 0xff00ff) + (((s & 0xff00ff) * a >> 8) & 0xff00ff), g = (d & 0x00ff00) + (((s & 0x00ff00) * a >> 8) & 0x00ff00);
    v4 o = rb & 0x1000100; rb |= o - (o >> 8);
    o = g & 0x10000; g |= o - (o >> 8);
    return (rb & 0xff00ff) | (g & 0x00ff00);
}
static inline v4 mul_tint4(v4 c, uint32_t tint) {
    v4 r = ((c >> 16 & 255) * ((tint >> 16 & 255) + 1)) >> 8, g = ((c >> 8 & 255) * ((tint >> 8 & 255) + 1)) >> 8, b = ((c & 255) * ((tint & 255) + 1)) >> 8;
    return (c & 0xff000000u) | r << 16 | g << 8 | b;
}
static void span(uint32_t *restrict d, const uint32_t *restrict s, int n, uint32_t tint, uint32_t alpha, int add) {
    const int tinted = tint != 0xffffff, plain = !tinted && alpha == 255 && !add;
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const uint32_t any = s[i] | s[i + 1] | s[i + 2] | s[i + 3], all = s[i] & s[i + 1] & s[i + 2] & s[i + 3];
        if (!(any >> 24)) continue;
        v4 c = *(const v4u *)(s + i);
        if (plain) { *(v4u *)(d + i) = all >> 24 == 255 ? c : blend4(*(v4u *)(d + i), c, c >> 24); continue; }
        if (tinted) c = mul_tint4(c, tint);
        v4 a = (c >> 24) * (alpha + 1) >> 8;
        *(v4u *)(d + i) = add ? add_sat4(*(v4u *)(d + i), c, a) : blend4(*(v4u *)(d + i), c, a);
    }
    for (; i < n; i++) {
        uint32_t c = s[i];
        if (!(c >> 24)) continue;
        if (tinted) c = mul_tint(c, tint);
        uint32_t a = (c >> 24) * (alpha + 1) >> 8;
        d[i] = add ? add_sat(d[i], c, a) : a == 255 ? c : blend(d[i], c, a);
    }
}
/* One colour over n pixels. */
static void span_solid(uint32_t *d, uint32_t c, int n, uint32_t tint, uint32_t alpha, int add) {
    if (!(c >> 24)) return;
    if (tint != 0xffffff) c = mul_tint(c, tint);
    const uint32_t a = (c >> 24) * (alpha + 1) >> 8;
    int i = 0;
    if (!add && a == 255) { for (; i < n; i++) d[i] = c; return; }
    const v4 cc = { c, c, c, c }, aa = { a, a, a, a };
    for (; i + 4 <= n; i += 4) *(v4u *)(d + i) = add ? add_sat4(*(v4u *)(d + i), cc, aa) : blend4(*(v4u *)(d + i), cc, aa);
    for (; i < n; i++) d[i] = add ? add_sat(d[i], c, a) : blend(d[i], c, a);
}

static void draw_sprite(const vs_sprite *s, int c0, int c1, int copy) {
    if (!s->tex || !s->alpha || !sane(s->dx) || !sane(s->dy) || !sane(s->angle_deg) || !(s->scale_x > 0.001f && s->scale_x < 1e4f) || !(s->scale_y > 0.001f && s->scale_y < 1e4f)) return;
    if (s->sx < 0 || s->sy < 0 || s->sw <= 0 || s->sh <= 0 || s->sx + s->sw > s->tex->w || s->sy + s->sh > s->tex->h) return;
    const float dw = s->sw * s->scale_x, dh = s->sh * s->scale_y, cx = s->dx + dw * 0.5f, cy = s->dy + dh * 0.5f;
    float co = 1, si = 0, hx = dw * 0.5f, hy = dh * 0.5f;
    const int rot = s->angle_deg != 0;
    if (rot) {
        float r = s->angle_deg * 0.017453293f;
        co = cosf(r); si = sinf(r);
        hx = 0.5f * (fabsf(co) * dw + fabsf(si) * dh); hy = 0.5f * (fabsf(si) * dw + fabsf(co) * dh);
    }
    if (cx + hx <= 0 || cy + hy <= 0 || cx - hx >= g_w || cy - hy >= g_h) return;
    int x0 = (int)ceilf(cx - hx - 0.5f), x1 = (int)ceilf(cx + hx - 0.5f), y0 = (int)ceilf(cy - hy - 0.5f), y1 = (int)ceilf(cy + hy - 0.5f);
    if (x0 < 0) x0 = 0;
    if (y0 < c0) y0 = c0;
    if (x1 > g_w) x1 = g_w;
    if (y1 > c1) y1 = c1;
    if (x0 >= x1 || y0 >= y1) return;
    const float ix = 1 / s->scale_x, iy = 1 / s->scale_y, px = x0 + 0.5f - cx;
    const int64_t umax = (int64_t)s->sw * ONE, vmax = (int64_t)s->sh * ONE;
    int32_t du = (int32_t)(co * ix * ONE), dv = (int32_t)(-si * iy * ONE);
    const int fx = s->flip & VS_FLIP_X, fy = s->flip & VS_FLIP_Y;
    if (fx) du = -du;
    if (fy) dv = -dv;
    const uint32_t tint = s->tint & 0xffffff, alpha = s->alpha;
    const int tw = s->tex->w;
    const uint32_t *base = s->tex->px + (size_t)s->sy * tw + s->sx;
    uint32_t row_px[2048];   /* the source row, picked at screen resolution */
    int row_v = -1, row_u = 0, row_n = 0;
    int lo = 0, hi = 0;
    for (int y = y0; y < y1; y++) {
        float py = y + 0.5f - cy;
        int64_t u0 = (int64_t)(((co * px + si * py) * ix + s->sw * 0.5f) * ONE), v0 = (int64_t)(((co * py - si * px) * iy + s->sh * 0.5f) * ONE);
        if (fx) u0 = umax - 1 - u0;
        if (fy) v0 = vmax - 1 - v0;
        if (rot || y == y0) {
            lo = 0; hi = x1 - x0;
            clip_axis(u0, du, umax, &lo, &hi);
        }
        int l = lo, h = hi;
        clip_axis(v0, dv, vmax, &l, &h);
        if (l >= h) continue;
        uint32_t *d = g_fb + (size_t)y * g_w + x0 + l, *end = d + (h - l);
        int32_t u = (int32_t)(u0 + (int64_t)du * l), v = (int32_t)(v0 + (int64_t)dv * l);
#define LOOP(FETCH, BODY) for (; d < end; d++, u += du, v += dv) { uint32_t c = FETCH; uint32_t a = c >> 24; if (!a) continue; BODY }
#define ROW row[u >> 16]
#define ANY base[(v >> 16) * tw + (u >> 16)]
#define KINDS(F) \
        if (s->blend == VS_BLEND_ADD) LOOP(F, if (tint != 0xffffff) c = mul_tint(c, tint); a = a * (alpha + 1) >> 8; *d = add_sat(*d, c, a);) \
        else if (alpha == 255 && tint == 0xffffff) LOOP(F, *d = a == 255 ? c : blend(*d, c, a);) \
        else LOOP(F, if (tint != 0xffffff) c = mul_tint(c, tint); a = a * (alpha + 1) >> 8; *d = a == 255 ? c : blend(*d, c, a);)
        if (copy) { memcpy(d, base + (size_t)(v >> 16) * tw + (u >> 16), (size_t)(h - l) * 4); continue; }
        const int n = h - l;
        if (dv == 0 && n >= 8 && n <= 2048) {
            const uint32_t *row = base + (size_t)(v >> 16) * tw, *from = row_px;
            const int add = s->blend == VS_BLEND_ADD;
            if (u >> 16 == (u + (int64_t)du * (n - 1)) >> 16) { span_solid(d, row[u >> 16], n, tint, alpha, add); continue; }
            if (du == ONE) from = row + (u >> 16);
            else if (row_v != v >> 16 || row_u != u || row_n != n) {
                int32_t q = u;
                for (int i = 0; i < n; i++, q += du) row_px[i] = row[q >> 16];
                row_v = v >> 16; row_u = u; row_n = n;
            }
            span(d, from, n, tint, alpha, add);
        }
        else if (dv == 0) { const uint32_t *row = base + (size_t)(v >> 16) * tw; KINDS(ROW) }
        else { KINDS(ANY) }
    }
}

void vs_plat_draw_tiled(vs_texture *t, float ox, float oy, uint32_t tint) {
    if (!t) return;
    tint &= 0xffffff;
    const uint32_t *px = t->px;
    if (tint != 0xffffff) {   /* the tint changes rarely: keep a tinted copy */
        if (!t->tinted || t->tint != tint) {
            if (!t->tinted) t->tinted = malloc((size_t)t->w * t->h * 4);
            if (t->tinted) for (int i = 0; i < t->w * t->h; i++) t->tinted[i] = mul_tint(t->px[i], tint);
            t->tint = tint;
        }
        if (t->tinted) px = t->tinted;
    }
    int sx = (int)floorf(fmodf(ox, (float)t->w)), sy = (int)floorf(fmodf(oy, (float)t->h));
    if (sx < 0) sx += t->w;
    if (sy < 0) sy += t->h;
    if (g_cmds >= MAX_CMDS) return;
    if (g_cmds == 1 && g_cmd[0].kind == CMD_CLEAR) g_cmds = 0;   /* fully covered */
    cmd *c = &g_cmd[g_cmds++];
    c->kind = CMD_TILED; c->y0 = 0; c->y1 = (int16_t)g_h; c->px = px; c->sx = sx; c->sy = sy; c->s.tex = t;
}
static void draw_tiled(const cmd *c, int c0, int c1) {
    const vs_texture *t = c->s.tex;
    for (int y = c0; y < c1; y++) {
        const uint32_t *row = c->px + (size_t)((c->sy + y) % t->h) * t->w;
        if (g_covered[y]) continue;
        uint32_t *d = g_fb + (size_t)y * g_w;
        for (int x = 0, u = c->sx; x < g_w; u = 0) { int n = t->w - u; if (n > g_w - x) n = g_w - x; memcpy(d + x, row + u, (size_t)n * 4); x += n; }
    }
}

void vs_plat_end_frame(void) {
    double r = now_ms();
    render_all();
    double e = now_ms();
    screen_flip();
    double c = now_ms();
    if (g_last_end && ++g_warm > 60) {   /* after the warm-up */
        scene_stats *t = &g_stats[g_scene];
        double tick = g_begin - g_last_end, total = c - g_last_end, drawn = e - g_begin;
        t->n++; t->tick += tick; t->prep += r - g_begin; t->draw += e - r; t->wait += c - e;
        t->slow += total > 20;
        if (total > t->worst) t->worst = total;
        t->hist[drawn < 100 ? (int)drawn : 100]++;
    }
    g_last_end = now_ms();
}

#ifdef __linux__
int vs_plat_poll(vs_pad *pad) {
    static const struct { uint16_t key; uint16_t btn; } map[] = {
        { KEY_UP, VS_BTN_UP }, { KEY_DOWN, VS_BTN_DOWN }, { KEY_LEFT, VS_BTN_LEFT }, { KEY_RIGHT, VS_BTN_RIGHT },
        { KEY_SPACE, VS_BTN_A }, { KEY_LEFTCTRL, VS_BTN_B }, { KEY_LEFTSHIFT, VS_BTN_X }, { KEY_LEFTALT, VS_BTN_Y },
        { KEY_ENTER, VS_BTN_START }, { KEY_RIGHTCTRL, VS_BTN_BACK } };
    static uint32_t held;
    uint32_t tapped = 0;   /* pressed and released since the last poll: still counts once */
    struct input_event ev;
    while (g_input >= 0 && read(g_input, &ev, sizeof ev) == (ssize_t)sizeof ev) {
        if (ev.type != EV_KEY || ev.value == 2) continue;
        if (ev.code == KEY_ESC && ev.value == 1) g_quit = 1;   /* MENU */
        for (size_t i = 0; i < sizeof map / sizeof *map; i++)
            if (map[i].key == ev.code) { if (ev.value) { held |= map[i].btn; tapped |= map[i].btn; } else held &= ~(uint32_t)map[i].btn; }
    }
    memset(pad, 0, sizeof *pad);
    pad->buttons = held | tapped;
    return !g_quit;
}
#else
int vs_plat_poll(vs_pad *pad) { memset(pad, 0, sizeof *pad); return !g_live; }
#endif
uint64_t vs_plat_time_ms(void) { return (uint64_t)now_ms(); }
void vs_plat_sleep_ms(uint32_t ms) { struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000 }; nanosleep(&t, NULL); }

void *vs_plat_read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    void *b = n > 0 ? malloc((size_t)n) : NULL;
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b && size) *size = (size_t)n;
    return b;
}
void vs_plat_free(void *p) { free(p); }

int vs_plat_screenshot(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t len = (uint32_t)(g_w * g_h * 4), hd[13] = { 54 + len, 0, 54, 40, (uint32_t)g_w, (uint32_t)-g_h, 1 | 32 << 16, 0, len, 0, 0, 0, 0 };
    fwrite("BM", 1, 2, f); fwrite(hd, 4, 13, f); fwrite(g_fb, 4, (size_t)(g_w * g_h), f);
    return fclose(f);
}
void vs_plat_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); }

/* ---- sound: a thread feeds /dev/dsp from a ring buffer ---- */
#ifdef __linux__
#define RING 8192
static int16_t g_ring[RING * 2];
static int g_head, g_count, g_dsp = -1, g_audio_stop;
static uint64_t g_played;
static pthread_t g_audio;
static pthread_mutex_t g_amu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_acv = PTHREAD_COND_INITIALIZER;
static void *audio_thread(void *arg) {
    (void)arg;
    static int16_t buf[512 * 2];
    for (;;) {
        pthread_mutex_lock(&g_amu);
        while (!g_count && !g_audio_stop) pthread_cond_wait(&g_acv, &g_amu);
        if (g_audio_stop) { pthread_mutex_unlock(&g_amu); return NULL; }
        int n = g_count < 512 ? g_count : 512;
        for (int i = 0; i < n; i++) { int k = (g_head + i) % RING; buf[2 * i] = g_ring[2 * k]; buf[2 * i + 1] = g_ring[2 * k + 1]; }
        g_head = (g_head + n) % RING; g_count -= n; g_played += (uint64_t)n;
        pthread_mutex_unlock(&g_amu);
        for (size_t off = 0, len = (size_t)n * 4; off < len;) {
            ssize_t w = write(g_dsp, (char *)buf + off, len - off);
            if (w > 0) off += (size_t)w;
            else if (w < 0 && (errno == EINTR || errno == EAGAIN)) vs_plat_sleep_ms(2);
            else { vs_plat_sleep_ms((uint32_t)(n * 1000 / 44100)); break; }   /* device lost: keep time */
        }
    }
}
int vs_plat_audio_open(int rate) {
    int fmt = AFMT_S16_LE, ch = 2, sp = rate;
    g_dsp = open("/dev/dsp", O_WRONLY);
    if (g_dsp < 0) { vs_plat_log("sound: cannot open /dev/dsp (errno %d)", errno); return -1; }
    if (ioctl(g_dsp, SNDCTL_DSP_SETFMT, &fmt) < 0 || ioctl(g_dsp, SNDCTL_DSP_CHANNELS, &ch) < 0 || ioctl(g_dsp, SNDCTL_DSP_SPEED, &sp) < 0)
        vs_plat_log("sound: format request refused (errno %d)", errno);
    vs_plat_log("sound: /dev/dsp format %d, %d channels, %d Hz", fmt, ch, sp);
    g_audio_stop = 0;
    if (pthread_create(&g_audio, NULL, audio_thread, NULL)) { close(g_dsp); g_dsp = -1; return -1; }
    return 0;
}
void vs_plat_audio_close(void) {
    if (g_dsp < 0) return;
    pthread_mutex_lock(&g_amu); g_audio_stop = 1; pthread_cond_signal(&g_acv); pthread_mutex_unlock(&g_amu);
    pthread_join(g_audio, NULL);
    close(g_dsp); g_dsp = -1;
}
int vs_plat_audio_queued(void) { pthread_mutex_lock(&g_amu); int n = g_count; pthread_mutex_unlock(&g_amu); return n; }
void vs_plat_audio_push(const int16_t *f, int c) {
    pthread_mutex_lock(&g_amu);
    for (int i = 0; i < c && g_count < RING; i++, g_count++) { int k = (g_head + g_count) % RING; g_ring[2 * k] = f[2 * i]; g_ring[2 * k + 1] = f[2 * i + 1]; }
    pthread_cond_signal(&g_acv);
    pthread_mutex_unlock(&g_amu);
}
uint64_t vs_plat_audio_played(void) { return g_played; }
#else
int vs_plat_audio_open(int rate) { (void)rate; return -1; }
void vs_plat_audio_close(void) {}
int vs_plat_audio_queued(void) { return 0; }
void vs_plat_audio_push(const int16_t *f, int c) { (void)f; (void)c; }
uint64_t vs_plat_audio_played(void) { return 0; }
#endif
int vs_plat_audio_toggle_swap(void) { return 0; }
