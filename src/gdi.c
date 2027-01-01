/*
 * gdi.c - GDI32 on a 256-colour display.
 *
 * The screen is what a Windows 95 machine in 8-bit mode had: one surface of
 * palette indices and a 256-entry hardware palette. Window DCs draw straight
 * into it through clip regions, AnimatePalette changes the palette and nothing
 * else, and main.c turns indices into colours when it shows a frame.
 */
#include "win.h"
#include <math.h>
#include <ft2build.h>
#include FT_FREETYPE_H

/* ------------------------------------------------------------ regions */
void rg_clear(Rgn *g) { g->n = 0; }
void rg_free(Rgn *g) { free(g->r); g->r = NULL; g->n = g->cap = 0; }
static void rg_push(Rgn *g, R r) {
    if (r_empty(r)) return;
    if (g->n == g->cap) g->r = realloc(g->r, (size_t)(g->cap = g->cap ? g->cap * 2 : 8) * sizeof(R));
    g->r[g->n++] = r;
}
void rg_set(Rgn *g, R r) { g->n = 0; rg_push(g, r); }
void rg_copy(Rgn *d, const Rgn *s) { d->n = 0; for (int i = 0; i < s->n; i++) rg_push(d, s->r[i]); }
void rg_sub(Rgn *g, R c) {
    if (r_empty(c)) return;
    Rgn o = {0};
    for (int i = 0; i < g->n; i++) {
        R a = g->r[i], x = r_and(a, c);
        if (r_empty(x)) { rg_push(&o, a); continue; }
        rg_push(&o, (R){ a.l, a.t, a.r, x.t });
        rg_push(&o, (R){ a.l, x.b, a.r, a.b });
        rg_push(&o, (R){ a.l, x.t, x.l, x.b });
        rg_push(&o, (R){ x.r, x.t, a.r, x.b });
    }
    free(g->r); *g = o;
}
void rg_and(Rgn *g, R c) {
    int n = 0;
    for (int i = 0; i < g->n; i++) { R x = r_and(g->r[i], c); if (!r_empty(x)) g->r[n++] = x; }
    g->n = n;
}
void rg_add(Rgn *g, R r) {
    if (r_empty(r)) return;
    rg_sub(g, r); rg_push(g, r);
    if (g->n > 200) rg_set(g, rg_box(g));            /* an update region this ragged is cheaper whole */
}
void rg_off(Rgn *g, int x, int y) { for (int i = 0; i < g->n; i++) g->r[i] = r_off(g->r[i], x, y); }
void rg_andrg(Rgn *g, const Rgn *o) {
    Rgn n = {0};
    for (int i = 0; i < g->n; i++) for (int k = 0; k < o->n; k++) rg_push(&n, r_and(g->r[i], o->r[k]));
    free(g->r); *g = n;
}
void rg_addrg(Rgn *g, const Rgn *o) { for (int i = 0; i < o->n; i++) { rg_sub(g, o->r[i]); rg_push(g, o->r[i]); } }
void rg_subrg(Rgn *g, const Rgn *o) { for (int i = 0; i < o->n; i++) rg_sub(g, o->r[i]); }
R rg_box(const Rgn *g) {
    R b = {0,0,0,0};
    for (int i = 0; i < g->n; i++) b = i ? (R){ MIN(b.l,g->r[i].l), MIN(b.t,g->r[i].t), MAX(b.r,g->r[i].r), MAX(b.b,g->r[i].b) } : g->r[i];
    return b;
}

/* ------------------------------------------------------------ objects */
enum { O_PEN = 1, O_BRUSH, O_DC, O_BITMAP, O_FONT, O_PAL, O_RGN };
typedef struct {
    int w, h, bpp, stride;                           /* stride negative: bottom-up */
    uint8_t *top;                                    /* row 0 */
    uint8_t *own;                                    /* host memory to free */
    uint32_t va;                                     /* a DIB section's bits */
    int isdib, secsize;
    uint32_t ctab[256];                              /* 0x00RRGGBB */
} Surf;
typedef struct { int adv, left, top, w, h; uint8_t *bits; } Glyph;
typedef struct { int type, stock; union {
    struct { int style, width; uint32_t color; } pen;
    struct { int style; uint32_t color; int hatch; uint8_t pat[64]; int mono; uint32_t pcol[64]; } br;   /* style 0 solid, 1 null, 2 hatch, 3 pattern */
    Surf bm;
    struct { uint8_t lf[60]; int ready, asc, desc, height, avg, maxw, intlead, italic, under; Glyph *g; } font;
    struct { int n; uint32_t e[256]; uint8_t fl[256], map[256]; } pal;
    Rgn rg;
    struct DC *dc;
}; } Obj;
typedef struct DC {
    Surf *s; int ox, oy;
    uint32_t hwnd, hpen, hbr, hfont, hbm, hpal;
    uint32_t text, bk; int bkmode, align, rop2, smode, mm, polyfill;
    int wox, woy, wex, wey, vox, voy, vex, vey, cx, cy, box, boy, extra, arc;
    Rgn vis, user, clip; int has_user;
    struct DC *saved; int nsaved;
} DC;

static Obj **g_o; static int g_no;
#define HBASE 0x00020000u
static uint32_t o_new(int type) {
    static int hint = 1;
    for (int k = 0; k < g_no; k++) { int i = (hint + k) % g_no; if (i && !g_o[i]) { hint = i + 1; g_o[i] = calloc(1, sizeof(Obj)); g_o[i]->type = type; return HBASE + 4u * (uint32_t)i; } }
    int o = g_no; g_no = g_no ? g_no * 2 : 256;
    g_o = realloc(g_o, (size_t)g_no * sizeof *g_o); memset(g_o + o, 0, (size_t)(g_no - o) * sizeof *g_o);
    hint = o ? o : 1;
    return o_new(type);
}
static Obj *o_get(uint32_t h, int type) {
    if (h < HBASE || (h & 3)) return NULL;
    uint32_t i = (h - HBASE) / 4;
    return i < (uint32_t)g_no && g_o[i] && (!type || g_o[i]->type == type) ? g_o[i] : NULL;
}
static DC *dc_get(uint32_t h) { Obj *o = o_get(h, O_DC); return o ? o->dc : NULL; }

int g_sw, g_sh, g_fb_dirty; uint8_t *g_fb;
uint32_t g_syspal[256]; static uint32_t g_sysbase[256];
static Surf g_screen;
static int g_nostatic, g_palgen;
static uint32_t g_stock[20], g_monobm;

static const uint32_t STAT[20] = { 0x000000,0x800000,0x008000,0x808000,0x000080,0x800080,0x008080,0xC0C0C0,0xC0DCC0,0xA6CAF0,
    0xFFFBF0,0xA0A0A4,0x808080,0xFF0000,0x00FF00,0xFFFF00,0x0000FF,0xFF00FF,0x00FFFF,0xFFFFFF };
#define SWAP(c) ((((c)&0xff)<<16)|((c)&0xff00)|(((c)>>16)&0xff))

/* ------------------------------------------------------------ colours */
static int dist(uint32_t a, uint32_t b) {
    int r = (int)((a>>16)&255) - (int)((b>>16)&255), g = (int)((a>>8)&255) - (int)((b>>8)&255), bl = (int)(a&255) - (int)(b&255);
    return r*r*3 + g*g*4 + bl*bl*2;
}
static uint8_t near_in(const uint32_t *t, uint32_t c) {
    int best = 0, bd = 1 << 30;
    for (int i = 0; i < 256; i++) { int d = dist(t[i], c); if (d < bd) { bd = d; best = i; if (!d) break; } }
    return (uint8_t)best;
}
static uint8_t near_sys(uint32_t rgb) {
    static uint32_t key[4096]; static uint8_t val[4096]; static int gen = -1;
    if (gen != g_palgen) { memset(key, 0xff, sizeof key); gen = g_palgen; }
    uint32_t h = (rgb ^ (rgb >> 9) ^ (rgb >> 17)) & 4095;
    if (key[h] != rgb) { key[h] = rgb; val[h] = near_in(g_sysbase, rgb); }
    return val[h];
}
/* an RGB in a surface's own pixels */
static uint32_t to_px(const Surf *s, uint32_t rgb) {
    switch (s->bpp) {
    case 1:  return s->isdib ? (uint32_t)(dist(s->ctab[1], rgb) < dist(s->ctab[0], rgb)) : (((rgb>>16)&255)+((rgb>>8)&255)+(rgb&255)) > 382;
    case 4:  { int b = 0; for (int i = 1; i < 16; i++) if (dist(s->ctab[i], rgb) < dist(s->ctab[b], rgb)) b = i; return (uint32_t)b; }
    case 8:  if (!s->isdib) return near_sys(rgb);
             { static const Surf *ls; static uint32_t lc, lr; static uint32_t l0; if (ls == s && lc == rgb && l0 == s->ctab[lr]) return lr;
               ls = s; lc = rgb; lr = near_in(s->ctab, rgb); l0 = s->ctab[lr]; return lr; }
    case 16: return ((rgb>>9)&0x7c00) | ((rgb>>6)&0x3e0) | ((rgb>>3)&0x1f);
    default: return rgb;
    }
}
static uint32_t to_rgb(const Surf *s, uint32_t p) {
    switch (s->bpp) {
    case 1:  return s->isdib ? s->ctab[p&1] : p ? 0xFFFFFF : 0;
    case 4:  return s->ctab[p&15];
    case 8:  return s->isdib ? s->ctab[p&255] : g_sysbase[p&255];
    case 16: { uint32_t r=(p>>10)&31,g=(p>>5)&31,b=p&31; return (r<<19|(r>>2)<<16)|(g<<11|(g>>2)<<8)|(b<<3|b>>2); }
    default: return p & 0xFFFFFF;
    }
}
static uint32_t ref_rgb(DC *d, uint32_t c) {         /* COLORREF -> 0x00RRGGBB */
    if ((c >> 24) == 1) { Obj *p = o_get(d->hpal, O_PAL); uint32_t i = c & 0xffff; return p && i < (uint32_t)p->pal.n ? p->pal.e[i] : g_sysbase[i&255]; }
    return SWAP(c & 0xFFFFFF);
}
static uint32_t ref_px(DC *d, uint32_t c) {
    if ((c >> 24) == 1 && d->s && d->s->bpp == 8) {
        Obj *p = o_get(d->hpal, O_PAL); uint32_t i = c & 255;
        if (!d->s->isdib) return p && i < (uint32_t)p->pal.n ? p->pal.map[i] : i;
        uint32_t rgb = ref_rgb(d, c);
        if (d->s->ctab[i] == rgb) return i;
    }
    return d->s ? to_px(d->s, ref_rgb(d, c)) : 0;
}

