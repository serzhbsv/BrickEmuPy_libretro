#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include "face_render.h"

#define MAX_SEGS 512

typedef struct {
    int addr, bit;
    int x, y, w, h;
    unsigned char *pix;      /* straight RGBA спрайт */
    float op;                /* текущая прозрачность (motion blur) */
    NSVGshape *shp[32];
    int nshapes;
} seg_t;

static seg_t segs[MAX_SEGS];
static int   nsegs = 0;
static uint32_t *bg32 = NULL;   /* фон в XRGB8888 */
static int   fw = 0, fh = 0;
static float s_blur = 0.6f, s_ghost = 0.02f;
static int   s_shadow = 0;
static NSVGrasterizer *rast = NULL;
/* Зона ЖК-экрана. Если зелёный налезает на рамку — сузь,
   если по краям остаётся чёрная кайма — расширь. */
#define LCD_X0 176
#define LCD_Y0 284
#define LCD_X1 522
#define LCD_Y1 602

/* ---------- base64 ---------- */

static int b64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static unsigned char *b64_decode(const char *s, int *outlen)
{
    int cap = 1 + (int)strlen(s) * 3 / 4;
    unsigned char *out = (unsigned char *)malloc(cap ? (size_t)cap : 1);
    int n = 0, val = 0, bits = 0;
    for (; *s; s++) {
        if (*s == '=') break;
        int v = b64v((unsigned char)*s);
        if (v < 0) continue;
        val = (val << 6) | v; bits += 6;
        if (bits >= 8) { bits -= 8; out[n++] = (unsigned char)((val >> bits) & 0xFF); }
    }
    *outlen = n;
    return out;
}

static float tag_f(const char *tag, const char *name)
{
    char pat[24]; snprintf(pat, sizeof pat, "%s=\"", name);
    const char *p = strstr(tag, pat);
    return p ? (float)strtod(p + strlen(pat), 0) : -1e9f;
}

/* ---------- блит RGBA-картинки (отражатель) ---------- */

static void blit_rgba(unsigned char *dst, int dw, int dh,
                      const unsigned char *src, int sw, int sh,
                      int dx, int dy, int rw, int rh)
{
    for (int y = 0; y < rh; y++) {
        int py = dy + y; if (py < 0 || py >= dh) continue;
        int sy = sh ? y * sh / rh : 0;
        const unsigned char *srow = src + (size_t)sy * sw * 4;
        unsigned char *drow = dst + ((size_t)py * dw + (dx < 0 ? 0 : dx)) * 4;
        int x0 = dx < 0 ? -dx : 0;
        for (int x = x0; x < rw; x++) {
            int px = dx + x; if (px >= dw) break;
            int sx = sw ? x * sw / rw : 0;
            const unsigned char *s = srow + sx * 4;
            float a = s[3] / 255.0f;
            unsigned char *d = drow + px * 4;
            d[0] = (unsigned char)(s[0]*a + d[0]*(1-a));
            d[1] = (unsigned char)(s[1]*a + d[1]*(1-a));
            d[2] = (unsigned char)(s[2]*a + d[2]*(1-a));
            d[3] = (unsigned char)(s[3]   + d[3]*(1-a));
        }
    }
}

/* ---------- pre-proc: <g id="N_B"> -> id на дочерние шейпы ---------- */

static const char *find_attr(const char *p, size_t len, const char *attr)
{
    const char *end = p + len;
    size_t alen = strlen(attr);
    for (const char *q = p; q + alen <= end; q++)
        if (!strncasecmp(q, attr, alen) &&
            (q == p || (!isalnum((unsigned char)q[-1]) && q[-1] != '-' && q[-1] != ':')))
            return q;
    return NULL;
}

