/* What Affogato's runtime calls of this game (project.h GAME_PAD_POLL, GAME_TEX_PACK_DIR, GAME_FS_HOOKS). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "game_options.h"
#include "gfx_options.h"
#include "nnpad.h"
#include "dpad_weapons.h"
#include "achievements.h"

/* ---- GAME_PAD_POLL: player 1's pad is polled */
void prompts_menu_swap_tick(void);                      /* prompts.c */
void pcmenu_note(const char *t);                        /* pcmenu.c */
extern __declspec(dllimport) volatile int game_dpad_weapons, game_dpad_pair[4], game_dpad_event;     /* game_shim_eh.c (issue #162) */
extern __declspec(dllimport) volatile int game_lock_dodge;                                            /* ... (issue #189) */
/* D-pad weapon sets (issue #162): what the game library did last goes on screen, a pair it stored into controllers.ini, and
 * the library follows the settings */
static void dpad_weapons_sync(void) {
    static const char *const dir[4] = {"Up", "Down", "Left", "Right"};
    static int pair[4] = {-1, -1, -1, -1};
    static unsigned gen;
    int ev = game_dpad_event;
    char t[96] = "";
    if (gen != nnpad_bindings_gen()) {                  /* the start, or controllers.ini was read again */
        gen = nnpad_bindings_gen();
        nnpad_game_key("dpad_weapon_pairs", t, sizeof t);
        dpad_pairs_parse(t, pair);
    }
    if (ev) {
        int d = ev >> 4 & 3, set = ev >> 6 & 1, ok;
        game_dpad_event = 0;
        switch (ev & 15) {
        case DPAD_STORED:
            pair[d] = ev >> 8 & 0xffff;
            dpad_pairs_format(pair, t, sizeof t);
            ok = nnpad_game_key_set("dpad_weapon_pairs", t);
            snprintf(t, sizeof t, ok ? "Weapons stored on D-pad %s" : "Weapons stored on D-pad %s for now (controllers.ini cannot be written)", dir[d]);
            break;
        case DPAD_LOADED: snprintf(t, sizeof t, "D-pad %s loaded into set %c", dir[d], 'A' + set); break;
        case DPAD_EMPTY: snprintf(t, sizeof t, "D-pad %s is empty: hold it to store your weapons", dir[d]); break;
        case DPAD_NOT_OWNED: snprintf(t, sizeof t, "D-pad %s: this save does not have those weapons", dir[d]); break;
        case DPAD_NOT_NOW: snprintf(t, sizeof t, "Weapons cannot be loaded right now"); break;
        }
        printf("dpad weapons: %s (weapons %d/%d)\n", t, ev >> 8 & 255, ev >> 16 & 255);
        pcmenu_note(t);
    }
    for (int i = 0; i < 4; i++) game_dpad_pair[i] = pair[i];
    game_dpad_weapons = nnpad_game_switch(GAME_PAD_SWITCH_DPAD_WEAPONS);
}
void b2_pad_poll(void) {
    dpad_weapons_sync();
    game_lock_dodge = nnpad_game_switch(GAME_PAD_SWITCH_LOCK_DODGE);
    prompts_menu_swap_tick();
}

/* ---- GAME_TEX_PACK_DIR: the pack of `agbuild wiiu-textures` (#134) comes before the BC7 one */
const char *b2_tex_pack_dir(void) {
    const char *e = getenv("AG_WIIU_TEXTURES");
    if (e && e[0] ? atoi(e) != 0 || !_stricmp(e, "on") : game_switch(GAME_SWITCH_WIIU_TEXTURES)) return "../cache/wiiu";
    return NULL;
}

/* ---- GAME_FS_HOOKS: the pictures of a button prompt mod, and the save data the achievements read */
static char g_prompt_root[MAX_PATH];                     /* finding 148: the button prompt mod's romfs folder + '\\' */
static int g_prompt_swap;                                /* ... and its A / B and X / Y pictures change places (prompt_swap_open) */
/* [Recomps#1] finding 148, Bayonetta 2 1.2: the HUD's action prompt ("Check", ...; FUN_7100d34050) has four button places
 * around its ring, top / left / right / bottom, given the masks of a table at 0x7101464340: X, Y, A, B (the Switch places).
 * With the face buttons by printed letter Y belongs at the top and A at the bottom: the table becomes Y, X, B, A. Written
 * only when it holds the four values expected, so another game or version is left alone. */