/* ------------------------------------------------------------ pixels */
static inline uint32_t px_get(const Surf *s, int x, int y) {
    const uint8_t *p = s->top + (intptr_t)y * s->stride;
    switch (s->bpp) {
    case 1:  return (p[x>>3] >> (7-(x&7))) & 1;
    case 4:  return x & 1 ? p[x>>1] & 15 : p[x>>1] >> 4;
    case 8:  return p[x];
    case 16: return ((const uint16_t *)p)[x];
    case 24: return p[x*3] | p[x*3+1] << 8 | (uint32_t)p[x*3+2] << 16;
    default: return ((const uint32_t *)p)[x] & 0xFFFFFF;
    }
}
static inline void px_set(Surf *s, int x, int y, uint32_t v) {
    uint8_t *p = s->top + (intptr_t)y * s->stride;
    switch (s->bpp) {
    case 1:  if (v & 1) p[x>>3] |= (uint8_t)(0x80 >> (x&7)); else p[x>>3] &= (uint8_t)~(0x80 >> (x&7)); break;
    case 4:  p[x>>1] = x & 1 ? (uint8_t)((p[x>>1] & 0xf0) | (v & 15)) : (uint8_t)((p[x>>1] & 15) | (v << 4)); break;
    case 8:  p[x] = (uint8_t)v; break;
    case 16: ((uint16_t *)p)[x] = (uint16_t)v; break;
    case 24: p[x*3] = (uint8_t)v; p[x*3+1] = (uint8_t)(v>>8); p[x*3+2] = (uint8_t)(v>>16); break;
    default: ((uint32_t *)p)[x] = v;
    }
}
static inline uint32_t rop3(unsigned c, uint32_t P, uint32_t Sr, uint32_t D) {
    uint32_t r = 0;
    if (c & 1) r |= ~P & ~Sr & ~D;  if (c & 2) r |= ~P & ~Sr & D;  if (c & 4) r |= ~P & Sr & ~D;  if (c & 8) r |= ~P & Sr & D;
    if (c & 16) r |= P & ~Sr & ~D;  if (c & 32) r |= P & ~Sr & D;  if (c & 64) r |= P & Sr & ~D;  if (c & 128) r |= P & Sr & D;
    return r;
}
static void touched(DC *d) { if (d->s == &g_screen) { g_fb_dirty = 1; host_present_soon(); } }

/* ------------------------------------------------------------ DCs */
static void dc_clip(DC *d) {
    rg_copy(&d->clip, &d->vis);
    if (d->has_user) { Rgn u = {0}; rg_copy(&u, &d->user); rg_off(&u, d->ox, d->oy); rg_andrg(&d->clip, &u); rg_free(&u); }
    if (d->s) rg_and(&d->clip, (R){ 0, 0, d->s->w, d->s->h });
}
static uint32_t dc_new(void) {
    uint32_t h = o_new(O_DC); DC *d = calloc(1, sizeof *d); o_get(h, O_DC)->dc = d;
    d->hpen = g_stock[7]; d->hbr = g_stock[0]; d->hfont = g_stock[13]; d->hpal = g_stock[15];
    d->bk = 0xFFFFFF; d->bkmode = 2; d->rop2 = 13; d->smode = 1; d->mm = 1; d->polyfill = 1; d->arc = 1;
    d->wex = d->wey = d->vex = d->vey = 1;
    return h;
}
static void dc_drop(DC *d) { rg_free(&d->vis); rg_free(&d->user); rg_free(&d->clip); while (d->saved) { DC *s = d->saved; d->saved = s->saved; s->saved = NULL; rg_free(&s->user); free(s); } free(d); }
uint32_t gdi_window_dc(uint32_t hwnd, int ox, int oy, Rgn *vis) {
    uint32_t h = dc_new(); DC *d = dc_get(h); d->s = &g_screen; d->hwnd = hwnd; gdi_set_vis(h, ox, oy, vis); return h;
}
void gdi_set_vis(uint32_t h, int ox, int oy, Rgn *vis) { DC *d = dc_get(h); if (!d) return; d->ox = ox; d->oy = oy; rg_copy(&d->vis, vis); dc_clip(d); }
void gdi_free_dc(uint32_t h) { Obj *o = o_get(h, O_DC); if (!o) return; dc_drop(o->dc); g_o[(h-HBASE)/4] = NULL; free(o); }
uint32_t gdi_dc_hwnd(uint32_t h) { DC *d = dc_get(h); return d ? d->hwnd : 0; }

static int dv(int v, int n, int q) { return n == q ? v : q ? (int)lrint((double)v * n / q) : v; }
static int LX(DC *d, int x) { return dv(x - d->wox, d->vex, d->wex) + d->vox + d->ox; }
static int LY(DC *d, int y) { return dv(y - d->woy, d->vey, d->wey) + d->voy + d->oy; }
static int LW(DC *d, int w) { return dv(w, d->vex, d->wex); }
static int LH(DC *d, int h) { return dv(h, d->vey, d->wey); }
static R LR(DC *d, R r) { R q = { LX(d,r.l), LY(d,r.t), LX(d,r.r), LY(d,r.b) }; if (q.l > q.r) { int t=q.l; q.l=q.r; q.r=t; } if (q.t > q.b) { int t=q.t; q.t=q.b; q.b=t; } return q; }

static const uint8_t HATCH[6][8] = { {0,0,0,0xff,0,0,0,0},{8,8,8,8,8,8,8,8},{1,2,4,8,16,32,64,128},{128,64,32,16,8,4,2,1},{8,8,8,0xff,8,8,8,8},{0x81,0x42,0x24,0x18,0x18,0x24,0x42,0x81} };
/* a brush as 64 destination pixels; 0 none, 1 solid, 2 patterned, 3 patterned with holes (mask) */
static int brush_px(DC *d, Obj *b, uint32_t *out, uint64_t *mask) {
    *mask = ~0ull;
    if (!b || b->br.style == 1) return 0;
    if (b->br.style == 0) { uint32_t c = ref_px(d, b->br.color); for (int i = 0; i < 64; i++) out[i] = c; return 1; }
    uint32_t t = ref_px(d, d->text), k = ref_px(d, d->bk);
    if (b->br.style == 2) {
        t = ref_px(d, b->br.color); *mask = 0;
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { int on = HATCH[b->br.hatch%6][y] >> (7-x) & 1; out[y*8+x] = on ? t : k; if (on || d->bkmode == 2) *mask |= 1ull << (y*8+x); }
        return 3;
    }
    for (int i = 0; i < 64; i++) out[i] = b->br.mono ? (b->br.pat[i] ? k : t) : to_px(d->s, b->br.pcol[i]);
    return 2;
}
static void fill_rop(DC *d, R r, Obj *br, unsigned code) {   /* r in surface pixels */
    if (!d->s) return;
    uint32_t pat[64]; uint64_t mask; int kind = brush_px(d, br, pat, &mask);
    int needs = ((code >> 4) ^ code) & 15;
    if (!kind && needs) return;
    if (!kind) memset(pat, 0, sizeof pat), mask = ~0ull;
    int ox = d->ox + d->box, oy = d->oy + d->boy;
    for (int i = 0; i < d->clip.n; i++) {
        R c = r_and(r, d->clip.r[i]);
        if (r_empty(c)) continue;
        if (code == 0xF0 && kind == 1 && d->s->bpp == 8) { for (int y = c.t; y < c.b; y++) memset(d->s->top + (intptr_t)y*d->s->stride + c.l, (int)pat[0], (size_t)(c.r-c.l)); continue; }
        for (int y = c.t; y < c.b; y++) for (int x = c.l; x < c.r; x++) {
            int k = ((y-oy)&7)*8 + ((x-ox)&7);
            if (mask >> k & 1) px_set(d->s, x, y, code == 0xF0 ? pat[k] : rop3(code, pat[k], 0, px_get(d->s, x, y)));
        }
    }
    touched(d);
}

/* source pixel values -> destination pixel values */
static void build_map(DC *d, const Surf *s, uint32_t *map) {
    Surf *t = d->s; int n = 1 << s->bpp;
    if (s->bpp == 1 && !s->isdib) { map[0] = ref_px(d, d->text); map[1] = ref_px(d, d->bk); if (t->bpp == 1) map[0] = 0, map[1] = 1; return; }
    if (t->bpp == 1 && !t->isdib) { uint32_t bk = ref_px(d, d->bk); (void)bk; uint32_t rgb = ref_rgb(d, d->bk); for (int i = 0; i < n; i++) map[i] = to_rgb(s, (uint32_t)i) == rgb; return; }
    for (int i = 0; i < n; i++) {
        if (s->bpp == 8 && t->bpp == 8) {
            if (!s->isdib && !t->isdib) { map[i] = (uint32_t)i; continue; }
            uint32_t a = s->isdib ? s->ctab[i] : g_sysbase[i];
            if (t->isdib ? t->ctab[i] == a : (g_sysbase[i] == a || g_syspal[i] == a)) { map[i] = (uint32_t)i; continue; }
        }
        map[i] = to_px(t, to_rgb(s, (uint32_t)i));
    }
}
/* dx.. in surface pixels, sx.. in source pixels; negative sizes mirror */
static void blit(DC *d, int dx, int dy, int dw, int dh, const Surf *s, int sx, int sy, int sw, int sh, unsigned code) {
    if (!d->s || !dw || !dh || !sw || !sh) return;
    uint32_t map[256]; int ind = s->bpp <= 8; if (ind) build_map(d, s, map);
    int ident = ind && s->bpp == 8 && d->s->bpp == 8; if (ident) for (int i = 0; i < 256; i++) if (map[i] != (uint32_t)i) { ident = 0; break; }
    uint32_t pat[64]; uint64_t mask; memset(pat, 0, sizeof pat);
    int usepat = ((code >> 4) ^ code) & 15; if (usepat) brush_px(d, o_get(d->hbr, O_BRUSH), pat, &mask);
    if (dw < 0) { dx += dw; dw = -dw; sx += sw; sw = -sw; }
    if (dh < 0) { dy += dh; dh = -dh; sy += sh; sh = -sh; }
    R r = { dx, dy, dx + dw, dy + dh };
    int *xs = malloc((size_t)dw * sizeof *xs);
    for (int i = 0; i < dw; i++) xs[i] = sw == dw ? sx + i : sw > 0 ? sx + (int)((int64_t)i * sw / dw) : sx - 1 - (int)((int64_t)i * -sw / dw);
    /* overlapping copy on one surface: take the source aside */
    Surf tmp; uint8_t *cp = NULL;
    if (s->top == d->s->top) { tmp = *s; size_t st = (size_t)abs(s->stride); cp = malloc(st * (size_t)s->h); for (int y = 0; y < s->h; y++) memcpy(cp + st*(size_t)y, s->top + (intptr_t)y*s->stride, st); tmp.top = cp; tmp.stride = (int)st; s = &tmp; }
    for (int i = 0; i < d->clip.n; i++) {
        R c = r_and(r, d->clip.r[i]);
        for (int y = c.t; y < c.b; y++) {
            int k = y - dy, v = sh == dh ? sy + k : sh > 0 ? sy + (int)((int64_t)k * sh / dh) : sy - 1 - (int)((int64_t)k * -sh / dh);
            if (v < 0 || v >= s->h) continue;
            if (code == 0xCC && ident && sw == dw) {
                int a = c.l, b = c.r; if (sx + a - dx < 0) a = dx - sx; if (sx + b - dx > s->w) b = s->w + dx - sx;
                if (b > a) memcpy(d->s->top + (intptr_t)y*d->s->stride + a, s->top + (intptr_t)v*s->stride + sx + a - dx, (size_t)(b - a));
                continue;
            }
            if (code == 0xCC && s->bpp == 8 && d->s->bpp == 8) {
                uint8_t *o = d->s->top + (intptr_t)y*d->s->stride; const uint8_t *in = s->top + (intptr_t)v*s->stride;
                for (int x = c.l; x < c.r; x++) { int u = xs[x-dx]; if (u >= 0 && u < s->w) o[x] = (uint8_t)map[in[u]]; }
                continue;
            }
            for (int x = c.l; x < c.r; x++) {
                int u = xs[x-dx]; if (u < 0 || u >= s->w) continue;
                uint32_t p = px_get(s, u, v);
                if (ind) p = map[p]; else if (d->s->bpp == 1 && !d->s->isdib) p = to_rgb(s, p) == ref_rgb(d, d->bk); else p = to_px(d->s, to_rgb(s, p));
                px_set(d->s, x, y, code == 0xCC ? p : rop3(code, pat[((y-d->oy-d->boy)&7)*8+((x-d->ox-d->box)&7)], p, px_get(d->s, x, y)));
            }
        }
    }
    free(cp); free(xs); touched(d);
}