static int tag_is_shape(const char *p, const char **name_end)
{
    static const char *names[] = { "path","rect","circle","ellipse","polygon","polyline","line" };
    if (*p != '<') return 0;
    p++;
    for (int i = 0; i < 7; i++) {
        size_t l = strlen(names[i]);
        if (!strncasecmp(p, names[i], l)) {
            char c = p[l];
            if (c==' '||c=='>'||c=='\t'||c=='\n'||c=='\r'||c=='/') { *name_end = p + l; return 1; }
        }
    }
    return 0;
}

/* Каждому прямому ребенку-шейпу группы с id="N_B" добавляем id="N_B".
   Собственный id ребенка переименовываем в lid=, чтобы не спорил. */
static char *svg_tag_groups(const char *src)
{
    size_t cap = strlen(src) + 65536;
    char *out = (char *)malloc(cap);
    char *o = out;
    const char *p = src;

    while (*p) {
        if (p[0]=='<' && p[1]=='g' && (p[2]==' '||p[2]=='>')) {
            const char *gt = strchr(p, '>');
            if (!gt) break;
            size_t tl = (size_t)(gt - p) + 1;
            char gid[64]; gid[0] = 0;
            const char *idpos = find_attr(p, tl, "id=");
            if (idpos) {
                const char *q = idpos + 3;
                if (*q == '\"') { q++; const char *e = strchr(q, '\"');
                    size_t l = (e && e < gt) ? (size_t)(e - q) : 0;
                    if (l < sizeof gid) { memcpy(gid, q, l); gid[l] = 0; } }
            }
            int a, b;
            int isseg = gid[0] && sscanf(gid, "%d_%d", &a, &b) == 2 &&
                       a >= 0 && a < 64 && b >= 0 && b < 8;
            memcpy(o, p, tl); o += tl; p = gt + 1;

            if (isseg) {
                int depth = 0;
                while (*p) {
                    if (p[0]=='<' && !strncmp(p, "</g", 3)) {
                        if (depth == 0) break;
                        depth--; memcpy(o, p, 4); o += 4; p += 4; continue;
                    }
                    if (p[0]=='<' && p[1]=='g' && (p[2]==' '||p[2]=='>')) {
                        depth++;
                        const char *gt2 = strchr(p, '>'); if (!gt2) break;
                        size_t tl2 = (size_t)(gt2 - p) + 1;
                        memcpy(o, p, tl2); o += tl2; p = gt2 + 1; continue;
                    }
                    const char *ne;
                    if (tag_is_shape(p, &ne) && depth == 0) {
                        const char *gt2 = strchr(p, '>'); if (!gt2) break;
                        size_t tl2 = (size_t)(gt2 - p) + 1;
                        size_t nameoff = (size_t)(ne - p);
                        memcpy(o, p, nameoff); o += nameoff;          /* "<path" */
                        memcpy(o, " id=\"", 5); o += 5;
                        size_t gl = strlen(gid); memcpy(o, gid, gl); o += gl;
                        *o++ = '\"';
                        const char *own = find_attr(p, tl2, "id=");
                        if (own) {
                            size_t pre = (size_t)(own - p);
                            memcpy(o, p + nameoff, pre - nameoff); o += pre - nameoff;
                            memcpy(o, "lid=", 4); o += 4;             /* id= -> lid= */
                            memcpy(o, p + pre + 3, tl2 - pre - 3); o += tl2 - pre - 3;
                        } else {
                            memcpy(o, p + nameoff, tl2 - nameoff); o += tl2 - nameoff;
                        }
                        p = gt2 + 1;
                        continue;
                    }
                    *o++ = *p++;
                }
            }
            continue;
        }
        *o++ = *p++;
    }
    *o = 0;
    return out;
}

/* ---------- id N_B ---------- */

static int is_seg_id(const char *id, int *a, int *b)
{
    int va, vb; char c;
    if (sscanf(id, "%d_%d%c", &va, &vb, &c) != 2) return 0;
    if (va < 0 || va > 63 || vb < 0 || vb > 7) return 0;
    *a = va; *b = vb;
    return 1;
}

/* ---------- растрирование подмножества шейпов ---------- */

