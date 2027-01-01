/* Bayonetta 2's part of the game library: the helpers called from the lifted code (games/bayonetta2/agbuild/post_lift.rs):
 *   - Findings 146 & 150: cutscenes release deleted characters and rebind safely when no package is unloading;
 *   - Finding 148: action prompt ring crescent rotates to match printed-letter button positions;
 *   - Findings 107, 113, 114, 129, 134, 136, 139, 144: >60 fps (up to 120 fps) clock, smart tick counters,
 *     float timer overshoot reloads, closed-form smoothings, cinematic shot holds, time-channel 0 slowmo,
 *     and movie player timeout scaling;
 *   - Ultrawide (21:9 / 32:9): Hor+ render width & centered 2D projection driven by RECOMPS_UW_WIDTH / RECOMPS_ASPECT.
 *
 * Uses only standard C / UCRT symbols and avoids TLS runtime dependencies so it links cleanly into both
 * Linux game.so and Windows -nostdlib game.dll (UCRT only). */
#include "game_shim_eh.h"
#include "rebind.h"
#include "mash_assist.h"
#include "dpad_weapons.h"
#include "lock_dodge.h"
#include "stick_flip.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* [moonriver] Rich Presence state (achievements.c): chapter (-1 in menus, 0 Records of Time,
 * 1..17 story chapters, 22..26 Witch Trials I-V), difficulty (0..3), verse (0: none), reserved. */
__declspec(dllexport) volatile int game_presence[4] = {-1, 0, 0, 0};

/* The player's button bindings for the game's own prompts (rebind.h; prompts.c writes them): game_rebind[logical] =
 * physical Pro button, game_rebind_on = 1 while they differ from the game's and a controller is in use. game_in_play: no menu
 * is open, so the pad layer applies the bindings (prompts_in_play). */
__declspec(dllexport) volatile uint8_t game_rebind[16] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};
__declspec(dllexport) volatile int game_rebind_on, game_in_play;

/* ============================================================================
 * 0. Recomp Achievements (docs/ACHIEVEMENTS.md)
 * ============================================================================ */
#include "achievements.h"

static uint64_t g_ach_ms_seen;
static int g_ach_defined, g_ach_env = -1;

/* achievements.c achievements_event, once it has started */
__declspec(dllexport) void (*volatile game_ach_event)(int, uint32_t, const char *, const char *, uint32_t);

static int ach_active(void) {
    if (!game_ach_event) return 0;
    if (g_ach_env < 0) { const char *e = getenv("RL_SESSION"); g_ach_env = e && e[0]; }
    return g_ach_env;
}

static void presence_tick(Ctx *c) {
    static unsigned frame;
    if (frame++ & 63) return;
    uint64_t save_obj = rd64(0x71018668d0ULL);
    uint64_t phase_mgr = rd64(0x71018669e8ULL);
    uint64_t ch_table = rd64(0x7101869650ULL);
    int ch = -1;
    if (phase_mgr && ch_table) {
        uint32_t phase_id = rd32(phase_mgr + 44ULL);
        if (phase_id) {
            Ctx t = *c;
            t.x[0] = ch_table;
            t.x[1] = phase_id;
            t.x[2] = phase_mgr + 52ULL;
            t.x[3] = 1ULL;
            t.x[30] = 0;
            call_indirect(&t, 0x7100b22a60ULL);
            ch = (int32_t)(uint32_t)t.x[0];
        }
    }
    static const int wt_diff[5] = { 1, 2, 2, 2, 3 };
    game_presence[0] = ch;
    game_presence[1] = (ch >= 22 && ch <= 26) ? wt_diff[ch - 22] : (save_obj ? (int)rd32(save_obj + 492ULL) : 0);
    game_presence[2] = 0;
    game_presence[3] = 0;
}

static void achieve_define_all(void) {
    game_ach_event(ACH_EV_READY, 0, NULL, NULL, 0);
    g_ach_defined = 1;
}

static int8_t achieve_read_chapter(uint64_t save_obj, uint32_t diff, uint32_t ch) {
    uint64_t slot = save_obj + 500ULL + (uint64_t)diff * 0x804ULL + (uint64_t)ch * 0x4cULL;
    return mr_ach_record(rd8(slot + 16ULL), rd32(slot + 68ULL));
}

static void achieve_eval_milestones(int live) {
    if (!ach_active() || !g_ach_defined) return;
    uint64_t save_obj = rd64(0x71018668d0ULL);
    if (!save_obj) return;
    MrAchSnapshot snap;
    memset(&snap, 0, sizeof snap);
    for (uint32_t i = 0; i < MR_ACH_STORY_CHAPTERS; i++)
        for (uint32_t d = 0; d < 4; d++)
            snap.story[i][d] = achieve_read_chapter(save_obj, d, mr_ach_story_chapters[i]);
    for (uint32_t i = 0; i < MR_ACH_WITCH_TRIALS; i++) {
        for (uint32_t d = 0; d < 4; d++) {
            if (achieve_read_chapter(save_obj, d, mr_ach_witch_trial_chapters[i]) >= 0) {
                snap.witch_trial_cleared[i] = 1;
                break;
            }
        }
    }
    snap.bewitchments_mask = rd32(save_obj + 432ULL);
    snap.weapons_mask = rd32(save_obj + 0xa46cULL);
    uint64_t mask = mr_ach_eval(&snap);
    uint64_t added = mask & ~g_ach_ms_seen;
    if (added) {
        uint32_t n_new = (uint32_t)__builtin_popcountll(added);
        for (uint32_t i = 0; i < MR_ACH_COUNT; i++) {
            uint64_t bit = 1ull << i;
            if (added & bit) {
                if (live) game_ach_event(ACH_EV_UNLOCK, MR_ACH_BASE + i, NULL, NULL, 0);
                else game_ach_event(ACH_EV_BITFIELD, MR_ACH_BASE + i, NULL, NULL, n_new);
            }
        }
    }
    g_ach_ms_seen = mask;
}

void recomps_ach_live_eval(Ctx *c) {
    /* A chapter cleared again is earned live too: the launcher moves it up from Casual */
    if (c->fn == 0x7100d943b4ULL) g_ach_ms_seen &= ~mr_ach_clear_bit((uint32_t)c->x[1]);
    achieve_eval_milestones(1);
}

void recomps_ach_tick(Ctx *c) {
    static unsigned tick_frame;
    if (!ach_active()) return;
    presence_tick(c);
    unsigned f = tick_frame++;
    if (!g_ach_defined) achieve_define_all();
    if ((f & 63) == 0) achieve_eval_milestones(0);
    game_ach_event(ACH_EV_FRAME, 0, NULL, NULL, 0);
}

/* ============================================================================
 * 1. Cutscenes keep no deleted character (Findings 146 & 150)
 * ============================================================================ */
static int evfix_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("RECOMPS_EVENT_FIX"); v = !e || atoi(e); }
    return v;
}
static uint64_t evfix_slot[16];
static unsigned evfix_tries[16], evfix_wait[16];

static int evfix_unloading(void) {
    uint64_t m = rd64(0x7101868130ULL);
    if (!m) return 0;
    static const int lists[2][2] = { {0xb0, 0xbc}, {0xd0, 0xdc} };
    int n = 0;
    for (int l = 0; l < 2; l++) {
        uint64_t arr = rd64(m + lists[l][0]);
        uint32_t cnt = rd32(m + lists[l][1]);
        for (uint32_t i = 0; arr && i < cnt && i < 4096; i++) {
            uint64_t e = rd64(arr + 8 * (uint64_t)i);
            uint32_t st = e ? rd32(e + 0x60) : 0;
            n += st == 8 || st == 9;
        }
    }
    return n;
}

static int evfix_events(uint64_t *ev, int max) {
    int n = 0;
    uint64_t t = rd64(0x7101871808ULL);
    for (int i = 0; t && i < 8 && n < max; i++) ev[n++] = t + 64 * (uint64_t)i;
    uint64_t lst = rd64(0x7101871810ULL);
    if (lst) {
        uint64_t a = rd64(lst + 8), k = rd64(lst + 16);
        for (uint64_t j = 0; a && j < k && n < max; j++) ev[n++] = rd64(a + 8 * j);
    }
    return n;
}

void recomps_evfix_deleted(Ctx *c, uint64_t entry) {
    (void)c;
    if (!entry || !evfix_on()) return;
    uint64_t ev[72];
    int n = evfix_events(ev, 72);
    for (int e = 0; e < n; e++) {
        if (!ev[e] || !(rd32(ev[e]) & 1)) continue;
        uint64_t scene = rd64(ev[e] + 40);
        if (!scene) continue;
        static const int lists[2][2] = { {0xa8, 0xb4}, {0xd8, 0xe4} };
        for (int l = 0; l < 2; l++) {
            uint64_t arr = rd64(scene + lists[l][0]);
            int cnt = (int)rd32(scene + lists[l][1]);
            for (int j = 0; arr && j < cnt && j < 256; j++) {
                uint64_t s = arr + 192 * (uint64_t)j;
                if (rd64(s + 0x38) != entry) continue;
                wr64(s + 0x38, 0);
                wr64(s + 0x40, 0);
                int k = 0;
                while (k < 16 && evfix_slot[k] && evfix_slot[k] != s) k++;
                if (k < 16) { evfix_slot[k] = s; evfix_tries[k] = 0; evfix_wait[k] = 0; }
                printf("events: character %x deleted while event %x/%x/%x held it (scene slot %d): let go%s\n",
                       rd32(s + 0x2c), rd32(ev[e] + 4), rd32(ev[e] + 8), rd32(ev[e] + 12), j,
                       k < 16 ? "; bound again at its next update" : "");
                fflush(stdout);
            }
        }
    }
}

