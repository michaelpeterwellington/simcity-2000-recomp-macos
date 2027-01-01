/*
 * main.c - the Mac host: a window for the 256-colour screen, mouse and
 * keyboard in, sound and music out, and the boot of the recompiled game.
 *
 *   sc2k [options] <folder with SIMCITY.EXE> [city.sc2]
 *   --headless WxH   no window; with --script, for tests
 *   --script "..."   T:verb args; ...  (T in ms) click x,y | down x,y | up x,y | move x,y | rclick x,y | key VK | type text | cmd id | shot file | dump | quit
 */
#include "win.h"
#include "host.h"
#include "pe_loader.h"
#include <SDL3/SDL.h>
#include <pthread.h>
#include <signal.h>
#include <fcntl.h>
#include <execinfo.h>
#include <sys/stat.h>
#include <unistd.h>

int g_headless, g_trace; static SDL_Window *g_win; static SDL_Renderer *g_ren; static SDL_Texture *g_tex; static int g_tw, g_th;
static uint32_t g_last; static char g_support[1024]; const char *g_file_answer;
uint32_t host_ms(void) { return (uint32_t)SDL_GetTicks(); }

/* ------------------------------------------------------------ picture */
static void present(void) {
    g_last = host_ms(); if (g_headless || !g_fb_dirty || !g_ren) return; g_fb_dirty = 0;
    if (!g_tex || g_tw != g_sw || g_th != g_sh) { if (g_tex) SDL_DestroyTexture(g_tex); g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, g_tw = g_sw, g_th = g_sh); SDL_SetTextureScaleMode(g_tex, SDL_SCALEMODE_NEAREST); }
    void *p; int pitch; if (!SDL_LockTexture(g_tex, NULL, &p, &pitch)) return;
    for (int y = 0; y < g_sh; y++) { uint32_t *o = (uint32_t *)((char *)p + y * pitch); const uint8_t *s = g_fb + (size_t)y * (size_t)g_sw; for (int x = 0; x < g_sw; x++) o[x] = g_syspal[s[x]]; }
    SDL_UnlockTexture(g_tex); SDL_RenderClear(g_ren); SDL_RenderTexture(g_ren, g_tex, NULL, NULL); SDL_RenderPresent(g_ren);
}
void host_present_soon(void) { if (pthread_main_np() && host_ms() - g_last > 40) present(); }   /* long work still shows */
static void shot(const char *n) { char f[1200]; const char *d = getenv("SC2K_SHOTS"); snprintf(f, sizeof f, "%s%s%s", d ? d : "", d ? "/" : "", n); FILE *o = fopen(f, "wb"); if (!o) return; fprintf(o, "P6\n%d %d\n255\n", g_sw, g_sh); for (int i = 0; i < g_sw * g_sh; i++) { uint32_t c = g_syspal[g_fb[i]]; fputc(c >> 16 & 255, o); fputc(c >> 8 & 255, o); fputc(c & 255, o); } fclose(o); fprintf(stderr, "[shot] %s\n", f); }

/* ------------------------------------------------------------ input */
static uint32_t vk_of(SDL_Keycode k) {
    if (k >= 'a' && k <= 'z') return (uint32_t)k - 32; if (k >= '0' && k <= '9') return (uint32_t)k; if (k >= SDLK_F1 && k <= SDLK_F12) return 0x70u + (uint32_t)(k - SDLK_F1);
    switch (k) { case SDLK_RETURN: case SDLK_KP_ENTER: return 13; case SDLK_ESCAPE: return 27; case SDLK_BACKSPACE: return 8; case SDLK_TAB: return 9; case SDLK_SPACE: return 32; case SDLK_LEFT: return 0x25; case SDLK_UP: return 0x26; case SDLK_RIGHT: return 0x27; case SDLK_DOWN: return 0x28; case SDLK_DELETE: return 0x2E; case SDLK_INSERT: return 0x2D; case SDLK_HOME: return 0x24; case SDLK_END: return 0x23; case SDLK_PAGEUP: return 0x21; case SDLK_PAGEDOWN: return 0x22;
    case SDLK_LSHIFT: case SDLK_RSHIFT: return 16; case SDLK_LCTRL: case SDLK_RCTRL: case SDLK_LGUI: case SDLK_RGUI: return 17; case SDLK_LALT: case SDLK_RALT: return 18; case SDLK_KP_PLUS: return 0x6B; case SDLK_KP_MINUS: return 0x6D; case '-': return 0xBD; case '=': case '+': return 0xBB; case ',': return 0xBC; case '.': return 0xBE; case '/': return 0xBF; case ';': return 0xBA; case '\'': return 0xDE; case '[': return 0xDB; case ']': return 0xDD; case '\\': return 0xDC; case '`': return 0xC0; }
    return 0; }
