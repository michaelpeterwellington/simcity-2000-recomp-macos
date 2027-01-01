/*
 * fixes.c - bugs of the original game, fixed.
 *
 * Ported from sc2kfix (MIT licence, (c) 2025-2026 OpenCity Foundation,
 * https://github.com/sc2kfix/sc2kfix; licence text in LICENSES/sc2kfix.txt).
 * Each function here replaces the lifted entry thunk of the same address,
 * which `make lift` declares weak. Its small code patches are in patch.py.
 * SC2K_NOFIXES=1 in the environment runs the original code instead.
 */
#include "win.h"
#define weak used   /* the definitions here are the strong ones */
#include "recomp_funcs.h"
#undef weak
static int off(void) { static int v = -1; if (v < 0) v = getenv("SC2K_NOFIXES") != NULL; return v; }
static uint32_t call(uint32_t va, uint32_t self, int n, const uint32_t *a) { g_ecx = self; return hle_call_guest(va, n, a); }
#define LABEL_SIZE 25u
#define APP 0x004C7010u
#define TILES(t) ((int)(int16_t)MEM16(MEM32(0x4CA4C8u) + 2u * (uint32_t)(t)))
#define COST(group, tool) ((int)MEM32(0x4DC140u + 4u * (uint32_t)((tool) + 12 * (group))))
#define AT(map, x, y) MEM8(MEM32((map) + 4u * (uint32_t)(x)) + (uint32_t)(y))
enum { POWER = 3, WATER, REWARDS, ROADS, RAIL, PORTS, EDUCATION = 12, SERVICES, PARKS };

void fixes_data(void) {   /* in the mapped image, before the game starts */
    if (off()) return;
    if (MEM8(0x4E7267u) == 'e') MEM8(0x4E7267u) = 'a';                                                /* signs asked for the font "Ariel" */
    if (!strcmp(hle_ptr(0x4E6130u), "presents.bmp")) strcpy(hle_ptr(0x4E6130u), "presnts.bmp");       /* the Maxis Presents picture's real name */
}
/* Debug menu, Add All Inventions: did nothing */
void sub_00402388(void) { if (off()) { sub_00412320(); return; } memset(hle_ptr(0x4CB430u), 0, 34); call(0x4023ECu, 0, 0, NULL); uint32_t z = 514; call(0x401096u, APP, 1, &z); RET(0, 0); }
/* Removing a label kept its text and its microsim */
void sub_00401DCA(void) {
    if (off()) { sub_0044CED0(); return; } int id = (int16_t)A32(0), zero = 0;
    if (id > 0 && id <= 200) { if (id <= 50) zero = 1; else if (id >= 61) { MEM8(MEM32(0x4CB3ECu) + 8u * (uint32_t)(id - 51)) = 0; zero = 1; } } else if (id > 200 && id <= 240) MEM8(MEM32(0x4CA434u) + 12u * (uint32_t)(id - 201) + 10) = 0;
    if (zero) memset(hle_ptr(MEM32(0x4CA198u) + LABEL_SIZE * (uint32_t)id), 0, LABEL_SIZE); RET(g_eax, 0); }
/* Cancel in the Quit dialog left the simulation stopped */
void sub_00401753(void) {
    if (g_trace) fprintf(stderr, "[fix] quit\n");
    if (off()) { sub_00406680(); return; } uint32_t app = g_ecx, a = MEM32(app + 0x338), z = 0; MEM32(app + 0x100) = 1; MEM32(app + 0xFC) = 0;
    uint32_t r = call(0x40150Au, app, 1, &a); if (g_trace) fprintf(stderr, "[fix] answer %u\n", r); if (r == 2) { MEM32(app + 0x100) = 0; MEM32(app + 0xFC) = 0; RET(0, 0); }
    if (r == 6) call(0x4015A0u, app, 0, NULL); call(0x40103Cu, MEM32(app + 0x1C), 1, &z); call(0x4AA573u, app, 0, NULL); RET(0, 0); }