void recomps_evfix_slot(Ctx *c, uint64_t slot) {
    for (int k = 0; k < 16; k++) {
        if (evfix_slot[k] != slot) continue;
        if (rd64(slot + 0x38)) { evfix_slot[k] = 0; return; }
        if (++evfix_tries[k] > 120) {
            if (evfix_wait[k])
                printf("events: character %x not bound again (120 updates, %u of them waiting for character data on its way out)\n",
                       rd32(slot + 0x2c), evfix_wait[k]);
            else
                printf("events: character %x not bound again (nothing found in 120 updates)\n", rd32(slot + 0x2c));
            fflush(stdout);
            evfix_slot[k] = 0;
            return;
        }
        int out = evfix_unloading();
        if (out) {
            if (!evfix_wait[k]++) {
                printf("events: character %x: bound again later: %d character data on its way out (a chapter select or the title?)\n",
                       rd32(slot + 0x2c), out);
                fflush(stdout);
            }
            return;
        }
        wr32(slot + 0x94, rd32(slot + 0x94) & ~0x12u);
        Ctx save = *c;
        c->x[0] = slot; c->x[1] = 0; c->x[30] = 0;
        call_indirect(c, 0x7100e27b20ULL);
        *c = save;
        if (rd64(slot + 0x38)) {
            printf("events: character %x bound again (%u update%s later)\n",
                   rd32(slot + 0x2c), evfix_tries[k], evfix_tries[k] == 1 ? "" : "s");
            fflush(stdout);
            evfix_slot[k] = 0;
        }
        return;
    }
}

/* The kind-0 cutscene that was still running when the room last changed, until it is gone (issue #172). */
static uint64_t evflt_carried;
static void evflt_track_room(void) {
    static uint32_t room;
    uint64_t rm = rd64(0x71018669e8ULL), ev[72];
    uint32_t now = rm ? rd32(rm + 44ULL) : 0;
    if (evflt_carried && rd32(evflt_carried + 20ULL) != 3u && rd32(evflt_carried + 20ULL) != 4u) evflt_carried = 0;
    if (now == room) return;
    room = now;
    evflt_carried = 0;
    int n = evfix_events(ev, 72);
    for (int i = 0; i < n; i++)
        if (ev[i] && (rd32(ev[i]) & 0x80000001u) == 1u && rd32(ev[i] + 4ULL) == 0u && rd32(ev[i] + 20ULL) == 3u)
            evflt_carried = ev[i];
}

void recomps_evfix_test(Ctx *c) {
    evflt_track_room();
    static int ev = -2, at, slot, after;
    static unsigned long long upd, started;
    static uint64_t scene;
    static int ulog = -1, ulast, ulines;
    static unsigned long long uupd;
    if (ulog < 0) { const char *e = getenv("RECOMPS_EVENT_UNLOADLOG"); ulog = e && atoi(e); }
    if (ulog && ulines < 60) {
        int n = evfix_unloading();
        uupd++;
        if (n != ulast) {
            printf("events: TEST: character data on its way out: %d (logic update %llu)\n", n, uupd);
            fflush(stdout);
            ulast = n; ulines++;
        }
    }
    /* Debug aids (issue #60). RECOMPS_EVENT_LOG=1: the eight event slots and the room, each time one changes.
     * RECOMPS_EVENT_PLAY=<update>,<kind>,<event hex>,<room hex>: asks the game to play that event (its own call,
     * 0x7100e1a6bc); only an event the current room can load starts, any other goes to state 6. */
    static int elog = -1, pkind, psub; static unsigned pid, eseen[8][5], eroom; static long long pat = -2, eupd;
    if (elog < 0) {
        const char *e = getenv("RECOMPS_EVENT_LOG"), *p = getenv("RECOMPS_EVENT_PLAY");
        elog = e && atoi(e);
        if (!p || sscanf(p, "%lld,%d,%x,%x", &pat, &pkind, (unsigned *)&psub, &pid) != 4) pat = -1;
    }
    eupd++;
    if (elog) {
        uint64_t tb = rd64(0x7101871808ULL), rm = rd64(0x71018669e8ULL);
        unsigned room = rm ? rd32(rm + 44) : 0;
        if (room != eroom) { printf("events: LOG: update %lld: room %x\n", eupd, room); fflush(stdout); eroom = room; }
        for (int i = 0; tb && i < 8; i++) {
            unsigned now[5] = { rd32(tb + 64 * i), rd32(tb + 64 * i + 4), rd32(tb + 64 * i + 8), rd32(tb + 64 * i + 12), rd32(tb + 64 * i + 20) };
            if (!memcmp(now, eseen[i], sizeof now)) continue;
            memcpy(eseen[i], now, sizeof now);
            printf("events: LOG: update %lld: slot %d flags %x key %x,%x,%x state %u\n", eupd, i, now[0], now[1], now[2], now[3], now[4]);
            fflush(stdout);
        }
    }
    if (pat >= 0 && eupd == pat) {
        Ctx save = *c;
        c->x[31] -= 32;
        wr32(c->x[31], (uint32_t)pkind); wr32(c->x[31] + 4, (uint32_t)psub); wr32(c->x[31] + 8, pid);
        c->x[0] = c->x[31]; c->x[30] = 0;
        call_indirect(c, 0x7100e1a6bcULL);
        printf("events: PLAY: event %x,%x,%x asked for at update %lld: %s\n", pkind, psub, pid, eupd, c->x[0] ? "taken" : "refused");
        fflush(stdout);
        *c = save;
    }
    /* RECOMPS_PHASE_JUMP=<update>,<phase hex>,<NAME>: asks the game to go to that phase at that named step, with its own
     * "go to phase" call (0x71009935a8, what its menus use). The names are in the game's code: P450_START, P460_EVENT, ... */
    static long long jat = -2; static unsigned jid; static char jname[33];
    if (jat == -2) {
        const char *j = getenv("RECOMPS_PHASE_JUMP");
        if (!j || sscanf(j, "%lld,%x,%32[^,]", &jat, &jid, jname) != 3) jat = -1;
    }
    if (jat >= 0 && eupd == jat && rd64(0x71018668f8ULL)) {
        Ctx save = *c;
        c->x[31] -= 48;
        for (int i = 0; i < 33; i++) wr8(c->x[31] + i, (uint8_t)jname[i]);
        c->x[0] = rd64(0x71018668f8ULL); c->x[1] = jid; c->x[2] = c->x[31]; c->x[30] = 0;
        call_indirect(c, 0x71009935a8ULL);
        *c = save;
        printf("events: JUMP: phase %x %s asked for at update %lld\n", jid, jname, eupd);
        fflush(stdout);
    }
    if (ev == -2) {
        const char *e = getenv("RECOMPS_EVENT_TEST");
        ev = -1;
        if (e && sscanf(e, "%d,%d,%d,%d", &ev, &at, &slot, &after) != 4) ev = -1;
    }
    if (ev < 0 || ev > 7) return;
    upd++;
    uint64_t t = rd64(0x7101871808ULL), s = t ? t + 64 * (uint64_t)ev : 0;
    if (!s) return;
    if (!scene) {
        if (upd >= (unsigned long long)at && (rd32(s) & 0x80000003u) == 3 && rd32(s + 20) == 2 && !(rd32(s) & 4)) {
            wr32(s, rd32(s) | 4);
            printf("events: TEST: event slot %d (%x) asked to start at update %llu\n", ev, rd32(s + 8), upd);
            fflush(stdout);
        }
        if (rd32(s + 20) == 3 && rd64(s + 40)) { scene = rd64(s + 40); started = upd; }
        return;
    }
    if (upd != started + (unsigned)after || rd64(s + 40) != scene) return;
    uint64_t arr = rd64(scene + 0xa8);
    if (!arr || slot < 0 || slot >= (int)rd32(scene + 0xb4)) return;
    uint64_t entry = rd64(arr + 192 * (uint64_t)slot + 0x38);
    if (!entry) return;
    printf("events: TEST: deletion of character %x (scene slot %d) requested %d updates into the scene\n",
           rd32(arr + 192 * (uint64_t)slot + 0x2c), slot, after);
    fflush(stdout);
    Ctx save = *c;
    c->x[0] = entry; c->x[30] = 0;
    call_indirect(c, 0x71009a6e44ULL);
    *c = save;
    ev = -1;
}

/* Overlapping cutscene teardown safety (issues #60, #80, #114).
 * When an outgoing event finishes on the update after the next cutscene has already started
 * (as happens at 60 fps between Chapter IX's event 4a02 and event 4010, or whenever a background
 * event ends during a cutscene), its teardown (0x7100e26b28 -> 0x7100e26df4) unconditionally
 * calls 0x7100eb05fc([0x710186b520]) and 0x7100985f7c([0x71018679f0]), clearing
 * StageFilterMgr+14092 and wiping the new cutscene's filter/light tracks even though the manager
 * already holds the new cutscene's (kind, id, room) key at +9316/+14096. With +14092 == 0 while
 * 0x7100e1abd4() == 2, neither 0x7100eb77e0 nor 0x7100984e3c -> 0x7100eb7e24 ever calls
 * 0x7100eb78d0(FilterManager) to reset FilterManager+1248 back to 1.0, so per-frame
 * multiplicative flashes (0x7100eb7a20, lightning in event 4010) compound exponentially to white.
 * 0x7100e26b28 also calls 0x71007b4788(0) unconditionally, clearing 30 fps / whole-step state
 * while the incoming cutscene is still active. RECOMPS_EVFLT_FIX=0 restores the game's own. */
