/*
 * user.c - USER32: windows that really draw, on gdi.c's 256-colour screen.
 *
 * The whole Windows desktop is one Mac window. The game's main frame fills it
 * and has no caption or menu of its own (the Mac window and menu bar are
 * those); everything else (toolbars, dialogs, maps, graphs) is drawn in it
 * with Windows 95's frames. Controls are in ctrl.c.
 */
#include "user.h"

W *g_desk, *g_frame; static W *g_w[8192]; static int g_wn = 1;
static uint32_t g_focus, g_active, g_capture, g_cursor; int g_mx, g_my; static uint8_t g_key[256], g_akey[256];
static int g_cursor_count;
#define HW 0x00100000u
W *wget(uint32_t h) { uint32_t i = (h - HW) / 4; return h >= HW && !(h & 3) && i < 8192 ? g_w[i] : NULL; }
#define WA(i) W *w = wget(A32(i))

/* ------------------------------------------------------------ classes */
typedef struct { char name[64]; uint32_t style, proc, extra, icon, cursor, brush, menu, inst; int atom; } Cls;
static Cls g_cls[256]; static int g_ncls;
static Cls *cls_find(uint32_t n) { for (int i = g_ncls - 1; i >= 0; i--) if (n < 0x10000 ? g_cls[i].atom == (int)n : !strcasecmp(g_cls[i].name, hle_ptr(n))) return &g_cls[i]; return NULL; }
static Cls *cls_add(const char *n, uint32_t style, uint32_t proc, uint32_t extra, uint32_t cursor, uint32_t brush) { Cls *c = &g_cls[g_ncls]; memset(c,0,sizeof *c); snprintf(c->name,64,"%s",n); c->style=style; c->proc=proc; c->extra=extra; c->cursor=cursor; c->brush=brush; c->atom=0xC000+g_ncls++; return c; }
S(RegisterClassA) { uint32_t p=A32(0); char nm[32]; uint32_t n=MEM32(p+36); if (n<0x10000) snprintf(nm,32,"#%u",n); Cls *c=cls_add(n<0x10000?nm:hle_ptr(n),MEM32(p),MEM32(p+4),MEM32(p+12),MEM32(p+24),MEM32(p+28)); c->inst=MEM32(p+16); c->icon=MEM32(p+20); c->menu=MEM32(p+32); RET(c->atom,1); }
S(GetClassInfoA) { uint32_t n=A32(1),p=A32(2); Cls *c=cls_find(n); if (!c) RET(0,3); uint32_t v[10]={c->style,c->proc,0,c->extra,c->inst,c->icon,c->cursor,c->brush,c->menu,n}; for (int i=0;i<10;i++) MEM32(p+4u*(uint32_t)i)=v[i]; RET(1,3); }
S(GetClassNameA) { WA(0); if (!w) RET(0,3); snprintf(ASTR(1),A32(2),"%s",g_cls[w->cls].name); RET(strlen(ASTR(1)),3); }

/* ------------------------------------------------------------ tree, regions */
int w_vis(W *w) { for (; w && w != g_desk; w = w->par) if (!(w->style & WS_VISIBLE)) return 0; return 1; }
static W *w_top(W *w) { while (w && w->par && w->par != g_desk) w = w->par; return w; }
static void unlink_(W *w) { if (!w->par) return; for (W **p=&w->par->child; *p; p=&(*p)->next) if (*p==w) { *p=w->next; break; } w->next=NULL; }
static void link_(W *w, W *after) { /* after NULL: top; (W*)1: bottom */
    W **p=&w->par->child; if (after==(W*)1) while (*p) p=&(*p)->next; else if (after) { while (*p && *p!=after) p=&(*p)->next; if (*p) p=&(*p)->next; }
    else if (!(w->ex&8)) while (*p && ((*p)->ex&8)) p=&(*p)->next;
    w->next=*p; *p=w; }
static void vis_rgn(W *w, int client, Rgn *g) {
    rg_clear(g); if (!w_vis(w)) return; rg_set(g, client ? w->c : w->r);
    for (W *x=w; x && x!=g_desk; x=x->par) { rg_and(g, x->par->c); if (x->par==g_desk || (x->style & WS_CLIPSIBLINGS)) for (W *s=x->par->child; s && s!=x; s=s->next) if (s->style & WS_VISIBLE) rg_sub(g, s->r); }
    if (client && (w->style & WS_CLIPCHILDREN)) for (W *c=w->child; c; c=c->next) if (c->style & WS_VISIBLE) rg_sub(g, c->r);
}
static struct { uint32_t h, hwnd; int kind, own; } g_dc[256];
static void dcs_refresh(void) { for (int i=0;i<256;i++) if (g_dc[i].h && g_dc[i].kind<2) { W *w=wget(g_dc[i].hwnd); Rgn v={0}; if (w) { vis_rgn(w,g_dc[i].kind==0,&v); gdi_set_vis(g_dc[i].h, g_dc[i].kind?w->r.l:w->c.l, g_dc[i].kind?w->r.t:w->c.t, &v); } rg_free(&v); } }
uint32_t dc_open(W *w, int kind, Rgn *clip) { /* kind 0 client, 1 whole window, 2 client for one paint */
    int own = kind==0 && (g_cls[w->cls].style & 0x20);
    if (own) for (int i=0;i<256;i++) if (g_dc[i].h && g_dc[i].own && g_dc[i].hwnd==w->h) return g_dc[i].h;
    Rgn v={0}; vis_rgn(w, kind!=1, &v); if (clip) rg_andrg(&v, clip);
    uint32_t h=gdi_window_dc(w->h, kind==1?w->r.l:w->c.l, kind==1?w->r.t:w->c.t, &v); rg_free(&v);
    for (int i=0;i<256;i++) if (!g_dc[i].h) { g_dc[i].h=h; g_dc[i].hwnd=w->h; g_dc[i].kind=kind; g_dc[i].own=own; return h; }
    fprintf(stderr,"[user] leaked DCs\n"); return h; }
void dc_close(uint32_t h) { for (int i=0;i<256;i++) if (g_dc[i].h==h) { if (g_dc[i].own) return; g_dc[i].h=0; gdi_free_dc(h); return; } }
static void dcs_drop(uint32_t hwnd) { for (int i=0;i<256;i++) if (g_dc[i].h && g_dc[i].hwnd==hwnd) { gdi_free_dc(g_dc[i].h); g_dc[i].h=0; } }
static void inval_rg(W *w, const Rgn *g, int erase, int kids) { /* screen coordinates */
    Rgn a={0}; rg_copy(&a,g); rg_and(&a,w->c);
    if (a.n) { if (kids || !(w->style&WS_CLIPCHILDREN)) for (W *c=w->child;c;c=c->next) if (c->style&WS_VISIBLE) inval_rg(c,&a,1,kids);
        if (w->style&WS_CLIPCHILDREN) for (W *c=w->child;c;c=c->next) if (c->style&WS_VISIBLE) rg_sub(&a,c->r);
        rg_addrg(&w->upd,&a); if (w->upd.n>120) rg_set(&w->upd,rg_box(&w->upd)); if (erase) w->erase=1; }
    Rgn o={0}; rg_copy(&o,g); rg_and(&o,w->r); rg_sub(&o,w->c); if (o.n) w->ncd=1; rg_free(&o); rg_free(&a); }
void inval(W *w, const R *r, int erase) { if (!w || !w_vis(w)) return; Rgn g={0}; rg_set(&g, r ? r_off(*r,w->c.l,w->c.t) : w->c); rg_and(&g,w->c); inval_rg(w,&g,erase,0); rg_free(&g); }
static void expose(Rgn *g) { for (W *w=g_desk->child; w && g->n; w=w->next) if (w->style&WS_VISIBLE) { Rgn a={0}; rg_copy(&a,g); rg_and(&a,w->r); if (a.n) inval_rg(w,&a,1,1); rg_free(&a); rg_sub(g,w->r); } }
static void expose_r(R r) { Rgn g={0}; rg_set(&g,r); expose(&g); rg_free(&g); }

/* ------------------------------------------------------------ calling procedures, hooks */
static struct { int type; uint32_t proc, h; } g_hook[32]; static int g_nhook, g_hookat;
static uint32_t hook_from(int i, int type, int code, uint32_t wp, uint32_t lp) { for (; i>=0; i--) if (g_hook[i].type==type) { int o=g_hookat; g_hookat=i; uint32_t a[3]={(uint32_t)code,wp,lp},r=hle_call_guest(g_hook[i].proc,3,a); g_hookat=o; return r; } return 0; }
static uint32_t hook(int type, int code, uint32_t wp, uint32_t lp) { return hook_from(g_nhook-1,type,code,wp,lp); }
S(SetWindowsHookExA) { static uint32_t n; if (g_nhook>=32) RET(0,4); g_hook[g_nhook].type=(int)A32(0); g_hook[g_nhook].proc=A32(1); g_hook[g_nhook].h=0x00600000u+4*++n; RET(g_hook[g_nhook++].h,4); }
S(UnhookWindowsHookEx) { for (int i=0;i<g_nhook;i++) if (g_hook[i].h==A32(0)) { memmove(g_hook+i,g_hook+i+1,(size_t)(--g_nhook-i)*sizeof *g_hook); RET(1,1); } RET(0,1); }
S(CallNextHookEx) { uint32_t r=g_hookat>0?hook_from(g_hookat-1,g_hook[g_hookat].type,(int)A32(1),A32(2),A32(3)):0; RET(r,4); }
uint32_t call_proc(uint32_t proc, uint32_t h, uint32_t m, uint32_t wp, uint32_t lp) { uint32_t a[4]={h,m,wp,lp}; return proc ? hle_call_guest(proc,4,a) : 0; }
uint32_t user_send(uint32_t h, uint32_t m, uint32_t wp, uint32_t lp) {
    W *w=wget(h); if (!w) return 0;
    if (g_trace>1) fprintf(stderr,"[send] %x %s m=%x w=%x l=%x\n",h,g_cls[w->cls].name,m,wp,lp);
    for (int i=0;i<g_nhook;i++) if (g_hook[i].type==4) { uint32_t k=hle_scratch_mark(),p=hle_scratch(16); MEM32(p)=lp; MEM32(p+4)=wp; MEM32(p+8)=m; MEM32(p+12)=h; hook(4,0,1,p); hle_scratch_release(k); break; }
    return call_proc(w->proc,h,m,wp,lp); }
#define send user_send
uint32_t send_str(uint32_t h, uint32_t m, uint32_t wp, const char *s) { uint32_t k=hle_scratch_mark(),p=hle_scratch_copy(s,(uint32_t)strlen(s)+1),r=send(h,m,wp,p); hle_scratch_release(k); return r; }

/* ------------------------------------------------------------ the message queue */
typedef struct { uint32_t h,m,w,l; int x,y; uint32_t t; int ch; } Msg;
static Msg g_q[1024]; static int g_qn, g_quit; static uint32_t g_quitcode; static Msg g_cur;
typedef struct { uint32_t m; int x,y,k; uint32_t vk,scan; int ch; uint32_t t; } Raw;
static Raw g_raw[256]; static int g_nraw;
static struct { uint32_t h,id,ms,proc,due; } g_tm[128];
void user_post(uint32_t h,uint32_t m,uint32_t w,uint32_t l) { if (g_qn<1024) g_q[g_qn++]=(Msg){h,m,w,l,g_mx,g_my,host_ms(),0}; }
void hle_post_message(uint32_t h,uint32_t m,uint32_t w,uint32_t l) { user_post(h,m,w,l); }
void user_mouse(uint32_t m,int x,int y,int wheel) {
    if (m==WM_MOUSEMOVE && g_nraw && g_raw[g_nraw-1].m==m) { g_raw[g_nraw-1].x=x; g_raw[g_nraw-1].y=y; } else if (g_nraw<256) g_raw[g_nraw++]=(Raw){m,x,y,wheel,0,0,0,host_ms()};
    g_mx=x; g_my=y; if (m==0x201) g_akey[1]=0x81; if (m==0x202) g_akey[1]&=1; if (m==0x204) g_akey[2]=0x81; if (m==0x205) g_akey[2]&=1; }
void user_key(int down,uint32_t vk,uint32_t scan,int ch) { if (g_nraw<256) g_raw[g_nraw++]=(Raw){down?WM_KEYDOWN:WM_KEYUP,0,0,0,vk,scan,ch,host_ms()}; if (down) g_akey[vk&255]=0x81; else g_akey[vk&255]&=1; }
static W *hit(W *p,int x,int y) { /* deepest visible, enabled window; a disabled child falls to its parent */
    for (W *c=p->child;c;c=c->next) if ((c->style&WS_VISIBLE) && r_has(c->r,x,y)) { if ((c->style&WS_DISABLED) && p!=g_desk) continue; if (!r_has(c->c,x,y)||(c->style&WS_DISABLED)) return c; W *d=hit(c,x,y); return d?d:c; } return NULL; }
static uint32_t LP(int x,int y) { return ((uint32_t)x&0xffff)|(uint32_t)y<<16; }
static uint32_t mkstate(void) { return (g_key[1]>>7)|(uint32_t)(g_key[2]>>7)<<1|(uint32_t)(g_key[16]>>7)<<2|(uint32_t)(g_key[17]>>7)<<3; }
static void activate(W *w);
static int raw_to_msg(void) {
    Raw r=g_raw[0]; memmove(g_raw,g_raw+1,(size_t)--g_nraw*sizeof r);
    if (r.m==WM_KEYDOWN||r.m==WM_KEYUP) { int down=r.m==WM_KEYDOWN,was=g_key[r.vk&255]>>7; if (down) g_key[r.vk&255]=(uint8_t)(0x80|((g_key[r.vk&255]^1)&1)); else g_key[r.vk&255]&=1;
        uint32_t t=g_focus?g_focus:g_active; int alt=(g_key[18]&0x80)&&!(g_key[17]&0x80); uint32_t m=(down?WM_KEYDOWN:WM_KEYUP)+(alt||r.vk==18?4:0); if (!t) return 0;
        g_q[g_qn++]=(Msg){t,m,r.vk,1|(r.scan&0xff)<<16|(r.scan&0x100)<<16|(uint32_t)was<<30|(down?0:0x80000000u)|(alt?1u<<29:0),g_mx,g_my,r.t,r.ch}; return 1; }
    if (r.m==0x201) g_key[1]=0x80; if (r.m==0x202) g_key[1]=0; if (r.m==0x204) g_key[2]=0x80; if (r.m==0x205) g_key[2]=0;
    if (r.m==WM_MOUSEWHEEL) { if (g_focus) g_q[g_qn++]=(Msg){g_focus,r.m,(uint32_t)r.k<<16,LP(r.x,r.y),r.x,r.y,r.t,0}; return 1; }
    W *w=wget(g_capture); int ht=1;
    if (!w) { w=hit(g_desk,r.x,r.y); if (!w) return 0;
        if ((w->style&WS_DISABLED)) { if (r.m==0x201) hle_resolve("MessageBeep"); return 0; }
        for (;;) { ht=(int)send(w->h,WM_NCHITTEST,0,LP(r.x,r.y)); if (ht!=-1||w->par==g_desk||!w->par) break; W *s=w->next; for (;s;s=s->next) if ((s->style&(WS_VISIBLE|WS_DISABLED))==WS_VISIBLE && r_has(s->r,r.x,r.y)) break; w=s?s:w->par; }
        int btn=r.m==0x201||r.m==0x204;
        if (btn) { W *t=w_top(w); if (t && t->h!=g_active) { uint32_t a=send(w->h,WM_MOUSEACTIVATE,t->h,(uint32_t)(ht&0xffff)|r.m<<16); if (a!=3&&a!=4) activate(t); if (a==2||a==4) return 0; } else if (t) send(w->h,WM_MOUSEACTIVATE,t->h,(uint32_t)(ht&0xffff)|r.m<<16); }
        if (btn) for (W *t=w;t&&t!=g_desk;t=t->par) if (t->ex&0x40) { uint32_t wh=w->h; send(t->par->h,0x222,t->h,0); if (!wget(wh)) return 0; break; }
        send(w->h,WM_SETCURSOR,w->h,(uint32_t)(ht&0xffff)|r.m<<16); }
    uint32_t m=r.m; static uint32_t lt; static int lx,ly; static uint32_t lm,lh;
    if (m==0x201||m==0x204) { if (r.t-lt<450&&abs(lx-r.x)<4&&abs(ly-r.y)<4&&lm==m&&lh==w->h&&((g_cls[w->cls].style&8)||ht!=1)) { m+=2; lt=0; } else lt=r.t; lx=r.x; ly=r.y; lm=r.m; lh=w->h; }
    if (ht==1) g_q[g_qn++]=(Msg){w->h,m,mkstate(),LP(r.x-w->c.l,r.y-w->c.t),r.x,r.y,r.t,0}; else g_q[g_qn++]=(Msg){w->h,m-0x200+0xA0,(uint32_t)ht,LP(r.x,r.y),r.x,r.y,r.t,0};
    return 1; }