static void key(const SDL_KeyboardEvent *e) { uint32_t vk = vk_of(e->key); if (!vk) return; int ch = 0, ctl = (e->mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0; SDL_Keycode c = SDL_GetKeyFromScancode(e->scancode, e->mod & (SDL_KMOD_SHIFT | SDL_KMOD_CAPS), false);
    if (ctl && e->key >= 'a' && e->key <= 'z') ch = (int)e->key - 96; else if (!ctl && c >= 32 && c < 256) ch = (int)c; if (vk == 13 || vk == 8 || vk == 9 || vk == 27) ch = (int)vk; user_key(e->down, vk, 0, ch); }
static int g_menu_resize;
static void events(void) { SDL_Event e; while (SDL_PollEvent(&e)) switch (e.type) {
    case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: user_close_app(); break;
    case SDL_EVENT_MOUSE_MOTION: user_mouse(0x200, (int)e.motion.x, (int)e.motion.y, 0); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: { int up = e.type == SDL_EVENT_MOUSE_BUTTON_UP, r = e.button.button == SDL_BUTTON_RIGHT; static int asr; if (!up && !r) { asr = (SDL_GetModState() & SDL_KMOD_CTRL) != 0; } if (!r && e.button.button != SDL_BUTTON_LEFT) break; if (asr && !r) { r = 1; if (up) asr = 0; } user_mouse((r ? 0x204u : 0x201u) + (uint32_t)up, (int)e.button.x, (int)e.button.y, 0); break; }
    case SDL_EVENT_MOUSE_WHEEL: { static float acc; acc += e.wheel.y; int n = (int)acc; if (n) { acc -= (float)n; user_mouse(0x20A, (int)e.wheel.mouse_x, (int)e.wheel.mouse_y, n * 120); } break; }
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: key(&e.key); break;
    case SDL_EVENT_WINDOW_FOCUS_LOST: user_activate_app(0); break; case SDL_EVENT_WINDOW_FOCUS_GAINED: user_activate_app(1); g_fb_dirty = 1; break; case SDL_EVENT_WINDOW_EXPOSED: g_fb_dirty = 1; break;
    case SDL_EVENT_WINDOW_RESIZED: g_menu_resize = 1; break; } }
typedef struct { uint32_t t; char verb[16], arg[256]; } Step; static Step g_step[400]; static int g_nst, g_ist; static uint32_t g_t0;
static void script_parse(const char *s) { while (*s) { while (*s == ' ' || *s == ';' || *s == '\n') s++; if (!*s) break; Step *q = &g_step[g_nst++]; char *e; q->t = (uint32_t)strtoul(s, &e, 10); s = e + 1; int n = 0; while (*s && *s != ' ' && *s != ';') q->verb[n++] = *s++; while (*s == ' ') s++; n = 0; while (*s && *s != ';' && n < 255) q->arg[n++] = *s++; } }
static void winshot(const char *n) { if (!g_ren) return; g_fb_dirty = 1; void *p; int pitch; (void)p; (void)pitch; present(); SDL_RenderTexture(g_ren, g_tex, NULL, NULL); SDL_Surface *s = SDL_RenderReadPixels(g_ren, NULL); char f[1200]; snprintf(f, sizeof f, "%s/%s", getenv("SC2K_SHOTS") ? getenv("SC2K_SHOTS") : ".", n); int pw, ph, ww, wh; SDL_GetWindowSizeInPixels(g_win, &pw, &ph); SDL_GetWindowSize(g_win, &ww, &wh); if (s) { SDL_SaveBMP(s, f); fprintf(stderr, "[winshot] %dx%d, window %dx%d points %dx%d pixels\n", s->w, s->h, ww, wh, pw, ph); SDL_DestroySurface(s); } }
static void sdl_button(int down, int x, int y, int b) { SDL_Event e = { 0 }; e.type = SDL_EVENT_MOUSE_MOTION; e.motion.windowID = SDL_GetWindowID(g_win); e.motion.x = (float)x; e.motion.y = (float)y; SDL_PushEvent(&e); memset(&e, 0, sizeof e); e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP; e.button.down = down; e.button.button = (Uint8)b; e.button.x = (float)x; e.button.y = (float)y; SDL_PushEvent(&e); }
/* "monkey <seed>": a random player, for finding crashes */
static uint32_t g_monkey; static uint32_t rnd(uint32_t n) { g_monkey = g_monkey * 1664525u + 1013904223u; return (g_monkey >> 8) % n; }
static void monkey(void) { static uint32_t t; static int down, x, y; uint32_t n = host_ms(); if (n - t < 12) return; t = n; extern uint32_t g_menu_answer; if (down) { if (rnd(3)) { x += (int)rnd(41) - 20; y += (int)rnd(41) - 20; user_mouse(0x200, x, y, 0); } else { user_mouse(0x202, x, y, 0); down = 0; } return; }
    if (rnd(3)) { x = (int)rnd((uint32_t)g_sw); y = (int)rnd((uint32_t)g_sh); } uint32_t k = rnd(100); if (k < 50) user_mouse(0x200, x, y, 0); else if (k < 84) { user_mouse(0x200, x, y, 0); user_mouse(0x201, x, y, 0); down = 1; } else if (k < 87) { user_mouse(0x204, x, y, 0); user_mouse(0x205, x, y, 0); } else if (k < 92) { uint32_t c = (uint32_t[]){ 13, 27, 9, 8, 37, 38, 39, 40 }[rnd(8)]; user_key(1, c, 0, c < 28 ? (int)c : 0); user_key(0, c, 0, 0); } else user_press(rnd(3) ? 1 + rnd(2) : 100 + rnd(20)); (void)g_menu_answer; }
static void script(void) { if (g_monkey) monkey(); if (!g_t0) g_t0 = host_ms(); uint32_t n = host_ms() - g_t0; while (g_ist < g_nst && g_step[g_ist].t <= n) { Step *q = &g_step[g_ist++]; int x = 0, y = 0; sscanf(q->arg, "%i,%i", &x, &y); const char *v = q->verb;
        if (!g_headless && (!strcmp(v, "click") || !strcmp(v, "rclick"))) { int b = *v == 'r' ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT; sdl_button(1, x, y, b); sdl_button(0, x, y, b); } else if (!strcmp(v, "winshot")) winshot(q->arg); else if (!strcmp(v, "pick")) { extern void mac_pick(uint32_t); mac_pick((uint32_t)x); } else if (!strcmp(v, "focus")) user_activate_app(x); else if (!strcmp(v, "musicend")) { extern void mac_midi_finish(void); mac_midi_finish(); } else if (!strcmp(v, "panel")) { extern int g_mac_test; g_mac_test = x; } else if (!strcmp(v, "winsize")) SDL_SetWindowSize(g_win, x, y); else if (!strcmp(v, "close")) { SDL_Event e = { .type = SDL_EVENT_WINDOW_CLOSE_REQUESTED }; SDL_PushEvent(&e); }
        else if (!strcmp(v, "click") || !strcmp(v, "rclick")) { uint32_t b = *v == 'r' ? 0x204 : 0x201; user_mouse(0x200, x, y, 0); user_mouse(b, x, y, 0); user_mouse(b + 1, x, y, 0); } else if (!strcmp(v, "down")) user_mouse(0x200, x, y, 0), user_mouse(0x201, x, y, 0); else if (!strcmp(v, "up")) user_mouse(0x200, x, y, 0), user_mouse(0x202, x, y, 0); else if (!strcmp(v, "move")) user_mouse(0x200, x, y, 0);
        else if (!strcmp(v, "key")) { user_key(1, (uint32_t)x, 0, x == 13 || x == 27 || x == 8 || x == 9 ? x : 0); user_key(0, (uint32_t)x, 0, 0); } else if (!strcmp(v, "type")) for (char *c = q->arg; *c; c++) user_key(1, (uint32_t)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c), 0, *c); else if (!strcmp(v, "menu")) { extern uint32_t g_menu_answer; g_menu_answer = (uint32_t)x; } else if (!strcmp(v, "btn")) user_press((uint32_t)x); else if (!strcmp(v, "cmd")) user_post(user_frame(), 0x111, (uint32_t)x, 0); else if (!strcmp(v, "file")) g_file_answer = q->arg; else if (!strcmp(v, "shot")) shot(q->arg); else if (!strcmp(v, "monkey")) g_monkey = (uint32_t)x; else if (!strcmp(v, "dump")) user_dump(); else if (!strcmp(v, "stats")) { uint32_t A = 0x4C7010u; fprintf(stderr, "[stats] %s", q->arg);
            static const struct { const char *n; uint32_t a; int w; } F[] = { { "days", 0x4CAE04u, 4 }, { "funds", 0x4CA444u, 4 }, { "pop", 0x4CAA74u, 4 }, { "mode", 0x4CA42Cu, 2 }, { "auto", 0x4CC4B0u, 4 }, { "value", 0x4CA4D0u, 4 }, { "bonds", 0x4CC4E8u, 4 }, { "railconn", 0x4CA3F0u, 2 }, { "roadconn", 0x4CC4D8u, 2 }, { "invent0", 0x4CB430u, 2 }, { "invent16", 0x4CB450u, 2 } };
            for (size_t i = 0; i < sizeof F / sizeof *F; i++) if (F[i].w) fprintf(stderr, " %s=%d", F[i].n, F[i].w == 2 ? (int)(int16_t)MEM16(F[i].a) : (int)MEM32(F[i].a)); fprintf(stderr, " quit=%u/%u\n", MEM32(A + 0x100), MEM32(A + 0xFC)); } else if (!strcmp(v, "size")) { gdi_resize(x, y); user_screen_resized(); } else if (!strcmp(v, "quit")) { fprintf(stderr, "[script] done\n"); exit(0); } } }