/* ------------------------------------------------------------ palettes */
S(CreatePalette) {
    uint32_t p = A32(0), h = o_new(O_PAL); Obj *o = o_get(h, O_PAL); int n = MEM16(p + 2); o->pal.n = MIN(n, 256);
    for (int i = 0; i < o->pal.n; i++) { uint32_t e = p + 4 + 4u*(uint32_t)i; o->pal.e[i] = (uint32_t)MEM8(e)<<16 | (uint32_t)MEM8(e+1)<<8 | MEM8(e+2); o->pal.fl[i] = MEM8(e+3); o->pal.map[i] = near_sys(o->pal.e[i]); }
    RET(h, 1);
}
S(SelectPalette) { DC *d = dc_get(A32(0)); uint32_t o = d ? d->hpal : 0; if (d && o_get(A32(1), O_PAL)) d->hpal = A32(1); RET(o, 3); }
static int realize(DC *d) {
    Obj *o = o_get(d->hpal, O_PAL); int ch = 0;
    if (!o || d->hpal == g_stock[15]) return 0;
    if (d->s && d->s != &g_screen && !d->hbm) return 0;
    int lo = g_nostatic ? 1 : 10, hi = g_nostatic ? 255 : 246;
#define PUT(i, c) do { if (g_sysbase[i] != (c)) ch++; g_sysbase[i] = g_syspal[i] = (c); } while (0)
    if (o->pal.n == 256) {                           /* the identity palette every 256-colour game builds */
        for (int i = 0; i < 256; i++) if (i >= lo && i < hi) { PUT(i, o->pal.e[i]); o->pal.map[i] = (uint8_t)i; }
    } else {
        int next = lo;
        for (int i = 0; i < o->pal.n; i++) {
            int k = -1; if (!(o->pal.fl[i] & 5)) for (int j = 0; j < 20 && k < 0; j++) if (STAT[j] == o->pal.e[i]) k = j < 10 ? j : j + 236;
            if (k < 0 && next < hi) { PUT(next, o->pal.e[i]); k = next++; }
            o->pal.map[i] = (uint8_t)(k < 0 ? 0 : k);
        }
    }
    if (ch) { g_palgen++; g_fb_dirty = 1; host_present_soon(); }
    if (o->pal.n == 256) for (int i = 0; i < 256; i++) if (i < lo || i >= hi) o->pal.map[i] = g_sysbase[i] == o->pal.e[i] ? (uint8_t)i : near_sys(o->pal.e[i]);
    return ch;
}
S(RealizePalette) { DC *d = dc_get(A32(0)); int n = d && d->s == &g_screen ? realize(d) : 0; RET((uint32_t)n, 1); }
S(AnimatePalette) {
    Obj *o = o_get(A32(0), O_PAL); uint32_t st = A32(1), n = A32(2), p = A32(3); if (!o) RET(0, 4);
    for (uint32_t i = 0; i < n && st + i < (uint32_t)o->pal.n; i++) {
        uint32_t e = p + 4*i, c = (uint32_t)MEM8(e)<<16 | (uint32_t)MEM8(e+1)<<8 | MEM8(e+2), k = st + i;
        if (!(o->pal.fl[k] & 1)) continue;
        o->pal.e[k] = c; g_syspal[o->pal.map[k]] = c;
    }
    g_fb_dirty = 1; host_present_soon(); RET(1, 4);
}
S(GetPaletteEntries) { Obj *o = o_get(A32(0), O_PAL); uint32_t st=A32(1), n=A32(2), p=A32(3); if (!o) RET(0,4); if (!p) RET(o->pal.n,4); uint32_t i=0; for (; i<n && st+i<(uint32_t)o->pal.n; i++) MEM32(p+4*i) = SWAP(o->pal.e[st+i]) | (uint32_t)o->pal.fl[st+i]<<24; RET(i,4); }
S(GetSystemPaletteEntries) { uint32_t st=A32(1), n=A32(2), p=A32(3), i=0; if (!p) RET(256,4); for (; i<n && st+i<256; i++) MEM32(p+4*i) = SWAP(g_syspal[st+i]); RET(i,4); }
S(SetSystemPaletteUse) { uint32_t o = g_nostatic ? 2 : 1; g_nostatic = A32(1) == 2; if (!g_nostatic) { for (int i=0;i<10;i++) { g_sysbase[i]=g_syspal[i]=STAT[i]; g_sysbase[246+i]=g_syspal[246+i]=STAT[10+i]; } g_palgen++; } RET(o, 2); }
S(GetNearestColor) { DC *d = dc_get(A32(0)); uint32_t c = A32(1); if (d && d->s && d->s->bpp <= 8) c = SWAP(to_rgb(d->s, ref_px(d, c))); RET(c & 0xFFFFFF, 2); }

/* ------------------------------------------------------------ bitmaps */
static void surf_alloc(Surf *s, int w, int h, int bpp) { s->w=w; s->h=h; s->bpp=bpp; s->stride=((w*bpp+31)/32)*4; s->own=calloc(1,(size_t)s->stride*(size_t)h+4); s->top=s->own; }
/* a BITMAPINFO in guest memory; bits 0 leaves the pixels unset. Returns the header's whole size. */
static uint32_t dib_desc(DC *d, uint32_t bmi, uint32_t usage, uint32_t bits, Surf *s, int *comp) {
    memset(s, 0, sizeof *s); s->isdib = 1;
    uint32_t hs = MEM32(bmi); int w, h, bpp, used = 0, ent = 4;
    if (hs == 12) { w = MEM16(bmi+4); h = MEM16(bmi+6); bpp = MEM16(bmi+10); ent = 3; *comp = 0; }
    else { w = (int)MEM32(bmi+4); h = (int)MEM32(bmi+8); bpp = MEM16(bmi+14); *comp = (int)MEM32(bmi+16); used = (int)MEM32(bmi+32); }
    int n = bpp <= 8 ? (used && used <= 1<<bpp ? used : 1<<bpp) : 0;
    if (usage == 1) ent = 2;
    Obj *pal = d ? o_get(d->hpal, O_PAL) : NULL;
    for (int i = 0; i < n; i++) { uint32_t e = bmi+hs+(uint32_t)(i*ent);
        if (usage == 1) { uint32_t k = MEM16(e); s->ctab[i] = pal && k < (uint32_t)pal->pal.n ? g_sysbase[pal->pal.map[k]] : g_sysbase[k&255]; }
        else s->ctab[i] = (uint32_t)MEM8(e+2)<<16 | (uint32_t)MEM8(e+1)<<8 | MEM8(e); }
    s->w = w; s->h = abs(h); s->bpp = bpp; int st = ((w*bpp+31)/32)*4;
    uint32_t total = hs + (uint32_t)(n*ent) + (*comp == 3 ? 12 : 0);
    s->secsize = st * s->h; s->stride = h > 0 ? -st : st;
    if (bits) { uint8_t *b = hle_ptr(bits); s->va = bits; s->top = h > 0 ? b + (intptr_t)st*(s->h-1) : b; }
    return total;
}
static void un_rle8(Surf *s, uint32_t bits) {
    uint32_t p = bits; int x = 0, y = s->h - 1; surf_alloc(s, s->w, s->h, 8);
    while (y >= 0) { int n = MEM8(p), c = MEM8(p+1); p += 2;
        if (n) { while (n--) { if (x < s->w) s->top[y*s->stride+x] = (uint8_t)c; x++; } }
        else if (c == 0) x = 0, y--; else if (c == 1) break; else if (c == 2) { x += MEM8(p); y -= MEM8(p+1); p += 2; }
        else { for (int i = 0; i < c; i++) { if (x < s->w) s->top[y*s->stride+x] = MEM8(p+(uint32_t)i); x++; } p += (uint32_t)((c+1)&~1); } }
}
uint32_t gdi_load_bitmap(uint32_t hmod, uint32_t name) {
    uint32_t r = hle_find_resource(hmod, name, 2), n; if (!r) return 0;
    uint32_t bmi = hle_resource_data(hmod, r, &n); Surf s; int comp;
    uint32_t hs = dib_desc(NULL, bmi, 0, 0, &s, &comp); dib_desc(NULL, bmi, 0, bmi + hs, &s, &comp);
    if (comp == 1) un_rle8(&s, bmi + hs);
    uint32_t h = o_new(O_BITMAP); Obj *o = o_get(h, O_BITMAP);
    int st = abs(s.stride); uint8_t *cp = malloc((size_t)st*(size_t)s.h); for (int y = 0; y < s.h; y++) memcpy(cp+(size_t)(y*st), s.top+(intptr_t)y*s.stride, (size_t)st);
    free(s.own); s.top = s.own = cp; s.stride = st; s.va = 0; o->bm = s;
    return h;
}
S(CreateBitmap) { int w=(int)A32(0),h=(int)A32(1),bpp=(int)(A32(2)*A32(3)); uint32_t bits=A32(4),o=o_new(O_BITMAP); Surf *s=&o_get(o,O_BITMAP)->bm; surf_alloc(s,MAX(w,1),MAX(h,1),bpp);
    if (bits) { int st=((w*bpp+15)/16)*2; for (int y=0;y<h;y++) memcpy(s->top+y*s->stride, hle_ptr(bits+(uint32_t)(y*st)), (size_t)st); } RET(o,5); }