static void paint_nc(W *w) { w->ncd=0; if (w_vis(w)) send(w->h,WM_NCPAINT,1,0); }
static W *paint_find(W *p) { for (W *w=p->child;w;w=w->next) { if (!(w->style&WS_VISIBLE)) continue; if (w->ncd) { paint_nc(w); return paint_find(g_desk); }
        if (w->upd.n) { Rgn v={0}; vis_rgn(w,1,&v); rg_andrg(&v,&w->upd); int n=v.n; rg_free(&v); if (n) return w; rg_clear(&w->upd); w->erase=0; } W *c=paint_find(w); if (c) return c; } return NULL; }
/* 1: a message in g_cur. */
static int get(uint32_t h,uint32_t lo,uint32_t hi,int remove) {
    if (!hi) hi=~0u; host_pump(); misc_tick(); static int depth;
    for (int pass=0;;pass++) {
        for (int i=0;i<g_qn;i++) { W *t=wget(g_q[i].h); if (g_q[i].h&&!t) { memmove(g_q+i,g_q+i+1,(size_t)(--g_qn-i)*sizeof *g_q); i--; continue; }
            int own=!h||g_q[i].h==h; for (W *x=t;x&&!own;x=x->par) own=x->h==h;
            if (own&&g_q[i].m>=lo&&g_q[i].m<=hi) { g_cur=g_q[i]; if (remove) memmove(g_q+i,g_q+i+1,(size_t)(--g_qn-i)*sizeof *g_q); return 1; } }
        if (g_nraw&&pass<300) { int k=g_raw[0].m==WM_KEYDOWN||g_raw[0].m==WM_KEYUP; if (k?(lo<=0x105&&hi>=0x100):(lo<=0x20A&&hi>=0xA0)) { raw_to_msg(); continue; } }
        break; }
    if (g_quit&&!h) { g_cur=(Msg){0,WM_QUIT,g_quitcode,0,g_mx,g_my,host_ms(),0}; if (remove) g_quit=0; return 1; }
    if (lo<=WM_PAINT&&hi>=WM_PAINT&&depth<4) { depth++; W *w=paint_find(g_desk); depth--; if (w&&(!h||w->h==h||1)) { g_cur=(Msg){w->h,WM_PAINT,0,0,g_mx,g_my,host_ms(),0}; return 1; } }
    if (lo<=WM_TIMER&&hi>=WM_TIMER) { uint32_t n=host_ms(); for (int i=0;i<128;i++) if (g_tm[i].ms&&(int)(n-g_tm[i].due)>=0&&(!h||g_tm[i].h==h)) { if (remove) g_tm[i].due=n+g_tm[i].ms; g_cur=(Msg){g_tm[i].h,WM_TIMER,g_tm[i].id,g_tm[i].proc,g_mx,g_my,n,0}; return 1; } }
    return 0; }
static void wait_msg(void) { uint32_t n=host_ms(); int ms=10; for (int i=0;i<128;i++) if (g_tm[i].ms) { int d=(int)(g_tm[i].due-n); if (d<ms) ms=MAX(d,0); } hle_block_begin(); host_wait(ms); hle_block_end(); }
static void put_msg(uint32_t p) { MEM32(p)=g_cur.h; MEM32(p+4)=g_cur.m; MEM32(p+8)=g_cur.w; MEM32(p+12)=g_cur.l; MEM32(p+16)=g_cur.t; MEM32(p+20)=(uint32_t)g_cur.x; MEM32(p+24)=(uint32_t)g_cur.y; }
S(GetMessageA) { uint32_t p=A32(0),h=A32(1),lo=A32(2),hi=A32(3); while (!get(h,lo,hi,1)) wait_msg(); put_msg(p); if (g_nhook) hook(3,0,1,p); RET(MEM32(p+4)!=WM_QUIT,4); }
S(PeekMessageA) { uint32_t p=A32(0); int r=get(A32(1),A32(2),A32(3),(int)A32(4)&1); if (r) { put_msg(p); if (g_nhook) hook(3,0,A32(4)&1,p); } else { static uint32_t last; static int spin; uint32_t n=host_ms(); if (n!=last) last=n,spin=0; if (++spin>40) { hle_block_begin(); host_wait(1); hle_block_end(); } } RET(r,5); }
S(WaitMessage) { while (!get(0,0,0,0)) wait_msg(); RET(1,0); }
static uint32_t dispatch(uint32_t h,uint32_t m,uint32_t w,uint32_t l) { if (m==WM_TIMER&&l) { uint32_t a[4]={h,m,w,host_ms()}; return hle_call_guest(l,4,a); } uint32_t r=send(h,m,w,l); W *x=wget(h); if (m==WM_PAINT&&x) { rg_clear(&x->upd); x->erase=0; } return r; }
S(DispatchMessageA) { uint32_t p=A32(0); RET(dispatch(MEM32(p),MEM32(p+4),MEM32(p+8),MEM32(p+12)),1); }
static void translate(uint32_t h,uint32_t m,uint32_t l) { if ((m==WM_KEYDOWN||m==0x104)&&g_cur.ch) { memmove(g_q+1,g_q,(size_t)g_qn*sizeof *g_q); g_qn++; g_q[0]=(Msg){h,m==0x104?0x106:WM_CHAR,(uint32_t)g_cur.ch,l,g_mx,g_my,host_ms(),0}; g_cur.ch=0; } }
S(TranslateMessage) { uint32_t p=A32(0); translate(MEM32(p),MEM32(p+4),MEM32(p+12)); RET(1,1); }
S(PostMessageA) { user_post(A32(0),A32(1),A32(2),A32(3)); RET(1,4); }
S(SendMessageA) { RET(A32(0)==0xFFFF?0:send(A32(0),A32(1),A32(2),A32(3)),4); }
S(PostQuitMessage) { g_quit=1; g_quitcode=A32(0); RETV(1); }
S(CallWindowProcA) { RET(call_proc(A32(0),A32(1),A32(2),A32(3),A32(4)),5); }
S(GetMessagePos) { RET(LP(g_cur.x,g_cur.y),0); } S(GetMessageTime) { RET(g_cur.t,0); }
STUB(SetMessageQueue,1,1)
S(SetTimer) { uint32_t h=A32(0),id=A32(1),ms=MAX(A32(2),10u),pr=A32(3); int f=-1; static uint32_t nid=0x7000; if (!h) id=++nid; for (int i=0;i<128;i++) { if (g_tm[i].ms&&g_tm[i].h==h&&g_tm[i].id==id) { f=i; break; } if (!g_tm[i].ms&&f<0) f=i; } if (f<0) RET(0,4); g_tm[f].h=h; g_tm[f].id=id; g_tm[f].ms=ms; g_tm[f].proc=pr; g_tm[f].due=host_ms()+ms; RET(id?id:1,4); }
S(KillTimer) { for (int i=0;i<128;i++) if (g_tm[i].ms&&g_tm[i].h==A32(0)&&g_tm[i].id==A32(1)) { g_tm[i].ms=0; RET(1,2); } RET(0,2); }
/* A nested loop's turn (dragging, tracking): everything but input is dispatched; the next raw input comes back. */
int track(uint32_t *m,int *x,int *y) {
    for (;;) { host_pump(); misc_tick();
        if (g_nraw) { Raw r=g_raw[0]; memmove(g_raw,g_raw+1,(size_t)--g_nraw*sizeof r); *m=r.m; if (r.m==WM_KEYDOWN||r.m==WM_KEYUP) { *x=(int)r.vk; *y=0; } else { *x=r.x; *y=r.y; } if (r.m==0x201) g_key[1]=0x80; if (r.m==0x202) g_key[1]=0; if (r.m==0x204) g_key[2]=0x80; if (r.m==0x205) g_key[2]=0; return 1; }
        W *w=paint_find(g_desk); if (w) { dispatch(w->h,WM_PAINT,0,0); continue; }
        wait_msg(); return 0; } }

/* ------------------------------------------------------------ painting */
S(BeginPaint) { WA(0); uint32_t p=A32(1); if (!w) RET(0,2); if (w->ncd) paint_nc(w); Rgn g={0}; rg_copy(&g,&w->upd); rg_clear(&w->upd); int er=w->erase; w->erase=0;
    uint32_t dc=dc_open(w,2,&g); R b=rg_box(&g); rg_free(&g); int left=0; if (er) left=!send(w->h,WM_ERASEBKGND,dc,0);
    memset(hle_ptr(p),0,64); MEM32(p)=dc; MEM32(p+4)=(uint32_t)left; r_put(p+8,r_empty(b)?(R){0,0,0,0}:r_off(b,-w->c.l,-w->c.t)); RET(dc,2); }
S(EndPaint) { dc_close(MEM32(A32(1))); RET(1,2); }
S(GetDC) { W *w=A32(0)?wget(A32(0)):g_desk; RET(w?dc_open(w,0,NULL):0,1); }
S(GetWindowDC) { W *w=A32(0)?wget(A32(0)):g_desk; RET(w?dc_open(w,1,NULL):0,1); }
S(GetDCEx) { W *w=A32(0)?wget(A32(0)):g_desk; RET(w?dc_open(w,A32(2)&1,NULL):0,3); }
S(ReleaseDC) { dc_close(A32(1)); RET(1,2); }
S(InvalidateRect) { W *w=wget(A32(0)); R r; if (A32(1)) r=r_get(A32(1)); if (w) inval(w,A32(1)?&r:NULL,(int)A32(2)); RET(1,3); }
S(ValidateRect) { WA(0); if (w) { if (A32(1)) rg_sub(&w->upd,r_off(r_get(A32(1)),w->c.l,w->c.t)); else rg_clear(&w->upd); } RET(1,2); }
void update_now(W *w,int kids) { if (!w||!w_vis(w)) return; if (w->ncd) paint_nc(w); if (w->upd.n) { Rgn v={0}; vis_rgn(w,1,&v); rg_andrg(&v,&w->upd); if (v.n) dispatch(w->h,WM_PAINT,0,0); else rg_clear(&w->upd); rg_free(&v); } uint32_t h=w->h; if (kids&&wget(h)) for (W *c=w->child;c;c=c->next) update_now(c,1); }
S(UpdateWindow) { update_now(wget(A32(0)),1); RET(1,1); }
S(RedrawWindow) { W *w=A32(0)?wget(A32(0)):g_desk; uint32_t f=A32(3); if (!w) RET(0,4); R r=A32(1)?r_off(r_get(A32(1)),w->c.l,w->c.t):w->r; if ((f&1)&&w_vis(w)) { Rgn g={0}; rg_set(&g,r); if (!(f&0x400)) rg_and(&g,w->c); if (w==g_desk) expose(&g); else inval_rg(w,&g,f&4?1:0,f&0x80?1:0); rg_free(&g); } if (f&8) rg_clear(&w->upd); if (f&0x100) update_now(w,1); RET(1,4); }
S(GetUpdateRect) { WA(0); R b={0,0,0,0}; if (w&&w->upd.n) b=r_off(rg_box(&w->upd),-w->c.l,-w->c.t); if (A32(1)) r_put(A32(1),b); RET(!r_empty(b),3); }
S(ScrollWindow) { WA(0); int dx=(int)A32(1),dy=(int)A32(2); if (w) { if (!A32(3)) for (W *c=w->child;c;c=c->next) { extern void move_tree(W*,int,int); move_tree(c,dx,dy); } inval(w,NULL,1); dcs_refresh(); } RET(1,5); }
STUB(LockWindowUpdate,1,1)

/* ------------------------------------------------------------ frames */
#define NOFRAME(w) ((w)==g_frame)
static int border_of(uint32_t st,uint32_t ex) { int b=0; if ((ex&0x40)&&(st&0x1000000)) return 0; if (st&WS_THICKFRAME) b=4; else if ((ex&1)||(st&0xC00000)==0x400000||(st&0xC00000)==0xC00000) b=3; else if (st&0x800000) b=1; if (ex&0x200) b+=2; if (ex&0x20000) b+=1; return b; }
static int cap_of(uint32_t st,uint32_t ex) { return (st&0xC00000)==0xC00000?(ex&0x80?16:19):0; }
static R client_of(W *w,R r) { if (NOFRAME(w)) return r; int b=border_of(w->style,w->ex); r.l+=b; r.r-=b; r.t+=b+cap_of(w->style,w->ex); r.b-=b; if (w->style&WS_VSCROLL) r.r-=16; if (w->style&WS_HSCROLL) r.b-=16; if (r.r<r.l) r.r=r.l; if (r.b<r.t) r.b=r.t; return r; }
S(AdjustWindowRectEx) { R r=r_get(A32(0)); int b=border_of(A32(1),A32(3)); r.l-=b; r.r+=b; r.t-=b+cap_of(A32(1),A32(3))+(A32(2)?19:0); r.b+=b; r_put(A32(0),r); RET(1,4); }
static R close_box(W *w) { int b=border_of(w->style,w->ex),c=cap_of(w->style,w->ex); R r={w->r.r-b-c+1,w->r.t+b+2,w->r.r-b-2,w->r.t+b+c-3}; return r; }
static R cap_btn(W *w,int i) { R x=close_box(w); int k=x.r-x.l; return i==0?x:r_off(x,-(2+k*i),0); }   /* 0 close, 1 max, 2 min */
static int has_mm(W *w) { return (w->style&0x30000)&&(w->style&WS_SYSMENU)&&cap_of(w->style,w->ex)&&!w->isdlg&&!(w->ex&0x80); }
static uint32_t g_capfont;
static void nc_paint(W *w) { if (NOFRAME(w)) return; uint32_t dc=dc_open(w,1,NULL); R r={0,0,w->r.r-w->r.l,w->r.b-w->r.t}; int b=border_of(w->style,w->ex),c=cap_of(w->style,w->ex),act=w->nca; R q=r;
    int e=w->ex&0x200?2:0; int f=b-e-(w->ex&0x20000?1:0);
    if (f>=3) { gdi_edge(dc,q,0); for (int i=2;i<f;i++) { R t={i,i,r.r-i,r.b-i}; gdi_frame(dc,t,sys_brush(15)); } } else if (f==1) gdi_frame(dc,q,sys_brush(6));
    q=(R){f,f,r.r-f,r.b-f}; if (c) { R t={f,f,r.r-f,f+c-1}; gdi_fill(dc,t,sys_brush(act?2:3)); gdi_line(dc,f,f+c-1,r.r-f-1,f+c-1,0xC0C0C0); if (!g_capfont) g_capfont=gdi_font(-11,700,"MS Sans Serif"); uint32_t o=gdi_select(dc,g_capfont); gdi_colors(dc,act?0xFFFFFF:0xC0C0C0,0,1); R tx={f+3,f,r.r-f-(has_mm(w)?3*c:w->style&WS_SYSMENU?c:2),f+c-1}; if (w->text) gdi_drawtext(dc,w->text,-1,&tx,0x824); gdi_select(dc,o);
        if (w->style&WS_SYSMENU) { R x=r_off(close_box(w),-w->r.l,-w->r.t); gdi_fill(dc,x,sys_brush(15)); gdi_edge(dc,x,0); int s=c>17?7:6,cx=(x.l+x.r-s-1)/2,cy=(x.t+x.b-s)/2; for (int i=0;i<s;i++) { gdi_line(dc,cx+i,cy+i,cx+i+1,cy+i,0); gdi_line(dc,cx+s-1-i,cy+i,cx+s-i,cy+i,0); }
            if (has_mm(w)) { R a=r_off(cap_btn(w,1),-w->r.l,-w->r.t),m=r_off(cap_btn(w,2),-w->r.l,-w->r.t); gdi_fill(dc,a,sys_brush(15)); gdi_edge(dc,a,0); gdi_fill(dc,m,sys_brush(15)); gdi_edge(dc,m,0); gdi_fill(dc,(R){m.l+4,m.b-5,m.l+10,m.b-3},sys_brush((w->style&0x20000)?6:16));
                int z=(w->style&0x1000000)!=0; R g1={a.l+3+(z?2:0),a.t+2,a.r-4,a.b-3-(z?3:0)},g2={a.l+3,a.t+5,a.r-6,a.b-3}; gdi_frame(dc,g1,sys_brush(6)); gdi_line(dc,g1.l,g1.t+1,g1.r-1,g1.t+1,0); if (z) { gdi_fill(dc,g2,sys_brush(15)); gdi_frame(dc,g2,sys_brush(6)); gdi_line(dc,g2.l,g2.t+1,g2.r-1,g2.t+1,0); } } } q.t+=c; }
    if (e) gdi_edge(dc,q,2); if (w->ex&0x20000) gdi_edge(dc,q,4);
    for (int i=0;i<2;i++) if (w->style&(i?WS_VSCROLL:WS_HSCROLL)) sb_draw(dc,r_off(sb_rect(w,i),-w->r.l,-w->r.t),i,&w->sb[i],0);
    if ((w->style&(WS_VSCROLL|WS_HSCROLL))==(WS_VSCROLL|WS_HSCROLL)) { R k={w->c.r-w->r.l,w->c.b-w->r.t,w->c.r-w->r.l+16,w->c.b-w->r.t+16}; gdi_fill(dc,k,sys_brush(15)); }
    dc_close(dc); }