void host_pump(void) { if (!pthread_main_np()) return; static int in; if (in) return; in = 1; if (g_nst) script(); if (!g_headless) { static uint32_t le; uint32_t n = host_ms(); if (n != le) { le = n; events(); } if (n - g_last >= 15) present(); } in = 0;
    if (g_menu_resize) { g_menu_resize = 0; int w, h; SDL_GetWindowSize(g_win, &w, &h); if (w != g_sw || h != g_sh) { gdi_resize(w, h); user_screen_resized(); } } }
void host_largest(int *w, int *h) { *w = 2560; *h = 1600; if (g_headless) return; int n = 0; SDL_DisplayID *d = SDL_GetDisplays(&n); *w = *h = 0; for (int i = 0; i < n; i++) { SDL_Rect r; if (SDL_GetDisplayBounds(d[i], &r)) { *w = MAX(*w, r.w); *h = MAX(*h, r.h); } } SDL_free(d); }
void host_wait(int ms) { if (ms > 5) ms = 5; if (ms > 0) SDL_Delay((uint32_t)ms); }
void host_title(const char *t) { if (g_win) SDL_SetWindowTitle(g_win, t && *t ? t : "SimCity 2000"); }
void host_warp(int x, int y) { if (g_win) SDL_WarpMouseInWindow(g_win, (float)x, (float)y); }
void host_show_cursor(int on) { if (!g_headless) { if (on) SDL_ShowCursor(); else SDL_HideCursor(); } }
void host_set_cursor(uint32_t k, int w, int h, int hx, int hy, const uint32_t *px) { if (g_headless) return; static struct { uint32_t k; SDL_Cursor *c; } t[200]; static int n; for (int i = 0; i < n; i++) if (t[i].k == k) { SDL_SetCursor(t[i].c); return; } SDL_Cursor *c;
    if (px) { SDL_Surface *s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_ARGB8888, (void *)px, w * 4); c = SDL_CreateColorCursor(s, hx, hy); SDL_DestroySurface(s); } else { SDL_SystemCursor s = SDL_SYSTEM_CURSOR_DEFAULT; switch (k) { case 32513: s = SDL_SYSTEM_CURSOR_TEXT; break; case 32514: s = SDL_SYSTEM_CURSOR_WAIT; break; case 32515: s = SDL_SYSTEM_CURSOR_CROSSHAIR; break; case 32642: s = SDL_SYSTEM_CURSOR_NWSE_RESIZE; break; case 32643: s = SDL_SYSTEM_CURSOR_NESW_RESIZE; break; case 32644: s = SDL_SYSTEM_CURSOR_EW_RESIZE; break; case 32645: s = SDL_SYSTEM_CURSOR_NS_RESIZE; break; case 32646: s = SDL_SYSTEM_CURSOR_MOVE; break; } c = SDL_CreateSystemCursor(s); }
    if (n < 200) t[n].k = k, t[n++].c = c; if (c) SDL_SetCursor(c); }

