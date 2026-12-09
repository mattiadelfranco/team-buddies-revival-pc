// build_hud.cpp - the BUILD box and the AUTO button, above the battle's MENU button (hud_modern.cpp draws them).
//
// The game's build instructions are L2's: a tap tells the player's team what to build next, along a fixed chain
// (NONE, then items 1, 2, 3, 6, 7, 11, then NONE again: the u8 table next[] at 800B9B60, ENG 80077624), and a hold
// of about 0.8 s turns free build on (the team builds what it needs; ENG 8007772C), which any shorter press turns off.
// Both are the team's: u32 +4 the item, u32 +220 free build (TEAMS 800BAC58, 228 bytes a team).
// The BUILD box shows the item; a click opens the list, and a click on an item there walks the chain to it. AUTO is lit
// while free build is on; a click turns it on or off. Neither writes the game's RAM: they press L2 on this machine's
// own pad (player 1's offline), before netplay_sync, so online every machine sees a player's own input, as from the
// pad. The game takes a tap held 2 vblanks or more, steps about 12 vblanks after the press, misses a press less than
// about 22 vblanks after the one before, and turns free build on after 46 vblanks held (40 on the European disc, at
// 50 Hz): taps here are 4 vblanks, 28 apart, and a hold is 60. After each one the item and free build are read again
// from RAM, so a step the game did not take is simply taken again. The player's own L2 cancels what is queued.
// Shown in a running battle when the player has a team, not while the battle's menu is open.
#include "platform_common.h"
#include "region.h"
#include <algorithm>
#include <atomic>
#include <mutex>

namespace {

const u32 TEAMS = ra(0x800BAC58u), NEXT_ITEM = ra(0x800B9B60u), BATTLE_STATE = ra(0x800BDF8Cu);
const u32 TEAM_ITEM = 4, TEAM_FREE = 220, UNIT_TEAM = 792;
const int ITEMS[BUILD_ROWS] = {0, 1, 2, 3, 6, 7, 11}; // the chain's order from NONE
// the game has no names for them: a best reading of each item's picture and of the crates the stacking pad outlines
// for it, against the recipes (1 crate a weapon, 2 flat grenades, 2 stacked a buddy, 4 a big weapon or buddy, 8 a vehicle)
const char* const LABELS[BUILD_ROWS] = {"NONE", "WEAPON", "GRENADES", "BUDDY", "BIG WEAPON", "BIG BUDDY", "VEHICLE"};
const int TAP = 4, HOLD = 60, GAP = 28, AFTER_HOLD = 30, MAX_PRESSES = 12;

inline bool in_ram(u32 a) { return a >= 0x80000000u && a < 0x80000000u + RAM_BYTES; }
u32 links() { return g_six ? 0x8000B000u : ra(0x800BB37Cu); } // per view 12 bytes: view, camera, player

// this machine's player's team (online: its view; offline: player 1's, view 0), 0 if none
u32 my_team() {
    const u32 view = netplay_active() ? (u32)std::max(0, online_player_view(netplay_local_slot())) : 0;
    const u32 p = mem_read32(links() + 12 * view + 8), u = in_ram(p) ? mem_read32(p) : 0;
    const u32 t = in_ram(u) ? mem_read32(u + UNIT_TEAM) : 0;
    return in_ram(t) && t >= TEAMS && (t - TEAMS) % 228 == 0 ? t : 0;
}

// taps from item `from` to item `to` along the game's chain (next[]), -1 when it never gets there (the log's)
int taps_to(int from, int to) {
    for (int n = 0, i = from; n <= BUILD_ROWS + 1; n++, i = (s8)mem_read8(NEXT_ITEM + (u32)i))
        if (i == to) return n;
        else if (i < 0 || i > 31) return -1;
    return -1;
}

int row_of(int item) {
    for (int i = 0; i < BUILD_ROWS; i++) if (ITEMS[i] == item) return i;
    return -1;
}

// the game thread's state
int s_target = -1;    // the item wanted, -1: none
int s_auto = -1;      // free build wanted: 1 on, 0 off, -1 nothing
int s_down = 0;       // vblanks L2 stays pressed by us
int s_wait = 0;       // vblanks before the next press
int s_presses = 0;    // presses for what is wanted now (a limit, should the game not follow)
bool s_list, s_mouse_prev;

// shared with the presenter
std::mutex s_mx;
BuildBoxView s_view;
bool s_shown;
BuildBoxRects s_rects; // as last drawn

void cancel() { s_target = s_auto = -1; s_down = 0; s_presses = 0; }

void press(int vblanks) {
    s_down = vblanks;
    s_wait = std::max(GAP, vblanks + (vblanks >= HOLD ? AFTER_HOLD : 0));
    s_presses++;
}

void publish(bool shown, const BuildBoxView& v) {
    std::lock_guard<std::mutex> g(s_mx);
    s_shown = shown;
    s_view = v;
}

} // namespace