R sb_rect(W *w,int bar) { return bar?(R){w->c.r,w->c.t,w->c.r+16,w->c.b}:(R){w->c.l,w->c.b,w->c.r,w->c.b+16}; }
static int nc_hit(W *w,int x,int y) { if (r_has(w->c,x,y)) return 1; if (!r_has(w->r,x,y)) return 0; if ((w->style&WS_VSCROLL)&&r_has(sb_rect(w,1),x,y)) return 7; if ((w->style&WS_HSCROLL)&&r_has(sb_rect(w,0),x,y)) return 6; int b=border_of(w->style,w->ex),c=cap_of(w->style,w->ex);
    if (w->style&WS_THICKFRAME) { int L=x<w->r.l+b,Rr=x>=w->r.r-b,Tt=y<w->r.t+b,B=y>=w->r.b-b; int nl=x<w->r.l+14,nr=x>=w->r.r-14,nt=y<w->r.t+14,nb=y>=w->r.b-14; if ((L&&nt)||(Tt&&nl)) return 13; if ((Rr&&nt)||(Tt&&nr)) return 14; if ((L&&nb)||(B&&nl)) return 16; if ((Rr&&nb)||(B&&nr)) return 17; if (L) return 10; if (Rr) return 11; if (Tt) return 12; if (B) return 15; }
    if (c&&y<w->r.t+b+c&&has_mm(w)) { if (r_has(cap_btn(w,1),x,y)) return 9; if (r_has(cap_btn(w,2),x,y)) return 8; }
    if (c&&y<w->r.t+b+c) return (w->style&WS_SYSMENU)&&r_has(close_box(w),x,y)?20:2; return 18; }
void move_tree(W *w,int dx,int dy) { w->r=r_off(w->r,dx,dy); w->c=r_off(w->c,dx,dy); rg_off(&w->upd,dx,dy); for (W *c=w->child;c;c=c->next) move_tree(c,dx,dy); }
static void calc_client(W *w,int full) { uint32_t k=hle_scratch_mark(),p=hle_scratch(96); R o=w->c; r_put(p,w->r); if (full) { r_put(p+16,w->r); r_put(p+32,w->c); uint32_t wp=p+56; MEM32(p+48)=wp; MEM32(wp)=w->h; } W *par=w->par; int px=par&&par!=g_desk?par->c.l:0,py=par&&par!=g_desk?par->c.t:0; r_put(p,r_off(w->r,-px,-py)); send(w->h,WM_NCCALCSIZE,(uint32_t)full,p); w->c=r_off(r_get(p),px,py); if (w->c.r<w->c.l) w->c.r=w->c.l; if (w->c.b<w->c.t) w->c.b=w->c.t; hle_scratch_release(k); int dx=w->c.l-o.l,dy=w->c.t-o.t; if (dx||dy) for (W *c=w->child;c;c=c->next) move_tree(c,dx,dy); }
void set_pos(W *w,uint32_t after,int x,int y,int cx,int cy,uint32_t fl) {
    if (!w||w==g_desk) return; uint32_t h=w->h,k=hle_scratch_mark(),p=hle_scratch(28); int px=w->par==g_desk?0:w->par->c.l,py=w->par==g_desk?0:w->par->c.t;
    if (fl&2) { x=w->r.l-px; y=w->r.t-py; } if (fl&1) { cx=w->r.r-w->r.l; cy=w->r.b-w->r.t; } if (cx<0) cx=0; if (cy<0) cy=0;
    uint32_t v[7]={h,after,(uint32_t)x,(uint32_t)y,(uint32_t)cx,(uint32_t)cy,fl}; memcpy(hle_ptr(p),v,28); if (!(fl&0x400)) send(h,0x46,0,p);
    if (!(w=wget(h))) { hle_scratch_release(k); return; } after=MEM32(p+4); x=(int)MEM32(p+8); y=(int)MEM32(p+12); cx=(int)MEM32(p+16); cy=(int)MEM32(p+20); fl=MEM32(p+24); if (w==g_frame) x=y=0,cx=g_sw,cy=g_sh;
    R old=w->r,nw={x+px,y+py,x+px+cx,y+py+cy}; int wasv=w_vis(w),moved=(old.l!=nw.l||old.t!=nw.t),sized=(cx!=old.r-old.l||cy!=old.b-old.t); Rgn ov={0}; if (wasv) vis_rgn(w,0,&ov); int zch=0;
    if (!(fl&4)) { W *t=after==0||after==~0u?NULL:after==1?(W*)1:after==(uint32_t)-2?NULL:wget(after); if (after==~0u) w->ex|=8; if (after==(uint32_t)-2) w->ex&=~8u; if (t!=w) { W *n=w->next; W *pv=NULL; for (W *s=w->par->child;s&&s!=w;s=s->next) pv=s; unlink_(w); link_(w,t); W *pn=NULL; for (W *s=w->par->child;s&&s!=w;s=s->next) pn=s; zch=n!=w->next||pv!=pn;
            if (w->par==g_desk&&after!=1) for (W *o=g_desk->child,*nx;o;o=nx) { nx=o->next; if (o->own==w&&o!=w) { int above=0; for (W *s=w->next;s;s=s->next) if (s==o) above=1; if (above) { unlink_(o); W **q=&g_desk->child; while (*q!=w) q=&(*q)->next; o->next=w; *q=o; o->ncd=1; Rgn g={0}; rg_set(&g,o->r); if (o->style&WS_VISIBLE) inval_rg(o,&g,1,1); rg_free(&g); } } } } }
    if (fl&0x80) w->style&=~WS_VISIBLE; if (fl&0x40) w->style|=WS_VISIBLE;
    if (moved) move_tree(w,nw.l-old.l,nw.t-old.t); w->r=nw; R oc=w->c; if (sized||(fl&0x20)) calc_client(w,1); if (!(w=wget(h))) { rg_free(&ov); hle_scratch_release(k); return; }
    int nowv=w_vis(w); dcs_refresh();
    if (!(fl&8)) { if (wasv&&(moved||sized||!nowv)) { if (nowv) rg_sub(&ov,w->r); expose(&ov); } if (nowv&&(!wasv||moved||sized||zch||(fl&0x20))) { Rgn g={0}; rg_set(&g,w->r); inval_rg(w,&g,1,1); w->ncd=1; rg_free(&g); } } rg_free(&ov);
    if (!sized) fl|=1; if (!moved) fl|=2; if (oc.r-oc.l!=w->c.r-w->c.l||oc.b-oc.t!=w->c.b-w->c.t) fl&=~1u; MEM32(p+8)=(uint32_t)x; MEM32(p+12)=(uint32_t)y; MEM32(p+16)=(uint32_t)cx; MEM32(p+20)=(uint32_t)cy; MEM32(p+24)=fl;
    if (!(fl&0x400)) send(h,0x47,0,p); hle_scratch_release(k);
    if ((fl&0x40)&&!(fl&0x10)&&(w=wget(h))&&w->par==g_desk) activate(w); else if (!(fl&0x14)&&(w=wget(h))&&w->par==g_desk&&nowv) activate(w); else if (!(fl&0x10)&&(w=wget(h))&&(w->ex&0x40)) send(h,0x22,0,0); }
S(SetWindowPos) { set_pos(wget(A32(0)),A32(1),(int)A32(2),(int)A32(3),(int)A32(4),(int)A32(5),A32(6)); RET(1,7); }
S(MoveWindow) { set_pos(wget(A32(0)),0,(int)A32(1),(int)A32(2),(int)A32(3),(int)A32(4),0x14|(A32(5)?0:8)); RET(1,6); }
S(BeginDeferWindowPos) { RET(0x00700000,1); } S(EndDeferWindowPos) { RET(1,1); }
S(DeferWindowPos) { set_pos(wget(A32(1)),A32(2),(int)A32(3),(int)A32(4),(int)A32(5),(int)A32(6),A32(7)); RET(A32(0),8); }
S(BringWindowToTop) { set_pos(wget(A32(0)),0,0,0,0,0,3); RET(1,1); }
static void show(W *w,int cmd) { if (!w) return;
    if (w!=g_frame&&(w->ex&0x40)) { /* an MDI child */ uint32_t h=w->h; W *p=w->par; if (cmd==2||cmd==6||cmd==7) return; int z=(w->style&0x1000000)!=0;
        if (cmd==3&&!z) { w->norm=r_off(w->r,-p->c.l,-p->c.t); w->style|=0x1000000; set_pos(w,0,0,0,p->c.r-p->c.l,p->c.b-p->c.t,0x30|0x40); if (wget(h)) send(h,WM_SIZE,2,((uint32_t)(w->c.r-w->c.l)&0xffff)|(uint32_t)(w->c.b-w->c.t)<<16); }
        else if ((cmd==1||cmd==9)&&z) { w->style&=~0x1000000u; set_pos(w,0,w->norm.l,w->norm.t,w->norm.r-w->norm.l,w->norm.b-w->norm.t,0x30|0x40); }
        else if (cmd) { int was=(w->style&WS_VISIBLE)!=0; if (!was) { send(h,0x18,1,0); if (wget(h)) set_pos(w,0,0,0,0,0,0x53); } } else goto plain;
        if ((w=wget(h))&&cmd!=4&&cmd!=8) send(w->par->h,0x222,h,0); return; } plain:; int was=(w->style&WS_VISIBLE)!=0,on=cmd!=0&&cmd!=6&&cmd!=2&&cmd!=7; if (cmd==3) w->style|=0x1000000; if (cmd==2||cmd==6||cmd==7) return; if (was==on&&cmd!=3) { if (on&&cmd!=4&&cmd!=8&&w->par==g_desk) activate(w); return; } uint32_t h=w->h; if (was!=on) send(h,0x18,(uint32_t)on,0); if (!(w=wget(h))) return;
    if (!on) { set_pos(w,0,0,0,0,0,0x97); if (g_active==h) { W *n=w->own&&w_vis(w->own)?w->own:NULL; if (!n) for (n=g_desk->child;n;n=n->next) if (n!=w&&(n->style&(WS_VISIBLE|WS_DISABLED))==WS_VISIBLE&&!(n->ex&0x80)) break; if (n) activate(n); } for (W *f=wget(g_focus);f;f=f->par) if (f==w) { g_focus=0; if (w->par!=g_desk) set_focus(w->par->h); break; } }
    else { int na=cmd==4||cmd==8||w->par!=g_desk; set_pos(w,0,0,0,g_sw,g_sh,0x40|(na?0x10:0)|(w->par!=g_desk?4:0)|(cmd==3&&w==g_frame?0x20:3)); if ((w=wget(h))&&w==g_frame) { send(h,WM_SIZE,2,LP(w->c.r-w->c.l,w->c.b-w->c.t)); } } }
S(ShowWindow) { WA(0); uint32_t v=w&&(w->style&WS_VISIBLE)?1:0; show(w,(int)A32(1)); RET(v,2); }
S(ShowOwnedPopups) { WA(0); for (W *o=g_desk->child,*n;o;o=n) { n=o->next; if (w&&o->own==w) show(o,A32(1)?4:0); } RET(1,2); }