static int evflt_fix_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("RECOMPS_EVFLT_FIX"); v = !e || atoi(e); }
    return v;
}
int recomps_evflt_owns(uint64_t ev7264, uint64_t mgr, uint64_t owner_off) {
    if (!evflt_fix_on() || !ev7264 || !mgr) return 1;
    uint64_t ev = rd64(ev7264);
    if (!ev) return 1;
    uint64_t key = rd64(ev + 8464ULL);
    if (!key) key = ev + 8448ULL;
    return rd64(key) == rd64(mgr + owner_off) &&
           rd32(key + 8ULL) == rd32(mgr + owner_off + 8ULL);
}
int recomps_evflt_active(void) {
    if (!evflt_fix_on()) return 1;
    uint64_t sf = rd64(0x71018679f0ULL);
    return sf && rd32(sf + 14092ULL) != 0;
}
int recomps_evflt_other_cutscene(uint64_t ev) {
    if (!evflt_fix_on() || !ev) return 0;
    uint64_t em = rd64(0x71018717e8ULL);
    if (!em) return 0;
    uint32_t active = rd32(em + 8ULL);
    return active > (rd32(ev + 8448ULL) == 0u ? 1u : 0u);
}
/* Defer starting a kind-0 real-time cutscene while another kind-0 cutscene is still in state 3
 * (issue #114): at cutscene_fps = 60, Ch. IX's 0/4010 starts one update before 0/4a02 finishes
 * tearing down. Because 0/4a02 hides Bayonetta (obj+1268 bit 2), 0/4010's f_71009b0b44 sees her
 * hidden and sets obj+1441 bit 3 ("was hidden"), so 0/4a02's f_71009b0bc8 skips unhiding her on
 * the next update, leaving Bayonetta invisible for all of 0/4010 (and deleting shared actors like
 * f0178 out from under 0/4010). Waiting until the outgoing kind-0 cutscene finishes its teardown
 * (bounded to 16 updates so it can never stall) restores the console's non-overlapping handoff.
 * An event of another kind may overlap a kind-0 cutscene, so it only waits for one that is ending: one carried
 * over a room change (issue #172). Ch. V's 0/2250 changes the room to 275 just before its end, and 2/3 (Loki runs)
 * starts there. At 30 fps that is one update after 0/2250's teardown; at 60 it was the same update and Loki stayed
 * invisible for the scene, at 120 it was before the teardown and he fell through the floor.
 * RECOMPS_EVDEFER_FIX=0 disables only this guard for A/B testing. */
int recomps_evflt_defer_start(uint64_t slot) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("RECOMPS_EVDEFER_FIX"); on = e ? atoi(e) : evflt_fix_on(); }
    if (!on || !slot) return 0;
    uint64_t ev[72];
    int other_running = 0, n = 0;
    if (rd32(slot + 4ULL) == 0u) n = evfix_events(ev, 72);
    else if (evflt_carried && evflt_carried != slot)
        /* +28 is 4 in state 4 only for the rest of the update that did the teardown (0x7100e1c3ec) */
        other_running = rd32(evflt_carried + 20ULL) == 3u ||
                        (rd32(evflt_carried + 20ULL) == 4u && rd32(evflt_carried + 28ULL) == 4u);
    for (int i = 0; i < n; i++) {
        uint64_t s = ev[i];
        if (!s || s == slot) continue;
        if ((rd32(s) & 0x80000001u) != 1u) continue;
        if (rd32(s + 4ULL) != 0u) continue;
        if (rd32(s + 20ULL) == 3u && rd64(s + 40ULL) != 0ULL) {
            other_running = 1;
            break;
        }
    }
    static uint64_t wait_slot;
    static unsigned wait_count;
    if (!other_running) {
        if (wait_slot == slot) { wait_slot = 0; wait_count = 0; }
        return 0;
    }
    if (wait_slot != slot) { wait_slot = slot; wait_count = 0; }
    if (++wait_count > 16u) return 0;
    return 1;
}

/* ============================================================================
 * 2. Action prompt ring angle (Finding 148)
 * ============================================================================ */
void recomps_prompt_ring(uint64_t at, uint32_t mask) {
    static int on = -1, said;
    if (on < 0) { const char *e = getenv("RECOMPS_PROMPT_RING"); on = !e || atoi(e); }
    static const int deg[4] = { 270, 180, 0, 90 };
    uint32_t t[4];
    int p[4], n = 0, a;
    for (int i = 0; i < 4; i++) t[i] = rd32(0x7101464340ULL + 4 * (uint64_t)i);
    if (!on || (mask != 0x10 && mask != 0x20 && mask != 0x40 && mask != 0x80 && mask != 0x50)) return;
    /* issue #48: the game asks for its own (Type A) button; with gameplay rebinding the ring shows the one really bound */
    uint32_t phys = mask;
    if (game_rebind_on) {
        uint8_t r[16];
        for (int i = 0; i < 16; i++) r[i] = game_rebind[i];
        phys = rb_to_pad(r, mask);
    }
    if (phys == mask && t[0] == 0x40 && t[1] == 0x80 && t[2] == 0x10 && t[3] == 0x20) return;
    if (!phys || (phys & ~0xf0u)) return;                  /* bound to a shoulder, stick or D-pad: no place on the ring */
    mask = phys;
    for (int i = 0; i < 4; i++) if (t[i] & mask) p[n++] = i;
    if (n == 1) a = deg[p[0]];
    else if (n == 2 && (deg[p[0]] - deg[p[1]]) % 180) {
        int x = deg[p[0]], y = deg[p[1]];
        if (x - y > 180) y += 360; else if (y - x > 180) x += 360;
        a = (x + y) / 2 % 360;
    } else return;
    float f = (float)(a > 180 ? a - 360 : a), old;
    uint32_t b, ob = rd32(at);
    memcpy(&b, &f, 4); memcpy(&old, &ob, 4);
    wr32(at, b);
    if (said < 8 && b != ob) {
        said++;
        printf("prompts: the action prompt's ring for button %x turns to %g degrees (the game's: %g), its place in the table\n",
               mask, f, old);
        fflush(stdout);
    }
}

/* ============================================================================
 * 3. Frame rate above 60 fps (Findings 107, 113, 114, 129, 134, 136, 139, 144)
 * ============================================================================ */
int recomps_uncap_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("RECOMPS_UNCAP"); v = e && atoi(e); }
    return v;
}
float recomps_uncap_min(void) {
    static float m = -1.0f;
    if (m < 0.0f) { const char *e = getenv("RECOMPS_UNCAP_MIN"); m = e ? (float)atof(e) : 0.0625f; }
    return m;
}
float recomps_uncap_f(uint64_t a) { uint32_t b = rd32(a); float f; memcpy(&f, &b, 4); return f; }

static long long uncap_now_ns(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (long long)ts.tv_sec * 1000000000LL + (long long)ts.tv_nsec;
}
void recomps_uncap_limit(void) {
    static long long next;
    static int fps = -1;
    if (fps < 0) { const char *e = getenv("RECOMPS_UNCAP_FPS"); fps = e ? atoi(e) : 0; }
    if (fps <= 0) return;
    long long per = 1000000000LL / fps, now = uncap_now_ns();
    if (!next || now - next > 4 * per) next = now;
    next += per;
    while (now < next) {
#if defined(__x86_64__)
        __builtin_ia32_pause();
#endif
        now = uncap_now_ns();
    }
}

int recomps_fps_tick = 1;
static uint64_t recomps_fps_n, recomps_fps_g, fps_gtab[256];
static float fps_stab[256];
static uint64_t g_fps_clock_tpidr;

typedef struct { uint64_t key, field, S, U; int64_t now, carry; float f; } FpsRec;
#define FPS_RECS 4096
static FpsRec fps_rec[FPS_RECS];
static uint64_t fps_st[8];
static uint64_t fps_sm[2];
static uint64_t fps_rl[2];

static int fps_smart_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("RECOMPS_FPS_SMART"); v = !e || atoi(e); }
    return v;
}

static uint64_t fps_seq_key;
static int fps_sitelog_on(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("RECOMPS_FPS_SITELOG");
        v = e && strtoull(e, 0, 16);
        if (v) fps_seq_key = strtoull(e, 0, 16);
    }
    return v;
}
static struct { uint64_t key, visits, held, de0, again, off, fields, last; int chains; } fps_sl[64];

static void fps_chain(Ctx *c, char *out, int n) {
    int k = snprintf(out, (size_t)n, "%llx", (unsigned long long)c->x[30]);
    uint64_t fp = c->x[29];
    for (int i = 0; i < 8 && fp && !(fp & 7) && k < n - 20; i++) {
        k += snprintf(out + k, (size_t)(n - k), " %llx", (unsigned long long)rd64(fp + 8));
        fp = rd64(fp);
    }
}