S(CreateCompatibleBitmap) { DC *d=dc_get(A32(0)); int w=(int)A32(1),h=(int)A32(2); uint32_t o=o_new(O_BITMAP); Surf *s=&o_get(o,O_BITMAP)->bm; int bpp=d&&d->s?d->s->bpp:8;
    surf_alloc(s,MAX(w,1),MAX(h,1),bpp); if (d&&d->s&&d->s->isdib) { s->isdib=1; memcpy(s->ctab,d->s->ctab,sizeof s->ctab); } RET(o,3); }
S(CreateDIBSection) {
    DC *d = dc_get(A32(0)); uint32_t bmi=A32(1), use=A32(2), pp=A32(3), h=o_new(O_BITMAP); Surf *s=&o_get(h,O_BITMAP)->bm; int comp;
    dib_desc(d, bmi, use, 0, s, &comp); uint32_t va = hle_va(hle_heap_alloc((uint32_t)s->secsize + 16, 1)); dib_desc(d, bmi, use, va, s, &comp);
    if (pp) MEM32(pp) = va; RET(h, 6);
}
S(SetDIBColorTable) { DC *d=dc_get(A32(0)); uint32_t st=A32(1),n=A32(2),p=A32(3),i=0; if (!d||!d->s||!d->s->isdib) RET(0,4); for (;i<n&&st+i<256;i++) d->s->ctab[st+i]=MEM32(p+4*i)&0xFFFFFF; RET(i,4); }
S(GetDIBColorTable) { DC *d=dc_get(A32(0)); uint32_t st=A32(1),n=A32(2),p=A32(3),i=0; if (!d||!d->s||!d->s->isdib) RET(0,4); for (;i<n&&st+i<(1u<<MIN(d->s->bpp,8));i++) MEM32(p+4*i)=d->s->ctab[st+i]; RET(i,4); }
S(BitBlt) {
    DC *d=dc_get(A32(0)),*q=dc_get(A32(5)); int x=(int)A32(1),y=(int)A32(2),w=(int)A32(3),h=(int)A32(4); uint32_t rop=A32(8); if (!d) RET(0,9);
    unsigned c=(rop>>16)&255; int src=((c>>2)^c)&0x33;
    R r=LR(d,(R){x,y,x+w,y+h});
    if (!src||!q) { fill_rop(d,r,o_get(d->hbr,O_BRUSH),c); RET(1,9); }
    int sx=LX(q,(int)A32(6)),sy=LY(q,(int)A32(7)); if (!q->s) RET(0,9);
    blit(d,r.l,r.t,r.r-r.l,r.b-r.t,q->s,sx,sy,LW(q,w),LH(q,h),c); RET(1,9);
}
S(StretchBlt) {
    DC *d=dc_get(A32(0)),*q=dc_get(A32(5)); if (!d||!q||!q->s) RET(0,11);
    int x=LX(d,(int)A32(1)),y=LY(d,(int)A32(2)),x2=LX(d,(int)(A32(1)+A32(3))),y2=LY(d,(int)(A32(2)+A32(4)));
    int a=LX(q,(int)A32(6)),b=LY(q,(int)A32(7)),a2=LX(q,(int)(A32(6)+A32(8))),b2=LY(q,(int)(A32(7)+A32(9)));
    blit(d,x,y,x2-x,y2-y,q->s,a,b,a2-a,b2-b,(A32(10)>>16)&255); RET(1,11);
}
S(StretchDIBits) { /* dc,dx,dy,dw,dh,sx,sy,sw,sh,bits,bmi,usage,rop */
    DC *d=dc_get(A32(0)); if (!d) RET(0,13); Surf s; int comp; uint32_t bits=A32(9);
    dib_desc(d,A32(10),A32(11),bits,&s,&comp); if (comp==1) un_rle8(&s,bits);
    int x=LX(d,(int)A32(1)),y=LY(d,(int)A32(2)),x2=LX(d,(int)(A32(1)+A32(3))),y2=LY(d,(int)(A32(2)+A32(4)));
    int sx=(int)A32(5),sy=(int)A32(6),sw=(int)A32(7),sh=(int)A32(8); int ty = (int)MEM32(A32(10)+8) > 0 ? s.h-sy-sh : sy;   /* source y counts from the bottom */
    blit(d,x,y,x2-x,y2-y,&s,sx,ty,sw,sh,(A32(12)>>16)&255); free(s.own); RET(s.h,13);
}
S(PatBlt) { DC *d=dc_get(A32(0)); if (!d) RET(0,6); int x=(int)A32(1),y=(int)A32(2); fill_rop(d,LR(d,(R){x,y,x+(int)A32(3),y+(int)A32(4)}),o_get(d->hbr,O_BRUSH),(A32(5)>>16)&255); RET(1,6); }
void gdi_blit_bitmap(uint32_t hdc, int x, int y, uint32_t hbm) { DC *d=dc_get(hdc); Obj *b=o_get(hbm,O_BITMAP); if (d&&b) blit(d,LX(d,x),LY(d,y),b->bm.w,b->bm.h,&b->bm,0,0,b->bm.w,b->bm.h,0xCC); }
/* one picture of a strip, without the pixels of a colour */
void gdi_blit_keyed(uint32_t hdc,int x,int y,uint32_t hbm,int sx,int w,uint32_t key) { DC *d=dc_get(hdc); Obj *b=o_get(hbm,O_BITMAP); if (!d||!b||!d->s) return; int h=b->bm.h; x=LX(d,x); y=LY(d,y);
    for (int v=0;v<h;v++) for (int u=0;u<w;u++) { uint32_t p=px_get(&b->bm,sx+u,v),c=b->bm.isdib?b->bm.ctab[p&255]:g_syspal[p&255]; if (x+u<0||y+v<0||x+u>=d->s->w||y+v>=d->s->h) continue; if ((c&0xFFFFFF)==key) continue; for (int i=0;i<d->clip.n;i++) if (r_has(d->clip.r[i],x+u,y+v)) { Surf q=b->bm; blit(d,x+u,y+v,1,1,&q,sx+u,v,1,1,0xCC); break; } } }
int gdi_bitmap_size(uint32_t hbm, int *w, int *h) { Obj *b=o_get(hbm,O_BITMAP); if (!b) return 0; *w=b->bm.w; *h=b->bm.h; return 1; }

/* ------------------------------------------------------------ pens, brushes, lines */
static uint32_t mk_brush(int style, uint32_t c, int hatch) { uint32_t h=o_new(O_BRUSH); Obj *o=o_get(h,O_BRUSH); o->br.style=style; o->br.color=c; o->br.hatch=hatch; return h; }
S(CreateSolidBrush) { RET(mk_brush(0,A32(0),0),1); }
S(CreateHatchBrush) { RET(mk_brush(2,A32(1),(int)A32(0)),2); }
S(CreatePatternBrush) { Obj *b=o_get(A32(0),O_BITMAP); uint32_t h=mk_brush(3,0,0); Obj *o=o_get(h,O_BRUSH); if (b) { o->br.mono=b->bm.bpp==1; for (int i=0;i<64;i++) { uint32_t p=px_get(&b->bm,(i&7)%b->bm.w,(i>>3)%b->bm.h); o->br.pat[i]=(uint8_t)(p&1); o->br.pcol[i]=to_rgb(&b->bm,p); } } RET(h,1); }
static uint32_t mk_pen(int st,int w,uint32_t c) { uint32_t h=o_new(O_PEN); Obj *o=o_get(h,O_PEN); o->pen.style=st; o->pen.width=w; o->pen.color=c; return h; }
S(CreatePen) { RET(mk_pen((int)A32(0),(int)A32(1),A32(2)),3); }
S(ExtCreatePen) { uint32_t b=A32(2); RET(mk_pen((int)A32(0)&15,(int)A32(1),b?MEM32(b+4):0),5); }
static void dot(DC *d,int x,int y,uint32_t c,unsigned code) { for (int i=0;i<d->clip.n;i++) if (r_has(d->clip.r[i],x,y)) { px_set(d->s,x,y,code==0xF0?c:rop3(code,c,0,px_get(d->s,x,y))); return; } }
static void seg(DC *d,int x0,int y0,int x1,int y1,int last) {
    Obj *p=o_get(d->hpen,O_PEN); if (!p||p->pen.style==5||!d->s) return;
    unsigned r2=(unsigned)(d->rop2-1)&15, code=0; for (int i=0;i<8;i++) if (r2>>(((i>>2)&1)*2+(i&1))&1) code|=1u<<i;
    uint32_t c=ref_px(d,p->pen.color); int w=MAX(1,LW(d,p->pen.width)),n=0;
    static const uint32_t ST[5]={~0u,0xFFFFC0FFu,0xCCCCCCCCu,0xFF8C7F8Cu,0xF998F998u};
    int dx=abs(x1-x0),sx=x0<x1?1:-1,dy=-abs(y1-y0),sy=y0<y1?1:-1,e=dx+dy;
    for (;;) { int end=x0==x1&&y0==y1; if (end&&!last) break;
        if (ST[p->pen.style%5]>>(n++&31)&1) { if (w==1) dot(d,x0,y0,c,code); else for (int a=0;a<w;a++) for (int b=0;b<w;b++) dot(d,x0+a-w/2,y0+b-w/2,c,code); }
        if (end) break; int e2=2*e; if (e2>=dy) { e+=dy; x0+=sx; } if (e2<=dx) { e+=dx; y0+=sy; } }
    touched(d);
}
S(MoveToEx) { DC *d=dc_get(A32(0)); if (!d) RET(0,4); if (A32(3)) MEM32(A32(3))=(uint32_t)d->cx,MEM32(A32(3)+4)=(uint32_t)d->cy; d->cx=(int)A32(1); d->cy=(int)A32(2); RET(1,4); }
S(LineTo) { DC *d=dc_get(A32(0)); if (!d) RET(0,3); int x=(int)A32(1),y=(int)A32(2); seg(d,LX(d,d->cx),LY(d,d->cy),LX(d,x),LY(d,y),0); d->cx=x; d->cy=y; RET(1,3); }
S(PolylineTo) { DC *d=dc_get(A32(0)); if (!d) RET(0,3); for (uint32_t i=0;i<A32(2);i++) { int x=(int)MEM32(A32(1)+8*i),y=(int)MEM32(A32(1)+8*i+4); seg(d,LX(d,d->cx),LY(d,d->cy),LX(d,x),LY(d,y),0); d->cx=x; d->cy=y; } RET(1,3); }
S(Rectangle) { DC *d=dc_get(A32(0)); if (!d) RET(0,5); R r=LR(d,(R){(int)A32(1),(int)A32(2),(int)A32(3),(int)A32(4)}); if (r_empty(r)) RET(1,5);
    fill_rop(d,r,o_get(d->hbr,O_BRUSH),0xF0); seg(d,r.l,r.t,r.r-1,r.t,1); seg(d,r.r-1,r.t,r.r-1,r.b-1,1); seg(d,r.r-1,r.b-1,r.l,r.b-1,1); seg(d,r.l,r.b-1,r.l,r.t,1); RET(1,5); }