/* ------------------------------------------------------------ sound effects, MIDI through MCI */
static SDL_AudioStream *g_snd; static uint8_t *g_loop; static int g_looplen;
S(sndPlaySoundA) { uint32_t p = A32(0), fl = A32(1); if (g_headless) RET(1, 2); if ((fl & 0x10) && g_snd && SDL_GetAudioStreamQueued(g_snd) > 0) RET(0, 2); free(g_loop); g_loop = NULL; if (g_snd) SDL_ClearAudioStream(g_snd); if (!p) RET(1, 2);
    SDL_AudioSpec sp; uint8_t *b = NULL; uint32_t n = 0; bool ok; if (fl & 4) { uint32_t sz = MEM32(p + 4) + 8; SDL_IOStream *io = SDL_IOFromConstMem(hle_ptr(p), sz); ok = SDL_LoadWAV_IO(io, true, &sp, &b, &n); } else { char h[1024]; if (!hle_host_path(ASTR(0), h, sizeof h)) RET(0, 2); ok = SDL_LoadWAV(h, &sp, &b, &n); } if (!ok) RET(0, 2);
    if (!g_snd) { g_snd = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &sp, NULL, NULL); if (g_snd) SDL_ResumeAudioStreamDevice(g_snd); } if (g_snd) { SDL_SetAudioStreamFormat(g_snd, &sp, NULL); SDL_PutAudioStreamData(g_snd, b, (int)n); if (fl & 8) { g_loop = malloc(n); memcpy(g_loop, b, n); g_looplen = (int)n; } else SDL_FlushAudioStream(g_snd); } if (g_trace) fprintf(stderr, "[sound] %u bytes at %d Hz, device %s\n", n, sp.freq, g_snd ? "open" : SDL_GetError()); SDL_free(b); RET(1, 2); }