static FpsRec *fps_find(uint64_t key, uint64_t field) {
    uint64_t h = (key * 0x9E3779B97F4A7C15ull) ^ (field * 0xC2B2AE3D27D4EB4Full);
    h ^= h >> 29;
    FpsRec *victim = 0;
    for (int i = 0; i < 8; i++) {
        FpsRec *r = &fps_rec[(h + (uint64_t)i) % FPS_RECS];
        uint64_t k = __atomic_load_n(&r->key, __ATOMIC_ACQUIRE);
        if (k == key && r->field == field) return r;
        if (!k) {
            if (__atomic_compare_exchange_n(&r->key, &k, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                r->field = field; r->U = ~0ull; r->now = r->carry = 0;
                return r;
            }
            if (k == key && r->field == field) return r;
            continue;
        }
        if (!victim || r->U < victim->U) victim = r;
    }
    if (!victim) victim = &fps_rec[h % FPS_RECS];
    fps_st[6]++;
    victim->key = key; victim->field = field; victim->U = ~0ull; victim->now = victim->carry = 0;
    return victim;
}

static int64_t fps_visit(Ctx *c, uint64_t key, uint64_t field, FpsRec **rp) {
    uint64_t n = __atomic_load_n(&recomps_fps_n, __ATOMIC_ACQUIRE), g = fps_gtab[n & 255];
    FpsRec *r = fps_find(key, field);
    int held = r->U == n - 1, again = r->U == n;
    int on_clock = c->tpidr == __atomic_load_n(&g_fps_clock_tpidr, __ATOMIC_RELAXED);
    int64_t de;
    if (again) { de = r->now; fps_st[4]++; }
    else {
        if (held) { de = (int64_t)(g - r->S); if (de < 0) de = 0; if (de > 4) de = 4; de += r->carry; }
        else { de = 1; fps_st[3]++; }
        r->carry = 0;
        if (de > 8) { r->carry = de - 8; de = 8; }
        r->now = de;
    }
    r->S = g; r->U = n;
    if (!on_clock) fps_st[5]++;
    if (fps_sitelog_on()) {
        unsigned s = (unsigned)((key >> 2) * 2654435761u) & 63u;
        for (int i = 0; i < 64; i++, s = (s + 1) & 63u)
            if (fps_sl[s].key == key || !fps_sl[s].key) {
                fps_sl[s].key = key; fps_sl[s].visits++; fps_sl[s].held += (uint64_t)held;
                fps_sl[s].de0 += (uint64_t)(de == 0); fps_sl[s].again += (uint64_t)again;
                fps_sl[s].off += (uint64_t)(!on_clock);
                if (fps_sl[s].last != field) { fps_sl[s].fields++; fps_sl[s].last = field; }
                if (!on_clock && fps_sl[s].chains < 3) {
                    char ch[200]; fps_chain(c, ch, (int)sizeof ch); fps_sl[s].chains++;
                    printf("fps_site: %llx off the clock's thread (tpidr %llx, update %llu): return addresses %s\n",
                           (unsigned long long)key, (unsigned long long)c->tpidr, (unsigned long long)n, ch);
                }
                break;
            }
    }
    if (fps_seq_key == key) {
        static int seq;
        if (seq++ < 400)
            printf("fps_seq: %llx update %llu frames due %llu field %llx: %s, credit %lld, tpidr %llx%s\n",
                   (unsigned long long)key, (unsigned long long)n, (unsigned long long)g,
                   (unsigned long long)field, again ? "again in this update" : held ? "ran in the previous update" : "first visit",
                   (long long)de, (unsigned long long)c->tpidr, on_clock ? " (the clock's)" : "");
    }
    *rp = r;
    return de;
}

static void fps_limit(FpsRec *r, int64_t *de, int64_t keep) {
    if (*de > keep) { r->carry += *de - keep; if (r->carry > 8) r->carry = 8; *de = keep; fps_st[7]++; }
}

static void fps_sites_log(long n) {
    printf("uncap: counters: visits credited 0 / 1 / more frames %llu / %llu / %llu, first visits %llu, again in the same update %llu, "
           "off the clock's thread %llu, records given way %llu, held back by a limit %llu\n",
           (unsigned long long)fps_st[0], (unsigned long long)fps_st[1], (unsigned long long)fps_st[2],
           (unsigned long long)fps_st[3], (unsigned long long)fps_st[4], (unsigned long long)fps_st[5],
           (unsigned long long)fps_st[6], (unsigned long long)fps_st[7]);
    memset(fps_st, 0, sizeof fps_st);
    printf("uncap: reloads: %llu float timers kept their overshoot (%llu of them a period or more behind)\n",
           (unsigned long long)fps_rl[0], (unsigned long long)fps_rl[1]);
    memset(fps_rl, 0, sizeof fps_rl);
    printf("uncap: smoothing: %llu visits, %llu of them given the step\n",
           (unsigned long long)fps_sm[0], (unsigned long long)fps_sm[1]);
    memset(fps_sm, 0, sizeof fps_sm);
    if (fps_sitelog_on() && n % 6000 == 0) {
        for (int i = 0; i < 64; i++)
            if (fps_sl[i].visits)
                printf("fps_site: %llx visits %llu, ran in the previous update %llu, credited 0 %llu, again in the same update %llu, off the clock's thread %llu, field changes %llu\n",
                       (unsigned long long)fps_sl[i].key, (unsigned long long)fps_sl[i].visits, (unsigned long long)fps_sl[i].held,
                       (unsigned long long)fps_sl[i].de0, (unsigned long long)fps_sl[i].again, (unsigned long long)fps_sl[i].off,
                       (unsigned long long)fps_sl[i].fields);
        memset(fps_sl, 0, sizeof fps_sl);
    }
}

void recomps_uncap_tick(Ctx *c, float step) {
    static int on = -1;
    static double acc, acc_g, sum, mn = 99, mx;
    static long n, ticks, due;
    if (on < 0) { const char *e = getenv("RECOMPS_FPS_TICKS"); on = !e || atoi(e); }
    __atomic_store_n(&g_fps_clock_tpidr, c->tpidr, __ATOMIC_RELAXED);
    if (!on) { recomps_fps_tick = 1; return; }
    acc += step;
    if (acc >= 0.999) { recomps_fps_tick = 1; acc -= 1.0; if (acc >= 0.999) acc = 0; }
    else recomps_fps_tick = 0;
    acc_g += step;
    int t = (int)(acc_g + 1e-3);
    if (t > 4) { t = 4; acc_g = 4.0; }
    acc_g -= t;
    if (acc_g < 0) acc_g = 0;
    recomps_fps_g += (uint64_t)t;
    fps_gtab[(recomps_fps_n + 1) & 255] = recomps_fps_g;
    fps_stab[(recomps_fps_n + 1) & 255] = step;
    __atomic_store_n(&recomps_fps_n, recomps_fps_n + 1, __ATOMIC_RELEASE);
    {
        static int log = -1;
        if (log < 0) { const char *e = getenv("RECOMPS_UNCAP_LOG"); log = e && atoi(e); }
        if (log) {
            n++; ticks += recomps_fps_tick; due += t; sum += step;
            if (step < mn) mn = step;
            if (step > mx) mx = step;
            if (n % 600 == 0) {
                printf("uncap: 600 clock updates: step mean %.3f min %.3f max %.3f, %ld ticks, %ld frames due\n",
                       sum / 600, mn, mx, ticks, due);
                fps_sites_log(n);
                fflush(stdout);
                sum = 0; mn = 99; mx = 0; ticks = 0; due = 0;
            }
        }
    }
}

uint32_t recomps_fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign) {
    if (!recomps_uncap_on() || !recomps_fps_n) return (uint32_t)k;
    if (!fps_smart_on()) return (uint32_t)(k * recomps_fps_tick);
    FpsRec *r;
    int64_t de = fps_visit(c, key, field, &r), w = (int32_t)wb;
    if (sign < 0) {
        if (de == 0 && w == 0) de = 1;
        fps_limit(r, &de, w > k ? 1 + (w - k) / k : 1);
    } else fps_limit(r, &de, 1);
    fps_st[de == 0 ? 0 : de == 1 ? 1 : 2]++;
    return (uint32_t)(k * de);
}

int recomps_fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign) {
    if (!recomps_uncap_on() || !recomps_fps_n) return 1;
    if (!fps_smart_on()) return recomps_fps_tick;
    FpsRec *r;
    int64_t de = fps_visit(c, key, field, &r);
    fps_limit(r, &de, sign < 0 ? (w >= 2.0f ? 1 + (int64_t)(w - 1.0f) : 1) : 1);
    fps_st[de == 0 ? 0 : de == 1 ? 1 : 2]++;
    return (int)de;
}

float recomps_fps_fs(Ctx *c, uint64_t key, uint64_t field) {
    (void)c;
    if (!recomps_uncap_on() || !recomps_fps_n) return 1.0f;
    if (!fps_smart_on()) return (float)recomps_fps_tick;
    uint64_t n = __atomic_load_n(&recomps_fps_n, __ATOMIC_ACQUIRE);
    FpsRec *r = fps_find(key, field);
    float f = r->U == n ? r->f : r->U == n - 1 ? fps_stab[n & 255] : 1.0f;
    if (!(f > 0.0f)) f = 0.0f;
    else if (f > 4.0f) f = 4.0f;
    r->f = f; r->U = n; r->S = fps_gtab[n & 255];
    return f;
}

static struct { int64_t d; float a; } fps_lin[16][4];
static unsigned fps_lin_tid(Ctx *c) { return (unsigned)((c->tpidr >> 6) & 15u); }

float recomps_fps_lmul(Ctx *c, int slot, uint64_t key, uint64_t field, float a) {
    int64_t d = 1;
    float p = a;
    if (recomps_uncap_on() && recomps_fps_n) {
        if (!fps_smart_on()) d = recomps_fps_tick;
        else {
            FpsRec *r;
            d = fps_visit(c, key, field, &r);
            fps_st[d == 0 ? 0 : d == 1 ? 1 : 2]++;
            p = 1.0f;
            for (int64_t i = 0; i < d; i++) p *= a;
        }
    }
    unsigned tid = fps_lin_tid(c);
    fps_lin[tid][slot & 3].d = d;
    fps_lin[tid][slot & 3].a = a;
    return p;
}

float recomps_fps_lsum(Ctx *c, int slot) {
    unsigned tid = fps_lin_tid(c);
    int64_t d = fps_lin[tid][slot & 3].d;
    float a = fps_lin[tid][slot & 3].a, s = 0.0f, p = 1.0f;
    for (int64_t i = 0; i < d; i++) { s += p; p *= a; }
    return s;
}

float recomps_fps_smk(Ctx *c, float k, uint64_t key, uint64_t field) {
    (void)c;
    if (!recomps_uncap_on() || !fps_smart_on() || !recomps_fps_n) return k;
    uint64_t n = __atomic_load_n(&recomps_fps_n, __ATOMIC_ACQUIRE);
    FpsRec *r = fps_find(key, field);
    float f = r->U == n ? r->f : r->U == n - 1 ? fps_stab[n & 255] : 1.0f;
    r->f = f; r->U = n; r->S = fps_gtab[n & 255];
    fps_sm[0]++;
    if (f == 1.0f || !(f > 0.0f)) return k;
    if (k > 0.0f && k < 1.0f) { fps_sm[1]++; return 1.0f - powf(1.0f - k, f); }
    if (k < 0.0f && k > -1.0f) { fps_sm[1]++; return -(1.0f - powf(1.0f + k, f)); }
    return k;
}

void recomps_fps_reload(Ctx *c, int C, int X) {
    if (!recomps_uncap_on() || !fps_smart_on()) return;
    uint32_t b = (uint32_t)c->x[C];
    float p, r = c->v[X].f[0], v;
    memcpy(&p, &b, 4);
    if (!(p > 0.0f && r < 0.0f)) return;
    if (r > -p) v = p + r;
    else { v = p + fmodf(r, p); if (!(v > 0.0f && v <= p)) v = p; fps_rl[1]++; }
    memcpy(&b, &v, 4);
    c->x[C] = b;
    fps_rl[0]++;
}