static Obj *any_brush(uint32_t h) { if (h && h < 32) h = sys_brush((int)h-1); return o_get(h,O_BRUSH); }
void gdi_fill(uint32_t hdc,R r,uint32_t b) { DC *d=dc_get(hdc); if (d&&!r_empty(r)) fill_rop(d,LR(d,r),any_brush(b),0xF0); }
void gdi_frame(uint32_t hdc,R r,uint32_t b) { gdi_fill(hdc,(R){r.l,r.t,r.r,r.t+1},b); gdi_fill(hdc,(R){r.l,r.b-1,r.r,r.b},b); gdi_fill(hdc,(R){r.l,r.t,r.l+1,r.b},b); gdi_fill(hdc,(R){r.r-1,r.t,r.r,r.b},b); }
S(FillRect) { gdi_fill(A32(0),r_get(A32(1)),A32(2)); RET(1,3); }
S(FrameRect) { gdi_frame(A32(0),r_get(A32(1)),A32(2)); RET(1,3); }
S(InvertRect) { DC *d=dc_get(A32(0)); if (d) fill_rop(d,LR(d,r_get(A32(1))),NULL,0x55); RET(1,2); }
S(DrawFocusRect) { DC *d=dc_get(A32(0)); if (d&&d->s) { R r=LR(d,r_get(A32(1))); uint32_t m=d->s->bpp==8?255:0xFFFFFF; for (int x=r.l;x<r.r;x++) { if ((x^r.t)&1) dot(d,x,r.t,m,0x5A); if ((x^(r.b-1))&1) dot(d,x,r.b-1,m,0x5A); } for (int y=r.t+1;y<r.b-1;y++) { if ((r.l^y)&1) dot(d,r.l,y,m,0x5A); if (((r.r-1)^y)&1) dot(d,r.r-1,y,m,0x5A); } touched(d); } RET(1,2); }
void gdi_line(uint32_t hdc,int x0,int y0,int x1,int y1,uint32_t col) { R r={MIN(x0,x1),MIN(y0,y1),MAX(x0,x1)+1,MAX(y0,y1)+1}; gdi_fill(hdc,r,gdi_solid(col)); }
static void edge1(uint32_t h,R r,uint32_t tl,uint32_t br) { gdi_line(h,r.l,r.t,r.r-2,r.t,tl); gdi_line(h,r.l,r.t,r.l,r.b-2,tl); gdi_line(h,r.l,r.b-1,r.r-1,r.b-1,br); gdi_line(h,r.r-1,r.t,r.r-1,r.b-1,br); }
void gdi_edge(uint32_t h,R r,int kind) {
    uint32_t W=0xFFFFFF,L=0xC0C0C0,G=0x808080,K=0; R i={r.l+1,r.t+1,r.r-1,r.b-1};
    switch (kind) { case 0: edge1(h,r,W,K); edge1(h,i,L,G); break; case 1: edge1(h,r,K,W); edge1(h,i,G,L); break;
    case 2: edge1(h,r,G,W); edge1(h,i,K,L); break; case 3: edge1(h,r,G,W); edge1(h,i,W,G); break; default: edge1(h,r,W,G); }
}
uint32_t gdi_solid(uint32_t c) { static struct { uint32_t c,h; } t[64]; static int n; for (int i=0;i<n;i++) if (t[i].c==c) return t[i].h; uint32_t h=mk_brush(0,c,0); o_get(h,O_BRUSH)->stock=1; if (n<64) t[n].c=c,t[n++].h=h; return h; }
uint32_t sys_color(int i) { static const uint32_t c[25]={0xC0C0C0,0x808000,0x800000,0x808080,0xC0C0C0,0xFFFFFF,0,0,0,0xFFFFFF,0xC0C0C0,0xC0C0C0,0x808080,0x800000,0xFFFFFF,0xC0C0C0,0x808080,0x808080,0,0xC0C0C0,0xFFFFFF,0,0xC0C0C0,0,0xE1FFFF}; return i>=0&&i<25?c[i]:0; }
uint32_t sys_brush(int i) { return gdi_solid(sys_color(i)); }
S(GetSysColor) { RET(sys_color((int)A32(0)),1); }

/* ------------------------------------------------------------ fonts and text */
static FT_Library g_ft;
static FT_Face face_for(const char *f, int bold, int ital) {
    const char *b = "Arial";
    if (strcasestr(f,"times")||strcasestr(f,"serif")&&!strcasestr(f,"sans")||strcasestr(f,"tms")||strcasestr(f,"roman")) b="Times New Roman"; else if (strcasestr(f,"courier")||strcasestr(f,"fixed")||strcasestr(f,"terminal")) b="Courier New";
    static struct { char p[200]; FT_Face f; } c[24]; static int n; char p[200];
    snprintf(p,sizeof p,"/System/Library/Fonts/Supplemental/%s%s%s%s.ttf",b,bold||ital?" ":"",bold?"Bold":"",ital?bold?" Italic":"Italic":"");
    for (int i=0;i<n;i++) if (!strcmp(c[i].p,p)) return c[i].f;
    FT_Face fc=NULL; if (!g_ft) FT_Init_FreeType(&g_ft);
    if (FT_New_Face(g_ft,p,0,&fc)) { fprintf(stderr,"[gdi] no font %s\n",p); if (strcmp(b,"Arial")||bold||ital) return face_for("Arial",0,0); abort(); }
    strcpy(c[n].p,p); c[n++].f=fc; return fc;
}
static const uint16_t C1252[32]={0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,0x90,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178};
static Obj *font_real(uint32_t h) {
    Obj *o=o_get(h,O_FONT); if (!o) o=o_get(g_stock[13],O_FONT); if (o->font.ready) return o;
    int32_t *lf=(int32_t*)o->font.lf; int ht=lf[0],wd=lf[1],wt=lf[4]; int ital=o->font.lf[20]; const char *fn=(char*)o->font.lf+28;
    FT_Face f=face_for(fn,wt>=600,ital); int ras=strcasestr(fn,"sans serif")||!strcasecmp(fn,"system")||strcasestr(fn,"helv")?1:0; if (ras&&(ht<0?-ht<11:ht<13)) ht=-11; if (!ht) ht=-12; double em=f->units_per_EM; int A,D;

    double asc=0.905,des=0.212; if (strcasestr(f->family_name,"Times")) asc=0.891,des=0.216; else if (strcasestr(f->family_name,"Courier")) asc=0.833,des=0.300;
    int ppem=ht<0?-ht:(int)(ht/(asc+des)+0.5); if (ppem<1) ppem=1; int px=ppem;
    A=(int)(asc*ppem+0.5); D=(int)(des*ppem+0.5); if (ht>0) D=MAX(0,ht-A); if (ras&&ppem==11) A=11,D=2;
    FT_Set_Pixel_Sizes(f,0,(FT_UInt)ppem); FT_Load_Char(f,'x',FT_LOAD_NO_SCALE); double avg=f->glyph->advance.x/em*ppem;
    if (wd) { px=(int)(ppem*abs(wd)/(avg>0?avg:1)+0.5); if (px<1) px=1; }
    FT_Set_Pixel_Sizes(f,(FT_UInt)px,(FT_UInt)ppem);
    o->font.g=calloc(256,sizeof(Glyph)); long sum=0;
    for (int c=32;c<256;c++) { uint32_t u=c>=128&&c<160?C1252[c-128]:(uint32_t)c; Glyph *g=&o->font.g[c];
        if (FT_Load_Char(f,u,FT_LOAD_RENDER|FT_LOAD_TARGET_MONO)) continue; FT_GlyphSlot s=f->glyph;
        g->adv=(int)((s->advance.x+32)>>6); g->left=s->bitmap_left; g->top=s->bitmap_top; g->w=(int)s->bitmap.width; g->h=(int)s->bitmap.rows;
        g->bits=malloc((size_t)(g->w*g->h)+1); for (int y=0;y<g->h;y++) for (int x=0;x<g->w;x++) g->bits[y*g->w+x]=s->bitmap.buffer[y*s->bitmap.pitch+(x>>3)]>>(7-(x&7))&1;
        if (c>='a'&&c<='z') sum+=g->adv; o->font.maxw=MAX(o->font.maxw,g->adv); }
    o->font.asc=A; o->font.desc=D; o->font.height=A+D; o->font.intlead=MAX(0,A+D-ppem); o->font.avg=(int)(sum/26); if (o->font.avg<1) o->font.avg=1;
    o->font.italic=ital; o->font.under=o->font.lf[21]; o->font.ready=1; return o;
}
static uint32_t mk_font(const int32_t *v,int ital,int under,const char *face) { uint32_t h=o_new(O_FONT); Obj *o=o_get(h,O_FONT); memcpy(o->font.lf,v,20); o->font.lf[20]=(uint8_t)ital; o->font.lf[21]=(uint8_t)under; snprintf((char*)o->font.lf+28,32,"%s",face?face:""); return h; }
uint32_t gdi_font(int height,int weight,const char *face) { int32_t v[5]={height,0,0,0,weight}; return mk_font(v,0,0,face); }
S(CreateFontIndirectA) { uint32_t h=o_new(O_FONT); memcpy(o_get(h,O_FONT)->font.lf,APTR(0),60); o_get(h,O_FONT)->font.lf[59]=0; RET(h,1); }
S(CreateFontA) { int32_t v[5]; for (int i=0;i<5;i++) v[i]=(int32_t)A32(i); uint32_t h=mk_font(v,(int)A32(5),(int)A32(6),ASTR(13)); Obj *o=o_get(h,O_FONT); o->font.lf[22]=(uint8_t)A32(7); o->font.lf[23]=(uint8_t)A32(8); o->font.lf[27]=(uint8_t)A32(12); RET(h,14); }
static int text_w(DC *d,const uint8_t *s,int n) { Obj *o=font_real(d->hfont); int w=0; for (int i=0;i<n;i++) w+=o->font.g[s[i]].adv+d->extra; return w; }
/* x,y are surface pixels of the cell's top left */
static void text_at(DC *d,int x,int y,const uint8_t *s,int n,const int *dx) {
    Obj *o=font_real(d->hfont); if (!d->s) return; uint32_t c=ref_px(d,d->text); int x0=x;
    R b=rg_box(&d->clip);
    for (int i=0;i<n;i++) { Glyph *g=&o->font.g[s[i]]; int gx=x+g->left,gy=y+o->font.asc-g->top;
        if (gx<b.r&&gx+g->w>b.l&&gy<b.b&&gy+g->h>b.t) for (int k=0;k<d->clip.n;k++) { R q=r_and((R){gx,gy,gx+g->w,gy+g->h},d->clip.r[k]);
            for (int v=q.t;v<q.b;v++) for (int u=q.l;u<q.r;u++) if (g->bits[(v-gy)*g->w+u-gx]) px_set(d->s,u,v,c); }
        x+=dx?dx[i]:g->adv+d->extra; }
    if (o->font.under) for (int u=x0;u<x;u++) dot(d,u,y+o->font.asc+1,c,0xF0);
    touched(d);
}
static void text_out(DC *d,int x,int y,uint32_t opt,R *r,const uint8_t *s,int n,uint32_t dxva) { if (g_trace) { Obj *fo=font_real(d->hfont); fprintf(stderr,"[text] %d,%d align %x h %d lf %d '%s' %.*s\n",x,y,d->align,fo->font.height,*(int32_t*)o_get(d->hfont,O_FONT)->font.lf,(char*)o_get(d->hfont,O_FONT)->font.lf+28,n,(const char*)s); }
    Obj *o=font_real(d->hfont); int *dx=NULL; if (dxva) { dx=malloc((size_t)(n+1)*sizeof(int)); for (int i=0;i<n;i++) dx[i]=LW(d,(int)MEM32(dxva+4u*(uint32_t)i)); }
    int w=0; if (dx) for (int i=0;i<n;i++) w+=dx[i]; else w=text_w(d,s,n);
    if (d->align&1) x=d->cx,y=d->cy; int px=LX(d,x),py=LY(d,y);
    if ((d->align&6)==6) px-=w/2; else if (d->align&2) { px-=w; if (d->align&1) d->cx-=w; } else if (d->align&1) d->cx+=w;
    if ((d->align&24)==24) py-=o->font.asc; else if (d->align&8) py-=o->font.height;
    Obj bk={.type=O_BRUSH}; bk.br.color=d->bk; Rgn keep={0}; int lim=0; R q={0,0,0,0};
    if (r) { q=LR(d,*r); if (opt&2) fill_rop(d,q,&bk,0xF0); if (opt&4) { rg_copy(&keep,&d->clip); rg_and(&d->clip,q); lim=1; } }
    if (n&&d->bkmode==2) fill_rop(d,(R){px,py,px+w,py+o->font.height},&bk,0xF0);
    text_at(d,px,py,s,n,dx); if (lim) { rg_copy(&d->clip,&keep); } rg_free(&keep); free(dx);
}
S(TextOutA) { DC *d=dc_get(A32(0)); if (d) text_out(d,(int)A32(1),(int)A32(2),0,NULL,APTR(3),(int)A32(4),0); RET(1,5); }
S(ExtTextOutA) { DC *d=dc_get(A32(0)); R r; if (A32(4)) r=r_get(A32(4)); if (d) text_out(d,(int)A32(1),(int)A32(2),A32(3),A32(4)?&r:NULL,A32(5)?APTR(5):(void*)"",A32(5)?(int)A32(6):0,A32(7)); RET(1,8); }
S(GetTextExtentPointA) { DC *d=dc_get(A32(0)); if (!d) RET(0,4); MEM32(A32(3))=(uint32_t)text_w(d,APTR(1),(int)A32(2)); MEM32(A32(3)+4)=(uint32_t)font_real(d->hfont)->font.height; RET(1,4); }
S(GetTextMetricsA) { DC *d=dc_get(A32(0)); uint32_t p=A32(1); if (!d) RET(0,2); Obj *o=font_real(d->hfont); memset(hle_ptr(p),0,53);
    uint32_t v[]={o->font.height,o->font.asc,o->font.desc,o->font.intlead,0,o->font.avg,o->font.maxw,MAX(400,*(int*)(o->font.lf+16)),0,96,96}; for (int i=0;i<11;i++) MEM32(p+4u*(uint32_t)i)=v[i];
    MEM8(p+44)=32; MEM8(p+45)=255; MEM8(p+46)=31; MEM8(p+47)=32; MEM8(p+48)=(uint8_t)o->font.italic; MEM8(p+49)=(uint8_t)o->font.under; MEM8(p+51)=0x27; RET(1,2); }