static struct { int open, playing; uint32_t cb; char path[1024]; } g_mci;
S(mciSendCommandA) { uint32_t cmd = A32(1), fl = A32(2), p = A32(3); switch (cmd) {
    case 0x803: if (!(fl & 0x200) || !p || (fl & 0x100) ) RET(263, 4); if (!hle_host_path(hle_ptr(MEM32(p + 12)), g_mci.path, sizeof g_mci.path)) RET(275, 4); g_mci.open = 1; MEM32(p + 4) = 1; RET(0, 4);
    case 0x804: case 0x808: if (g_mci.playing) mac_midi_stop(); g_mci.playing = 0; RET(0, 4);
    case 0x806: if (g_headless) RET(0, 4); { int ok = mac_midi_play(g_mci.path); if (g_trace) fprintf(stderr, "[music] %s %s\n", g_mci.path, ok ? "playing" : "FAILED"); if (!ok) RET(277, 4); } g_mci.playing = 1; g_mci.cb = fl & 1 ? MEM32(p) : 0; RET(0, 4);
    case 0x814: if (p) MEM32(p + 4) = MEM32(p + 8) == 4 ? (g_mci.playing ? 526u : 525u) : 0; RET(0, 4); } RET(0, 4); }
void misc_tick(void) { if (g_loop && g_snd && SDL_GetAudioStreamQueued(g_snd) < g_looplen / 2 + 2048) SDL_PutAudioStreamData(g_snd, g_loop, g_looplen); if (g_mci.playing && mac_midi_done()) { if (g_trace) fprintf(stderr, "[music] ended\n"); g_mci.playing = 0; mac_midi_stop(); if (g_mci.cb) user_post(g_mci.cb, 0x3B9, 1, 1); } }
/* winmm.c's waveOut, which this game never calls */
int hle_audio_stream_open(int rate, int channels) { return -1; }
void hle_audio_stream_push(int id, const int16_t *pcm, int frames) {}
int hle_audio_stream_queued(int id) { return 0; }
void hle_audio_stream_gain(int id, float gain) {}
void hle_audio_stream_close(int id) {}