#include "step_whole.h"
static int g_cutscene_want_30;
static int recomps_cutscene_60_on(void);

/* Clock lower clamp (issue #61): at frame_rate=60 with cutscene_fps=60, keeping bit 37 clear puts
 * f_7100dd1d60 on the variable real-time clock; leaving the console 1.0f floor rectifies every
 * frame-time jitter into positive drift (video ahead of audio). Lower it during 60 fps cutscenes
 * just as uncapped mode does. */
float recomps_clock_min(void) {
    if (recomps_uncap_on() || (g_cutscene_want_30 && recomps_cutscene_60_on()))
        return recomps_uncap_min();
    return 1.0f;
}

/* Cinematic shot hold (Finding 129, issue #61): preserve fractional overshoot across shot cuts
 * both above 60 fps and in cutscene_fps=60 at frame_rate=60 (where the clock step is fractional). */
int recomps_cine_fix_on(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("RECOMPS_CINE_FIX"); env = !e || atoi(e); }
    return env && (recomps_uncap_on() || (g_cutscene_want_30 && recomps_cutscene_60_on()));
}
static struct { uint64_t cur; int32_t shot; float excess, delta; } cine_st[8];
static int cine_slot(uint64_t cur, int add) {
    int s;
    for (s = 0; s < 8 && cine_st[s].cur != cur; s++) {}
    if (s < 8 || !add) return s < 8 ? s : -1;
    for (s = 0; s < 8 && cine_st[s].cur; s++) {}
    if (s == 8) s = 0;
    cine_st[s].cur = cur; cine_st[s].shot = -1; cine_st[s].excess = cine_st[s].delta = 0;
    return s;
}
static double cine_hold(int s, int32_t i, float fc, float fn, float lim) {
    double t = (fc >= lim && cine_st[s].shot == i ? (double)lim + cine_st[s].excess : (double)fc) + ((double)fn - (double)fc);
    cine_st[s].shot = i; cine_st[s].excess = (float)(t - lim); cine_st[s].delta = fn - fc;
    return t;
}
void recomps_cine_shot_end(Ctx *c) {
    uint64_t cur = c->x[20], nxt = c->x[19];
    float fc = recomps_uncap_f(cur + 4), lim = c->v[1].f[0], out;
    int s = cine_slot(cur, 1);
    double t = cine_hold(s, (int32_t)rd32(cur), fc, c->v[0].f[0], lim), k = (double)(int32_t)(uint32_t)c->x[21];
    if (t < (double)lim + k) out = lim;
    else { wr32(nxt, (uint32_t)c->x[23]); out = (float)(t - lim - k); cine_st[s].shot = (int32_t)c->x[23]; cine_st[s].excess = 0; }
    uint32_t b; memcpy(&b, &out, 4); wr32(nxt + 4, b);
}
void recomps_cine_last_hold(Ctx *c) {
    uint64_t cur = c->x[20];
    cine_hold(cine_slot(cur, 1), (int32_t)rd32(cur), recomps_uncap_f(cur + 4), c->v[1].f[0], c->v[0].f[0]);
}
int recomps_cine_end_early(Ctx *c) {
    uint64_t cur = c->x[20];
    int s = cine_slot(cur, 0);
    if (s < 0 || cine_st[s].shot != (int32_t)rd32(cur)) return 0;
    return (double)cine_st[s].excess + cine_st[s].delta < (double)((int32_t)(uint32_t)c->x[11] - (int32_t)(uint32_t)c->x[10]) - 1e-3;
}

/* Slow motion of time channel 0 (Finding 144), above 60 fps and in cutscene_fps=60 cutscenes (issue #170). The game counts
 * its timer per update and ends it with half of what is left to the next even frame, which is all of it at the console's
 * step of 2.0. At a step of 1.0 the slow motion was half as long, then each update did half of the rest: the picture froze. */
int recomps_slowmo_fix(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("RECOMPS_SLOWMO_FIX"); env = e ? atoi(e) : 2; }
    return recomps_uncap_on() || (g_cutscene_want_30 && recomps_cutscene_60_on()) ? env : 0;
}
void recomps_slowmo_timer(Ctx *c) {
    float k = ((rd32(rd64(0x71018668e0ULL) + 4) >> 5 & 1) || g_cutscene_want_30) ? 2.0f : 1.0f;
    c->v[2].f[0] = c->v[2].f[0] * recomps_uncap_f(rd64(0x7101867708ULL) + 200) / k;
}
int recomps_slowmo_align(Ctx *c) {
    float rem = c->v[0].f[0], s = recomps_uncap_f(c->x[0] + 200);
    if (!(rem > 1e-3f) || rem > 2.0f - 1e-3f || !(s > 0.0f)) return 1;
    vzero(&c->v[0]);
    c->v[0].f[0] = rem / s < 1.0f ? rem / s : 1.0f;
    return 0;
}

/* Native 60 fps real-time cutscenes without unlocking frame_rate above 60 (issue #31).
 * Real-time 3D cutscenes call f_71007b4788(1) from f_7100e260e0 when hdr[112]/hdr[113] == 2,
 * setting bit 37 of [0x71018668e0] (+4 bit 5) so the main loop switches to present interval 2
 * (30 fps) and fixed step 2.0; f_7100e26d48 calls f_71007b4788(0) on exit. Pre-rendered .usm
 * movies (f_71008977bc) write bit 37 directly and keep their native 30 fps. With cutscene_fps=60
 * (MR_CUTSCENE_FPS=60) and !recomps_uncap_on(), keep bit 37 clear so cutscenes stay in Bayonetta 2's
 * own 60 fps mode (interval 1, real-time step 1.0, f_71007b47c0() == 1). */
static int recomps_cutscene_60_on(void) {
    if (recomps_uncap_on()) return 0;
    const char *e = getenv("AG_CUTSCENE_FPS");
    return e && atoi(e) == 60;
}

void recomps_cutscene_fps_set(Ctx *c) {
    uint32_t v = (uint32_t)c->x[0];
    if (v == 1u) {
        g_cutscene_want_30 = 1;
        if (recomps_cutscene_60_on()) c->x[0] = 0;
    } else if (v == 0u) {
        g_cutscene_want_30 = 0;
    }
}

/* The flag's bit as the game would have it without cutscene_fps = 60, for code that reads it as "a cutscene runs"
 * and not as a frame rate (issue #52: the three part show / hide functions at 0x7100664bdc..0x71006661ac). */
uint32_t recomps_cutscene_30_bit(void) { return g_cutscene_want_30 ? 0x20u : 0u; }

void recomps_cutscene_fps_sync(void) {
    static float whole_acc;                         /* issue #112: real time owed to the cutscene's whole steps (step_whole.h) */
    if (!g_cutscene_want_30 || recomps_uncap_on()) { whole_acc = 0; return; }
    uint64_t p_flag = rd64(0x71018668e0ULL);
    if (!p_flag) return;
    uint32_t f = rd32(p_flag + 4ULL);
    int want_60 = recomps_cutscene_60_on();
    if (want_60 && (f & 0x20u)) wr32(p_flag + 4ULL, f & ~0x20u);
    else if (!want_60 && !(f & 0x20u)) wr32(p_flag + 4ULL, f | 0x20u);
    /* Called by the clock right after it stored this frame's step: the game reads the whole one. RECOMPS_STEP_WHOLE=0: the clock's own. */
    static int whole = -1;
    if (whole < 0) { const char *e = getenv("RECOMPS_STEP_WHOLE"); whole = !e || atoi(e); }
    uint64_t p_clk = rd64(0x7101867708ULL);
    if (!want_60 || !whole || !p_clk) { whole_acc = 0; return; }
    float s = recomps_uncap_f(p_clk + 200), o = step_whole(&whole_acc, s);
    uint32_t b; memcpy(&b, &o, 4); wr32(p_clk + 200, b);
}

/* Movie timeout above 60 fps (B2recomp issue #63 / PR #65) and with cutscene_fps=60. The game's
 * movie player 0x7100b75dc0 sets a float timeout of (length_s + 1.5) * 30 ([0x710186d000 + 2248] + 4)
 * and subtracts 1.0 each update (0x7100b76284); at 0 it ends the movie. During a movie the game asks
 * for 30 fps (bit 37 of [0x71018668e0] + 4), which is ignored above 60 fps (or suppressed when a movie
 * runs inside a cutscene with cutscene_fps=60), cutting movies off early. Scale the decrement by
 * step / k (k = 2 while 30 fps is requested, else 1). RECOMPS_MOVIE_FIX=0 restores the game's own. */
int recomps_movie_fix_on(void) {
    static int env = -1;
    if (env < 0) { const char *e = getenv("RECOMPS_MOVIE_FIX"); env = !e || atoi(e); }
    return env && (recomps_uncap_on() || (g_cutscene_want_30 && recomps_cutscene_60_on()));
}
void recomps_movie_timeout_step(Ctx *c) {
    uint64_t p_flag = rd64(0x71018668e0ULL), p_clk = rd64(0x7101867708ULL);
    if (!p_flag || !p_clk) return;
    float k = ((rd32(p_flag + 4) >> 5 & 1) || g_cutscene_want_30) ? 2.0f : 1.0f;
    float s = recomps_uncap_f(p_clk + 200);
    if (s > 0.0f) c->v[1].f[0] = c->v[1].f[0] * s / k;
}

/* ============================================================================
 * 4. Aspect ratios: Hor+ wider than 16:9 (21:9 / 32:9) and Vert+ narrower than 16:9 (16:10 / 4:3)
 * ============================================================================ */