S(GetCharWidthA) { DC *d=dc_get(A32(0)); if (d) for (uint32_t c=A32(1);c<=A32(2)&&c<256;c++) MEM32(A32(3)+4*(c-A32(1)))=(uint32_t)font_real(d->hfont)->font.g[c].adv; RET(1,4); }
S(GetTextFaceA) { DC *d=dc_get(A32(0)); Obj *o=d?o_get(d->hfont,O_FONT):NULL; const char *f=o?(char*)o->font.lf+28:"Arial"; int n=(int)A32(1); if (A32(2)) snprintf(ASTR(2),(size_t)n,"%s",f); RET(strlen(f),3); }
int gdi_text_w(uint32_t h,const char *s,int n) { DC *d=dc_get(h); return d?text_w(d,(const uint8_t*)s,n<0?(int)strlen(s):n):0; }
int gdi_font_h(uint32_t h) { DC *d=dc_get(h); return d?font_real(d->hfont)->font.height:16; }
int gdi_text(uint32_t h,int x,int y,const char *s,int n) { DC *d=dc_get(h); if (!d) return 0; if (n<0) n=(int)strlen(s); int a=d->align; d->align=0; text_out(d,x,y,0,NULL,(const uint8_t*)s,n,0); d->align=a; return 1; }
int gdi_drawtext(uint32_t hdc,const char *s,int n,R *r,uint32_t fl) {
    DC *d=dc_get(hdc); if (!d||!s) return 0; if (n<0) n=(int)strlen(s); int lh=font_real(d->hfont)->font.height,y=r->t,W=r->r-r->l,mw=0;
    char *b=malloc((size_t)n*8+2); int *ln=malloc(((size_t)n+2)*2*sizeof(int)),*un=malloc(((size_t)n+2)*sizeof(int)),nl=0,bn=0; for (int i=0;i<n+2;i++) un[i]=-1;
    int i=0; while (i<n||!nl) { int st=bn,sp=-1,spi=0,w=0; un[nl]=-1;
        for (;i<n;i++) { char c=s[i]; if (!(fl&0x20)&&(c=='\n'||c=='\r')) break; if ((fl&0x20)&&(c=='\n'||c=='\r')) continue;
            if (c=='&'&&!(fl&0x800)) { if (i+1<n&&s[i+1]=='&') i++; else { un[nl]=bn-st; continue; } }
            if (c=='\t') { if (fl&0x40) { int k=8-(bn-st)%8; while (k--) b[bn++]=' '; w=text_w(d,(uint8_t*)b+st,bn-st); continue; } c=' '; }
            int cw=text_w(d,(uint8_t*)&c,1); if ((fl&0x10)&&!(fl&0x20)&&w+cw>W&&bn>st) { if (c==' ') { i++; break; } if (sp>=0) { bn=sp; i=spi+1; } break; }
            if (c==' ') sp=bn,spi=i; b[bn++]=c; w+=cw; }
        ln[nl*2]=st; ln[nl*2+1]=bn; mw=MAX(mw,text_w(d,(uint8_t*)b+st,bn-st)); nl++;
        if (i<n&&(s[i]=='\r'||s[i]=='\n')&&!(fl&0x20)) { if (s[i]=='\r'&&i+1<n&&s[i+1]=='\n') i++; i++; if (i>=n) break; } }
    int hgt=nl*lh;
    if (fl&0x400) { r->r=r->l+mw; if (!(fl&0x20)||!(fl&12)) r->b=r->t+hgt; }
    else { if ((fl&0x20)&&(fl&4)) y=r->t+(r->b-r->t-lh)/2; else if ((fl&0x20)&&(fl&8)) y=r->b-lh; int al=d->align; d->align=0;
        for (int k=0;k<nl;k++,y+=lh) { int a=ln[k*2],e=ln[k*2+1],w=text_w(d,(uint8_t*)b+a,e-a),x=r->l; if (fl&1) x+=(W-w)/2; else if (fl&2) x=r->r-w;
            text_out(d,x,y,fl&0x100?0:4,r,(uint8_t*)b+a,e-a,0); if (un[k]>=0&&un[k]<e-a) { int ux=x+text_w(d,(uint8_t*)b+a,un[k]),uw=text_w(d,(uint8_t*)b+a+un[k],1); gdi_line(hdc,ux,y+font_real(d->hfont)->font.asc+1,ux+uw-2,y+font_real(d->hfont)->font.asc+1,d->text); } }
        d->align=al; }
    free(b); free(ln); free(un); return hgt;
}
S(DrawTextA) { R r=r_get(A32(3)); int h=gdi_drawtext(A32(0),ASTR(1),(int)A32(2),&r,A32(4)); if (A32(4)&0x400) r_put(A32(3),r); RET(h,5); }
static int tabbed(DC *d,int x,int y,const uint8_t *s,int n,int nt,uint32_t tabs,int org,int draw) {
    int w=0,a=0; for (int i=0;i<=n;i++) if (i==n||s[i]=='\t') { if (draw) text_out(d,x+w,y,0,NULL,s+a,i-a,0); w+=text_w(d,s+a,i-a); a=i+1;
        if (i<n) { int pos=x+w-org,t=0,k; for (k=0;k<nt;k++) { t=(int)MEM32(tabs+4u*(uint32_t)k); if (nt>1&&abs(t)>pos) break; } if (nt==1||k==nt) { int q=nt==1?MAX(1,abs((int)MEM32(tabs))):8*font_real(d->hfont)->font.avg; t=(pos/q+1)*q; } w=abs(t)+org-x; } }
    return w; }
S(TabbedTextOutA) { DC *d=dc_get(A32(0)); int w=d?tabbed(d,(int)A32(1),(int)A32(2),APTR(3),(int)A32(4),(int)A32(5),A32(6),(int)A32(7),1):0; RET((uint32_t)w|(uint32_t)gdi_font_h(A32(0))<<16,8); }
S(GetTabbedTextExtentA) { DC *d=dc_get(A32(0)); int w=d?tabbed(d,0,0,APTR(1),(int)A32(2),(int)A32(3),A32(4),0,0):0; RET((uint32_t)w|(uint32_t)gdi_font_h(A32(0))<<16,5); }
S(GrayStringA) { DC *d=dc_get(A32(0)); if (d) { uint32_t o=d->text; d->text=0x808080; const char *s=ASTR(3); if (s&&!A32(2)) gdi_text(A32(0),(int)A32(5),(int)A32(6),s,A32(4)?(int)A32(4):-1); d->text=o; } RET(1,9); }