/* ------------------------------------------------------------ the small DLLs */
static int file_dlg(int save) { uint32_t o = A32(0); char dir[1024] = "", name[512] = "", ext[16] = "", out[1024] = ""; uint32_t f = MEM32(o + 28), mx = MEM32(o + 32), fi = MEM32(o + 12); if (MEM32(o + 44)) hle_host_path(hle_ptr(MEM32(o + 44)), dir, sizeof dir); else if (!getcwd(dir, sizeof dir)) dir[0] = 0;
    if (f && MEM8(f)) { const char *q = hle_ptr(f), *b = strrchr(q, '\\'); snprintf(name, sizeof name, "%s", b ? b + 1 : q); if (strchr(name, '*')) name[0] = 0; } if (fi) { uint32_t ix = MAX(1u, MEM32(o + 24)); uint32_t p = fi; for (uint32_t i = 1; i < ix && MEM8(p); i++) { p += (uint32_t)strlen(hle_ptr(p)) + 1; p += (uint32_t)strlen(hle_ptr(p)) + 1; } if (MEM8(p)) { p += (uint32_t)strlen(hle_ptr(p)) + 1; const char *d = strchr(hle_ptr(p), '.'); if (d) { int n = 0; for (d++; isalnum((unsigned char)*d) && n < 15; d++) ext[n++] = *d; ext[n] = 0; } } }
    if (g_headless || g_file_answer) { if (!g_file_answer) return 0; snprintf(out, sizeof out, "%s", g_file_answer); g_file_answer = NULL; } else if (!mac_file_dialog(save, MEM32(o + 48) ? hle_ptr(MEM32(o + 48)) : "", dir, name, ext, out, sizeof out)) return 0;
    char g[1024]; hle_guest_path(out, g, sizeof g); if (strlen(g) >= mx) return 0; strcpy(hle_ptr(f), g); char *b = strrchr(g, '\\'), *d = strrchr(g, '.'); MEM16(o + 56) = (uint16_t)(b ? b + 1 - g : 0); MEM16(o + 58) = (uint16_t)(d ? d + 1 - g : 0); if (MEM32(o + 36)) snprintf(hle_ptr(MEM32(o + 36)), MEM32(o + 40), "%s", b ? b + 1 : g); fprintf(stderr, "[file] %s\n", g); return 1; }