/* Rail and highway connections to the neighbours were not counted after loading a city */
void sub_00402743(void) {
    sub_00434B70(); if (off()) return; int n = 0;
    for (int x = 0; x < 128; x++) for (int y = 0; y < 128; y++) if (AT(0x4CA600u, x, y) == 250) { int t = AT(0x4CC4F0u, x, y); if ((t >= 44 && t <= 62) || (t >= 69 && t <= 80) || (t >= 97 && t <= 105)) n++; }
    MEM16(0x4CA3F0u) = (uint16_t)n; }
/* The city's value: wrong costs and areas for many buildings (it sets the bond rating) */
void sub_00401F50(void) {
    if (off()) { sub_0046A270(); return; } int v = COST(RAIL, 1) * MEM16(0x4CA41Cu);
    for (int t = 14; t <= 111; t++) { int k = t <= 28 ? COST(POWER, 0) : t <= 43 ? COST(ROADS, 0) : t <= 62 ? COST(RAIL, 0) : t <= 80 ? 15 : t <= 96 ? 100 : t <= 107 ? COST(ROADS, 1) : COST(RAIL, 4); v += k * TILES(t); }
    static const struct { uint8_t a, b, group, tool, area; } B[] = { { 198, 199, POWER, 3, 1 }, { 200, 200, POWER, 7, 1 }, { 201, 201, POWER, 5, 16 }, { 202, 202, POWER, 4, 16 }, { 203, 203, POWER, 6, 16 }, { 204, 204, POWER, 8, 16 }, { 205, 205, POWER, 9, 16 }, { 206, 206, POWER, 10, 16 }, { 207, 207, POWER, 2, 16 },
        { 209, 209, SERVICES, 2, 9 }, { 210, 210, SERVICES, 0, 9 }, { 211, 211, SERVICES, 1, 9 }, { 212, 212, EDUCATION, 3, 9 }, { 213, 213, PARKS, 1, 9 }, { 214, 214, EDUCATION, 0, 9 }, { 215, 215, PARKS, 3, 16 }, { 216, 216, SERVICES, 3, 16 }, { 217, 217, EDUCATION, 1, 16 }, { 218, 218, PARKS, 2, 16 }, { 220, 220, WATER, 1, 1 },
        { 221, 222, PORTS, 1, 1 }, { 225, 225, PORTS, 1, 1 }, { 228, 230, PORTS, 1, 1 }, { 234, 234, PORTS, 1, 1 }, { 238, 238, PORTS, 1, 1 }, { 246, 246, PORTS, 1, 1 }, { 223, 224, PORTS, 0, 1 }, { 227, 227, PORTS, 0, 1 }, { 240, 240, PORTS, 0, 1 }, { 242, 242, PORTS, 0, 1 },
        { 233, 233, RAIL, 3, 1 }, { 235, 235, WATER, 2, 4 }, { 236, 236, ROADS, 4, 4 }, { 237, 237, RAIL, 2, 4 }, { 244, 244, WATER, 3, 4 }, { 245, 245, EDUCATION, 2, 4 }, { 248, 248, PARKS, 4, 9 }, { 250, 250, WATER, 4, 9 }, { 251, 251, REWARDS, 5, 16 }, { 252, 252, REWARDS, 6, 16 }, { 253, 253, REWARDS, 7, 16 }, { 254, 254, REWARDS, 8, 16 } };
    for (size_t i = 0; i < sizeof B / sizeof *B; i++) for (int t = B[i].a; t <= B[i].b; t++) v += COST(B[i].group, B[i].tool) * (TILES(t) / B[i].area);
    MEM32(0x4CA4D0u) = (uint32_t)v; RET(g_eax, 0); }
/* Not sc2kfix's: the city's picture is made once, as big as the screen; here the window can grow after that */
void sub_00401DED(void) { uint32_t f = g_ecx; sub_0040A3A0(); int w, h; host_largest(&w, &h); w = MIN(MAX(w, (int)MEM32(f + 0x4C8)) + 3, 4096) & ~3; h = MIN(MAX(h, (int)MEM32(f + 0x4CC)), 4096); MEM32(f + 0x4C8) = (uint32_t)w; MEM32(f + 0x4CC) = (uint32_t)h; }