const char* build_item_label(int row) { return row >= 0 && row < BUILD_ROWS ? LABELS[row] : "?"; }

void build_hud_input() {
    const bool battle = mem_read32(BATTLE_STATE) == 1 && rec_loaded_overlays().find("GAME") != std::string::npos &&
                        !netplay_warping();
    const u32 team = battle && !online_pause_open() ? my_team() : 0;
    int mx = -1, my = -1;
    bool down = false;
    const bool mouse = hud_mouse(mx, my, down) && down;
    const bool click = mouse && !s_mouse_prev;
    s_mouse_prev = mouse;
    if (!team) {
        if (s_target >= 0 || s_auto >= 0 || s_down) plog("build hud: cancelled (no battle or the menu is open)\n");
        cancel();
        s_list = false;
        publish(false, {});
        return;
    }
    PadState& pad = g_pads[0];
    if (pad.buttons & PAD_L2) { // the player's own L2: it goes on as theirs, what was queued is dropped
        if (s_target >= 0 || s_auto >= 0 || s_down) plog("build hud: the player's L2, queue dropped\n");
        cancel();
        s_wait = GAP;
    }
    const int item = (int)mem_read32(team + TEAM_ITEM);
    const bool free = mem_read32(team + TEAM_FREE) != 0;
    BuildBoxRects r;
    {
        std::lock_guard<std::mutex> g(s_mx);
        r = s_rects;
    }
    int hot = -1;
    for (int i = 0; i < r.n; i++)
        if (mx >= r.x[i] && my >= r.y[i] && mx < r.x[i] + r.w[i] && my < r.y[i] + r.h[i]) hot = i;
    if (click) {
        if (hot == 0) s_list = !s_list;
        else if (hot == 1) {
            s_list = false;
            cancel();
            s_auto = free ? 0 : 1;
            plog("build hud: free build %s\n", s_auto ? "on" : "off");
        } else if (hot >= 2) {
            s_list = false;
            cancel();
            const int to = ITEMS[hot - 2], n = taps_to(item, to);
            s_target = to; // walked tap by tap in any case (MAX_PRESSES): n is for the log
            plog("build hud: build %s (item %d, now %d%s): %d taps\n", LABELS[hot - 2], to, item, free ? ", free build" : "", n);
        } else s_list = false;
    }
    // what is queued, one press at a time, each from the state the game is in now
    if (s_wait > 0) s_wait--;
    if (s_down == 0 && s_wait == 0) {
        if (s_presses >= MAX_PRESSES) {
            plog("build hud: the game did not follow, given up\n");
            cancel();
        } else if (s_auto >= 0) {
            if (free == (s_auto == 1)) cancel();
            else press(s_auto ? HOLD : TAP);
        } else if (s_target >= 0) {
            if (item == s_target && !free) cancel();
            else press(TAP);
        }
    }
    if (s_down > 0) {
        pad.buttons |= PAD_L2;
        s_down--;
    }
    BuildBoxView v;
    v.row = row_of(item);
    v.auto_on = free;
    v.list = s_list;
    v.hot = hot < (s_list ? r.n : 2) ? hot : -1;
    publish(true, v);
}

const FpsOverlay* build_hud_overlay(int window_w, int window_h) {
    if (window_w <= 0 || window_h <= 0) return nullptr;
    bool shown;
    BuildBoxView v;
    {
        std::lock_guard<std::mutex> g(s_mx);
        shown = s_shown;
        v = s_view;
    }
    BuildBoxRects r;
    const FpsOverlay* o = shown ? hud_modern_build_box(window_w, window_h, v, r) : nullptr;
    std::lock_guard<std::mutex> g(s_mx);
    s_rects = o ? r : BuildBoxRects{};
    return o;
}