S(GetOpenFileNameA) { RET(file_dlg(0), 1); } S(GetSaveFileNameA) { RET(file_dlg(1), 1); } S(GetFileTitleA) { const char *s = ASTR(0), *b = strrchr(s, '\\'); snprintf(ASTR(1), A32(2) & 0xffff, "%s", b ? b + 1 : s); RET(0, 3); } STUB(PrintDlgA, 0, 1) STUB(CommDlgExtendedError, 0, 0)
STUB(DocumentPropertiesA, -1, 6) STUB(ClosePrinter, 0, 1) STUB(OpenPrinterA, 0, 3) STUB(DragQueryFileA, 0, 4) STUB(DragFinish, 0, 1) STUB(DragAcceptFiles, 0, 2)
STUB(ImageList_Merge, 0, 8) STUB(ImageList_Create, 0, 5) STUB(ImageList_Read, 0, 1) STUB(ImageList_Write, 0, 2) STUB(RegSetValueA, 0, 5) STUB(RegQueryValueA, 2, 4) STUB(smk, 0, 0)
S(GetVersion) { RET(0xC3B60004u, 0); } S(GetShortPathNameA) { const char *s = ASTR(0); uint32_t n = (uint32_t)strlen(s); if (A32(2) > n) memmove(ASTR(1), s, n + 1); RET(n, 3); } S(GetLogicalDrives) { RET(4, 0); }
const win32hle_shim shims_misc[] = { T(sndPlaySoundA), T(mciSendCommandA), T(GetOpenFileNameA), T(GetSaveFileNameA), T(GetFileTitleA), T(PrintDlgA), T(CommDlgExtendedError), T(DocumentPropertiesA), T(ClosePrinter), T(OpenPrinterA), T(DragQueryFileA), T(DragFinish), T(DragAcceptFiles), T(ImageList_Merge), T(ImageList_Create), T(ImageList_Read), T(ImageList_Write), T(RegSetValueA), T(RegQueryValueA), T(GetVersion), T(GetShortPathNameA), T(GetLogicalDrives),
#define K(n) { "smackw32.dll#" #n, s_smk }
    K(1), K(3), K(7), K(8), K(9), K(10), K(14), K(15), K(17), K(21), K(22), K(28), K(29), K(32), K(48), { 0, 0 } };