/* ------------------------------------------------------------ focus, activation */
void set_focus(uint32_t h) { uint32_t o=g_focus; if (o==h) return; W *w=wget(h); if (h&&!w) return; g_focus=h; if (w&&w_top(w)->h!=g_active) activate(w_top(w)); if (o&&wget(o)) send(o,WM_KILLFOCUS,h,0); if (g_focus==h&&h) send(h,WM_SETFOCUS,o,0); }
static void activate(W *w) { static int busy; if (!w||w->h==g_active||(w->style&WS_CHILD)||busy>3||(w->style&WS_DISABLED)) return; busy++; uint32_t h=w->h,o=g_active; if (o&&wget(o)) { send(o,WM_NCACTIVATE,0,0); send(o,WM_ACTIVATE,0,h); } g_active=h; if ((w=wget(h))) { set_pos(w,0,0,0,0,0,0x13); send(h,0x30F,0,0); send(h,WM_NCACTIVATE,1,0); send(h,WM_ACTIVATE,1,o); W *f=wget(g_focus); if (!f||w_top(f)->h!=h) { if (g_active==h&&wget(h)) set_focus(h); } } busy--; }
/* The game blacks its title pictures on a switch to another app and never draws them again, so it hears of one only in a city */
void user_activate_app(int on) { int step=(int)MEM32(0x4C7334u); if (g_frame&&(on||step==-1||step==0)) send(g_frame->h,0x1C,(uint32_t)on,0); if (!on) memset(g_key,0,256),memset(g_akey,0,256); }
S(SetFocus) { uint32_t o=g_focus; set_focus(A32(0)); RET(o,1); } S(GetFocus) { RET(g_focus,0); } S(GetActiveWindow) { RET(g_active,0); } S(GetForegroundWindow) { RET(g_active,0); }
S(SetActiveWindow) { uint32_t o=g_active; activate(wget(A32(0))); RET(o,1); } S(SetForegroundWindow) { activate(wget(A32(0))); RET(1,1); }
S(SetCapture) { uint32_t o=g_capture; g_capture=A32(0); if (o&&o!=g_capture&&wget(o)) send(o,0x215,0,g_capture); RET(o,1); } S(ReleaseCapture) { uint32_t o=g_capture; g_capture=0; if (o&&wget(o)) send(o,0x215,0,0); RET(1,0); } S(GetCapture) { RET(g_capture,0); }
S(EnableWindow) { WA(0); uint32_t was=w&&(w->style&WS_DISABLED)?1:0; if (w) { if (A32(1)) w->style&=~WS_DISABLED; else w->style|=WS_DISABLED; if (was==(A32(1)!=0)) { send(w->h,0x0A,A32(1)!=0,0); if (w->kind) inval(w,NULL,1); } if (!A32(1)&&g_focus==w->h) g_focus=0; if (!A32(1)&&g_capture==w->h) g_capture=0; } RET(was,2); }
S(IsWindowEnabled) { WA(0); int e=w!=NULL; for (;w&&w!=g_desk;w=w->par) if (w->style&WS_DISABLED) e=0; RET(e,1); }
S(IsWindow) { RET(wget(A32(0))!=NULL,1); } S(IsWindowVisible) { WA(0); RET(w&&w_vis(w),1); } S(IsIconic) { RET(0,1); } S(IsZoomed) { WA(0); RET(w&&(w->style&0x1000000)!=0,1); }
S(IsChild) { W *p=wget(A32(0)),*w=wget(A32(1)); int r=0; while (w&&w->par) { w=w->par; if (w==p) r=1; } RET(r,2); }
S(GetKeyState) { RET((uint32_t)(int32_t)(int16_t)((g_key[A32(0)&255]&0x80?0xFF80:0)|(g_key[A32(0)&255]&1)),1); }
S(GetAsyncKeyState) { host_pump(); uint8_t k=g_akey[A32(0)&255]; g_akey[A32(0)&255]&=0x80; RET((uint32_t)(int32_t)(int16_t)((k&0x80?0x8000:0)|(k&1)),1); }
S(GetCursorPos) { host_pump(); MEM32(A32(0))=(uint32_t)g_mx; MEM32(A32(0)+4)=(uint32_t)g_my; RET(1,1); }
S(ShowCursor) { g_cursor_count+=A32(0)?1:-1; host_show_cursor(g_cursor_count>=0); RET(g_cursor_count,1); }

/* ------------------------------------------------------------ creation, destruction */
W *w_create(uint32_t ex,uint32_t cn,uint32_t nm,uint32_t st,int x,int y,int cx,int cy,uint32_t par,uint32_t menu,uint32_t inst,uint32_t param) {
    Cls *c=cls_find(cn); if (!c) { fprintf(stderr,"[user] no class %s\n",cn<0x10000?"#atom":(char*)hle_ptr(cn)); return NULL; }
    int s=-1; for (int k=0;k<8191;k++) { int i=1+(g_wn-1+k)%8191; if (!g_w[i]) { s=i; g_wn=i+1; break; } } if (s<0) return NULL;
    W *w=g_w[s]=calloc(1,sizeof *w); uint32_t h=w->h=HW+4u*(uint32_t)s; W *p=wget(par); w->cls=(int)(c-g_cls); w->proc=c->proc; w->ex=ex; w->inst=inst; w->nxb=(int)MIN(c->extra,(uint32_t)sizeof w->xb); w->kind=ctl_kind(c->name);
    if (!(st&WS_CHILD)) st|=WS_CLIPSIBLINGS; if ((st&WS_CHILD)&&p) w->par=p; else { w->par=g_desk; w->own=p?w_top(p):NULL; if (!(st&0x80000000u)&&!(st&WS_CHILD)) st|=0xC00000; }
    w->style=st&~WS_VISIBLE; if (st&WS_CHILD) w->id=menu; else w->menu=menu?menu:c->menu?menu_load(c->inst,c->menu):0;
    if (!g_frame&&w->par==g_desk&&!w->own&&(st&0xCF0000)==0xCF0000) { g_frame=w; x=y=0; cx=g_sw; cy=g_sh; }
    if (x==(int)0x80000000) x=y=40; if (cx==(int)0x80000000) cx=g_sw*3/4,cy=g_sh*3/4; if (cy==(int)0x80000000) cy=g_sh*3/4;
    int ox=w->par==g_desk?0:w->par->c.l,oy=w->par==g_desk?0:w->par->c.t; w->r=(R){x+ox,y+oy,x+ox+MAX(cx,0),y+oy+MAX(cy,0)}; w->c=w->r; w->sb[0].max=w->sb[1].max=w->kind==K_SCROLL?0:100; link_(w,(st&WS_CHILD)?(W*)1:NULL);
    uint32_t k=hle_scratch_mark(),cs=hle_scratch(48),cb=hle_scratch(8); uint32_t v[12]={param,inst,(st&WS_CHILD)?menu:w->menu,par,(uint32_t)cy,(uint32_t)cx,(uint32_t)y,(uint32_t)x,st,nm,cn,ex}; memcpy(hle_ptr(cs),v,48); MEM32(cb)=cs;
    int ok=1; if (hook(5,3,h,cb)) ok=0; if (ok&&wget(h)&&!send(h,WM_NCCREATE,0,cs)) ok=0; if (ok&&(w=wget(h))) { if (!w->text&&nm>=0x10000) w->text=strdup(hle_ptr(nm)); calc_client(w,0); if (send(h,WM_CREATE,0,cs)==~0u) ok=0; }
    hle_scratch_release(k); w=wget(h); if (!ok) { if (w) w_destroy(w); return NULL; } if (!w) return NULL;
    if (g_trace) fprintf(stderr,"[create] %x %s '%s' par %x st %x ex %x id %d (%d,%d %dx%d)\n",h,c->name,w->text?w->text:"",par,st,ex,w->id,w->r.l,w->r.t,w->r.r-w->r.l,w->r.b-w->r.t);
    send(h,WM_SIZE,0,LP(w->c.r-w->c.l,w->c.b-w->c.t)); if (wget(h)) send(h,3,0,LP(w->c.l-ox,w->c.t-oy));
    if ((w=wget(h))&&w==g_frame) { mac_set_menubar(menu_get(w->menu)); host_title(w->text); }
    if ((w=wget(h))&&(st&WS_CHILD)&&!(ex&4)) send(w->par->h,0x210,1|w->id<<16,h); if ((w=wget(h))&&(st&WS_VISIBLE)) show(w,(st&WS_CHILD)?8:5); return wget(h); }
S(CreateWindowExA) { W *w=w_create(A32(0),A32(1),A32(2),A32(3),(int)A32(4),(int)A32(5),(int)A32(6),(int)A32(7),A32(8),A32(9),A32(10),A32(11)); RET(w?w->h:0,12); }
static void kill_tree(W *w) { uint32_t h=w->h; send(h,WM_DESTROY,0,0); if (!(w=wget(h))) return; while (w->child) { W *c=w->child; kill_tree(c); if (w->child==c) break; } send(h,WM_NCDESTROY,0,0); if (!(w=wget(h))) return;
    if (g_focus==h) g_focus=0; if (g_capture==h) g_capture=0; if (g_active==h) g_active=0; if (g_frame==w) g_frame=NULL; for (int i=0;i<128;i++) if (g_tm[i].h==h) g_tm[i].ms=0; dcs_drop(h); unlink_(w); rg_free(&w->upd); free(w->text); ctl_free(w); g_w[(h-HW)/4]=NULL; free(w); }
void w_destroy(W *w) { if (!w||w==g_desk) return; uint32_t h=w->h,own=w->own?w->own->h:0; for (W *o=g_desk->child,*n;o;o=n) { n=o->next; if (o->own==w) { w_destroy(o); n=g_desk->child; } } int act=g_active==h; if (act&&own&&wget(own)&&!(wget(own)->style&WS_DISABLED)) activate(wget(own)); if (!(w=wget(h))) return; if ((w->style&WS_CHILD)&&!(w->ex&4)) send(w->par->h,0x210,2|w->id<<16,h); if (w->style&WS_VISIBLE) show(w,0); if ((w=wget(h))) kill_tree(w); dcs_refresh();
    if (!g_active) { W *n=wget(own); if (!n||!w_vis(n)||(n->style&WS_DISABLED)) for (n=g_desk->child;n;n=n->next) if ((n->style&(WS_VISIBLE|WS_DISABLED))==WS_VISIBLE) break; activate(n); } }
S(DestroyWindow) { WA(0); if (w) w_destroy(w); RET(w!=NULL,1); }
S(SetParent) { WA(0); W *p=A32(1)?wget(A32(1)):g_desk; if (!w||!p) RET(0,2); W *o=w->par; int v=w_vis(w); R r=w->r; if (v) { w->style&=~WS_VISIBLE; expose_r(r); } unlink_(w); int dx=(p==g_desk?0:p->c.l)-(o==g_desk?0:o->c.l),dy=(p==g_desk?0:p->c.t)-(o==g_desk?0:o->c.t); w->par=p; link_(w,NULL); move_tree(w,dx,dy); if (v) { w->style|=WS_VISIBLE; Rgn g={0}; rg_set(&g,w->r); inval_rg(w,&g,1,1); rg_free(&g); } dcs_refresh(); RET(o==g_desk?0:o->h,2); }

/* ------------------------------------------------------------ properties */
static uint32_t *wlong(W *w,int i) { switch (i) { case -4: return &w->proc; case -16: return &w->style; case -20: return &w->ex; case -21: return &w->user; case -12: return &w->id; case -6: return &w->inst; } if (w->isdlg&&i>=0&&i<12) return &w->dlg[i/4]; static uint32_t z; return i>=0&&i+4<=(int)sizeof w->xb?(uint32_t*)(w->xb+i):&z; }
S(GetWindowLongA) { WA(0); int i=(int)A32(1); uint32_t v=0; if (w) { if (i==-8) v=w->par!=g_desk?w->par->h:w->own?w->own->h:0; else v=*wlong(w,i); } RET(v,2); }
S(SetWindowLongA) { WA(0); int i=(int)A32(1); uint32_t o=0; if (w) { if (i==-8) { o=w->own?w->own->h:0; w->own=wget(A32(2)); } else { uint32_t *p=wlong(w,i); o=*p; uint32_t v=A32(2); if (i==-16) v=(v&~WS_VISIBLE)|(o&WS_VISIBLE); *p=v; } } RET(o,3); }
S(GetDlgCtrlID) { WA(0); RET(w?w->id:0,1); }
S(SetPropA) { WA(0); uint32_t n=A32(1); char b[64]; snprintf(b,64,"#%u",n); if (n>=0x10000) snprintf(b,64,"%s",ASTR(1)); if (!w) RET(0,3); int f=-1; for (int i=0;i<8;i++) { if (!strcasecmp(w->pn[i],b)) { f=i; break; } if (!w->pn[i][0]&&f<0) f=i; } if (f>=0) { snprintf(w->pn[f],64,"%s",b); w->pv[f]=A32(2); } RET(f>=0,3); }
static uint32_t prop(W *w,uint32_t n,int del) { char b[64]; if (n<0x10000) snprintf(b,64,"#%u",n); else snprintf(b,64,"%s",(char*)hle_ptr(n)); if (w) for (int i=0;i<8;i++) if (!strcasecmp(w->pn[i],b)) { uint32_t v=w->pv[i]; if (del) w->pn[i][0]=0; return v; } return 0; }
S(GetPropA) { RET(prop(wget(A32(0)),A32(1),0),2); } S(RemovePropA) { RET(prop(wget(A32(0)),A32(1),1),2); }
S(SetWindowTextA) { RET(send(A32(0),WM_SETTEXT,0,A32(1)),2); } S(GetWindowTextA) { WA(0); if (A32(2)) MEM8(A32(1))=0; RET(w?send(w->h,WM_GETTEXT,A32(2),A32(1)):0,3); } S(GetWindowTextLengthA) { RET(send(A32(0),WM_GETTEXTLENGTH,0,0),1); }
S(GetParent) { WA(0); RET(!w?0:w->par!=g_desk?(w->par?w->par->h:0):w->own?w->own->h:0,1); } S(GetDesktopWindow) { RET(g_desk->h,0); } S(GetTopWindow) { W *w=A32(0)?wget(A32(0)):g_desk; RET(w&&w->child?w->child->h:0,1); }
S(GetWindow) { WA(0); uint32_t r=0; if (w) { W *s=w->par?w->par->child:w; switch (A32(1)) { case 0: r=s?s->h:0; break; case 1: while (s&&s->next) s=s->next; r=s?s->h:0; break; case 2: r=w->next?w->next->h:0; break; case 3: for (;s&&s!=w;s=s->next) if (s->next==w) r=s->h; break; case 4: r=w->own?w->own->h:0; break; case 5: r=w->child?w->child->h:0; } } RET(r,2); }
S(GetLastActivePopup) { WA(0); uint32_t r=A32(0); W *a=wget(g_active); if (w&&a&&a->own==w) r=a->h; RET(r,1); }
S(GetWindowRect) { WA(0); if (w) r_put(A32(1),w->r); RET(w!=NULL,2); } S(GetClientRect) { WA(0); R r={0,0,0,0}; if (w) r=r_off(w->c,-w->c.l,-w->c.t); r_put(A32(1),r); RET(w!=NULL,2); }
S(ClientToScreen) { WA(0); uint32_t p=A32(1); if (w) { MEM32(p)+=(uint32_t)w->c.l; MEM32(p+4)+=(uint32_t)w->c.t; } RET(1,2); } S(ScreenToClient) { WA(0); uint32_t p=A32(1); if (w) { MEM32(p)-=(uint32_t)w->c.l; MEM32(p+4)-=(uint32_t)w->c.t; } RET(1,2); }
S(WindowFromPoint) { W *w=hit(g_desk,(int)A32(0),(int)A32(1)); RET(w?w->h:g_desk->h,2); } S(ChildWindowFromPoint) { WA(0); uint32_t r=0; if (w) { int x=(int)A32(1)+w->c.l,y=(int)A32(2)+w->c.t; if (r_has(w->c,x,y)) r=w->h; for (W *c=w->child;c;c=c->next) if (r_has(c->r,x,y)) { r=c->h; break; } } RET(r,3); }
S(GetWindowThreadProcessId) { if (A32(1)) MEM32(A32(1))=1; uint32_t f=hle_resolve("GetCurrentThreadId"); uint32_t t=f?hle_call_guest(f,0,NULL):1; RET(t,2); }
STUB(FlashWindow,0,2)
S(GetSystemMetrics) { static const int m[]={0,0,16,16,19,1,1,3,3,16,16,32,32,32,32,19,0,0,0,1,16,16,0,0,0,0,0,0,112,27,18,18,4,4,112,27,4,4,75,75,8,0,0,2,0,2,2,160,24,16,16,16,13,13,18,18,160,24}; int i=(int)A32(0); int v=i>=0&&i<58?m[i]:0; if (i==0||i==16||i==59||i==61) v=g_sw; if (i==1||i==60||i==62) v=g_sh; if (i==17) v=g_sh-19; RET(v,1); }
S(SystemParametersInfoA) { uint32_t p=A32(2); int ok=1; switch (A32(0)) { case 48: r_put(p,(R){0,0,g_sw,g_sh}); break; case 41: memset((char*)hle_ptr(p)+4,0,336); break; case 38: if (p) MEM32(p)=0; break; default: ok=0; } RET(ok,4); }

