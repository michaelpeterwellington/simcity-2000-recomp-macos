/* win.h - shared between the Mac windowing (user.c), drawing (gdi.c) and host (main.c, mac.m). */
#ifndef WIN_H
#define WIN_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "win32hle.h"

#define S(n) static void s_##n(void)
#define T(n) { #n, s_##n }
#undef STUB
#define STUB(n, ret, argc) static void s_##n(void) { RET(ret, argc); }
#undef MIN
#undef MAX
#define MIN(a,b) ((a)<(b)?(a):(b))
#define MAX(a,b) ((a)>(b)?(a):(b))

typedef struct { int l, t, r, b; } R;
typedef struct { int n, cap; R *r; } Rgn;            /* disjoint rectangles */
static inline int r_empty(R a) { return a.l >= a.r || a.t >= a.b; }
static inline R   r_and(R a, R b) { R c = { MAX(a.l,b.l), MAX(a.t,b.t), MIN(a.r,b.r), MIN(a.b,b.b) }; return c; }
static inline R   r_off(R a, int x, int y) { R c = { a.l+x, a.t+y, a.r+x, a.b+y }; return c; }
static inline int r_has(R a, int x, int y) { return x >= a.l && x < a.r && y >= a.t && y < a.b; }
static inline R   r_get(uint32_t va) { R c = { (int)MEM32(va), (int)MEM32(va+4), (int)MEM32(va+8), (int)MEM32(va+12) }; return c; }
static inline void r_put(uint32_t va, R c) { MEM32(va)=(uint32_t)c.l; MEM32(va+4)=(uint32_t)c.t; MEM32(va+8)=(uint32_t)c.r; MEM32(va+12)=(uint32_t)c.b; }

void rg_clear(Rgn *g);  void rg_free(Rgn *g);  void rg_set(Rgn *g, R r);  void rg_copy(Rgn *d, const Rgn *s);
void rg_sub(Rgn *g, R r);  void rg_and(Rgn *g, R r);  void rg_add(Rgn *g, R r);  void rg_off(Rgn *g, int x, int y);
void rg_andrg(Rgn *g, const Rgn *o);  void rg_addrg(Rgn *g, const Rgn *o);  void rg_subrg(Rgn *g, const Rgn *o);
R    rg_box(const Rgn *g);

/* gdi.c */
extern int g_sw, g_sh;                               /* the emulated display */
extern uint8_t *g_fb;                                /* its 8-bit pixels, g_sw wide */
extern uint32_t g_syspal[256];                       /* 0x00RRGGBB */
extern int g_fb_dirty;
void     gdi_init(int w, int h);
void     gdi_resize(int w, int h);
uint32_t gdi_window_dc(uint32_t hwnd, int ox, int oy, Rgn *vis);
void     gdi_set_vis(uint32_t hdc, int ox, int oy, Rgn *vis);
void     gdi_free_dc(uint32_t hdc);
uint32_t gdi_dc_hwnd(uint32_t hdc);
uint32_t gdi_solid(uint32_t colorref);               /* a cached system brush */
void     gdi_fill(uint32_t hdc, R r, uint32_t hbrush);
void     gdi_frame(uint32_t hdc, R r, uint32_t hbrush);
void     gdi_edge(uint32_t hdc, R r, int kind);      /* 0 raised button, 1 pressed, 2 sunken field, 3 etched, 4 raised thin */
void     gdi_line(uint32_t hdc, int x0, int y0, int x1, int y1, uint32_t color);
uint32_t gdi_select(uint32_t hdc, uint32_t obj);
void     gdi_colors(uint32_t hdc, uint32_t text, uint32_t bk, int mode);
int      gdi_text(uint32_t hdc, int x, int y, const char *s, int n);
int      gdi_text_w(uint32_t hdc, const char *s, int n);
int      gdi_font_h(uint32_t hdc);
int      gdi_drawtext(uint32_t hdc, const char *s, int n, R *r, uint32_t fl);
uint32_t gdi_font(int height, int weight, const char *face);
void     gdi_blit_bitmap(uint32_t hdc, int x, int y, uint32_t hbm);
void     gdi_blit_keyed(uint32_t hdc, int x, int y, uint32_t hbm, int sx, int w, uint32_t key);
int      gdi_bitmap_size(uint32_t hbm, int *w, int *h);
uint32_t gdi_load_bitmap(uint32_t hmod, uint32_t name);
uint32_t sys_color(int i);
uint32_t sys_brush(int i);
extern const win32hle_shim shims_gdi[];

/* user.c */
extern const win32hle_shim shims_user[];
void     user_init(void);
void     user_screen_resized(void);
uint32_t user_send(uint32_t h, uint32_t m, uint32_t w, uint32_t l);
void     user_post(uint32_t h, uint32_t m, uint32_t w, uint32_t l);
void     user_mouse(uint32_t msg, int x, int y, int wheel);
void     user_key(int down, uint32_t vk, uint32_t scan, int ch);
uint32_t user_frame(void);
int      user_msgbox(const char *text, const char *title, uint32_t flags);
void     user_dump(void);
void     user_press(uint32_t id);                    /* tests: click a control of the active window */
void     user_activate_app(int on);

/* main.c: the host */
extern int g_headless, g_trace;
void     host_pump(void);                            /* Mac events in, picture out */
void     host_present_soon(void);
void     host_wait(int ms);
void     host_title(const char *t);
uint32_t host_ms(void);
void     host_set_cursor(uint32_t key, int w, int h, int hx, int hy, const uint32_t *argb);   /* key 0 arrow, 1 wait, ... */
void     host_show_cursor(int on);
void     host_warp(int x, int y);

/* mac.m: native menus, file dialogs, music */
typedef struct MItem { uint32_t id, flags; char *text; struct Menu *sub; } MItem;
typedef struct Menu { uint32_t h; int n; MItem *it; int popup; } Menu;
Menu    *menu_get(uint32_t h);
void     menu_about_to_show(Menu *m);                /* user.c: WM_INITMENUPOPUP */
void     menu_chosen(uint32_t id);
void     host_largest(int *w, int *h);   /* the biggest the window can get, in points */
void     user_close_app(void);           /* the window's close button, Cmd-Q */
void     mac_beep(void);
int      mac_install(const char *to);
void     mac_alert(const char *s);
void     mac_init(void);
void     mac_set_menubar(Menu *m);
uint32_t mac_popup(Menu *m, int win_x, int win_y);
int      mac_file_dialog(int save, const char *title, const char *dir, const char *name, const char *ext, char *out, int n);
int      mac_midi_play(const char *path);
void     mac_midi_stop(void);
int      mac_midi_done(void);
extern const win32hle_shim shims_misc[];
void     misc_tick(void);
#endif