/* ------------------------------------------------------------ boot */
/* a crash leaves "last crash.txt" next to the saved settings: signal, where in the game, and the calls that led there */
static void crash_to(int fd, int s) { char t[300]; int n = snprintf(t, sizeof t, "\n[crash] signal %d in lifted 0x%08X, import %s, esp 0x%08X\n", s, g_cur_func, g_cur_import ? g_cur_import : "-", g_esp); if (write(fd, t, (size_t)n) < 0) return; void *b[60]; backtrace_symbols_fd(b, backtrace(b, 60), fd); }
static void crash(int s) { for (int i = 0; i < 6; i++) signal((int[]){ SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGFPE }[i], SIG_DFL); crash_to(2, s); char f[1100]; snprintf(f, sizeof f, "%s/last crash.txt", g_support); int fd = open(f, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (fd >= 0) { crash_to(fd, s); close(fd); } _exit(99); }
static void registry(const char *home) { static const struct { const char *k, *n, *s; uint32_t d; } v[] = { { "Registration", "Mayor Name", "Mayor", 0 }, { "Registration", "Company Name", "SimCity", 0 }, { "Localize", "Language", "USA", 0 }, { "Paths", "Home", "", 0 }, { "Paths", "Cities", "\\CITIES", 0 }, { "Paths", "SaveGame", "\\CITIES", 0 }, { "Paths", "Scenarios", "\\SCENARIO", 0 }, { "Paths", "Data", "\\DATA", 0 }, { "Paths", "Graphics", "\\BITMAPS", 0 }, { "Paths", "Music", "\\SOUNDS", 0 }, { "Paths", "TileSets", "\\SCURKART", 0 }, { "Paths", "Goodies", "\\GOODIES", 0 }, { "Version", "SimCity 2000", NULL, 0x100 }, { "Version", "SCURK", NULL, 0x100 }, { "Options", "Disasters", NULL, 1 }, { "Options", "Music", NULL, 1 }, { "Options", "Sound", NULL, 1 }, { "Options", "AutoGoto", NULL, 1 }, { "Options", "AutoBudget", NULL, 0 }, { "Options", "AutoSave", NULL, 0 }, { "Options", "Speed", NULL, 1 } };
    for (int pass = 0; pass < 2; pass++) { for (size_t i = 0; i < sizeof v / sizeof *v; i++) for (uint32_t r = 0x80000001u; r <= 0x80000002u; r++) { int path = !strcmp(v[i].k, "Paths"); if (pass && !path) continue; char k[128], b[1200]; snprintf(k, sizeof k, "Software\\Maxis\\SimCity 2000\\%s", v[i].k); if (v[i].s) { snprintf(b, sizeof b, "%s%s", path ? home : "", v[i].s); hle_reg_set_string(r, k, v[i].n, b); } else hle_reg_set_dword(r, k, v[i].n, v[i].d); }
        if (!pass) { static char f[1100]; snprintf(f, sizeof f, "%s/registry.txt", g_support); hle_reg_load(f); } } }   /* saved settings over the defaults, today's paths over both */
int main(int argc, char **argv) {
    const char *dir = NULL, *city = NULL; int w = 1280, h = 800; for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "--headless") && i + 1 < argc) { g_headless = 1; sscanf(argv[++i], "%dx%d", &w, &h); } else if (!strcmp(argv[i], "--script") && i + 1 < argc) script_parse(argv[++i]); else if (!strcmp(argv[i], "--trace")) g_trace++; else if (!strncmp(argv[i], "-psn", 4)) {} else if (!dir) dir = argv[i]; else city = argv[i]; }
    static char alt[65536]; sigaltstack(&(stack_t){ .ss_sp = alt, .ss_size = sizeof alt }, NULL); for (int s = 0; s < 6; s++) sigaction((int[]){ SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGTRAP, SIGFPE }[s], &(struct sigaction){ .sa_handler = crash, .sa_flags = SA_ONSTACK }, NULL);
    const char *home = getenv("HOME"); snprintf(g_support, sizeof g_support, "%s/Library/Application Support/SimCity 2000", home ? home : "."); if (getenv("SC2K_SUPPORT")) snprintf(g_support, sizeof g_support, "%s", getenv("SC2K_SUPPORT")); mkdir(g_support, 0755);
    static char full[1024], exe[1100], bundled[1100]; if (!dir) { snprintf(bundled, sizeof bundled, "%s/game", g_support); dir = bundled; if (!mac_install(dir)) { if (!g_headless) mac_alert("The game files could not be found or copied. Check that there is free space on the disk, then open SimCity 2000 again."); return 1; } } if (!realpath(dir, full)) { fprintf(stderr, "no folder %s\n", dir); return 1; } snprintf(exe, sizeof exe, "%s/SIMCITY.EXE", full);
    if (!g_headless) { SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "0"); if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; } g_win = SDL_CreateWindow("SimCity 2000", w, h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY); g_ren = SDL_CreateRenderer(g_win, NULL); SDL_SetWindowMinimumSize(g_win, 640, 480); SDL_GetWindowSize(g_win, &w, &h); mac_init(); } else SDL_Init(0);
    hle_mem_init(); gdi_init(w, h); win32hle_register(shims_misc); win32hle_register(shims_gdi); win32hle_register(shims_user); win32hle_register(win32hle_kernel32); win32hle_register(win32hle_kernel32_ext); win32hle_register(win32hle_kernel32_crt); win32hle_register(win32hle_module); win32hle_register(win32hle_winmm); win32hle_register(win32hle_advapi32); user_init();
    hle_set_drive('C', full); registry("C:"); static pe_image img; if (recomp_pe_map(exe, &img)) { fprintf(stderr, "cannot map %s\n", exe); return 1; } hle_module_add("C:\\SIMCITY.EXE", img.base, img.resource_rva, img.resource_size, 1); extern void fixes_data(void); fixes_data(); int un = recomp_pe_bind(&img, hle_resolve_or_stub); fprintf(stderr, "[host] entry 0x%08X, %d unresolved\n", img.entry, un);
    if (chdir(full)) return 1; static char cl[1400]; snprintf(cl, sizeof cl, "C:\\SIMCITY.EXE%s%s", city ? " " : "", city ? city : ""); hle_set_command_line(cl); hle_call_guest(img.entry, 0, NULL); return 0; }