/* ------------------------------------------------------------ the default procedure */
static void drag_move(W *w,int sx,int sy) { uint32_t h=w->h,m; int x,y; R o=w->r; for (;;) { if (!track(&m,&x,&y)) continue; if (!(w=wget(h))) return; if (m==WM_MOUSEMOVE||m==0x202) { int nx=o.l+x-sx,ny=MAX(o.t+y-sy,0); if (ny>g_sh-12) ny=g_sh-12; if (nx!=w->r.l||ny!=w->r.t) set_pos(w,0,nx,ny,0,0,0x15); } if (m==0x202) break; } send(h,0x232,0,0); }
static void drag_size(W *w,int ht,int sx,int sy) { uint32_t h=w->h,m; int x,y; R o=w->r; uint32_t k=hle_scratch_mark(),p=hle_scratch(40); MEM32(p+24)=112; MEM32(p+28)=27; MEM32(p+32)=MEM32(p+8)=(uint32_t)g_sw; MEM32(p+36)=MEM32(p+12)=(uint32_t)g_sh; send(h,0x24,0,p); int mnx=(int)MEM32(p+24),mny=(int)MEM32(p+28),mxx=(int)MEM32(p+32),mxy=(int)MEM32(p+36); hle_scratch_release(k);
    for (;;) { if (!track(&m,&x,&y)) continue; if (!(w=wget(h))) return; if (m==WM_MOUSEMOVE||m==0x202) { int dx=x-sx,dy=y-sy; R n=o; int L=ht==10||ht==13||ht==16,Rr=ht==11||ht==14||ht==17,Tt=ht==12||ht==13||ht==14,B=ht==15||ht==16||ht==17; if (L) n.l=MAX(o.r-mxx,MIN(o.l+dx,o.r-mnx)); if (Rr) n.r=MIN(o.l+mxx,MAX(o.r+dx,o.l+mnx)); if (Tt) n.t=MAX(o.b-mxy,MIN(o.t+dy,o.b-mny)); if (B) n.b=MIN(o.t+mxy,MAX(o.b+dy,o.t+mny)); if (memcmp(&n,&w->r,sizeof n)) set_pos(w,0,n.l,n.t,n.r-n.l,n.b-n.t,0x14); } if (m==0x202) break; } send(h,0x232,0,0); }
void scroll_track(W *w,int bar,R r,int vert,int sx,int sy,uint32_t to) { /* w's bar, or a control (bar 2) */
    SB *s=&w->sb[bar==2?0:bar]; uint32_t h=w->h,m,msg=vert?0x115u:0x114u,lp=bar==2?h:0; int x=sx,y=sy,part=sb_part(r,vert,s,x,y),grab=vert?sy:sx,p0=s->pos; if (s->max-MAX(s->page-1,0)<=s->min||part<0) return; uint32_t next=host_ms()+300; static const int code[5]={0,2,5,3,1}; int first=1,held=1;
    while (held) { if (part!=2&&(first||(int)(host_ms()-next)>=0)) { if (sb_part(r,vert,s,x,y)==part||first) send(to,msg,(uint32_t)code[part],lp); if (!first) next=host_ms()+50; first=0; } if (!(w=wget(h))) return; s=&w->sb[bar==2?0:bar];
        if (!track(&m,&x,&y)) continue; if (!(w=wget(h))) return; s=&w->sb[bar==2?0:bar];
        if (m==0x202) held=0; if (part==2&&(m==WM_MOUSEMOVE||m==0x202)) { int len=(vert?r.b-r.t:r.r-r.l)-32,th=sb_thumb(r,vert,s),rng=s->max-MAX(s->page-1,0)-s->min; int np=p0+(len>th?(int)lrint((double)((vert?y:x)-grab)*rng/(len-th)):0); np=MAX(s->min,MIN(np,s->min+rng)); s->trk=np; s->trkon=1; sb_redraw(w,bar); send(to,msg,(uint32_t)(m==0x202?4:5)|(uint32_t)np<<16,lp); } }
    if ((w=wget(h))) { s=&w->sb[bar==2?0:bar]; s->trkon=0; sb_redraw(w,bar); send(to,msg,8,lp); } }
uint32_t def_proc(W *w,uint32_t m,uint32_t wp,uint32_t lp) {
    uint32_t h=w->h; int x=(int16_t)lp,y=(int16_t)(lp>>16); switch (m) {
    case WM_NCCREATE: if (MEM32(lp+36)>=0x10000) { free(w->text); w->text=strdup(hle_ptr(MEM32(lp+36))); } return 1;
    case WM_NCCALCSIZE: { W *p=w->par; int px=p&&p!=g_desk?p->c.l:0,py=p&&p!=g_desk?p->c.t:0; r_put(lp,r_off(client_of(w,r_off(r_get(lp),px,py)),-px,-py)); return 0; }
    case WM_NCPAINT: nc_paint(w); return 0; case WM_NCACTIVATE: w->nca=wp!=0; if (cap_of(w->style,w->ex)&&w_vis(w)) nc_paint(w); return 1;
    case WM_NCHITTEST: return (uint32_t)nc_hit(w,x,y);
    case WM_SETTEXT: free(w->text); w->text=strdup(lp?hle_ptr(lp):""); if (w==g_frame) host_title(w->text); else if (cap_of(w->style,w->ex)&&w_vis(w)) nc_paint(w); return 1;
    case WM_GETTEXT: if (!wp) return 0; snprintf(hle_ptr(lp),wp,"%s",w->text?w->text:""); return (uint32_t)strlen(hle_ptr(lp)); case WM_GETTEXTLENGTH: return w->text?(uint32_t)strlen(w->text):0;
    case WM_CLOSE: w_destroy(w); return 0; case 0x11: return 1;
    case WM_ERASEBKGND: { uint32_t b=g_cls[w->cls].brush; if (!b) return 0; gdi_fill(wp,(R){0,0,w->c.r-w->c.l,w->c.b-w->c.t},b); return 1; }
    case WM_PAINT: { Rgn g={0}; rg_copy(&g,&w->upd); rg_clear(&w->upd); if (w->erase) { w->erase=0; uint32_t dc=dc_open(w,2,&g); send(h,WM_ERASEBKGND,dc,0); dc_close(dc); } rg_free(&g); return 0; }
    case WM_MOUSEACTIVATE: if (w->style&WS_CHILD) { uint32_t r=send(w->par->h,m,wp,lp); if (r) return r; } return 1;
    case WM_SETCURSOR: { int ht=(int16_t)lp; if (w->style&WS_CHILD) { if (send(w->par->h,m,wp,lp)) return 1; } uint32_t c=0; if (ht==1) { W *t=wget(wp); c=t?g_cls[t->cls].cursor:0; if (!c) return 0; } else c=ht==10||ht==11?cur_sys(32644):ht==12||ht==15?cur_sys(32645):ht==13||ht==17?cur_sys(32642):ht==14||ht==16?cur_sys(32643):cur_sys(32512); cur_set(c); return 0; }
    case 0xA1: case 0xA3: if (m==0xA3&&wp==2&&has_mm(w)&&(w->style&0x10000)) { send(h,0x112,w->style&0x1000000?0xF120:0xF030,lp); return 0; } if (wp==2&&(w->style&0x1000000)) return 0;
        if (wp==2) { activate(w_top(w)); drag_move(w,x,y); } else if (wp>=10&&wp<=17) drag_size(w,(int)wp,x,y); else if (wp==20||wp==8||wp==9) { uint32_t mm; int a=x,b=y; for (;;) { if (track(&mm,&a,&b)&&mm==0x202) break; if (!wget(h)) return 0; } if (r_has(cap_btn(w,wp==20?0:wp==9?1:2),a,b)) send(h,0x112,wp==20?0xF060:wp==8?0xF020:w->style&0x1000000?0xF120:0xF030,lp); } else if (wp==7||wp==6) scroll_track(w,wp==7,sb_rect(w,wp==7),wp==7,x,y,h); return 0;
    case 0x112: if ((wp&0xfff0)==0xF060) send(h,WM_CLOSE,0,0); else if ((wp&0xfff0)==0xF030) show(w,3); else if ((wp&0xfff0)==0xF120) show(w,9); return 0;
    case 0x47: { uint32_t fl=MEM32(lp+24); W *p=w->par; if (!(fl&2)) send(h,3,0,LP(w->c.l-(p==g_desk?0:p->c.l),w->c.t-(p==g_desk?0:p->c.t))); if (!(fl&1)&&wget(h)) send(h,WM_SIZE,w==g_frame?2:0,LP(w->c.r-w->c.l,w->c.b-w->c.t)); return 0; }
    case 0x132: case 0x133: case 0x134: case 0x135: case 0x136: case 0x137: case 0x138: { int i=m==0x133||m==0x134?5:15; gdi_colors(wp,0,sys_color(i),2); return sys_brush(i); }
    case 0x205: if (w->style&WS_CHILD) return 0; return 0; case 0x104: if (wp==0x73) { user_post(w_top(w)->h,0x112,0xF060,0); } return 0;
    case WM_MOUSEWHEEL: if (w->style&WS_CHILD) return send(w->par->h,m,wp,lp); return 0;
    case 0x0D+0x1000: return 0; } return 0; }
S(DefWindowProcA) { WA(0); RET(w?def_proc(w,A32(1),A32(2),A32(3)):0,4); } 

/* ------------------------------------------------------------ MDI: dlg[0] the active child, [1] the Window menu, [2] the first child's id */
static void mdi_act(W *c,W *n) { uint32_t ch=c->h,o=c->dlg[0],h=n?n->h:0; if (o==h||(n&&n->par!=c)) return; int z=0; if (wget(o)) { z=(wget(o)->style&0x1000000)!=0; send(o,WM_NCACTIVATE,0,0); if (wget(o)) send(o,0x222,o,h); } if (!(c=wget(ch))) return; c->dlg[0]=h; if (!(n=wget(h))) return;
    set_pos(n,0,0,0,0,0,0x13); send(h,WM_NCACTIVATE,1,0); if (z&&wget(h)&&!(n->style&0x1000000)&&(n->style&0x10000)) show(n,3); W *f=wget(g_focus); int in=!f; for (;f&&f!=g_desk;f=f->par) if (f==n) in=0; else if (f==c||f==c->par) in=1; if (in&&wget(h)) set_focus(h); if (wget(h)) send(h,0x222,o,h); }
static W *mdi_create(W *c,uint32_t p) { uint32_t st=MEM32(p+28)|WS_CHILD|WS_CLIPSIBLINGS; if (!(c->style&1)) st=(st&~0x80000000u)|WS_VISIBLE|WS_CLIPCHILDREN|WS_SYSMENU|0xC00000|WS_THICKFRAME|0x30000; int n=0; for (W *x=c->child;x;x=x->next) n++; int W_=c->c.r-c->c.l,H=c->c.b-c->c.t,d=n%8*23; int x=(int)MEM32(p+12),y=(int)MEM32(p+16),cx=(int)MEM32(p+20),cy=(int)MEM32(p+24); if (x==(int)0x80000000) x=y=d; if (y==(int)0x80000000) y=d; if (cx==(int)0x80000000||!cx) cx=W_*3/4; if (cy==(int)0x80000000||!cy) cy=H*3/4;
    int vis=(st&WS_VISIBLE)!=0,z=(st&0x1000000)!=0; uint32_t ch=c->h; W *w=w_create(0x40,MEM32(p),MEM32(p+4),st&~(WS_VISIBLE|0x1000000u),x,y,cx,cy,ch,c->dlg[2]+(uint32_t)n,MEM32(p+8),p); if (!w) return NULL; if (vis) show(w,z?3:1); return w; }
static void mdi_gone(W *c,uint32_t h) { if (c->dlg[0]!=h) return; c->dlg[0]=0; for (W *x=c->child;x;x=x->next) if (x->h!=h&&(x->ex&0x40)&&(x->style&(WS_VISIBLE|WS_DISABLED))==WS_VISIBLE) { mdi_act(c,x); return; } }
static uint32_t mdiclient(W *w,uint32_t m,uint32_t wp,uint32_t lp) { W *k=wget(wp); switch (m) {
    case WM_CREATE: { uint32_t p=MEM32(lp); if (p) { w->dlg[1]=MEM32(p); w->dlg[2]=MEM32(p+4); } return 0; }
    case WM_ERASEBKGND: gdi_fill(wp,(R){0,0,w->c.r-w->c.l,w->c.b-w->c.t},sys_brush(12)); return 1;
    case 0x220: { W *n=mdi_create(w,lp); return n?n->h:0; } case 0x221: if (k) { uint32_t h=w->h; w_destroy(k); if ((w=wget(h))) mdi_gone(w,wp); } return 0; case 0x222: if (k) mdi_act(w,k); return 0; case 0x223: if (k) show(k,9); return 0; case 0x225: if (k) show(k,3); return 0;
    case 0x224: { W *l=w->child; while (l&&l->next) l=l->next; if (l&&l->h!=w->dlg[0]) mdi_act(w,l); return 0; }
    case 0x226: case 0x227: { int n=0,i=0,W_=w->c.r-w->c.l,H=w->c.b-w->c.t; uint32_t hs[64]; for (W *c=w->child;c&&n<64;c=c->next) if (c->style&WS_VISIBLE) hs[n++]=c->h; for (i=n-1;i>=0;i--) { W *c=wget(hs[i]); if (!c) continue; if (c->style&0x1000000) show(c,9); int q=n-1-i; if (m==0x227) set_pos(c,0,q%8*23,q%8*23,W_*3/4,H*3/4,0x14); else if (wp&1) set_pos(c,0,0,H*q/n,W_,H/n,0x14); else set_pos(c,0,W_*q/n,0,W_/n,H,0x14); } return 1; }
    case 0x229: { W *a=wget(w->dlg[0]); if (lp) MEM32(lp)=a&&(a->style&0x1000000)?1:0; return a?a->h:0; } case 0x230: { W *f=w->par; uint32_t o=f->menu; if (wp) { f->menu=wp; if (f==g_frame) mac_set_menubar(menu_get(wp)); } if (lp) w->dlg[1]=lp; return o; } case 0x234: case 0x228: return 0;
    case WM_SIZE: for (W *c=w->child;c;c=c->next) if (c->style&0x1000000) { uint32_t h=w->h; set_pos(c,0,0,0,w->c.r-w->c.l,w->c.b-w->c.t,0x14); if (!wget(h)) return 0; break; } return 0; case WM_SETFOCUS: if (wget(w->dlg[0])) set_focus(w->dlg[0]); return 0; case 0x210: if ((wp&0xffff)==2) { uint32_t h=w->h; (void)h; if (w->dlg[0]==lp) mdi_gone(w,lp); } return 0; } return def_proc(w,m,wp,lp); }
static void s_mdic(void) { WA(0); RET(w?mdiclient(w,A32(1),A32(2),A32(3)):0,4); } static const win32hle_shim mdi_shims[]={{"hle.MDI",s_mdic},{0,0}};
S(DefMDIChildProcA) { WA(0); uint32_t m=A32(1),wp=A32(2),lp=A32(3); if (!w) RET(0,4); W *c=w->par; switch (m) { case WM_CLOSE: send(c->h,0x221,w->h,0); RET(0,4); case WM_SETFOCUS: case 0x22: send(c->h,0x222,w->h,0); RET(0,4); case 0x24: MEM32(lp+8)=(uint32_t)(c->c.r-c->c.l); MEM32(lp+12)=(uint32_t)(c->c.b-c->c.t); RET(0,4); } RET(def_proc(w,m,wp,lp),4); }
S(DefFrameProcA) { WA(0); W *c=wget(A32(1)); uint32_t m=A32(2),wp=A32(3),lp=A32(4); if (!w) RET(0,5); if (c) switch (m) { case WM_SIZE: set_pos(c,0,0,0,(int)(lp&0xffff),(int)(lp>>16),0x14); break; case WM_SETFOCUS: set_focus(c->h); break; case WM_NCACTIVATE: if (wget(c->dlg[0])) send(c->dlg[0],WM_NCACTIVATE,wp,0); break; case WM_COMMAND: if ((wp&0xffff)>=c->dlg[2]&&c->dlg[2]&&!lp) for (W *x=c->child;x;x=x->next) if (x->id==(wp&0xffff)) { mdi_act(c,x); RET(0,5); } break; } RET(def_proc(w,m,wp,lp),5); }
STUB(TranslateMDISysAccel,0,2)

