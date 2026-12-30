/* Saving a run in progress (Miyoo port). The run's part of vs_game is stored
 * as it is in memory; everything holding pointers into the pack is rebuilt by
 * starting the same character and stage first. A file from another build,
 * pack or a damaged one is refused. <save>.run, previous copy <save>.run.bak. */
#include "game/game.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/vs_version.h"

#define RUN_FORMAT 2
int vs_run_saved, vs_run_seconds;
extern int32_t vs_stage_next_token;   /* stage.c */

typedef struct {
    char magic[8], version[16];
    uint32_t format, game_size, body_size, crc;
    uint64_t manifest;
    int32_t character, stage, seconds, token, hyper, reserved;
} header;

typedef struct { size_t off, len; } region;
#define SPAN(from, to) { offsetof(vs_game, from), offsetof(vs_game, to) - offsetof(vs_game, from) }
#define FIELD(f) { offsetof(vs_game, f), sizeof(((vs_game *)0)->f) }
static const region REGIONS[] = {
    SPAN(rng, logical_w),
    SPAN(base_player_px_speed, stage),      /* speeds, player, enemies … level-up */
    FIELD(stage),                           /* its three tables are put back after loading */
    FIELD(tilemap.cur), FIELD(tilemap.origin_x), FIELD(tilemap.origin_y),
    SPAN(fx, auto_pick),                    /* effects, timers, kills, coins */
    SPAN(run_kills, screen),
    FIELD(seed), FIELD(audio_rng), FIELD(ui_rng), FIELD(treasure), FIELD(item_found),
};
#define REGION_COUNT (sizeof REGIONS / sizeof REGIONS[0])

static size_t body_size(void) { size_t n = 0; for (size_t i = 0; i < REGION_COUNT; i++) n += REGIONS[i].len; return n; }

static uint32_t crc32_run(const uint8_t *p, size_t n) {
    static uint32_t t[256];
    if (!t[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    uint32_t c = 0xffffffffu;
    while (n--) c = t[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}

static void run_path(const vs_game *g, char *out, size_t n, const char *ext) { snprintf(out, n, "%s.run%s", g->save_path, ext); }

void vs_run_delete(vs_game *g) {
    char p[300];
    vs_run_saved = 0;
    if (!g->save_path[0]) return;
    run_path(g, p, sizeof p, ""); remove(p);
    run_path(g, p, sizeof p, ".bak"); remove(p);
}

int vs_run_save(vs_game *g) {
    if (!g->save_path[0] || g->screen != VS_SCREEN_GAME || g->game_over || g->run_recorded) return -1;
    size_t body = body_size(), total = sizeof(header) + body;
    uint8_t *buf = (uint8_t *)calloc(1, total), *o = buf + sizeof(header);
    if (!buf) return -1;
    for (size_t i = 0; i < REGION_COUNT; i++) { memcpy(o, (const uint8_t *)g + REGIONS[i].off, REGIONS[i].len); o += REGIONS[i].len; }
    header h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, "VSRUN\r\n", 8);
    snprintf(h.version, sizeof h.version, "%s", VS_VERSION);
    h.format = RUN_FORMAT; h.game_size = (uint32_t)sizeof(vs_game); h.body_size = (uint32_t)body;
    h.manifest = g->pack->manifest; h.character = g->player.character_enum; h.stage = g->stage.stage_enum;
    h.seconds = g->survived_seconds; h.token = vs_stage_next_token; h.hyper = g->hyper;
    memcpy(buf, &h, sizeof h);
    h.crc = crc32_run(buf, total);   /* computed with crc = 0 */
    memcpy(buf, &h, sizeof h);
    char path[300], bak[300], tmp[300];
    run_path(g, path, sizeof path, ""); run_path(g, bak, sizeof bak, ".bak"); run_path(g, tmp, sizeof tmp, ".tmp");
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(buf, 1, total, f) == total;
    if (f && fclose(f) != 0) ok = 0;
    free(buf);
    if (ok) { remove(bak); rename(path, bak); ok = rename(tmp, path) == 0; }
    if (!ok) { remove(tmp); vs_plat_log("run: SAVE FAILED (%s)", path); return -1; }
    vs_run_saved = 1; vs_run_seconds = g->survived_seconds;
    return 0;
}

/* Reads and checks one file; the caller frees it. */
static uint8_t *read_run(const vs_game *g, const char *ext, header *h) {
    char path[300];
    size_t n = 0, body = body_size();
    run_path(g, path, sizeof path, ext);
    uint8_t *b = (uint8_t *)vs_plat_read_file(path, &n);
    if (!b) return NULL;
    if (n == sizeof *h + body) {
        memcpy(h, b, sizeof *h);
        uint32_t crc = h->crc;
        header z = *h;
        z.crc = 0;
        memcpy(b, &z, sizeof z);
        if (!memcmp(h->magic, "VSRUN\r\n", 8) && !strncmp(h->version, VS_VERSION, sizeof h->version - 1) && h->format == RUN_FORMAT && h->game_size == sizeof(vs_game) &&
            h->body_size == body && h->manifest == g->pack->manifest && crc32_run(b, n) == crc) return b;
    }
    vs_plat_log("run: %s is damaged or from another version, ignored", path);
    vs_plat_free(b);
    return NULL;
}
static uint8_t *read_any(const vs_game *g, header *h) { uint8_t *b = read_run(g, "", h); return b ? b : read_run(g, ".bak", h); }

void vs_run_check(vs_game *g) {
    header h;
    uint8_t *b = g->save_path[0] ? read_any(g, &h) : NULL;
    vs_run_saved = b != NULL;
    if (b) { vs_run_seconds = h.seconds; vs_plat_free(b); }
}

int vs_run_resume(vs_game *g) {
    header h;
    uint8_t *b = g->save_path[0] ? read_any(g, &h) : NULL;
    if (!b) { vs_run_saved = 0; return -1; }
    g->hyper = h.hyper;
    if (vs_game_start_run(g, h.character, h.stage) != 0) { vs_plat_free(b); return -1; }
    vs_table table = g->stage.table, events = g->stage.events_table, treasure = g->stage.treasure_table;
    const uint8_t *in = b + sizeof h;
    for (size_t i = 0; i < REGION_COUNT; i++) { memcpy((uint8_t *)g + REGIONS[i].off, in, REGIONS[i].len); in += REGIONS[i].len; }
    g->stage.table = table; g->stage.events_table = events; g->stage.treasure_table = treasure;
    vs_stage_next_token = h.token;
    g->selected_character = h.character; g->selected_stage = h.stage;
    vs_plat_free(b);
    g->paused = 1;            /* time to get ready */
    vs_options_open(g);
    return 0;
}