unsigned recomps_uw_width(void) {
    static int w = -1;
    if (w < 0) {
        const char *ae = getenv("RECOMPS_ASPECT");
        double a = ae ? atof(ae) : 0.0;
        if (a > 16.0 / 9.0 + 0.01 && a <= 8.0) {
            w = (int)(720.0 * a + 0.5) & ~1;
        } else if (a >= 0.25 && a < 16.0 / 9.0 - 0.01) {
            w = 0;
        } else {
            const char *e = getenv("RECOMPS_UW_WIDTH");
            w = e ? atoi(e) : 0;
        }
        if (w <= 1280 || w > 8192) w = 0;
    }
    return (unsigned)w;
}

unsigned recomps_uw_height(void) {
    static int h = -1;
    if (h < 0) {
        const char *ae = getenv("RECOMPS_ASPECT");
        double a = ae ? atof(ae) : 0.0;
        if (a >= 0.25 && a < 16.0 / 9.0 - 0.01) {
            h = (int)(1280.0 / a + 0.5) & ~3;
        } else if (a > 16.0 / 9.0 + 0.01 && a <= 8.0) {
            h = 0;
        } else {
            const char *e = getenv("RECOMPS_UW_HEIGHT");
            h = e ? (atoi(e) & ~3) : 0;
        }
        if (h <= 720 || h > 4096) h = 0;
    }
    return (unsigned)h;
}

/* Vert+ vertical FOV expansion for narrower-than-16:9 screens (e.g. 16:10 Steam Deck at 1280x800):
 * keeps the exact 16:9 horizontal FOV while revealing more above and below.
 * frustum == 0: called right before f_7100da309c (s0 = fovy, s1 = aspect).
 * frustum == 1: called at entry to f_7100db61e8 (s0 = fovy, *(f32*)(x0 + 96) = aspect). */
void recomps_vert_plus_fov(Ctx *c, int frustum) {
    unsigned H = recomps_uw_height();
    if (!H) return;
    float want = 1280.0f / (float)H;
    float asp = 0.0f;
    if (frustum) {
        if (!c->x[0]) return;
        uint32_t bits = rd32(c->x[0] + 96ULL);
        memcpy(&asp, &bits, 4);
    } else {
        asp = c->v[1].f[0];
    }
    if (fabsf(asp - want) < 0.01f) {
        float fov = c->v[0].f[0];
        if (fov > 0.01f && fov < 3.0f) {
            c->v[0].f[0] = 2.0f * atanf(tanf(fov * 0.5f) * (16.0f / 9.0f) / asp);
        }
    }
}

/* ============================================================================
 * 5. Gameplay controller button rebinding (rebind.h)
 * ============================================================================ */
static void rebind_snapshot(uint8_t out[16]) {
    for (int i = 0; i < 16; i++) out[i] = game_rebind[i];
}

/* True while the player is in active gameplay (combat, exploration, QTEs) rather than
 * Title / Chapter Select / Gates of Hell / Pause / Subscreen / Yes-No dialogs. */
static int rebind_gameplay_focus(void) {
    uint64_t pm = rd64(0x71018668f8ULL);
    if (!pm || rd64(pm + 48ULL) == 0) return 0;            /* no active player object */
    uint64_t st = rd64(0x71018668e0ULL);
    if (!st) return 0;
    if (rd8(st + 2ULL) & 0x40u) return 0;                  /* paused / frozen */
    if (rd32(st + 8ULL) & 0x20000000u) return 0;           /* menu / subscreen / shop / UI open */
    uint64_t dlg = rd64(0x710186d260ULL);
    if (dlg && rd32(dlg) != 0) return 0;                   /* system / yes-no dialog open */
    return 1;
}

/* [moonriver] Mouse 360-degree spin activation (issue #58, after Witch Time #194). nnhid.c sets game_mouse_spin while
 * a circular mouse sweep is active; here, before the player update (f_7100026048 -> f_71000579d0) runs for the frame,
 * we keep player 1's eight octant timers (player + 0x4e40..0x4e5c) at >= 5 so f_71000579d0 sets player + 0x4e60
 * (Bullet Climax and weapon 360+P/K spin moves) without touching the left stick or WASD movement, and without
 * requiring a re-lift of main. Clamping to 5 survives even 15 fps (recomps_fps_ci max step 4) and leaves any longer
 * WASD timer (22 frames) untouched. */
static void mouse_spin_tick(void) {
    if (!game_mouse_spin || !rebind_gameplay_focus()) return;
    uint64_t pm = rd64(0x71018668f8ULL);
    uint64_t pl = pm ? rd64(pm + 48ULL) : 0;
    if (!pl) return;
    for (uint64_t i = 0; i < 8; i++) {
        uint64_t a = pl + 0x4e40ULL + i * 4ULL;
        if ((int32_t)rd32(a) < 5) wr32(a, 5u);
    }
}

/* [moonriver] The mouse turns the gameplay camera itself (after Witch Time #405): as a right stick it had the camera's dead zone
 * and its top speed. nnhid.c adds the mouse's movement to game_mouse_cam as an angle (microradians: right, up) while
 * game_mouse_cam_live says the camera took it in the frame before; elsewhere the mouse stays a stick. f_710093c13c turns the
 * gameplay camera by a stick, called from 113 places of the camera code (x19 the camera, x20 its copy of the stick: camera
 * + 2232 the right one, + 2224 the left; floats of +-1000, dead zone 200, full at 1000; yaw camera + 1652, pitch + 1648,
 * radians), and it calls here twice (post_lift.rs MOUSE_CAM_SITES): site 1 (0x710093c25c), the frame's pitch (s5) and yaw (s1)
 * from the stick (full stick at 60 fps: 0.0545 a frame): the mouse's angle is added before the camera's own rules (axes off,
 * the signs at camera + 1092 and + 1096, the pitch limit at + 2132), none while R3 (camera reset) is held, as for the stick;
 * site 0 (0x710093c308), the "stick in use" test (s2 the stick's x, s1 200): a moving mouse puts a resting stick just past the
 * dead zone, so the camera knows it is being steered. */
static int g_mouse_cam_ran, g_mouse_cam_moved;
void recomps_mouse_cam(Ctx *c, int site) {
    if (c->x[20] != c->x[19] + 2232ULL) return;            /* a camera on the left stick */
    if (site == 0) {
        uint32_t yb = rd32(c->x[20] + 4ULL);
        float y;
        memcpy(&y, &yb, 4);
        if (g_mouse_cam_moved && fabsf(c->v[2].f[0]) <= 200.0f && fabsf(y) <= 200.0f) c->v[2].f[0] = 200.0001f;
        g_mouse_cam_moved = 0;
        return;
    }
    g_mouse_cam_ran = 1;
    int ax = __atomic_exchange_n(&game_mouse_cam[0], 0, __ATOMIC_RELAXED), ay = __atomic_exchange_n(&game_mouse_cam[1], 0, __ATOMIC_RELAXED);
    g_mouse_cam_moved = ax | ay;
    uint64_t pad = rd64(0x7101866998ULL);
    if (pad && (rd32(pad) & 0x8000u)) return;               /* R3 held */
    c->v[1].f[0] += (float)ax * 1e-6f;                      /* yaw: the stick's right is positive here */
    c->v[5].f[0] -= (float)ay * 1e-6f;                      /* pitch: the stick's up is negative here */
}
static void mouse_cam_tick(void) {                          /* once a frame: an angle no camera took is dropped, not kept for later */
    if (!(game_mouse_cam_live = g_mouse_cam_ran)) game_mouse_cam[0] = game_mouse_cam[1] = 0;
    g_mouse_cam_ran = 0;
}

/* [moonriver] Mash assist (issue #140, mash_assist.h; [general] mash_assist of controllers.ini, off by default).
 * f_7100d353e0 is the per-frame update of the mash prompt's HUD (the button and its MEGATON count in a Torture Attack; it
 * loads hud1_qte_01 / hud1_qte_02): + 8 in use, + 336 its state (0 loading, 1 and 2 taking presses, 3 leaving), + 404 set
 * once it is done, + 428 the presses counted. It calls here while the prompt is up (post_lift.rs MASH_SITES); the frame's
 * pad words are then rewritten for a held face button, so the rest of the game's input is never touched. */
static int g_mash_live;                                     /* pad frames the prompt still counts as up */
static int mash_log(void) { static int on = -1; if (on < 0) on = getenv("AG_MASH_LOG") != NULL; return on; }     /* test aid */
void recomps_mash_hud(uint64_t hud) {
    uint32_t st = rd32(hud + 336ULL);
    if ((st == 1u || st == 2u) && !rd32(hud + 404ULL)) g_mash_live = 2;
    if (mash_log()) { static uint32_t n; if (rd32(hud + 428ULL) != n) printf("mash assist: %u presses counted\n", n = rd32(hud + 428ULL)); }
}
static void mash_tick(uint64_t pad) {
    static MashAssist s;
    static int was;
    int live = g_mash_live > 0;
    if (live) g_mash_live--;
    if (live != was && mash_log()) printf("mash assist: prompt %s (option %s)\n", live ? "up" : "gone", game_mash_assist ? "on" : "off");
    was = live;
    uint32_t w[4] = {rd32(pad), rd32(pad + 4ULL), rd32(pad + 8ULL), rd32(pad + 12ULL)};
    mash_assist_step(&s, live && game_mash_assist && rebind_gameplay_focus(), uncap_now_ns(), w);
    for (uint64_t i = 0; i < 4; i++) if (rd32(pad + i * 4ULL) != w[i]) wr32(pad + i * 4ULL, w[i]);
}

/* [moonriver] D-pad weapon sets (issue #162, dpad_weapons.h; [general] dpad_weapon_sets of controllers.ini, off by
 * default). The game has two sets (0 A, 1 B), so a stored pair replaces the one not in use and the game's own swap brings it out.
 *   save + 0xa3a0 + set * 8 + slot * 4: the weapon ids (slot 0 hands, 1 feet); + 0xa3d0 / + 0xa3d4 the set in use / asked for,
 *   as player + 10592 / + 10596 (2 in cutscenes); + 0xa46c the weapons owned, one bit an id, the highest bit first.
 *   [0x710186d0c8] the weapon files' loader (f_7100b15f0c, every frame): 1 = request the files of the four ids, 3 = all there
 *   (f_7100b17688 polls); [0x710186d078], [0x710186d080] the files it holds: + 8 the ids, + 16 room, + 20 how many.
 *   f_71000179a4 / f_7100010338 take the weapon models away / make them from the ids, f_7100af4738 renews the weapon tables.
 * The weapons book (f_7100b49d58) takes the old weapons away before it loads. Here the new files come first (files are
 * counted, so both can be held), and the models change within one frame: she is never without weapons. */