/* ------------------------------------------------------------ scroll bars */
static int sbar(W *w,uint32_t bar) { return w&&bar<2?(int)bar:0; }
void sb_redraw(W *w,int bar) { if (bar==2) { inval(w,NULL,0); return; } if (!(w->style&(bar?WS_VSCROLL:WS_HSCROLL))||!w_vis(w)) return; uint32_t dc=dc_open(w,1,NULL); sb_draw(dc,r_off(sb_rect(w,bar),-w->r.l,-w->r.t),bar,&w->sb[bar],0); dc_close(dc); }
S(SetScrollPos) { WA(0); uint32_t o=0; if (w) { SB *s=&w->sb[sbar(w,A32(1))]; o=(uint32_t)s->pos; s->pos=MAX(s->min,MIN((int)A32(2),s->max)); if (A32(3)) sb_redraw(w,(int)A32(1)); } RET(o,4); } S(GetScrollPos) { WA(0); RET(w?w->sb[sbar(w,A32(1))].pos:0,2); }
static void sb_show(W *w,uint32_t bar,int on) { if (bar==2) { show(w,on?8:0); return; } uint32_t b=(bar==0||bar==3?WS_HSCROLL:0)|(bar==1||bar==3?WS_VSCROLL:0),n=on?w->style|b:w->style&~b; if (n!=w->style) { w->style=n; set_pos(w,0,0,0,0,0,0x37); } }
S(SetScrollRange) { WA(0); if (w) { SB *s=&w->sb[sbar(w,A32(1))]; s->min=(int)A32(2); s->max=(int)A32(3); s->pos=MAX(s->min,MIN(s->pos,s->max)); if (A32(1)<2) sb_show(w,A32(1),s->min!=s->max); if (A32(4)) sb_redraw(w,(int)A32(1)); } RET(1,5); } S(GetScrollRange) { WA(0); if (w) { SB *s=&w->sb[sbar(w,A32(1))]; MEM32(A32(2))=(uint32_t)s->min; MEM32(A32(3))=(uint32_t)s->max; } RET(1,4); }
S(SetScrollInfo) { WA(0); uint32_t b=A32(1),p=A32(2),f=MEM32(p+4); if (!w) RET(0,4); SB *s=&w->sb[sbar(w,b)]; if (f&1) { s->min=(int)MEM32(p+8); s->max=(int)MEM32(p+12); } if (f&2) s->page=(int)MEM32(p+16); if (f&4) s->pos=(int)MEM32(p+20); int top=s->max-MAX(s->page-1,0); s->pos=MAX(s->min,MIN(s->pos,top)); uint32_t r=(uint32_t)s->pos; if (b<2&&(f&3)) sb_show(w,b,top>s->min||(f&8)); if (A32(3)&&wget(A32(0))) sb_redraw(w,(int)b); RET(r,4); }
S(GetScrollInfo) { WA(0); uint32_t p=A32(2),f=MEM32(p+4); if (!w) RET(0,3); SB *s=&w->sb[sbar(w,A32(1))]; if (f&1) { MEM32(p+8)=(uint32_t)s->min; MEM32(p+12)=(uint32_t)s->max; } if (f&2) MEM32(p+16)=(uint32_t)s->page; if (f&4) MEM32(p+20)=(uint32_t)s->pos; if (f&16) MEM32(p+24)=(uint32_t)(s->trkon?s->trk:s->pos); RET(1,3); }
S(ShowScrollBar) { WA(0); if (w) sb_show(w,A32(1),(int)A32(2)); RET(1,3); }

/* ------------------------------------------------------------ cursors, icons */
typedef struct { uint32_t id,mod,name; int w,h,hx,hy; uint32_t *px; } Cur; static Cur g_cu[200]; static int g_ncu;
uint32_t cur_sys(int id) { for (int i=0;i<g_ncu;i++) if (!g_cu[i].mod&&g_cu[i].name==(uint32_t)id) return 0x00500000u+4u*(uint32_t)i; g_cu[g_ncu].name=(uint32_t)id; return 0x00500000u+4u*(uint32_t)g_ncu++; }
static uint32_t load_pic(uint32_t mod,uint32_t nm,int icon) { if (!mod) return cur_sys((int)nm); for (int i=0;i<g_ncu;i++) if (g_cu[i].mod==mod&&g_cu[i].name==nm&&(int)g_cu[i].id==icon) return 0x00500000u+4u*(uint32_t)i;
    uint32_t r=hle_find_resource(mod,nm,icon?14:12); if (!r||g_ncu>=200) return 0; uint32_t g=hle_resource_data(mod,r,NULL); int n=MEM16(g+4),best=0; for (int i=0;i<n;i++) if (icon?MEM8(g+6+14u*(uint32_t)i)==32:1) { best=i; break; } uint32_t id=MEM16(g+6+14u*(uint32_t)best+12); r=hle_find_resource(mod,id,icon?3:1); if (!r) return 0; uint32_t p=hle_resource_data(mod,r,NULL); Cur *c=&g_cu[g_ncu]; c->mod=mod; c->name=nm; c->id=(uint32_t)icon; if (!icon) { c->hx=MEM16(p); c->hy=MEM16(p+2); p+=4; }
    int w=c->w=(int)MEM32(p+4),h=c->h=(int)MEM32(p+8)/2,bpp=MEM16(p+14),nc=bpp<=8?1<<bpp:0; uint32_t ct=p+MEM32(p),xo=ct+4u*(uint32_t)nc; int st=((w*bpp+31)/32)*4,ms=((w+31)/32)*4; uint32_t an=xo+(uint32_t)(st*h); c->px=malloc((size_t)(w*h)*4);
    for (int y=0;y<h;y++) for (int x=0;x<w;x++) { uint32_t row=xo+(uint32_t)((h-1-y)*st),v=0; if (bpp==1) v=MEM8(row+(uint32_t)(x>>3))>>(7-(x&7))&1; else if (bpp==4) v=x&1?MEM8(row+(uint32_t)(x>>1))&15u:MEM8(row+(uint32_t)(x>>1))>>4; else if (bpp==8) v=MEM8(row+(uint32_t)x); uint32_t rgb=bpp<=8?MEM32(ct+4*v)&0xFFFFFF:MEM32(row+(uint32_t)(x*bpp/8))&0xFFFFFF; int a=MEM8(an+(uint32_t)((h-1-y)*ms+(x>>3)))>>(7-(x&7))&1; c->px[y*w+x]=a?(rgb?0xFF000000u:0):0xFF000000u|rgb; }
    return 0x00500000u+4u*(uint32_t)g_ncu++; }
void cur_set(uint32_t h) { if (h==g_cursor) return; g_cursor=h; uint32_t i=(h-0x00500000u)/4; if (!h) { host_set_cursor(0,0,0,0,0,NULL); return; } if (h<0x00500000u||i>=(uint32_t)g_ncu) return; Cur *c=&g_cu[i]; if (!c->mod) host_set_cursor(c->name,0,0,0,0,NULL); else host_set_cursor(h,c->w,c->h,c->hx,c->hy,c->px); }
int icon_draw(uint32_t dc,uint32_t h,int x,int y) { uint32_t i=(h-0x00500000u)/4; if (h<0x00500000u||i>=(uint32_t)g_ncu) return 0; Cur *c=&g_cu[i]; if (!c->px) return 0; for (int v=0;v<c->h;v++) for (int u=0;u<c->w;u++) { uint32_t p=c->px[v*c->w+u]; if (p>>24) gdi_line(dc,x+u,y+v,x+u,y+v,((p&255)<<16)|(p&0xff00)|((p>>16)&255)); } return c->w; }
S(LoadCursorA) { RET(load_pic(A32(0),A32(1),0),2); } S(LoadIconA) { RET(load_pic(A32(0),A32(1),1),2); } uint32_t icon_load(uint32_t m,uint32_t n) { return load_pic(m,n,1); }
S(SetCursor) { uint32_t o=g_cursor; cur_set(A32(0)); RET(o,1); } STUB(DestroyCursor,1,1) S(LoadBitmapA) { RET(gdi_load_bitmap(A32(0),A32(1)),2); }

/* ------------------------------------------------------------ menus */
static Menu *g_m[512]; Menu *menu_get(uint32_t h) { uint32_t i=(h-0x00300000u)/4; return h>=0x00300000u&&!(h&3)&&i<512?g_m[i]:NULL; }
static Menu *menu_new(void) { for (uint32_t i=1;i<512;i++) if (!g_m[i]) { g_m[i]=calloc(1,sizeof(Menu)); g_m[i]->h=0x00300000u+4*i; return g_m[i]; } return NULL; }
static void mi_set(MItem *it,uint32_t fl,uint32_t id,uint32_t txt) { free(it->text); memset(it,0,sizeof *it); it->flags=fl&~0x400u; if (fl&0x10) { it->sub=menu_get(id); if (it->sub) it->sub->popup=1; } it->id=id; if (!(fl&0x904)&&txt) it->text=strdup(hle_ptr(txt)); else if ((fl&0x104)) it->text=strdup(""); }
static MItem *mi_add(Menu *m,int at) { m->it=realloc(m->it,(size_t)(m->n+1)*sizeof(MItem)); if (at<0||at>m->n) at=m->n; memmove(m->it+at+1,m->it+at,(size_t)(m->n-at)*sizeof(MItem)); memset(m->it+at,0,sizeof(MItem)); m->n++; return m->it+at; }
static uint32_t wstr(uint32_t *p) { uint32_t a=*p,n=0; while (MEM16(a+2*n)) n++; uint32_t h=hle_va(hle_heap_alloc(n+1,1)); for (uint32_t i=0;i<n;i++) MEM8(h+i)=(uint8_t)MEM16(a+2*i); *p=a+2*n+2; return h; }
static Menu *menu_parse(uint32_t *p) { Menu *m=menu_new(); for (;;) { uint32_t f=MEM16(*p); *p+=2; uint32_t id=0; if (!(f&0x10)) { id=MEM16(*p); *p+=2; } uint32_t t=wstr(p); MItem *it; if (f&0x10) { Menu *s=menu_parse(p); it=mi_add(m,-1); mi_set(it,f&~0x80u,s->h,t); } else { it=mi_add(m,-1); int sep=!id&&!MEM8(t); mi_set(it,(f&~0x80u)|(sep?0x800:0),id,t); } hle_heap_free(hle_ptr(t)); if (f&0x80) break; } return m; }
uint32_t menu_load(uint32_t mod,uint32_t nm) { uint32_t r=hle_find_resource(mod,nm,4); if (!r) return 0; uint32_t p=hle_resource_data(mod,r,NULL); p+=4+MEM16(p+2); return menu_parse(&p)->h; }
static MItem *mi_find(Menu *m,uint32_t id,uint32_t fl) { if (!m) return NULL; if (fl&0x400) return id<(uint32_t)m->n?m->it+id:NULL; for (int i=0;i<m->n;i++) { if (m->it[i].sub) { MItem *r=mi_find(m->it[i].sub,id,fl); if (r) return r; } else if (m->it[i].id==id) return m->it+i; } return NULL; }
S(LoadMenuA) { RET(menu_load(A32(0),A32(1)),2); } static void menu_free(Menu *m) { if (!m) return; for (int i=0;i<m->n;i++) { menu_free(m->it[i].sub); free(m->it[i].text); } g_m[(m->h-0x00300000u)/4]=NULL; free(m->it); free(m); } S(DestroyMenu) { menu_free(menu_get(A32(0))); RET(1,1); }
S(GetMenu) { WA(0); RET(w&&!(w->style&WS_CHILD)?w->menu:0,1); } S(SetMenu) { WA(0); if (w) { w->menu=A32(1); if (w==g_frame) mac_set_menubar(menu_get(w->menu)); } RET(1,2); } S(DrawMenuBar) { WA(0); if (w&&w==g_frame) mac_set_menubar(menu_get(w->menu)); RET(1,1); }
S(GetSubMenu) { Menu *m=menu_get(A32(0)); uint32_t i=A32(1); RET(m&&i<(uint32_t)m->n&&m->it[i].sub?m->it[i].sub->h:0,2); } S(GetMenuItemCount) { Menu *m=menu_get(A32(0)); RET(m?m->n:-1,1); } S(GetMenuItemID) { Menu *m=menu_get(A32(0)); uint32_t i=A32(1); RET(m&&i<(uint32_t)m->n?(m->it[i].sub?~0u:m->it[i].id):~0u,2); }
S(GetMenuStringA) { MItem *i=mi_find(menu_get(A32(0)),A32(1),A32(4)); const char *t=i&&i->text?i->text:""; if (A32(2)&&A32(3)) snprintf(ASTR(2),A32(3),"%s",t); RET(strlen(t),5); } S(GetMenuState) { MItem *i=mi_find(menu_get(A32(0)),A32(1),A32(2)); RET(!i?~0u:i->sub?(i->flags&0xff)|(uint32_t)i->sub->n<<8:i->flags,3); }
S(CheckMenuItem) { MItem *i=mi_find(menu_get(A32(0)),A32(1),A32(2)); if (!i) RET(~0u,3); uint32_t o=i->flags&8; i->flags=(i->flags&~8u)|(A32(2)&8); RET(o,3); } S(EnableMenuItem) { MItem *i=mi_find(menu_get(A32(0)),A32(1),A32(2)); if (!i) RET(~0u,3); uint32_t o=i->flags&3; i->flags=(i->flags&~3u)|(A32(2)&3); RET(o,3); }
S(AppendMenuA) { Menu *m=menu_get(A32(0)); if (m) mi_set(mi_add(m,-1),A32(1),A32(2),A32(3)); RET(m!=NULL,4); } S(InsertMenuA) { Menu *m=menu_get(A32(0)); if (m) { int at=-1; if (A32(2)&0x400) at=(int)A32(1); else for (int i=0;i<m->n;i++) if (m->it[i].id==A32(1)) at=i; mi_set(mi_add(m,at),A32(2),A32(3),A32(4)); } RET(m!=NULL,5); }
S(ModifyMenuA) { MItem *i=mi_find(menu_get(A32(0)),A32(1),A32(2)); if (i) { uint32_t c=i->flags&8; mi_set(i,A32(2)|c,A32(3),A32(4)); } RET(i!=NULL,5); } S(DeleteMenu) { Menu *m=menu_get(A32(0)); int f=-1; if (m) { for (int i=0;i<m->n;i++) if (A32(2)&0x400?i==(int)A32(1):m->it[i].id==A32(1)) f=i; if (f>=0) { menu_free(m->it[f].sub); free(m->it[f].text); memmove(m->it+f,m->it+f+1,(size_t)(--m->n-f)*sizeof(MItem)); } } RET(f>=0,3); }
STUB(SetMenuItemBitmaps,1,5) STUB(GetMenuCheckMarkDimensions,13|13<<16,0)
void menu_about_to_show(Menu *m) { if (!g_frame||!menu_get(m->h)) return; Menu *b=menu_get(g_frame->menu); uint32_t ix=0; if (b) for (int i=0;i<b->n;i++) if (b->it[i].sub==m) ix=(uint32_t)i; send(g_frame->h,0x117,m->h,ix); }
/* a dialog disables the frame: then, as on Windows, its menu and close button do nothing */
static int frame_busy(void) { if (g_frame&&(g_frame->style&WS_DISABLED)) { mac_beep(); return 1; } return 0; }
void user_close_app(void) { if (!g_frame) exit(0); if (!frame_busy()) user_post(g_frame->h,0x112,0xF060,0); }
void menu_chosen(uint32_t id) { if (g_frame&&!frame_busy()) user_post(g_frame->h,WM_COMMAND,id&0xffff,0); }
S(TrackPopupMenu) { Menu *m=menu_get(A32(0)); W *w=wget(A32(5)); uint32_t id=0; if (m&&w) { send(w->h,0x116,m->h,0); send(w->h,0x117,m->h,0); id=mac_popup(m,(int)A32(2),(int)A32(3)); memset(g_key,0,8); memset(g_akey,0,8); if (id&&!(A32(1)&0x100)) user_post(w->h,WM_COMMAND,id,0); } RET(A32(1)&0x100?id:1,7); }
S(LoadAcceleratorsA) { uint32_t r=hle_find_resource(A32(0),A32(1),9); RET(r?hle_resource_data(A32(0),r,NULL):0,2); }
S(TranslateAcceleratorA) { uint32_t t=A32(1),p=A32(2); if (!t||!p) RET(0,3); uint32_t m=MEM32(p+4),k=MEM32(p+8); int key=m==WM_KEYDOWN||m==0x104,chr=m==WM_CHAR||m==0x106; if (!key&&!chr) RET(0,3); int sh=g_key[16]>>7,ct=g_key[17]>>7,al=g_key[18]>>7;
    for (;;t+=8) { uint32_t f=MEM16(t),c=MEM16(t+2),id=MEM16(t+4); int ok=f&1?key&&c==k&&((f>>2)&1)==(uint32_t)sh&&((f>>3)&1)==(uint32_t)ct&&((f>>4)&1)==(uint32_t)al:chr&&c==k; if (ok) { Menu *b=g_frame?menu_get(g_frame->menu):NULL; if (b) for (int i=0;i<b->n;i++) if (b->it[i].sub&&mi_find(b->it[i].sub,id,0)) menu_about_to_show(b->it[i].sub); MItem *it=mi_find(b,id,0); g_cur.ch=0; if (!it||!(it->flags&3)) send(A32(0),WM_COMMAND,id|0x10000,0); RET(1,3); } if (f&0x80) break; } RET(0,3); }

