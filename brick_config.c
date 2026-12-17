#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include "brick_config.h"

brick_config g_bricks[BRICK_MAX_ROMS];
int g_brick_count = 0;

/* ---------- мини-JSON: только то, что есть в .brick ---------- */

static const char *skip_ws(const char *p) { while (*p && isspace((unsigned char)*p)) p++; return p; }

static const char *skip_braced(const char *p)
{
    char open = *p, close = (open == '{') ? '}' : ']';
    int depth = 0;
    while (*p) {
        if (*p == '\"') { p++; while (*p && *p != '\"') { if (*p=='\\' && p[1]) p++; p++; } if (!*p) return NULL; }
        else if (*p == open) depth++;
        else if (*p == close) { if (--depth == 0) return p + 1; }
        p++;
    }
    return NULL;
}

static const char *skip_value(const char *p)
{
    p = skip_ws(p);
    if (*p == '{' || *p == '[') return skip_braced(p);
    if (*p == '\"') { p++; while (*p && *p != '\"') { if (*p=='\\' && p[1]) p++; p++; } return *p ? p+1 : NULL; }
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != '\n') p++;
    return p;
}

/* найти значение ключа внутри объекта на p; NULL если нет */
static const char *find_key(const char *p, const char *key)
{
    p = skip_ws(p);
    if (*p != '{') return NULL;
    p = skip_ws(p + 1);
    while (*p && *p != '}') {
        if (*p != '\"') return NULL;
        const char *k0 = p + 1, *k1 = strchr(k0, '\"');
        if (!k1) return NULL;
        size_t klen = (size_t)(k1 - k0);
        p = skip_ws(k1 + 1);
        if (*p != ':') return NULL;
        p = skip_ws(p + 1);
        if (klen == strlen(key) && !strncmp(k0, key, klen)) return p;
        p = skip_value(p);
        if (!p) return NULL;
        p = skip_ws(p);
        if (*p == ',') p = skip_ws(p + 1);
    }
    return NULL;
}

/* путь через точки: "peripherals.direct_input.btnMode.port" */
static const char *mj_get(const char *json, const char *path)
{
    const char *p = json;
    while (*path) {
        char key[64];
        const char *dot = strchr(path, '.');
        size_t klen = dot ? (size_t)(dot - path) : strlen(path);
        if (klen >= sizeof key) return NULL;
        memcpy(key, path, klen); key[klen] = 0;
        p = find_key(p, key);
        if (!p) return NULL;
        if (!dot) return p;
        if (*p != '{') return NULL;
        path = dot + 1;
    }
    return NULL;
}

static long  mj_int  (const char *v, long  def) { return v ? strtol (v, 0, 0) : def; }
static float mj_float(const char *v, float def) { return v ? (float)strtod(v, 0) : def; }

static void mj_str(const char *v, char *out, size_t n)
{
    out[0] = 0;
    if (!v) return;
    v = skip_ws(v);
    if (*v == '\"') {
        v++;
        const char *e = strchr(v, '\"');
        size_t len = e ? (size_t)(e - v) : strlen(v);
        if (len >= n) len = n - 1;
        memcpy(out, v, len); out[len] = 0;
    }
}

void brick_dir_of(const char *path, char *out, size_t n)
{
    const char *s1 = strrchr(path, '/'), *s2 = strrchr(path, '\\');
    const char *s = (s2 > s1) ? s2 : s1;
    if (!s) { snprintf(out, n, "."); return; }
    size_t len = (size_t)(s - path); if (len >= n) len = n - 1;
    memcpy(out, path, len); out[len] = 0;
}

/* относительный путь из конфига -> имя файла рядом с .brick */
static void resolve_rel(const char *cfgdir, const char *rel, char *out, size_t n)
{
    const char *s1 = strrchr(rel, '/'), *s2 = strrchr(rel, '\\');
    const char *s = (s2 > s1) ? s2 : s1;
    s = s ? s + 1 : rel;
    snprintf(out, n, "%s/%s", cfgdir, s);
}

int brick_load_one(const char *brick_path, brick_config *cfg)
{
    static const char *bnames[4] = { "btnMode", "btnEnter", "btnExit", "btnRev" };
    memset(cfg, 0, sizeof *cfg);

    FILE *f = fopen(brick_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *js = malloc((size_t)sz + 1);
    if (!js || fread(js, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(js); return -1; }
    js[sz] = 0; fclose(f);

    mj_str(mj_get(js, "core"), cfg->core, sizeof cfg->core);
    if (strcmp(cfg->core, "SPLB20")) { free(js); return -1; }   /* чужие конфиги пропускаем */

    cfg->clock          = (uint32_t)mj_int  (mj_get(js, "clock"), 360000);
    cfg->motion_blur    =           mj_float(mj_get(js, "display.motion_blur"), 0.6f);
    cfg->ghost_segments =           mj_float(mj_get(js, "display.ghost_segments"), 0.02f);
    cfg->shadow         =    (int)mj_int  (mj_get(js, "display.shadow"), 0);
    cfg->pa_pullup      = (uint8_t)mj_int(mj_get(js, "mask_options.port_pullup.PA"), 0);

    for (int i = 0; i < 4; i++) {
        char path[128];
        snprintf(path, sizeof path, "peripherals.direct_input.%s.mask", bnames[i]);
        cfg->btn_mask[i] = (uint8_t)mj_int(mj_get(js, path), 0);
    }

    char face[512], rom[512], dir[1024];
    mj_str(mj_get(js, "face_path"), face, sizeof face);
    mj_str(mj_get(js, "mask_options.rom_path"), rom, sizeof rom);
    brick_dir_of(brick_path, dir, sizeof dir);
    resolve_rel(dir, face, cfg->face_path, sizeof cfg->face_path);
    resolve_rel(dir, rom,  cfg->rom_path,  sizeof cfg->rom_path);

    /* имя для меню = имя .brick без расширения */
    const char *s1 = strrchr(brick_path, '/'), *s2 = strrchr(brick_path, '\\');
    const char *base = (s2 > s1) ? s2 + 1 : (s1 ? s1 + 1 : brick_path);
    snprintf(cfg->name, sizeof cfg->name, "%s", base);
    char *dot = strrchr(cfg->name, '.'); if (dot) *dot = 0;

    free(js);
    return 0;
}

int brick_scan(const char *romdir)
{
    g_brick_count = 0;
    DIR *d = opendir(romdir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && g_brick_count < BRICK_MAX_ROMS) {
        size_t len = strlen(e->d_name);
        if (len < 7 || strcasecmp(e->d_name + len - 6, ".brick")) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", romdir, e->d_name);
        if (brick_load_one(path, &g_bricks[g_brick_count]) == 0)
            g_brick_count++;
    }
    closedir(d);
    return g_brick_count;
}