/* ------------------------------------------------------------ selecting, state */
uint32_t gdi_select(uint32_t hdc,uint32_t h) {
    DC *d=dc_get(hdc); Obj *o=o_get(h,0); uint32_t p=0; if (!d||!o) return 0;
    switch (o->type) { case O_PEN: p=d->hpen; d->hpen=h; break; case O_BRUSH: p=d->hbr; d->hbr=h; break; case O_FONT: p=d->hfont; d->hfont=h; break;
    case O_BITMAP: if (d->s==&g_screen) return 0; p=d->hbm; d->hbm=h; d->s=&o->bm; rg_set(&d->vis,(R){0,0,o->bm.w,o->bm.h}); dc_clip(d); break;
    case O_RGN: rg_copy(&d->user,&o->rg); d->has_user=1; dc_clip(d); return 2; }
    return p;
}
S(SelectObject) { RET(gdi_select(A32(0),A32(1)),2); }
S(DeleteObject) { uint32_t h=A32(0); Obj *o=o_get(h,0); if (!o||o->stock||o->type==O_DC) RET(o!=NULL,1);
    for (int i=0;i<g_no;i++) if (g_o[i]&&g_o[i]->type==O_DC) { DC *d=g_o[i]->dc; if (d->hbm==h) { d->hbm=g_monobm; d->s=&o_get(g_monobm,O_BITMAP)->bm; } if (d->hpen==h) d->hpen=g_stock[7]; if (d->hbr==h) d->hbr=g_stock[0]; if (d->hfont==h) d->hfont=g_stock[13]; if (d->hpal==h) d->hpal=g_stock[15]; }
    if (o->type==O_BITMAP) { free(o->bm.own); if (o->bm.va) hle_heap_free(hle_ptr(o->bm.va)); } else if (o->type==O_RGN) rg_free(&o->rg); else if (o->type==O_FONT&&o->font.g) { for (int i=0;i<256;i++) free(o->font.g[i].bits); free(o->font.g); }
    g_o[(h-HBASE)/4]=NULL; free(o); RET(1,1); }
S(GetStockObject) { uint32_t i=A32(0); RET(i<20?g_stock[i]:0,1); }
S(GetCurrentObject) { DC *d=dc_get(A32(0)); uint32_t r=0; if (d) switch (A32(1)) { case 1: r=d->hpen; break; case 2: r=d->hbr; break; case 5: r=d->hpal; break; case 6: r=d->hfont; break; case 7: r=d->hbm; } RET(r,2); }
S(GetObjectType) { Obj *o=o_get(A32(0),0); static const uint8_t m[]={0,1,2,3,7,6,5,8}; uint32_t r=o?m[o->type]:0; if (r==3&&o->dc->s!=&g_screen) r=10; RET(r,1); }
S(GetObjectA) { Obj *o=o_get(A32(0),0); uint32_t n=A32(1),p=A32(2); uint8_t b[84]; uint32_t sz=0; memset(b,0,sizeof b); uint32_t *v=(uint32_t*)b; if (!o) RET(0,3);
    switch (o->type) { case O_BITMAP: v[1]=(uint32_t)o->bm.w; v[2]=(uint32_t)o->bm.h; v[3]=(uint32_t)(o->bm.va?abs(o->bm.stride):((o->bm.w*o->bm.bpp+15)/16)*2); v[4]=1u|(uint32_t)o->bm.bpp<<16; v[5]=o->bm.va; sz=24; if (o->bm.va&&n>=84) { v[6]=40; v[7]=v[1]; v[8]=(uint32_t)(o->bm.stride<0?o->bm.h:-o->bm.h); v[9]=v[4]; v[11]=(uint32_t)o->bm.secsize; sz=84; } break;
    case O_PEN: v[0]=(uint32_t)o->pen.style; v[1]=(uint32_t)o->pen.width; v[3]=o->pen.color; sz=16; break; case O_BRUSH: v[0]=(uint32_t)o->br.style; v[1]=o->br.color; v[2]=(uint32_t)o->br.hatch; sz=12; break;
    case O_FONT: memcpy(b,o->font.lf,60); sz=60; break; case O_PAL: *(uint16_t*)b=(uint16_t)o->pal.n; sz=2; break; }
    if (!p) RET(sz,3); sz=MIN(sz,n); memcpy(hle_ptr(p),b,sz); RET(sz,3); }
S(CreateCompatibleDC) { uint32_t h=dc_new(); DC *d=dc_get(h); d->hbm=g_monobm; d->s=&o_get(g_monobm,O_BITMAP)->bm; rg_set(&d->vis,(R){0,0,1,1}); dc_clip(d); DC *q=dc_get(A32(0)); if (q) d->hpal=q->hpal; RET(h,1); }
S(CreateDCA) { Rgn v={0}; rg_set(&v,(R){0,0,g_sw,g_sh}); uint32_t h=gdi_window_dc(0,0,0,&v); rg_free(&v); RET(strcasecmp(A32(0)?ASTR(0):"","DISPLAY")?0:h,4); }
S(DeleteDC) { gdi_free_dc(A32(0)); RET(1,1); }
S(SaveDC) { DC *d=dc_get(A32(0)); if (!d) RET(0,1); DC *c=malloc(sizeof *c); *c=*d; memset(&c->vis,0,sizeof(Rgn)*3); rg_copy(&c->user,&d->user); d->saved=c; RET(++d->nsaved,1); }
S(RestoreDC) { DC *d=dc_get(A32(0)); int n=(int)A32(1); if (!d||!d->nsaved) RET(0,2); if (n<0) n=d->nsaved+n+1; if (n<1||n>d->nsaved) RET(0,2);
    while (d->nsaved>=n) { DC *c=d->saved; DC k=*d; *d=*c; d->vis=k.vis; d->clip=k.clip; rg_free(&k.user); d->ox=k.ox; d->oy=k.oy; d->nsaved=k.nsaved-1; free(c);
        if (d->hbm) { Obj *b=o_get(d->hbm,O_BITMAP); d->s=b?&b->bm:&o_get(g_monobm,O_BITMAP)->bm; rg_set(&d->vis,(R){0,0,d->s->w,d->s->h}); } }
    dc_clip(d); RET(1,2); }
void gdi_colors(uint32_t h,uint32_t t,uint32_t b,int m) { DC *d=dc_get(h); if (d) { d->text=t; d->bk=b; d->bkmode=m; } }
#define GETSET(N,f) S(Set##N) { DC *d=dc_get(A32(0)); uint32_t o=0; if (d) { o=(uint32_t)d->f; d->f=A32(1); } RET(o,2); } S(Get##N) { DC *d=dc_get(A32(0)); RET(d?d->f:0,1); }
GETSET(TextColor,text) GETSET(BkColor,bk) GETSET(BkMode,bkmode) GETSET(TextAlign,align) GETSET(ROP2,rop2) GETSET(StretchBltMode,smode) GETSET(PolyFillMode,polyfill)
S(SetTextCharacterExtra) { DC *d=dc_get(A32(0)); uint32_t o=0; if (d) o=(uint32_t)d->extra,d->extra=(int)A32(1); RET(o,2); }
static void out2(uint32_t p,int a,int b) { if (p) MEM32(p)=(uint32_t)a,MEM32(p+4)=(uint32_t)b; }
S(SetBrushOrgEx) { DC *d=dc_get(A32(0)); if (d) { out2(A32(3),d->box,d->boy); d->box=(int)A32(1); d->boy=(int)A32(2); } RET(1,4); }
S(SetMapMode) { DC *d=dc_get(A32(0)); uint32_t o=1; if (d) { o=(uint32_t)d->mm; int m=d->mm=(int)A32(1); static const int U[6]={0,0,254,2540,100,1000}; if (m==1) d->wex=d->wey=d->vex=d->vey=1; else if (m>=2&&m<=5) { d->wex=U[m]; d->wey=-U[m]; d->vex=d->vey=m<=3?96*(m==2?1:1):96; if (m==2||m==3) { d->wex=m==2?254:2540; d->wey=-d->wex; } } else if (m==6) d->wex=1440,d->wey=-1440,d->vex=d->vey=96; } RET(o,2); }
S(GetMapMode) { DC *d=dc_get(A32(0)); RET(d?d->mm:0,1); }
#define XY(N,a,b,guard) S(Set##N) { DC *d=dc_get(A32(0)); if (d) { out2(A32(3),d->a,d->b); if (guard) { d->a=(int)A32(1); d->b=(int)A32(2); } } RET(1,4); } S(Get##N) { DC *d=dc_get(A32(0)); if (d) out2(A32(1),d->a,d->b); RET(1,2); }
XY(WindowOrgEx,wox,woy,1) XY(ViewportOrgEx,vox,voy,1) XY(WindowExtEx,wex,wey,d->mm>=7) XY(ViewportExtEx,vex,vey,d->mm>=7)
S(OffsetWindowOrgEx) { DC *d=dc_get(A32(0)); if (d) { out2(A32(3),d->wox,d->woy); d->wox+=(int)A32(1); d->woy+=(int)A32(2); } RET(1,4); }
S(OffsetViewportOrgEx) { DC *d=dc_get(A32(0)); if (d) { out2(A32(3),d->vox,d->voy); d->vox+=(int)A32(1); d->voy+=(int)A32(2); } RET(1,4); }
S(ScaleWindowExtEx) { DC *d=dc_get(A32(0)); if (d) { out2(A32(5),d->wex,d->wey); if (d->mm>=7&&A32(2)&&A32(4)) d->wex=d->wex*(int)A32(1)/(int)A32(2),d->wey=d->wey*(int)A32(3)/(int)A32(4); } RET(1,6); }
S(ScaleViewportExtEx) { DC *d=dc_get(A32(0)); if (d) { out2(A32(5),d->vex,d->vey); if (d->mm>=7&&A32(2)&&A32(4)) d->vex=d->vex*(int)A32(1)/(int)A32(2),d->vey=d->vey*(int)A32(3)/(int)A32(4); } RET(1,6); }
S(GetCurrentPositionEx) { DC *d=dc_get(A32(0)); if (d) out2(A32(1),d->cx,d->cy); RET(1,2); }
S(LPtoDP) { DC *d=dc_get(A32(0)); if (d) for (uint32_t i=0;i<A32(2);i++) { uint32_t p=A32(1)+8*i; MEM32(p)=(uint32_t)(LX(d,(int)MEM32(p))-d->ox); MEM32(p+4)=(uint32_t)(LY(d,(int)MEM32(p+4))-d->oy); } RET(1,3); }
static int DX(DC *d,int x) { return dv(x-d->vox,d->wex,d->vex)+d->wox; } static int DY(DC *d,int y) { return dv(y-d->voy,d->wey,d->vey)+d->woy; }
S(DPtoLP) { DC *d=dc_get(A32(0)); if (d) for (uint32_t i=0;i<A32(2);i++) { uint32_t p=A32(1)+8*i; MEM32(p)=(uint32_t)DX(d,(int)MEM32(p)); MEM32(p+4)=(uint32_t)DY(d,(int)MEM32(p+4)); } RET(1,3); }