/* ------------------------------------------------------------ dialogs */
static W *dlg_item(W *d,uint32_t id) { if (d) for (W *c=d->child;c;c=c->next) if ((c->id&0xffff)==(id&0xffff)) return c; return NULL; }
#define DI(a,b) W *w=dlg_item(wget(A32(a)),A32(b))
S(GetDlgItem) { DI(0,1); RET(w?w->h:0,2); } S(SendDlgItemMessageA) { DI(0,1); RET(w?send(w->h,A32(2),A32(3),A32(4)):0,5); } S(SetDlgItemTextA) { DI(0,1); RET(w?send(w->h,WM_SETTEXT,0,A32(2)):0,3); } S(IsDlgButtonChecked) { DI(0,1); RET(w?send(w->h,0xF0,0,0):0,2); }
S(SetDlgItemInt) { DI(0,1); char b[20]; snprintf(b,20,A32(3)?"%d":"%u",A32(2)); if (w) send_str(w->h,WM_SETTEXT,0,b); RET(1,4); } S(GetDlgItemInt) { DI(0,1); const char *s=w&&w->text?w->text:""; char *e; long v=strtol(s,&e,10); if (A32(2)) MEM32(A32(2))=e!=s; RET(v,4); }
static uint32_t code_of(W *c) { return send(c->h,WM_GETDLGCODE,0,0); }
static int okc(W *c) { return (c->style&(WS_VISIBLE|WS_DISABLED))==WS_VISIBLE; }
static W *next_tab(W *d,W *c,int prev) { W *l[400]; int n=0,at=-1; for (W *x=d->child;x&&n<400;x=x->next) { if (x==c) at=n; l[n++]=x; } if (!n) return NULL; for (int k=1;k<=n;k++) { int i=((at<0?(prev?0:-1):at)+(prev?-k:k)+2*n)%n; if (okc(l[i])&&(l[i]->style&WS_TABSTOP)) return l[i]; } return c; }
static W *next_grp(W *d,W *c,int prev) { W *l[400]; int n=0,at=0; for (W *x=d->child;x&&n<400;x=x->next) { if (x==c) at=n; l[n++]=x; } if (!n) return NULL; int a=at,b=at+1; while (a>0&&!(l[a]->style&WS_GROUP)) a--; while (b<n&&!(l[b]->style&WS_GROUP)) b++; for (int k=1;k<=b-a;k++) { int i=a+((at-a)+(prev?-k:k)+2*(b-a))%(b-a); if (okc(l[i])) return l[i]; } return c; }
S(GetNextDlgTabItem) { W *d=wget(A32(0)),*r=d?next_tab(d,wget(A32(1)),(int)A32(2)):NULL; RET(r?r->h:0,3); } S(GetNextDlgGroupItem) { W *d=wget(A32(0)),*r=d?next_grp(d,wget(A32(1)),(int)A32(2)):NULL; RET(r?r->h:0,3); }
static void dlg_focus(W *c) { if (!c) return; set_focus(c->h); if (code_of(c)&8) send(c->h,0xB1,0,~0u); }
static int dlg_msg(W *d,uint32_t h,uint32_t m,uint32_t wp,uint32_t lp) { W *t=wget(h); if (!t) return 0; int in=0; for (W *x=t;x;x=x->par) if (x==d) in=1; if (!in) return 0; uint32_t dc=(m==WM_KEYDOWN||m==WM_CHAR)?code_of(t):0;
    if (m==WM_KEYDOWN) { if (dc&4) return 0; switch (wp) { case 9: if (dc&2) return 0; dlg_focus(next_tab(d,t->par==d?t:NULL,g_key[16]>>7)); return 1; case 0x25: case 0x26: case 0x27: case 0x28: if (dc&1) return 0; { W *n=next_grp(d,t,wp<0x27); if (n&&n!=t) { dlg_focus(n); if (code_of(n)&0x40) send(n->h,0xF5,0,0); } } return 1;
        case 13: { uint32_t id=dc&0x10||(t->kind==K_BUTTON&&(t->style&15)<2)?t->id:d->defid?d->defid:1; W *b=dlg_item(d,id); if (!b||okc(b)) send(d->h,WM_COMMAND,id,b?b->h:0); g_cur.ch=0; return 1; } case 27: { W *b=dlg_item(d,2); if (!b||okc(b)) send(d->h,WM_COMMAND,2,b?b->h:0); g_cur.ch=0; return 1; } } }
    if ((m==WM_CHAR&&!(dc&0x80))||m==0x106) for (W *c=d->child;c;c=c->next) if (okc(c)&&c->text) { const char *a=strchr(c->text,'&'); if (a&&a[1]!='&'&&tolower(a[1])==tolower((int)wp)) { if (c->kind==K_STATIC) dlg_focus(next_tab(d,c,0)); else if (c->kind==K_BUTTON&&(c->style&15)!=7) { dlg_focus(c); send(c->h,0xF5,0,0); } return 1; } }
    translate(h,m,lp); dispatch(h,m,wp,lp); return 1; }
S(IsDialogMessageA) { W *d=wget(A32(0)); uint32_t p=A32(1); RET(d?dlg_msg(d,MEM32(p),MEM32(p+4),MEM32(p+8),MEM32(p+12)):0,2); }
uint32_t dlg_proc(W *w,uint32_t m,uint32_t wp,uint32_t lp) { uint32_t h=w->h; w->dlg[0]=0; uint32_t r=w->dlg[1]?call_proc(w->dlg[1],h,m,wp,lp):0; if (!(w=wget(h))) return r; if (r) return m==0x110||m==0x39||m==0x2E||m==0x2F||(m>=0x132&&m<=0x138)?r:w->dlg[0];
    switch (m) { case WM_ERASEBKGND: { uint32_t b=send(h,0x136,wp,h); gdi_fill(wp,(R){0,0,w->c.r-w->c.l,w->c.b-w->c.t},b?b:sys_brush(15)); return 1; } case WM_CLOSE: { W *b=dlg_item(w,2); if (!b||!(b->style&WS_DISABLED)) user_post(h,WM_COMMAND,2,b?b->h:0); return 0; } case 0x400: return w->defid?w->defid|0x534B0000u:0; case 0x401: { W *o=dlg_item(w,w->defid),*n=dlg_item(w,wp); if (o&&(o->style&15)==1) { o->style&=~1u; inval(o,NULL,0); } if (n&&(n->style&15)==0&&n->kind==K_BUTTON) { n->style|=1; inval(n,NULL,0); } w->defid=wp; return 1; }
    case WM_ACTIVATE: if (wp&0xffff) { W *f=wget(w->savef); if (f&&okc(f)) set_focus(w->savef); else { W *t=next_tab(w,NULL,0); if (t) set_focus(t->h); } } else w->savef=g_focus; return 0; case WM_SETFOCUS: { W *f=wget(w->savef); if (!f) f=next_tab(w,NULL,0); if (f&&f->par==w) set_focus(f->h); return 0; } case 0x28: if (lp&0xffff) set_focus(wp); else { W *t=next_tab(w,wget(g_focus),(int)wp); if (t) set_focus(t->h); } return 0; case WM_GETFONT: return w->font; case WM_SETFONT: w->font=wp; return 0; }
    return def_proc(w,m,wp,lp); }