__declspec(dllexport) volatile int game_dpad_weapons, game_dpad_pair[4] = {-1, -1, -1, -1}, game_dpad_event;
static uint64_t dpad_call(Ctx *c, uint64_t f, uint64_t a0, uint64_t a1, uint64_t a2) {
    Ctx save = *c;
    c->x[0] = a0; c->x[1] = a1; c->x[2] = a2; c->x[30] = 0;
    call_indirect(c, f);
    uint64_t r = c->x[0];
    *c = save;
    return r;
}
/* story play with Bayonetta or Jeanne: as f_7100b493b0, which opens the weapons book (never in Tag Climax) */
static int dpad_mode_ok(Ctx *c, uint64_t save) {
    uint64_t m = rd64(0x7101866920ULL), q = rd64(0x7101866960ULL);
    if (!m || !q || (rd32(m + 16ULL) | 2u) == 2u || rd32(q) || (rd32(q + 12ULL) & 0x80000000u)) return 0;
    if ((rd32(rd64(0x71018668e0ULL) + 4ULL) & 0xa00000u) == 0x200000u) return 0;
    return ((uint32_t)dpad_call(c, 0x7100d933acULL, save, 0, 0) & ~1u) != 2u;
}
/* may her weapons change this frame: the game's own test for the weapons book, f_7100098e10 (alive, no scripted move, free to
 * act), or the same without "free to act" in a combo (its attacks, 0x6c..0x6e and 0x8d), which the change then ends */
static int dpad_may_change(Ctx *c, uint64_t pl) {
    uint64_t st = rd64(0x71018668e0ULL);
    if (!rebind_gameplay_focus() || rd32(pl + 10592ULL) > 1u || rd32(pl + 10592ULL) != rd32(pl + 10596ULL)) return 0;
    if ((uint32_t)dpad_call(c, 0x7100098e10ULL, pl, 0, 0)) return 1;
    uint32_t act = rd32(pl + 1384ULL);
    return ((act >= 0x6cu && act <= 0x6eu) || act == 0x8du) && (int32_t)rd32(pl + 1524ULL) > 0 && !rd32(pl + 0x4ef4ULL) &&
           !rd32(pl + 1872ULL) && !rd32(pl + 0xee58ULL) && !rd32(pl + 0xeec0ULL) && !(rd32(st) & 0xc5000000u) && !(rd8(st + 18ULL) & 0x20u);
}
static int dpad_owned(uint64_t save, uint32_t id) { return (rd32(save + 0xa46cULL + (id >> 5) * 4ULL) & (0x80000000u >> (id & 31u))) != 0; }
static void dpad_tell(int kind, int dir, uint32_t set, uint32_t pair) { game_dpad_event = kind | dir << 4 | (int)set << 6 | (int)(pair & 0xffffu) << 8; }

static void dpad_tick(Ctx *c, uint64_t pad) {
    static DpadWeapons s;
    static int want = -1, phase;                            /* the direction tapped; 0 idle, 1 loading, 2 the old files still to give back */
    static long long want_ns;
    static uint32_t files[2][64], nfiles[2], frames;
    static uint64_t who;
    static const uint64_t list_at[2] = {0x710186d078ULL, 0x710186d080ULL};
    uint64_t save = rd64(0x71018668d0ULL), pm = rd64(0x71018668f8ULL), pl = pm ? rd64(pm + 48ULL) : 0, ld = rd64(0x710186d0c8ULL);
    long long now = uncap_now_ns();

    if (phase == 1) {
        if (!pl || pl != who) phase = 2, frames = 0;        /* she is gone (another room, the title) */
        else if (rd32(ld) == 2u) dpad_call(c, 0x7100b17688ULL, 0, 0, 0);
        else if (rd32(ld) != 1u && rd32(ld) != 3u) phase = 2, frames = 0;                    /* the weapons book took over: it makes the models itself */
        if (phase == 1 && rd32(ld) == 3u && dpad_may_change(c, pl)) {
            dpad_call(c, 0x71000179a4ULL, pl, 0, 0);
            dpad_call(c, 0x7100af4738ULL, rd64(0x7101866950ULL), 0, 0);
            dpad_call(c, 0x7100010338ULL, pl, 0, 0);
            phase = 2; frames = 0;
        }
    } else if (phase == 2 && ++frames >= 8u) {              /* the frames in flight may still draw the old models */
        for (int k = 0; k < 2; k++)
            for (uint32_t i = 0; i < nfiles[k]; i++) dpad_call(c, 0x7100956ae8ULL, rd64(0x7101867dd8ULL), files[k][i], 0);
        phase = 0;
    }

    int live = game_dpad_weapons && pl && save && ld && rebind_gameplay_focus() && rd32(pl + 10592ULL) <= 1u && (int32_t)rd32(pl + 1524ULL) > 0 && dpad_mode_ok(c, save);
    int ev = dpad_weapons_step(&s, live, now, rd32(pad));
    if (!live) { want = -1; return; }
    for (uint64_t i = 0; i < 4; i++) { uint32_t w = rd32(pad + i * 4ULL); if (w & DPAD_PAD_BITS) wr32(pad + i * 4ULL, w & ~DPAD_PAD_BITS); }

    uint32_t set = rd32(save + 0xa3d0ULL);
    if (ev >= 4 && set <= 1u) {
        uint32_t hand = rd32(save + 0xa3a0ULL + set * 8ULL), leg = rd32(save + 0xa3a4ULL + set * 8ULL);
        if (dpad_pair_valid((int)hand, (int)leg)) dpad_tell(DPAD_STORED, ev - 4, set, hand | leg << 8);
    } else if (ev >= 0) { want = ev; want_ns = now; }
    if (want < 0) return;
    int pair = game_dpad_pair[want];
    if (pair < 0) { dpad_tell(DPAD_EMPTY, want, 0, 0); want = -1; return; }
    uint32_t hand = (uint32_t)pair & 0xffu, leg = (uint32_t)pair >> 8;
    if (!dpad_owned(save, hand) || !dpad_owned(save, leg)) { dpad_tell(DPAD_NOT_OWNED, want, 0, 0); want = -1; return; }
    if (phase || rd32(ld) != 3u || !dpad_may_change(c, pl)) {
        if (now - want_ns > 1000000000LL) { dpad_tell(DPAD_NOT_NOW, want, 0, 0); want = -1; }
        return;
    }
    uint32_t other = !set;
    uint64_t ids = save + 0xa3a0ULL + other * 8ULL;
    int dir = want;
    want = -1;
    if (rd32(ids) != hand || rd32(ids + 4ULL) != leg) {
        for (int k = 0; k < 2; k++) if (rd32(rd64(list_at[k]) + 20ULL) > 64u) return;         /* (the game makes them with room for 64) */
        for (int k = 0; k < 2; k++) {
            uint64_t l = rd64(list_at[k]);
            nfiles[k] = rd32(l + 20ULL);
            for (uint32_t i = 0; i < nfiles[k]; i++) files[k][i] = rd32(rd64(l + 8ULL) + i * 4ULL);
            wr32(l + 20ULL, 0);
        }
        wr32(ids, hand); wr32(ids + 4ULL, leg);
        wr32(ld, 1);
        who = pl; phase = 1;
    }
    dpad_tell(DPAD_LOADED, dir, other, (uint32_t)pair);
}

/* [moonriver] Jump dodges while locked on (issue #189, lock_dodge.h; [general] lock_on_dodge of controllers.ini, off by
 * default). f_7100025c68 keeps the masks of her control type on the player: + 10484 Lock-On, + 10488 Dodge, + 10492 Jump.
 * A mash prompt can ask for Jump's button, so it's left alone there. */
__declspec(dllexport) volatile int game_lock_dodge;
static void lock_dodge_tick(uint64_t pad) {
    static int on;
    uint64_t pm = rd64(0x71018668f8ULL), pl = pm ? rd64(pm + 48ULL) : 0;
    if (!pl) { on = 0; return; }
    int live = game_lock_dodge && !g_mash_live && rebind_gameplay_focus() && rd32(pl + 10592ULL) <= 1u && (int32_t)rd32(pl + 1524ULL) > 0;
    uint32_t w[4] = {rd32(pad), rd32(pad + 4ULL), rd32(pad + 8ULL), rd32(pad + 12ULL)};
    lock_dodge_step(&on, live, rd32(pl + 10484ULL), rd32(pl + 10492ULL), rd32(pl + 10488ULL), w);
    for (uint64_t i = 0; i < 4; i++) if (rd32(pad + i * 4ULL) != w[i]) wr32(pad + i * 4ULL, w[i]);
}

/* [moonriver] Back then forward on the keyboard (issue #192: Tetsuzanko, Heel Stomp). f_71000579d0 takes a push as new only if
 * the stick was at rest a frame earlier (player + 0x4e7c: it was pushed), and only a new push the other way opens the
 * back-forward window (+ 0x4e6c). Keys can go from S to W within one frame without that rest, so the push is made new here. */
static void stick_flip_tick(uint64_t pad) {
    uint64_t pm = rd64(0x71018668f8ULL), pl = pm ? rd64(pm + 48ULL) : 0;
    if (pl && stick_flipped(rd32(pad + 4ULL), rd32(pad + 8ULL)) && rebind_gameplay_focus()) wr32(pl + 0x4e7cULL, 0);
}