/* ------------------------------------------------------------ clipping */
static int cplx(const Rgn *g) { return g->n==0?1:g->n==1?2:3; }
static void need_user(DC *d) { if (!d->has_user) { rg_copy(&d->user,&d->vis); rg_off(&d->user,-d->ox,-d->oy); d->has_user=1; } }
static R LRd(DC *d,int base) { return r_off(LR(d,(R){(int)A32(base),(int)A32(base+1),(int)A32(base+2),(int)A32(base+3)}),-d->ox,-d->oy); }
S(IntersectClipRect) { DC *d=dc_get(A32(0)); if (!d) RET(0,5); need_user(d); rg_and(&d->user,LRd(d,1)); dc_clip(d); RET(cplx(&d->clip),5); }
S(ExcludeClipRect) { DC *d=dc_get(A32(0)); if (!d) RET(0,5); need_user(d); rg_sub(&d->user,LRd(d,1)); dc_clip(d); RET(cplx(&d->clip),5); }
S(OffsetClipRgn) { DC *d=dc_get(A32(0)); if (!d) RET(0,3); if (d->has_user) rg_off(&d->user,(int)A32(1),(int)A32(2)); dc_clip(d); RET(cplx(&d->clip),3); }
S(SelectClipRgn) { DC *d=dc_get(A32(0)); Obj *o=o_get(A32(1),O_RGN); if (!d) RET(0,2); if (o) { rg_copy(&d->user,&o->rg); d->has_user=1; } else d->has_user=0; dc_clip(d); RET(cplx(&d->clip),2); }
static void comb(Rgn *a,const Rgn *b,int m) { if (m==1) rg_andrg(a,b); else if (m==2) rg_addrg(a,b); else if (m==4) rg_subrg(a,b); else if (m==5) rg_copy(a,b); else if (m==3) { Rgn x={0}; rg_copy(&x,a); rg_andrg(&x,b); rg_addrg(a,b); rg_subrg(a,&x); rg_free(&x); } }
S(ExtSelectClipRgn) { DC *d=dc_get(A32(0)); Obj *o=o_get(A32(1),O_RGN); if (!d) RET(0,3); if (!o) d->has_user=0; else { need_user(d); comb(&d->user,&o->rg,(int)A32(2)); } dc_clip(d); RET(cplx(&d->clip),3); }
S(GetClipRgn) { DC *d=dc_get(A32(0)); Obj *o=o_get(A32(1),O_RGN); if (!d||!o||!d->has_user) RET(0,2); rg_copy(&o->rg,&d->user); RET(1,2); }
S(GetClipBox) { DC *d=dc_get(A32(0)); if (!d) RET(0,2); R b=r_off(rg_box(&d->clip),-d->ox,-d->oy); if (d->clip.n) { b.l=DX(d,b.l); b.r=DX(d,b.r); b.t=DY(d,b.t); b.b=DY(d,b.b); } else b=(R){0,0,0,0}; r_put(A32(1),b); RET(cplx(&d->clip),2); }
S(RectVisible) { DC *d=dc_get(A32(0)); int v=0; if (d) { R r=LR(d,r_get(A32(1))); for (int i=0;i<d->clip.n;i++) v|=!r_empty(r_and(r,d->clip.r[i])); } RET(v,2); }
S(PtVisible) { DC *d=dc_get(A32(0)); int v=0; if (d) for (int i=0;i<d->clip.n;i++) v|=r_has(d->clip.r[i],LX(d,(int)A32(1)),LY(d,(int)A32(2))); RET(v,3); }
static uint32_t mk_rgn(R r) { uint32_t h=o_new(O_RGN); rg_set(&o_get(h,O_RGN)->rg,r); return h; }
S(CreateRectRgn) { RET(mk_rgn((R){(int)A32(0),(int)A32(1),(int)A32(2),(int)A32(3)}),4); }
S(CreateRectRgnIndirect) { RET(mk_rgn(r_get(A32(0))),1); }
S(SetRectRgn) { Obj *o=o_get(A32(0),O_RGN); if (o) rg_set(&o->rg,(R){(int)A32(1),(int)A32(2),(int)A32(3),(int)A32(4)}); RET(1,5); }
S(CombineRgn) { Obj *o=o_get(A32(0),O_RGN),*a=o_get(A32(1),O_RGN),*b=o_get(A32(2),O_RGN); if (!o||!a) RET(0,4); Rgn t={0}; rg_copy(&t,&a->rg); if (b&&A32(3)!=5) comb(&t,&b->rg,(int)A32(3)); rg_free(&o->rg); o->rg=t; RET(cplx(&t),4); }
S(GetDeviceCaps) { uint32_t r=0; switch (A32(1)) { case 0: r=0x400; break; case 2: r=1; break; case 4: r=(uint32_t)(g_sw*254/960); break; case 6: r=(uint32_t)(g_sh*254/960); break; case 8: case 118: r=(uint32_t)g_sw; break; case 10: case 117: r=(uint32_t)g_sh; break;
    case 12: r=8; break; case 14: r=1; break; case 16: r=~0u; break; case 18: r=100; break; case 24: r=20; break; case 28: r=0x1ff; break; case 30: case 32: r=0xfe; break; case 34: r=0x7807; break; case 36: r=1; break; case 38: r=0x7F99; break; case 40: case 42: r=36; break; case 44: r=51; break; case 88: case 90: r=96; break; case 104: r=256; break; case 106: r=20; break; case 108: r=18; break; } RET(r,2); }

STUB(Escape,0,5) STUB(StartDocA,-1,2) STUB(EndDoc,-1,1) STUB(StartPage,-1,1) STUB(EndPage,-1,1) STUB(AbortDoc,-1,1) STUB(SetAbortProc,-1,2)
STUB(SetTextJustification,1,3) STUB(ArcTo,1,9) STUB(SetArcDirection,1,2) STUB(SetMapperFlags,0,2) STUB(SetColorAdjustment,1,2) STUB(PolyDraw,1,4) STUB(PolyBezierTo,1,3) STUB(SelectClipPath,1,2)
STUB(EnumMetaFile,0,4) STUB(PlayMetaFile,0,2) STUB(PlayMetaFileRecord,0,4)

static void statics(void) { for (int i=0;i<10;i++) { g_sysbase[i]=g_syspal[i]=STAT[i]; g_sysbase[246+i]=g_syspal[246+i]=STAT[10+i]; } }
void gdi_resize(int w,int h) { uint8_t *n=calloc(1,(size_t)w*(size_t)h); for (int y=0;g_fb&&y<MIN(h,g_sh);y++) memcpy(n+(size_t)y*(size_t)w,g_fb+(size_t)y*(size_t)g_sw,(size_t)MIN(w,g_sw)); free(g_fb); g_fb=n; g_sw=w; g_sh=h; g_screen.w=w; g_screen.h=h; g_screen.stride=w; g_screen.top=n; g_screen.bpp=8; g_fb_dirty=1; }
void gdi_init(int w,int h) {
    gdi_resize(w,h); for (int i=10;i<246;i++) { int k=i-10; g_sysbase[i]=g_syspal[i]=(uint32_t)((k%6)*51)<<16|(uint32_t)((k/6%6)*51)<<8|(uint32_t)((k/36)*36); } statics();
    static const uint32_t B[5]={0xFFFFFF,0xC0C0C0,0x808080,0x404040,0}; for (int i=0;i<5;i++) g_stock[i]=mk_brush(0,B[i],0); g_stock[5]=mk_brush(1,0,0);
    g_stock[6]=mk_pen(0,1,0xFFFFFF); g_stock[7]=mk_pen(0,1,0); g_stock[8]=mk_pen(5,1,0);
    g_stock[10]=g_stock[11]=g_stock[16]=gdi_font(-13,400,"Courier New"); g_stock[12]=g_stock[17]=gdi_font(-11,400,"MS Sans Serif"); g_stock[13]=g_stock[14]=gdi_font(-13,700,"System");
    g_stock[15]=o_new(O_PAL); Obj *p=o_get(g_stock[15],O_PAL); p->pal.n=20; for (int i=0;i<20;i++) p->pal.e[i]=STAT[i],p->pal.map[i]=(uint8_t)(i<10?i:i+236);
    for (int i=0;i<20;i++) if (o_get(g_stock[i],0)) o_get(g_stock[i],0)->stock=1;
    g_monobm=o_new(O_BITMAP); surf_alloc(&o_get(g_monobm,O_BITMAP)->bm,1,1,1); o_get(g_monobm,O_BITMAP)->stock=1;
}
const win32hle_shim shims_gdi[]={ T(CreatePalette),T(SelectPalette),T(RealizePalette),T(AnimatePalette),T(GetPaletteEntries),T(GetSystemPaletteEntries),T(SetSystemPaletteUse),T(GetNearestColor),
 T(CreateBitmap),T(CreateCompatibleBitmap),T(CreateDIBSection),T(SetDIBColorTable),T(GetDIBColorTable),T(BitBlt),T(StretchBlt),T(StretchDIBits),T(PatBlt),T(CreateSolidBrush),T(CreateHatchBrush),T(CreatePatternBrush),T(CreatePen),T(ExtCreatePen),
 T(MoveToEx),T(LineTo),T(PolylineTo),T(Rectangle),T(FillRect),T(FrameRect),T(InvertRect),T(DrawFocusRect),T(GetSysColor),T(CreateFontIndirectA),T(CreateFontA),T(TextOutA),T(ExtTextOutA),T(GetTextExtentPointA),T(GetTextMetricsA),T(GetCharWidthA),T(GetTextFaceA),T(DrawTextA),T(TabbedTextOutA),T(GetTabbedTextExtentA),T(GrayStringA),
 T(SelectObject),T(DeleteObject),T(GetStockObject),T(GetCurrentObject),T(GetObjectType),T(GetObjectA),T(CreateCompatibleDC),T(CreateDCA),T(DeleteDC),T(SaveDC),T(RestoreDC),
 T(SetTextColor),T(GetTextColor),T(SetBkColor),T(GetBkColor),T(SetBkMode),T(GetBkMode),T(SetTextAlign),T(GetTextAlign),T(SetROP2),T(GetROP2),T(SetStretchBltMode),T(GetStretchBltMode),T(SetPolyFillMode),T(GetPolyFillMode),T(SetTextCharacterExtra),T(SetBrushOrgEx),T(SetMapMode),T(GetMapMode),
 T(SetWindowOrgEx),T(GetWindowOrgEx),T(SetViewportOrgEx),T(GetViewportOrgEx),T(SetWindowExtEx),T(GetWindowExtEx),T(SetViewportExtEx),T(GetViewportExtEx),T(OffsetWindowOrgEx),T(OffsetViewportOrgEx),T(ScaleWindowExtEx),T(ScaleViewportExtEx),T(GetCurrentPositionEx),T(LPtoDP),T(DPtoLP),
 T(IntersectClipRect),T(ExcludeClipRect),T(OffsetClipRgn),T(SelectClipRgn),T(ExtSelectClipRgn),T(GetClipRgn),T(GetClipBox),T(RectVisible),T(PtVisible),T(CreateRectRgn),T(CreateRectRgnIndirect),T(SetRectRgn),T(CombineRgn),T(GetDeviceCaps),
 T(Escape),T(StartDocA),T(EndDoc),T(StartPage),T(EndPage),T(AbortDoc),T(SetAbortProc),T(SetTextJustification),T(ArcTo),T(SetArcDirection),T(SetMapperFlags),T(SetColorAdjustment),T(PolyDraw),T(PolyBezierTo),T(SelectClipPath),T(EnumMetaFile),T(PlayMetaFile),T(PlayMetaFileRecord),{0,0} };
