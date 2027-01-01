/* user.h - shared by user.c (windows) and ctrl.c (the standard controls). */
#ifndef USER_H
#define USER_H
#include "win.h"
#include <ctype.h>
#include <math.h>
#define WS_CHILD 0x40000000u
#define WS_VISIBLE 0x10000000u
#define WS_DISABLED 0x08000000u
#define WS_CLIPSIBLINGS 0x04000000u
#define WS_CLIPCHILDREN 0x02000000u
#define WS_VSCROLL 0x00200000u
#define WS_HSCROLL 0x00100000u
#define WS_SYSMENU 0x00080000u
#define WS_THICKFRAME 0x00040000u
#define WS_GROUP 0x00020000u
#define WS_TABSTOP 0x00010000u
enum { WM_CREATE=1, WM_DESTROY=2, WM_SIZE=5, WM_ACTIVATE=6, WM_SETFOCUS=7, WM_KILLFOCUS=8, WM_SETTEXT=0xC, WM_GETTEXT=0xD, WM_GETTEXTLENGTH=0xE, WM_PAINT=0xF, WM_CLOSE=0x10, WM_QUIT=0x12, WM_ERASEBKGND=0x14,
  WM_SETCURSOR=0x20, WM_MOUSEACTIVATE=0x21, WM_SETFONT=0x30, WM_GETFONT=0x31, WM_NCCREATE=0x81, WM_NCDESTROY=0x82, WM_NCCALCSIZE=0x83, WM_NCHITTEST=0x84, WM_NCPAINT=0x85, WM_NCACTIVATE=0x86, WM_GETDLGCODE=0x87,
  WM_KEYDOWN=0x100, WM_KEYUP=0x101, WM_CHAR=0x102, WM_COMMAND=0x111, WM_TIMER=0x113, WM_MOUSEMOVE=0x200, WM_MOUSEWHEEL=0x20A };
enum { K_NONE, K_BUTTON, K_STATIC, K_EDIT, K_LIST, K_COMBO, K_SCROLL };
typedef struct { int min, max, pos, page, trk, trkon; } SB;
typedef struct W {
    uint32_t h; struct W *par, *own, *child, *next; int cls, kind;
    uint32_t proc, style, ex, id, inst, user, menu; uint8_t xb[64]; int nxb;
    R r, c; char *text; Rgn upd; int erase, ncd; char pn[8][64]; uint32_t pv[8]; SB sb[2];
    R norm; int nca; int isdlg, ended; uint32_t dlg[3], result, font, defid, savef; void *ctl;
} W;
extern W *g_desk, *g_frame;
W *wget(uint32_t h); int w_vis(W *w);
uint32_t dc_open(W *w, int kind, Rgn *clip); void dc_close(uint32_t h);
void inval(W *w, const R *r, int erase); void update_now(W *w, int kids); int track(uint32_t *m, int *x, int *y);
uint32_t send_str(uint32_t h, uint32_t m, uint32_t wp, const char *s);
void set_pos(W *w, uint32_t after, int x, int y, int cx, int cy, uint32_t fl); void set_focus(uint32_t h); uint32_t user_focus(void);
W *w_create(uint32_t ex, uint32_t cn, uint32_t nm, uint32_t st, int x, int y, int cx, int cy, uint32_t par, uint32_t menu, uint32_t inst, uint32_t param); void w_destroy(W *w);
uint32_t def_proc(W *w, uint32_t m, uint32_t wp, uint32_t lp); uint32_t dlg_proc(W *w, uint32_t m, uint32_t wp, uint32_t lp);
R sb_rect(W *w, int bar); void sb_draw(uint32_t dc, R r, int vert, SB *s, int dis); int sb_part(R r, int vert, SB *s, int x, int y); int sb_thumb(R r, int vert, SB *s); void sb_redraw(W *w, int bar);
void scroll_track(W *w, int bar, R r, int vert, int sx, int sy, uint32_t to);
uint32_t cur_sys(int id); void cur_set(uint32_t h); int icon_draw(uint32_t dc, uint32_t h, int x, int y); uint32_t icon_load(uint32_t m, uint32_t n); uint32_t menu_load(uint32_t mod, uint32_t nm);
int ctl_kind(const char *cls); void ctl_free(W *w); void ctl_init(void); void cls_builtin(const char *n, const char *proc, uint32_t cur, uint32_t style);
#endif