static void prompt_places_by_letter(void) {
    uint32_t *t = (uint32_t *)(uintptr_t)0x7101464340ull;
    static const uint32_t sw[4] = {0x40, 0x80, 0x10, 0x20}, letter[4] = {0x80, 0x40, 0x20, 0x10};
    DWORD old;
    if (IsBadReadPtr(t, sizeof sw) || memcmp(t, sw, sizeof sw)) return;
    if (!VirtualProtect(t, sizeof sw, PAGE_READWRITE, &old)) return;
    memcpy(t, letter, sizeof letter);
    VirtualProtect(t, sizeof sw, old, &old);
    printf("romfs mods: the action prompt's button places follow the printed-letter layout (top Y, left X, right B, bottom A)\n");
}
void game_fs_prompt_mod(const char *romfs) {
    const char *e = getenv("AG_PROMPT_SWAP");
    if (!e || !e[0]) e = getenv("RECOMPS_PROMPT_SWAP");
    snprintf(g_prompt_root, sizeof g_prompt_root, "%s\\", romfs);
    g_prompt_swap = e && e[0] ? atoi(e) != 0 : nnpad_prompts_by_letter();
    printf("romfs mods: button prompts for face buttons %s\n",
           g_prompt_swap ? "by printed letter: the pictures of A and B, and of X and Y, change places" : "by position");
    if (g_prompt_swap) prompt_places_by_letter();
}
/* [Recomps#1] finding 148: the prompt mod's face buttons for the printed-letter layout. */
typedef struct { HANDLE h; int n; uint64_t off[8]; uint8_t val[8][20]; } PromptSwap;
static PromptSwap g_pswap[16];
static SRWLOCK g_pswap_lock = SRWLOCK_INIT;
static int read_some(HANDLE h, uint64_t off, void *buf, DWORD n) {
    OVERLAPPED ov = {0};
    DWORD got = 0;
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    return ReadFile(h, buf, n, &got, &ov) && got == n;
}
static void prompt_swap_open(HANDLE h, const char *path) {
    size_t lr = strlen(g_prompt_root), lp = strlen(path);
    if (!g_prompt_swap || !lr || lp < 4 || _strnicmp(path, g_prompt_root, lr) || _stricmp(path + lp - 4, ".dat")) return;
    uint32_t hd[7];
    if (!read_some(h, 0, hd, sizeof hd) || memcmp(hd, "DAT", 4) || !hd[1] || hd[1] > 4096) return;
    uint32_t n = hd[1], *offs = calloc(n, 4), *sizes = calloc(n, 4);
    char *ext = calloc(n, 4);
    PromptSwap ps;
    memset(&ps, 0, sizeof ps); ps.h = h;
    if (offs && sizes && ext && read_some(h, hd[2], offs, 4 * n) && read_some(h, hd[3], ext, 4 * n) && read_some(h, hd[5], sizes, 4 * n)) {
        for (uint32_t i = 0; i < n; i++) {
            uint32_t u[4];
            if (memcmp(ext + 4 * i, "uvd", 4) || sizes[i] < 16 || !read_some(h, offs[i], u, sizeof u)) continue;
            if (!u[1] || u[1] > 65536 || (uint64_t)u[2] + 96ull * u[1] > sizes[i]) continue;
            uint8_t *rec = malloc(96 * (size_t)u[1]);
            int at[5] = {-1, -1, -1, -1, -1};
            if (rec && read_some(h, (uint64_t)offs[i] + u[2], rec, 96 * u[1])) {
                for (uint32_t k = 0; k < u[1]; k++) { const char *nm = (const char *)rec + 96 * k; if (!memcmp(nm, "btn_00", 6) && nm[6] >= '1' && nm[6] <= '4' && !nm[7]) at[nm[6] - '0'] = (int)k; }
                for (int p = 1; p <= 3; p += 2) {
                    if (at[p] < 0 || at[p + 1] < 0 || ps.n + 2 > 8) continue;
                    for (int s = 0; s < 2; s++) {
                        ps.off[ps.n] = (uint64_t)offs[i] + u[2] + 96ull * (uint64_t)at[p + s] + 68;
                        memcpy(ps.val[ps.n], rec + 96 * (size_t)at[p + 1 - s] + 68, 20);
                        ps.n++;
                    }
                }
            }
            free(rec);
        }
    }
    free(offs); free(sizes); free(ext);
    if (!ps.n) return;
    AcquireSRWLockExclusive(&g_pswap_lock);
    for (int i = 0; i < 16; i++) if (!g_pswap[i].h) { g_pswap[i] = ps; break; }
    ReleaseSRWLockExclusive(&g_pswap_lock);
    printf("romfs mods: %s: the pictures of A and B, and of X and Y, change places\n", path + lr);
}
static void prompt_swap_read(HANDLE h, uint64_t off, uint8_t *buf, uint64_t got) {
    if (!g_prompt_swap) return;
    AcquireSRWLockShared(&g_pswap_lock);
    for (int i = 0; i < 16; i++) {
        if (g_pswap[i].h != h) continue;
        for (int k = 0; k < g_pswap[i].n; k++) {
            uint64_t a = g_pswap[i].off[k], b = a + 20, lo = a > off ? a : off, hi = b < off + got ? b : off + got;
            if (lo < hi) memcpy(buf + (lo - off), g_pswap[i].val[k] + (lo - a), (size_t)(hi - lo));
        }
        break;
    }
    ReleaseSRWLockShared(&g_pswap_lock);
}
static void prompt_swap_close(HANDLE h) {
    if (!g_prompt_swap) return;
    AcquireSRWLockExclusive(&g_pswap_lock);
    for (int i = 0; i < 16; i++) if (g_pswap[i].h == h) memset(&g_pswap[i], 0, sizeof g_pswap[i]);
    ReleaseSRWLockExclusive(&g_pswap_lock);
}

void game_fs_opened(uint64_t h, const char *rel, const char *path, int save, int write) {
    if (save && !write && !_strnicmp(rel, "save", 4) && _stricmp(rel, "savesystem.sav")) achievements_save_loaded();
    if (!save) prompt_swap_open((HANDLE)h, path);
}
void game_fs_read(uint64_t h, uint64_t off, uint8_t *buf, uint64_t n) { prompt_swap_read((HANDLE)h, off, buf, n); }
void game_fs_closed(uint64_t h) { prompt_swap_close((HANDLE)h); }