#define AL4(p) (((p)+3)&~3u)
static W *dlg_make(uint32_t inst,uint32_t t,uint32_t par,uint32_t proc,uint32_t param) {
    uint32_t st=MEM32(t),ex=MEM32(t+4); int n=MEM16(t+8),x=(int16_t)MEM16(t+10),y=(int16_t)MEM16(t+12),cx=(int16_t)MEM16(t+14),cy=(int16_t)MEM16(t+16); uint32_t p=t+18,menu=0,cls=0,clsh=0;
    if (MEM16(p)==0xFFFF) { menu=menu_load(inst,MEM16(p+2)); p+=4; } else if (MEM16(p)) { uint32_t s=wstr(&p); menu=menu_load(inst,s); } else p+=2;
    if (MEM16(p)==0xFFFF) { cls=MEM16(p+2); p+=4; } else if (MEM16(p)) cls=clsh=wstr(&p); else p+=2; uint32_t title=wstr(&p); uint32_t font=0; int bx=6,by=13;
    if (st&0x40) { int pt=MEM16(p); p+=2; uint32_t f=wstr(&p); char *fn=hle_ptr(f); font=gdi_font(-(pt*96+36)/72,400,fn); Rgn v={0}; uint32_t dc=gdi_window_dc(0,0,0,&v); gdi_select(dc,font); int bw=(gdi_text_w(dc,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz",52)/26+1)/2; if (!(pt==8&&(strcasestr(fn,"sans")||strcasestr(fn,"helv")))) bx=bw,by=gdi_font_h(dc); gdi_free_dc(dc); hle_heap_free(fn); }
    uint32_t k=hle_scratch_mark(); if (!cls) cls=hle_scratch_copy("#32770",7); int pw=cx*bx/4,ph=cy*by/8,b=border_of(st,ex|((st&0x80)?1:0)),c=cap_of(st,ex); int wx=x*bx/4,wy=y*by/8; W *pp=wget(par);
    if (!(st&WS_CHILD)) { if (st&0x80) ex|=1; W *tp=pp?w_top(pp):NULL; if (x==(int16_t)0x8000||(st&0x800)) { wx=(g_sw-pw)/2-b; wy=(g_sh-ph)/2-b-c; } else if (!(st&1)&&tp) { wx+=pp->c.l; wy+=pp->c.t; } wx=MAX(0,MIN(wx,g_sw-pw-2*b)); wy=MAX(0,MIN(wy,g_sh-ph-2*b-c)); }
    W *d=w_create(ex|0x10000,cls,title,st&~WS_VISIBLE,wx,wy,pw+2*b,ph+2*b+c,par,(st&WS_CHILD)?0:menu,inst,0); hle_scratch_release(k); hle_heap_free(hle_ptr(title)); if (clsh) hle_heap_free(hle_ptr(clsh)); if (!d) return NULL; uint32_t h=d->h; d->isdlg=1; d->dlg[1]=proc; if (font) { d->font=font; send(h,WM_SETFONT,font,0); }
    for (int i=0;i<n&&(d=wget(h));i++) { p=AL4(p); uint32_t cs=MEM32(p),ce=MEM32(p+4); int ix=(int16_t)MEM16(p+8),iy=(int16_t)MEM16(p+10),iw=(int16_t)MEM16(p+12),ih=(int16_t)MEM16(p+14); uint32_t id=MEM16(p+16); p+=18; k=hle_scratch_mark(); uint32_t cn,cf=0,tx,tf=0; static const char *std[]={"Button","Edit","Static","ListBox","ScrollBar","ComboBox"};
        if (MEM16(p)==0xFFFF) { int a=MEM16(p+2)-0x80; cn=hle_scratch_copy(a>=0&&a<6?std[a]:"Static",16); p+=4; } else cn=cf=wstr(&p); if (MEM16(p)==0xFFFF) { char bb[16]; snprintf(bb,16,"#%u",MEM16(p+2)); tx=hle_scratch_copy(bb,16); p+=4; } else tx=tf=wstr(&p); uint32_t ed=MEM16(p); uint32_t edp=ed?p:0; p+=2+ed;
        int l=ix*bx/4,tt=iy*by/8; W *w=w_create(ce|4,cn,tx,cs|WS_CHILD,l,tt,(ix+iw)*bx/4-l,(iy+ih)*by/8-tt,h,id,inst,edp); if (w) { if (font) send(w->h,WM_SETFONT,font,0); if (w->kind==K_BUTTON&&(w->style&15)==1&&wget(h)) wget(h)->defid=id; } else fprintf(stderr,"[dlg] control %s failed\n",(char*)hle_ptr(cn)); hle_scratch_release(k); if (cf) hle_heap_free(hle_ptr(cf)); if (tf) hle_heap_free(hle_ptr(tf)); }
    if (!(d=wget(h))) return NULL; W *f=next_tab(d,NULL,0); uint32_t fh=f?f->h:h; uint32_t r=proc?send(h,0x110,fh,param):1; if ((d=wget(h))&&!d->ended) { if (r&&!(st&WS_CHILD)) { d->savef=fh; } if ((st&WS_VISIBLE)) show(d,(st&WS_CHILD)?8:5); if (r&&(d=wget(h))&&wget(fh)&&!(st&WS_CHILD)) dlg_focus(wget(fh)); } return wget(h); }
/* a window holding the mouse must let go before a dialog takes over, or it thinks the button is still down */
static void cancel_capture(void) { uint32_t c=g_capture; if (c&&wget(c)) send(c,0x1F,0,0); if (g_capture==c) g_capture=0; }
static uint32_t dlg_run(W *d,uint32_t par) { if (!d) return ~0u; uint32_t h=d->h; cancel_capture(); if (!wget(h)) return ~0u; W *o=wget(par); if (o) o=w_top(o); uint32_t oh=o?o->h:0; int dis=o&&!(o->style&WS_DISABLED); if (dis) { o->style|=WS_DISABLED; send(oh,0x0A,0,0); } if (!d->ended&&!(d->style&WS_VISIBLE)) show(d,5); g_capture=0;
    while ((d=wget(h))&&!d->ended) { while (!get(0,0,0,1)) { wait_msg(); } Msg c=g_cur; if (c.m==WM_QUIT) { g_quit=1; g_quitcode=c.w; break; } int eat=0; if (g_nhook) { uint32_t k=hle_scratch_mark(),p=hle_scratch(28); put_msg(p); eat=(int)hook(-1,0,0,p); hle_scratch_release(k); } if (!eat&&!((d=wget(h))&&dlg_msg(d,c.h,c.m,c.w,c.l))) { translate(c.h,c.m,c.l); dispatch(c.h,c.m,c.w,c.l); } }
    uint32_t r=d?d->result:0; if (dis&&(o=wget(oh))) { o->style&=~WS_DISABLED; send(oh,0x0A,1,0); } if ((d=wget(h))) w_destroy(d); if (oh&&wget(oh)) activate(wget(oh)); return r; }
static uint32_t dlg_res(uint32_t m,uint32_t n) { uint32_t r=hle_find_resource(m,n,5); return r?hle_resource_data(m,r,NULL):0; }
S(CreateDialogParamA) { uint32_t t=dlg_res(A32(0),A32(1)); W *d=t?dlg_make(A32(0),t,A32(2),A32(3),A32(4)):NULL; RET(d?d->h:0,5); } S(CreateDialogIndirectParamA) { W *d=dlg_make(A32(0),A32(1),A32(2),A32(3),A32(4)); RET(d?d->h:0,5); }
S(DialogBoxParamA) { uint32_t t=dlg_res(A32(0),A32(1)); RET(t?dlg_run(dlg_make(A32(0),t,A32(2),A32(3),A32(4)),A32(2)):~0u,5); } S(DialogBoxIndirectParamA) { RET(dlg_run(dlg_make(A32(0),A32(1),A32(2),A32(3),A32(4)),A32(2)),5); } S(EndDialog) { WA(0); if (w) { w->ended=1; w->result=A32(1); show(w,0); } RET(1,2); }
S(GetDialogBaseUnits) { RET(8|16<<16,0); }
static void s_MsgProc(void) { WA(0); if (A32(1)==0x110) RET(1,4); if (A32(1)==WM_COMMAND&&w) { w->ended=1; w->result=A32(2)&0xffff; RET(1,4); } RET(0,4); }
int user_msgbox(const char *text,const char *title,uint32_t fl) { static const char *B[6][3]={{"OK"},{"OK","Cancel"},{"&Abort","&Retry","&Ignore"},{"&Yes","&No","Cancel"},{"&Yes","&No"},{"&Retry","Cancel"}}; static const int I[6][3]={{1},{1,2},{3,4,5},{6,7,2},{6,7},{4,2}}; int t=(int)(fl&15)%6,nb=0; while (nb<3&&B[t][nb]) nb++; if (g_trace||g_headless) fprintf(stderr,"[msgbox] %s: %s\n",title,text);
    Rgn v={0}; uint32_t dc=gdi_window_dc(0,0,0,&v),f=gdi_font(-11,400,"MS Sans Serif"); gdi_select(dc,f); R r={0,0,360,0}; int h=gdi_drawtext(dc,text,-1,&r,0xC50); gdi_free_dc(dc); int w=MAX(r.r+10,nb*60+10),W4=w*4/6+14,H=h*8/13+38;
    uint32_t k=hle_scratch_mark(),b=hle_scratch((uint32_t)(strlen(text)+strlen(title))*2+1024),p=b; 
#define D2(x) (MEM16(p)=(uint16_t)(x),p+=2)
#define WS_(s) do { for (const char *q=s;*q;q++) D2((uint8_t)*q); D2(0); } while (0)
    MEM32(p)=0x80C808C0u; p+=8; D2(nb+1); D2(0); D2(0); D2(W4); D2(H); D2(0); D2(0); WS_(title); D2(8); WS_("MS Sans Serif"); p=AL4(p); MEM32(p)=0x50000080u; p+=8; D2(7); D2(7); D2(W4-10); D2(H-32); D2(0xFFFF); D2(0xFFFF); D2(0x82); WS_(text); D2(0);
    for (int i=0;i<nb;i++) { p=AL4(p); MEM32(p)=0x50010000u|(i==(int)((fl>>8)&3)); p+=8; D2(W4/2-nb*22+i*44+2); D2(H-20); D2(40); D2(14); D2(I[t][i]); D2(0xFFFF); D2(0x80); WS_(B[t][i]); D2(0); }
    uint32_t own=g_active?g_active:g_frame?g_frame->h:0; uint32_t res=dlg_run(dlg_make(0x400000,b,own,hle_resolve("hle.MsgProc"),0),own); hle_scratch_release(k); return (int)res; }
S(MessageBoxA) { RET(user_msgbox(A32(1)?ASTR(1):"",A32(2)?ASTR(2):"Error",A32(3)),4); } STUB(MessageBeep,1,1)
S(WinHelpA) { RET(1,4); }

/* ------------------------------------------------------------ rectangles and strings */
S(SetRect) { r_put(A32(0),(R){(int)A32(1),(int)A32(2),(int)A32(3),(int)A32(4)}); RET(1,5); } S(SetRectEmpty) { r_put(A32(0),(R){0,0,0,0}); RET(1,1); } S(CopyRect) { r_put(A32(0),r_get(A32(1))); RET(1,2); } S(IsRectEmpty) { RET(r_empty(r_get(A32(0))),1); } S(EqualRect) { R a=r_get(A32(0)),b=r_get(A32(1)); RET(!memcmp(&a,&b,16),2); } S(OffsetRect) { r_put(A32(0),r_off(r_get(A32(0)),(int)A32(1),(int)A32(2))); RET(1,3); }
S(InflateRect) { R r=r_get(A32(0)); int x=(int)A32(1),y=(int)A32(2); r_put(A32(0),(R){r.l-x,r.t-y,r.r+x,r.b+y}); RET(1,3); } S(PtInRect) { RET(r_has(r_get(A32(0)),(int)A32(1),(int)A32(2)),3); } S(IntersectRect) { R r=r_and(r_get(A32(1)),r_get(A32(2))); int e=r_empty(r); if (e) r=(R){0,0,0,0}; r_put(A32(0),r); RET(!e,3); } S(UnionRect) { R a=r_get(A32(1)),b=r_get(A32(2)),r=r_empty(a)?b:r_empty(b)?a:(R){MIN(a.l,b.l),MIN(a.t,b.t),MAX(a.r,b.r),MAX(a.b,b.b)}; r_put(A32(0),r); RET(!r_empty(r),3); }
static uint8_t lo(uint8_t c) { return (c>='A'&&c<='Z')||(c>=0xC0&&c<=0xDE&&c!=0xD7)?c+32:c; } static uint8_t up(uint8_t c) { return (c>='a'&&c<='z')||(c>=0xE0&&c<=0xFE&&c!=0xF7)?c-32:c; }
S(CharLowerA) { uint32_t p=A32(0); if (p<0x10000) RET(lo((uint8_t)p),1); for (uint32_t q=p;MEM8(q);q++) MEM8(q)=lo(MEM8(q)); RET(p,1); } S(CharUpperA) { uint32_t p=A32(0); if (p<0x10000) RET(up((uint8_t)p),1); for (uint32_t q=p;MEM8(q);q++) MEM8(q)=up(MEM8(q)); RET(p,1); } S(CharLowerBuffA) { for (uint32_t i=0;i<A32(1);i++) MEM8(A32(0)+i)=lo(MEM8(A32(0)+i)); RET(A32(1),2); } S(IsCharLowerA) { uint8_t c=(uint8_t)A32(0); RET(up(c)!=c,1); } S(IsCharAlphaNumericA) { uint8_t c=(uint8_t)A32(0); RET((c>='0'&&c<='9')||up(c)!=c||lo(c)!=c,1); }
S(CharToOemA) { strcpy(ASTR(1),ASTR(0)); RET(1,2); } S(OemToCharA) { strcpy(ASTR(1),ASTR(0)); RET(1,2); } S(CharToOemBuffA) { memmove(APTR(1),APTR(0),A32(2)); RET(1,3); } S(OemToCharBuffA) { memmove(APTR(1),APTR(0),A32(2)); RET(1,3); }
static void s_wsprintfA(void) { char b[2048]; int n=hle_guest_format(b,sizeof b,ASTR(1),g_esp+12); memcpy(APTR(0),b,(size_t)n+1); RET(n,0); } S(wvsprintfA) { char b[2048]; int n=hle_guest_format(b,sizeof b,ASTR(1),A32(2)); memcpy(APTR(0),b,(size_t)n+1); RET(n,3); }
S(RegisterWindowMessageA) { static char *nm[128]; static int n; for (int i=0;i<n;i++) if (!strcasecmp(nm[i],ASTR(0))) RET(0xC100+i,1); nm[n]=strdup(ASTR(0)); RET(0xC100+n++,1); } STUB(ShowCaret,1,1) S(UnpackDDElParam) { RET(1,4); } STUB(ReuseDDElParam,0,5)

uint32_t user_frame(void) { return g_frame?g_frame->h:0; } uint32_t user_focus(void) { return g_focus; }
static void dump(W *p,int d) { for (W *w=p->child;w;w=w->next) { fprintf(stderr,"%*s%x %s '%s' id %d st %08x ex %x (%d,%d %dx%d)%s%s\n",d*2,"",w->h,g_cls[w->cls].name,w->text?w->text:"",w->id,w->style,w->ex,w->r.l,w->r.t,w->r.r-w->r.l,w->r.b-w->r.t,w->style&WS_VISIBLE?"":" hidden",w->style&WS_DISABLED?" disabled":""); dump(w,d+1); } } void user_dump(void) { fprintf(stderr,"[tree] focus %x active %x capture %x\n",g_focus,g_active,g_capture); dump(g_desk,1); }
void user_screen_resized(void) { g_desk->r=g_desk->c=(R){0,0,g_sw,g_sh}; if (g_frame) set_pos(g_frame,0,0,0,g_sw,g_sh,0x34); expose_r(g_desk->r); }
static const win32hle_shim builtin[]={{"hle.DefWindowProc",s_DefWindowProcA},{"hle.MsgProc",s_MsgProc},{0,0}};
void user_init(void) { win32hle_register(builtin); ctl_init(); win32hle_register(mdi_shims); cls_builtin("MDICLIENT","hle.MDI",32512,0); cls_add("#32769",0,hle_resolve("hle.DefWindowProc"),0,0,0); g_desk=g_w[1]=calloc(1,sizeof(W)); g_wn=2; g_desk->h=HW+4; g_desk->cls=g_ncls-1; g_desk->proc=hle_resolve("hle.DefWindowProc"); g_desk->style=WS_VISIBLE|WS_CLIPCHILDREN; g_desk->r=g_desk->c=(R){0,0,g_sw,g_sh}; }
void cls_builtin(const char *n,const char *proc,uint32_t cur,uint32_t style) { cls_add(n,8|style,hle_resolve(proc),strcmp(n,"#32770")?0:30,cur_sys((int)cur),0); }

const win32hle_shim shims_user[]={ T(RegisterClassA),T(GetClassInfoA),T(GetClassNameA),T(SetWindowsHookExA),T(UnhookWindowsHookEx),T(CallNextHookEx),T(GetMessageA),T(PeekMessageA),T(WaitMessage),T(DispatchMessageA),T(TranslateMessage),T(PostMessageA),T(SendMessageA),T(PostQuitMessage),T(CallWindowProcA),T(GetMessagePos),T(GetMessageTime),T(SetMessageQueue),T(SetTimer),T(KillTimer),
 T(BeginPaint),T(EndPaint),T(GetDC),T(GetWindowDC),T(GetDCEx),T(ReleaseDC),T(InvalidateRect),T(ValidateRect),T(UpdateWindow),T(RedrawWindow),T(GetUpdateRect),T(ScrollWindow),T(LockWindowUpdate),T(AdjustWindowRectEx),T(SetWindowPos),T(MoveWindow),T(BeginDeferWindowPos),T(EndDeferWindowPos),T(DeferWindowPos),T(BringWindowToTop),T(ShowWindow),T(ShowOwnedPopups),
 T(SetFocus),T(GetFocus),T(GetActiveWindow),T(GetForegroundWindow),T(SetActiveWindow),T(SetForegroundWindow),T(SetCapture),T(ReleaseCapture),T(GetCapture),T(EnableWindow),T(IsWindowEnabled),T(IsWindow),T(IsWindowVisible),T(IsIconic),T(IsZoomed),T(IsChild),T(GetKeyState),T(GetAsyncKeyState),T(GetCursorPos),T(ShowCursor),T(CreateWindowExA),T(DestroyWindow),T(SetParent),
 T(GetWindowLongA),T(SetWindowLongA),T(GetDlgCtrlID),T(SetPropA),T(GetPropA),T(RemovePropA),T(SetWindowTextA),T(GetWindowTextA),T(GetWindowTextLengthA),T(GetParent),T(GetDesktopWindow),T(GetTopWindow),T(GetWindow),T(GetLastActivePopup),T(GetWindowRect),T(GetClientRect),T(ClientToScreen),T(ScreenToClient),T(WindowFromPoint),T(ChildWindowFromPoint),T(GetWindowThreadProcessId),T(FlashWindow),T(GetSystemMetrics),T(SystemParametersInfoA),
 T(DefWindowProcA),T(DefMDIChildProcA),T(DefFrameProcA),T(TranslateMDISysAccel),T(SetScrollInfo),T(GetScrollInfo),T(SetScrollPos),T(GetScrollPos),T(SetScrollRange),T(GetScrollRange),T(ShowScrollBar),T(LoadCursorA),T(LoadIconA),T(SetCursor),T(DestroyCursor),T(LoadBitmapA),
 T(LoadMenuA),T(DestroyMenu),T(GetMenu),T(SetMenu),T(DrawMenuBar),T(GetSubMenu),T(GetMenuItemCount),T(GetMenuItemID),T(GetMenuStringA),T(GetMenuState),T(CheckMenuItem),T(EnableMenuItem),T(AppendMenuA),T(InsertMenuA),T(ModifyMenuA),T(DeleteMenu),T(SetMenuItemBitmaps),T(GetMenuCheckMarkDimensions),T(TrackPopupMenu),T(LoadAcceleratorsA),T(TranslateAcceleratorA),
 T(GetDlgItem),T(SendDlgItemMessageA),T(SetDlgItemTextA),T(IsDlgButtonChecked),T(SetDlgItemInt),T(GetDlgItemInt),T(GetNextDlgTabItem),T(GetNextDlgGroupItem),T(IsDialogMessageA),T(CreateDialogParamA),T(CreateDialogIndirectParamA),T(DialogBoxParamA),T(DialogBoxIndirectParamA),T(EndDialog),T(GetDialogBaseUnits),T(MessageBoxA),T(MessageBeep),T(WinHelpA),
 T(SetRect),T(SetRectEmpty),T(CopyRect),T(IsRectEmpty),T(EqualRect),T(OffsetRect),T(InflateRect),T(PtInRect),T(IntersectRect),T(UnionRect),T(CharLowerA),T(CharUpperA),T(CharLowerBuffA),T(IsCharLowerA),T(IsCharAlphaNumericA),T(CharToOemA),T(OemToCharA),T(CharToOemBuffA),T(OemToCharBuffA),T(wsprintfA),T(wvsprintfA),T(RegisterWindowMessageA),T(ShowCaret),T(UnpackDDElParam),T(ReuseDDElParam),{0,0} };
uint32_t user_shift(void) { return g_key[16]>>7; }
void user_press(uint32_t id) { W *a=wget(g_active),*w=dlg_item(a,id); if (!w) { fprintf(stderr,"[script] no control %u in %x\n",id,g_active); return; } int x=(w->r.l+w->r.r)/2,y=(w->r.t+w->r.b)/2; user_mouse(0x200,x,y,0); user_mouse(0x201,x,y,0); user_mouse(0x202,x,y,0); }