/* Called once per frame right after f_7100969c90 updates the game's pad buffers. */
void recomps_rebind_pad(Ctx *c) {
    mouse_spin_tick();
    mouse_cam_tick();
    game_in_play = rebind_gameplay_focus();
    uint64_t pad = rd64(0x7101866998ULL);
    if (!pad) return;
    mash_tick(pad);
    dpad_tick(c, pad);
    lock_dodge_tick(pad);
    stick_flip_tick(pad);
}

/* Called at the end of f_7100d900c8 and f_7100d900dc: when custom rebinding is active, gameplay
 * queries see Type A's action table (what the bindings page names), while the HUD Umbran Climax
 * badge (L/R/ZL/ZR sprites only) follows whichever shoulder button Umbran Climax is bound to. */
void recomps_rebind_action(Ctx *c, int for_p1) {
    if (!game_rebind_on || !for_p1) return;
    uint64_t save = rd64(0x71018668d0ULL);
    uint32_t act = (uint32_t)c->x[1];
    if (!save || act >= 16u) return;
    uint64_t lr = c->x[30];
    if (act == 14u && (lr == 0x7100c9a5b8ULL || lr == 0x7100c9b5e8ULL ||
                       lr == 0x7100d3737cULL || lr == 0x7100d373d8ULL || lr == 0x7100d3741cULL)) {
        uint8_t phys = game_rebind[RB_L];
        if (phys >= RB_L && phys <= RB_ZR) { c->x[0] = rb_game_bit[phys]; return; }
    }
    c->x[0] = rd32(save + 36ULL + (uint64_t)act * 4ULL);
}

/* prompts.c prompts_menu_swap_tick: the menus' confirm mask is Pro B while swap_confirm is in force */
static int swap_confirm_on(void) { return rd32(0x71018e4810ULL) == 0x20u; }

/* The Sound Jukebox's Play button (issue #156): its picture is a fixed btn_002 (A) of core_sys_btn in the panel's layout.
 * jukebox + 24 the panel; panel + 184 / 192 its parts (0x410 bytes each) and their number; part + 976 the part's sprite,
 * + 72 its atlas hash, + 80 the picture asked for. Repeat is Y and Pause X, so no other part is A or B. */
void recomps_swap_jukebox(uint64_t jukebox) {
    uint64_t panel = rd64(jukebox + 24ULL), parts = panel ? rd64(panel + 184ULL) : 0;
    if (!parts) return;
    uint32_t want = swap_confirm_on() ? 0x0e69c8e4u : 0x1760995eu, n = rd32(panel + 192ULL);     /* btn_001 (B) : btn_002 (A) */
    for (uint32_t i = 0; i < n; i++) {
        uint64_t spr = rd64(parts + i * 0x410ULL + 976ULL);
        if (!spr || rd64(spr) != 0x710181e2d8ULL || rd32(spr + 72ULL) != 0x79c096fau) continue;
        uint32_t pic = rd32(spr + 80ULL);
        if (pic != want && (pic == 0x1760995eu || pic == 0x0e69c8e4u)) wr32(spr + 80ULL, want);
    }
}

/* Called at entry to f_7100bd1b0c (inline button-prompt table lookup):
 *   - Dynamic gameplay IDs 102/113/114/115 (Lock-On, Umbran Climax, Dodge, Weapon Set) always remap;
 *   - Fixed gameplay IDs (2..9, 13..16, 18, 20, 21, 22) remap during gameplay while menu buttons
 *     (and IDs 0 Confirm / 1 Cancel everywhere) stay untouched;
 *   - the Gallery's OK / Return texts name the fixed IDs 3 A / 2 B while its input reads the confirm / cancel masks, so
 *     they follow swap_confirm there (issue #156). Elsewhere 2 and 3 can mean the real button. */
void recomps_rebind_guide_entry(Ctx *c) {
    uint32_t id = (uint32_t)c->x[0];
    if ((id == 2u || id == 3u) && swap_confirm_on()) {
        uint64_t rm = rd64(0x71018669e8ULL);
        if (rm && rd32(rm + 44ULL) == 0xf20u) { c->x[0] = id ^ 1u; return; }     /* room f20: the Gallery */
    }
    if (!game_rebind_on) return;
    if (id == 102u) id = 9u;
    else if (id == 113u) id = 8u;
    else if (id == 114u) id = 7u;
    else if (id == 115u) id = 6u;
    else if (!rebind_gameplay_focus()) return;
    uint8_t r[16];
    rebind_snapshot(r);
    c->x[0] = rb_btn_id(r, id);
}

/* Called right before the 0x7101537d88 binary search in f_7100d69b34 / f_7100d693cc (Combo / Technique list). */
void recomps_rebind_combo_id(Ctx *c) {
    if (!game_rebind_on) return;
    uint8_t r[16];
    rebind_snapshot(r);
    c->x[8] = rb_btn_id(r, (uint32_t)c->x[8]);
}

/* ============================================================================
 * Scarborough Fair (wp0020 / 0x30020) backup-gun override fix (issue #127)
 * ============================================================================
 * Pl0000 spawns a hidden Set 2 backup handgun slot (handles at player+12088/12092)
 * hardcoded to Love Is Blue (wp0000) so the dedicated Shoot button and scripted
 * gun actions work even when melee weapons are equipped. Those actions set
 * player[0x4b64] = 1 (hands) or 2 (hands & feet) unconditionally without checking
 * if Scarborough Fair is already equipped. Suppress the Set 2 override only when
 * the active set's slot actually holds Scarborough Fair (0x30020); every other
 * weapon, character, and costume stays untouched. RECOMPS_SF_GUN_FIX=0 disables. */
static int sf_gun_fix_on(void) {
    static int v = -1;
    if (v < 0) { const char *e = getenv("RECOMPS_SF_GUN_FIX"); v = !e || atoi(e); }
    return v;
}
static int sf_slot_equipped(uint64_t player, uint32_t slot) {
    if (!sf_gun_fix_on() || !player || slot > 1u) return 0;
    uint32_t set = rd32(player + 10592ULL);
    if (set >= 2u) return 0;
    if (rd32(player + 12072ULL + (uint64_t)set * 8ULL + (uint64_t)slot * 4ULL) == 0u) return 0;
    uint64_t ctrl = player + 0x2fa0ULL + (uint64_t)set * 0x940ULL + (uint64_t)slot * 0x4a0ULL;
    return rd32(ctrl + 128ULL) != 0u && rd32(ctrl + 488ULL) == 0x30020u;
}
uint32_t recomps_sf_override(uint64_t player, uint32_t mode) {
    if (mode == 1u) {
        return sf_slot_equipped(player, 0u) ? 0u : 1u;
    }
    if (mode == 2u) {
        int h = sf_slot_equipped(player, 0u);
        int f = sf_slot_equipped(player, 1u);
        if (h && f) return 0u;
        if (!h && f) return 1u;
        return 2u;
    }
    return mode;
}
uint32_t recomps_sf_vis_mode(uint64_t player, uint64_t slot, uint32_t mode) {
    if (slot == 0ULL && (mode == 1u || mode == 2u) && sf_slot_equipped(player, 0u)) return 0u;
    if (slot == 1ULL && mode == 2u && sf_slot_equipped(player, 1u)) return 0u;
    return mode;
}
uint32_t recomps_sf_hand_handle(uint64_t player, uint32_t set2_handle) {
    if (!sf_slot_equipped(player, 0u)) return set2_handle;
    uint32_t set = rd32(player + 10592ULL);
    uint32_t h = rd32(player + 12072ULL + (uint64_t)set * 8ULL);
    return h ? h : set2_handle;
}

/* ============================================================================
 * Model detail / LOD (model_lod = game | highest; MR_MODEL_LOD; PC Settings)
 * ============================================================================
 * f_7100962708 computes each cModel's LOD level into model + 0x2ad (685):
 * -1 (0xff) = culled past LostDistRate, 0 = finest, 1..max_lod = coarser
 * (max_lod at +0x283 = 643, auto-LOD flag bit 31 at +0x284 = 644).
 * Hooked in f_7100953bc4 right after f_7100962708 and parent-LOD inheritance
 * (L_7100953cec), before the hidden test (L_7100953cf0), shadow LOD
 * (f_71009644c8) and mesh submission:
 *   - every coarser level (lod > 0) stays at 0 (finest detail, keeping ShadowLOD);
 *   - multi-level models (max_lod > 0) culled by LostDistRate (lod == -1 with
 *     auto-LOD bit 31 set) stay at 0 so far detailed models stay drawn, while
 *     single-level props keep their distance cut. */
static int model_lod_highest(void) {
    if (!game_model_lod) {
        const char *e = getenv("AG_MODEL_LOD");
        int hi = 0;
        if (e) {
            const char *t = "highest";
            size_t i = 0;
            while (t[i] && (e[i] | 32) == t[i]) i++;
            hi = !t[i] && !e[i];
        }
        game_model_lod = hi ? 2 : 1;
    }
    return game_model_lod == 2;
}
void recomps_model_lod(uint64_t model) {
    if (!model || !model_lod_highest()) return;
    int8_t lod = (int8_t)rd8(model + 685ULL);
    int8_t max_lod = (int8_t)rd8(model + 643ULL);
    uint32_t flags = rd32(model + 644ULL);
    if (lod > 0 || (lod == -1 && max_lod > 0 && (flags & 0x80000000u)))
        wr8(model + 685ULL, 0U);
}

/* White box at a verse end (issue #166). A new UI layout (0x7100b9f7f8) gets its elements (0x410 bytes each) from a
 * game heap that is not cleared, and sets everything but their final matrix and colours: those come with the first
 * update. The kill effect is drawn one frame before that update, so its full-screen quad showed whatever the memory
 * held, often opaque white. Clear the elements: alpha 0 makes the game's own draw skip them until the first update.
 * RECOMPS_LAYOUT_FIX=0 restores the game's own. */
void recomps_layout_clear(uint64_t elems, uint32_t count) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("RECOMPS_LAYOUT_FIX"); on = !e || atoi(e); }
    if (on) memset((void *)elems, 0, (size_t)count * 0x410);
}