static void raster_subset(NSVGimage *img, NSVGshape **arr, int n,
                          unsigned char *out, int w, int h, float tx, float ty)
{
    if (!n) return;
    NSVGimage tmp = *img;
    NSVGshape *saved[MAX_SEGS];
    for (int i = 0; i < n; i++) saved[i] = arr[i]->next;
    for (int i = 0; i < n - 1; i++) arr[i]->next = arr[i + 1];
    arr[n-1]->next = NULL;
    tmp.shapes = arr[0];
    nsvgRasterize(rast, &tmp, tx, ty, 1.0f, out, w, h, w * 4);
    for (int i = 0; i < n; i++) arr[i]->next = saved[i];
}

/* ---------- загрузка ---------- */

int face_load(const char *svg_path, float blur, float ghost, int shadow)
{
    s_blur = blur; s_ghost = ghost; s_shadow = shadow;
    nsegs = 0;

    if (!rast) rast = nsvgCreateRasterizer();
    if (!rast) return -1;

    FILE *f = fopen(svg_path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *text = (char *)malloc((size_t)sz + 1);
    if (!text || fread(text, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(text); return -1; }
    text[sz] = 0; fclose(f);

    /* 1. отражатель: <image ... base64,JPEG> — ищем в исходном тексте */
    const char *it = strstr(text, "<image");
    unsigned char *refl = NULL;
    int rx = 0, ry = 0, rw = 0, rh = 0, reflw = 0, reflh = 0;
    if (it) {
        const char *b64 = strstr(it, "base64,");
        if (b64) {
            int jlen = 0;
            unsigned char *jpeg = b64_decode(b64 + 7, &jlen);
            int ic;
            refl = stbi_load_from_memory(jpeg, jlen, &reflw, &reflh, &ic, 4);
            free(jpeg);
            if (refl) {
                rx = (int)tag_f(it, "x");   ry = (int)tag_f(it, "y");
                rw = (int)tag_f(it, "width"); rh = (int)tag_f(it, "height");
                if (rw <= 0 || rh <= 0) { stbi_image_free(refl); refl = NULL; }
            }
        }
    }

    /* 2. pre-proc групп и разбор SVG */
    char *tagged = svg_tag_groups(text);
    free(text);

    NSVGimage *img = nsvgParse(tagged, "px", 96.0f);
    if (!img) { free(tagged); return -1; }
    fw = (int)img->width; fh = (int)img->height;

    if (fw <= 0 || fh <= 0) { nsvgDelete(img); free(tagged); return -1; }

    unsigned char *bg = (unsigned char *)malloc(4 * (size_t)fw * fh);
    bg32 = (uint32_t *)malloc(4 * (size_t)fw * fh);

    /* 3. фон: сначала отражатель, потом все нестегментные шейпы */
    memset(bg, 0, 4 * (size_t)fw * fh);
    for (size_t i = 0; i < (size_t)fw * fh; i++) bg[i*4+3] = 255;
    if (refl) { blit_rgba(bg, fw, fh, refl, reflw, reflh, rx, ry, rw, rh); stbi_image_free(refl); }

    int total = 0;
    for (NSVGshape *s = img->shapes; s; s = s->next) total++;
    NSVGshape **bgarr = (NSVGshape **)malloc(sizeof(void*) * (total ? (size_t)total : 1));
    int nb = 0;

    for (NSVGshape *s = img->shapes; s; s = s->next) {
        int a, b;
        if (is_seg_id(s->id, &a, &b)) {
            seg_t *t = NULL;
            for (int i = 0; i < nsegs; i++)
                if (segs[i].addr == a && segs[i].bit == b) { t = &segs[i]; break; }
            if (!t && nsegs < MAX_SEGS) {
                t = &segs[nsegs++];
                memset(t, 0, sizeof *t);
                t->addr = a; t->bit = b; t->op = s_ghost;
            }
            if (t && t->nshapes < 32) t->shp[t->nshapes++] = s;
        } else
            bgarr[nb++] = s;
    }
    raster_subset(img, bgarr, nb, bg, fw, fh, 0.0f, 0.0f);
    free(bgarr);

    /* фон в XRGB8888 один раз */
    for (size_t i = 0; i < (size_t)fw * fh; i++) {
        const unsigned char *b = bg + i * 4;
        bg32[i] = 0xFF000000u | ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2];

    }
    free(bg);
    /* 3b. Подложка ЖК-экрана: иначе чёрные сегменты на чёрном не видны */
    {
        const uint32_t LCD_BG = 0xFFB7DE9Cu;   /* светло-зелёный, как у настоящего LCD */
        for (int y = LCD_Y0; y < LCD_Y1; y++)
            for (int x = LCD_X0; x < LCD_X1; x++)
                bg32[(size_t)y * fw + x] = LCD_BG;
    }

    /* 4. спрайты сегментов */
    for (int i = 0; i < nsegs; i++) {
        seg_t *t = &segs[i];
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (int k = 0; k < t->nshapes; k++) {
            NSVGshape *sp = t->shp[k];
            if (sp->bounds[0] < x0) x0 = sp->bounds[0];
            if (sp->bounds[1] < y0) y0 = sp->bounds[1];
            if (sp->bounds[2] > x1) x1 = sp->bounds[2];
            if (sp->bounds[3] > y1) y1 = sp->bounds[3];
        }
        t->x = (int)floorf(x0); t->y = (int)floorf(y0);
        t->w = (int)ceilf(x1) - t->x + 1;
        t->h = (int)ceilf(y1) - t->y + 1;
        if (t->x < 0) { t->w += t->x; t->x = 0; }
        if (t->y < 0) { t->h += t->y; t->y = 0; }
        if (t->x + t->w > fw) t->w = fw - t->x;
        if (t->y + t->h > fh) t->h = fh - t->y;
        if (t->w <= 0 || t->h <= 0) { t->nshapes = 0; continue; }
        t->pix = (unsigned char *)calloc(4 * (size_t)t->w * t->h, 1);
        raster_subset(img, t->shp, t->nshapes, t->pix, t->w, t->h,
                      (float)-t->x, (float)-t->y);
    }

    /* ---- DEBUG: дамп в face_debug.log рядом с SVG ---- */

        char dbg[1024]; dbg[0] = 0;
        const char *s1 = strrchr(svg_path, '/'), *s2 = strrchr(svg_path, '\\');
        const char *sep = (s2 > s1) ? s2 : s1;
        if (sep) {
            size_t dl = (size_t)(sep - svg_path) + 1;
            memcpy(dbg, svg_path, dl); dbg[dl] = 0;
        }
        strcat(dbg, "face_debug.log");
        FILE *lg = fopen(dbg, "w");
        if (lg) {
            fprintf(lg, "svg: %s\n", svg_path);
            fprintf(lg, "size %dx%d, shapes total %d, segments %d\n\n",
                    fw, fh, total, nsegs);
            fprintf(lg, "--- группы <g id=...> ---\n");
            for (const char *q = tagged; (q = strstr(q, "<g ")) != NULL; q++) {
                const char *gt = strchr(q, '>');
                if (!gt) break;
                char gid[64] = "";
                const char *ip = strstr(q, "id=\"");
                if (ip && ip < gt) {
                    ip += 4;
                    size_t l = strcspn(ip, "\"");
                    if (l < sizeof gid) { memcpy(gid, ip, l); gid[l] = 0; }
                }
                fprintf(lg, "  g id='%s'\n", gid);
            }
            fprintf(lg, "--- все шейпы ---\n");
            int k = 0;
            for (NSVGshape *s = img->shapes; s; s = s->next, k++)
                fprintf(lg, "  [%3d] id='%s' bounds=(%.1f %.1f %.1f %.1f)\n",
                        k, s->id,
                        s->bounds[0], s->bounds[1], s->bounds[2], s->bounds[3]);
						        /* --- счётчик непрозрачных пикселей в спрайтах --- */
        int nempty = 0;
        for (int i = 0; i < nsegs; i++) {
            seg_t *t = &segs[i];
            int nz = 0;
            if (t->pix) {
                size_t nbytes = 4 * (size_t)t->w * t->h;
                for (size_t p = 3; p < nbytes; p += 4)
                    if (t->pix[p] > 0) nz++;
            }
            if (i < 24)
                fprintf(lg, "  seg %2d_%d: %dx%d opaque=%d\n",
                        t->addr, t->bit, t->w, t->h, nz);
            if (nz == 0) nempty++;
        }
        fprintf(lg, "empty sprites: %d of %d\n\n", nempty, nsegs);

        /* --- заливка первых сегментных шейпов --- */
        for (NSVGshape *s = img->shapes; s; s = s->next) {
            int a, b;
            if (is_seg_id(s->id, &a, &b)) {
                fprintf(lg, "  '%s': fill.type=%d color=%06x stroke.type=%d\n",
                        s->id, s->fill.type,
                        s->fill.color & 0xFFFFFF, s->stroke.type);
                int cnt = 0;
                for (NSVGshape *q = s->next; q && cnt < 5; q = q->next) {
                    if (is_seg_id(q->id, &a, &b)) {
                        fprintf(lg, "  '%s': fill.type=%d color=%06x\n",
                                q->id, q->fill.type, q->fill.color & 0xFFFFFF);
                        cnt++;
                    }
                }
                break;
            }
        }

            fclose(lg);
        }
    


    nsvgDelete(img);
    free(tagged);
    return nsegs > 0 ? 0 : -1;
}

int face_ready(void)  { return bg32 != NULL && nsegs > 0; }
int face_width(void)  { return fw; }
int face_height(void) { return fh; }

/* ---------- кадр ---------- */

static void blit_seg(uint32_t *dst, seg_t *s, float op, int is_shadow)
{
    if (!s->pix || op <= 0.002f) return;
    int dx = s->x + (is_shadow ? s_shadow : 0);
    int dy = s->y + (is_shadow ? s_shadow : 0);
    if (dx >= fw || dy >= fh) return;

    for (int y = 0; y < s->h; y++) {
        int py = dy + y;
        if (py < 0 || py >= fh) continue;
        const unsigned char *src = s->pix + (size_t)y * s->w * 4;
        uint32_t *drow = dst + (size_t)py * fw;
        for (int x = 0; x < s->w; x++) {
            int px = dx + x;
            if (px < 0 || px >= fw) { src += 4; continue; }
            int a = (int)(src[3] * op);
            if (a > 0) {
                uint32_t d = drow[px];
                int ia = 255 - a;
                int r = (a * src[0] + ia * ((d >> 16) & 0xFF)) / 255;
                int g = (a * src[1] + ia * ((d >> 8)  & 0xFF)) / 255;
                int b = (a * src[2] + ia * ( d        & 0xFF)) / 255;
                drow[px] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            }
            src += 4;
        }
    }
}

void face_frame(const uint8_t *lcdram, uint32_t *dst)
{
    if (!bg32 || !dst) return;
    memcpy(dst, bg32, 4 * (size_t)fw * fh);

    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < nsegs; i++) {
            seg_t *s = &segs[i];
            if (pass == 0) {
                if (s_shadow) blit_seg(dst, s, s->op, 1);
                continue;
            }
            int on = (lcdram[s->addr] >> s->bit) & 1;
            float target = on ? 1.0f : s_ghost;
            s->op += (1.0f - s_blur) * (target - s->op);
            blit_seg(dst, s, s->op, 0);
        }
}

void face_free(void)
{
    for (int i = 0; i < nsegs; i++) free(segs[i].pix);
    nsegs = 0;
    free(bg32); bg32 = NULL;
    fw = fh = 0;
}
