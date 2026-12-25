#include "ui_overlay.h"
#include "ui_main_menu.h"
#include "ui_quick_bar.h"
#include "ui_assets.h"
#include "ffxi_map.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace ui_overlay {

namespace {

// XInput button bits matching controller_hook.h
constexpr WORD kBtnDpadUp        = 0x0001;
constexpr WORD kBtnDpadDown      = 0x0002;
constexpr WORD kBtnDpadLeft      = 0x0004;
constexpr WORD kBtnDpadRight     = 0x0008;
constexpr WORD kBtnStart         = 0x0010;
constexpr WORD kBtnLeftShoulder  = 0x0100;
constexpr WORD kBtnRightShoulder = 0x0200;
constexpr WORD kBtnA             = 0x1000;
constexpr WORD kBtnB             = 0x2000;
constexpr WORD kBtnX             = 0x4000;
constexpr WORD kBtnY             = 0x8000;

const QuetzHostAPI* g_host = nullptr;

std::atomic<bool> g_visible{ false };                // Diagnostics window (F9)
std::atomic<bool> g_bar_pinned{ false };             // Pin top macro bar (F8)
std::atomic<bool> g_pinned_bar_direct_dpad{ true };  // Pinned bar accepts D-Pad directly
std::atomic<bool> g_quetz_mode{ true };              // Hide native UI + intercept controller (F10)
std::atomic<bool> g_in_event{ false };               // Auto-paused during player.status == 4
std::atomic<bool> g_target_list_visible{ true };     // Nearby Targets panel (F7)
std::atomic<bool> g_party_list_visible{ true };      // Persistent Party List HUD (F6)
std::atomic<bool> g_show_target_hud{ true };         // Reticle + Target Plate
std::atomic<bool> g_show_buffs{ true };              // Top-left Buffs & Timers
std::atomic<bool> g_show_recasts{ true };            // Left-side Recast Bars
std::atomic<bool> g_show_castbar{ true };            // Top-left Casting Bar
std::atomic<bool> g_show_battle_log{ true };         // Bottom-center Special-Ability Battle Log
std::atomic<bool> g_action_menu_open{ false };       // Context-sensitive Target Action Menu
std::atomic<uint32_t> g_has_target_flag{ 0 };

struct BattleLogItem {
    BattleEvent ev;
    double started_at = 0.0;
    double resolved_at = 0.0;
};

std::mutex g_data_mutex;
PlayerState g_player;
std::array<MacroSet, kNumSets> g_book{};
MacroBooksMeta g_books_meta{};
uint32_t g_book_version = 0;
std::vector<ActionEntry> g_action_catalog;
LearnedActions g_learned;
std::vector<EntityInfo> g_entities;
std::vector<PartyMember> g_party;
std::vector<BuffEntry> g_buffs;
double g_buffs_sync_time = 0.0;
std::vector<RecastEntry> g_recasts;
double g_recasts_sync_time = 0.0;
CastState g_cast;
double g_cast_start_time = 0.0;
double g_cast_end_time = 0.0;
std::vector<BattleLogItem> g_battle_log;
float g_battle_log_hold_sec = 5.0f;
float g_action_menu_top_y = 0.0f;
bool g_castbar_visible_this_frame = false;
uint32_t g_server_target_id = 0;
uint32_t g_prev_server_target_id = 0;
uint32_t g_selected_target_id = 0;
uint32_t g_hovered_entity_id = 0;
uint32_t g_frame_hover_id = 0;
float g_player_x = 0.0f;
float g_player_y = 0.0f;
float g_player_z = 0.0f;

std::mutex g_cmd_mutex;
std::vector<std::string> g_cmd_queue;

int g_active_set = 0;
int g_active_palette = 0;
int g_selected_slot[2] = { 0, 0 };
int g_target_filter = static_cast<int>(TargetFilter::All);

bool g_invert_y = false;
float g_height_offset = 1.0f;

bool g_picker_open = false;
int g_picker_kind = 0;
char g_picker_filter[64] = {};

// Target Action Menu state
constexpr int kMenuPageSize = 10;
enum class ActionMenuPage { Root = 0, Magic, JobAbilities, WeaponSkills, Items, Trusts };
ActionMenuPage g_menu_page = ActionMenuPage::Root;
std::vector<PartyFontOption> g_party_fonts;
ImFont* g_macro_font = nullptr;
std::atomic<int> g_party_font_idx{ 0 };
std::atomic<uint32_t> g_marked_target_id{ 0 };
bool g_autorun_active = false;
double g_autorun_start_t = 0.0;
bool g_autorun_stick_centered = false;
int g_menu_cursor = 0;
bool g_menu_scroll_to_cursor = false;
int g_menu_open_frame = 0;
char g_menu_search[64] = {};
int g_ctx_magic_type_idx = 0;
int g_ctx_magic_sort_mode = 0; // 0=Type+A-Z, 1=A-Z, 2=MP Cost
bool g_ctx_magic_focus_bar = false;
int g_ctx_magic_bar_cursor = 0;
std::string g_toast_text;
double g_toast_until = 0.0;

// Stable target-cycling order snapshot (prevents camera-pan bounce between mobs)
std::vector<uint32_t> g_cycle_order;
double g_cycle_last_time = 0.0;
int g_cycle_filter = -1;

// D-Pad hold-to-repeat state
struct DpadRepeatState {
    double next_fire[4] = { 0.0, 0.0, 0.0, 0.0 };
    bool was_held[4] = { false, false, false, false };

    void Reset() {
        for (int i = 0; i < 4; ++i) {
            next_fire[i] = 0.0;
            was_held[i] = false;
        }
    }

    WORD Update(bool active, WORD raw_buttons, double now) {
        if (!active) {
            Reset();
            return 0;
        }
        static constexpr WORD kBits[4] = { kBtnDpadUp, kBtnDpadDown, kBtnDpadLeft, kBtnDpadRight };
        static constexpr double kRepeatInterval[4] = { 0.065, 0.065, 0.15, 0.15 };
        static constexpr double kInitialDelay = 0.30;

        WORD fired = 0;
        for (int i = 0; i < 4; ++i) {
            const bool held = (raw_buttons & kBits[i]) != 0;
            if (!held) {
                was_held[i] = false;
                next_fire[i] = 0.0;
            } else if (!was_held[i]) {
                was_held[i] = true;
                next_fire[i] = now + kInitialDelay;
            } else if (now >= next_fire[i]) {
                fired |= kBits[i];
                next_fire[i] = now + kRepeatInterval[i];
            }
        }
        return fired;
    }
};
DpadRepeatState g_dpad_repeat;

// Per-frame cached input
QuetzFrameInputSnapshot g_pad{};
bool g_ctrl_held = false;
bool g_alt_held = false;
bool g_bar_open_this_frame = false;
bool g_bar_dpad_active = false;
float g_bar_left_x = 0.0f;
float g_bar_bottom_y = 0.0f;
float g_target_plate_right_x = 0.0f;
float g_target_plate_bottom_y = 0.0f;
float g_last_disp_w = 1280.0f;
float g_last_disp_h = 720.0f;
bool g_prev_event_pause = false;
ImVec2 g_last_mouse_pos{ -1.0f, -1.0f };
double g_last_mouse_move_time = -100.0;

// Persistent Minimap state (FFXIDB-style radar)
std::atomic<bool> g_minimap_visible{ false };
float g_minimap_zoom = 2.5f;
float g_minimap_size = 216.0f;
float g_minimap_opacity = 0.90f;
int g_minimap_dock = 2; // 0 = Left of Party, 1 = Above Party, 2 = Top-Right (FFXIDB), 3 = Free Drag
float g_minimap_pos_x = -1.0f;
float g_minimap_pos_y = -1.0f;
bool g_minimap_circular = true;
bool g_minimap_rotate = false;
bool g_minimap_show_pc = true;
bool g_minimap_show_npc = true;
bool g_minimap_show_mob = true;
MapState g_map_state;

void HostLog(const char* msg) {
    if (g_host && g_host->log_write && msg) g_host->log_write(msg);
}

void AddTextOutlined(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* text,
                     ImU32 outline = IM_COL32(0, 0, 0, 235)) {
    if (!dl || !text || !*text) return;
    dl->AddText(ImVec2(pos.x - 1.0f, pos.y), outline, text);
    dl->AddText(ImVec2(pos.x + 1.0f, pos.y), outline, text);
    dl->AddText(ImVec2(pos.x, pos.y - 1.0f), outline, text);
    dl->AddText(ImVec2(pos.x, pos.y + 1.0f), outline, text);
    dl->AddText(ImVec2(pos.x + 1.0f, pos.y + 1.0f), outline, text);
    dl->AddText(pos, col, text);
}

void AddTextStrongOutlined(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* text,
                           ImU32 outline = IM_COL32(8, 10, 16, 235),
                           ImU32 shadow = IM_COL32(0, 0, 0, 210)) {
    if (!dl || !text || !*text) return;
    static const ImVec2 kOffsets[8] = {
        { -1.5f,  0.0f }, {  1.5f,  0.0f }, {  0.0f, -1.5f }, {  0.0f,  1.5f },
        { -1.0f, -1.0f }, {  1.0f, -1.0f }, { -1.0f,  1.0f }, {  1.0f,  1.0f },
    };
    dl->AddText(ImVec2(pos.x + 2.0f, pos.y + 2.0f), shadow, text);
    for (const auto& off : kOffsets) {
        dl->AddText(ImVec2(pos.x + off.x, pos.y + off.y), outline, text);
    }
    dl->AddText(pos, col, text);
}

void FormatShortTimer(float sec, char* buf, size_t cap) {
    if (!buf || cap == 0) return;
    if (sec < 0.0f) { buf[0] = '\0'; return; }
    if (sec < 10.0f) {
        std::snprintf(buf, cap, "%.1fs", sec);
    } else if (sec < 60.0f) {
        std::snprintf(buf, cap, "%ds", static_cast<int>(std::ceil(sec)));
    } else if (sec < 3600.0f) {
        const int s = static_cast<int>(std::ceil(sec));
        std::snprintf(buf, cap, "%d:%02d", s / 60, s % 60);
    } else {
        const int s = static_cast<int>(sec);
        const int h = s / 3600;
        const int m = (s % 3600) / 60;
        std::snprintf(buf, cap, "%dh%02dm", h, m);
    }
}

void ShowToast(const std::string& msg, double seconds = 2.6) {
    g_toast_text = msg;
    g_toast_until = (ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0) + seconds;
}

std::string ToLower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

const char* SlotKeyLabel(int idx) {
    static const char* kKeys[10] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0" };
    return (idx >= 0 && idx < 10) ? kKeys[idx] : "?";
}

const char* PaletteName(int pal) { return (pal == 1) ? "alt" : "ctrl"; }

const char* FilterName(TargetFilter f) {
    switch (f) {
        case TargetFilter::All:     return "All";
        case TargetFilter::Enemies: return "Enemies";
        case TargetFilter::Npcs:    return "NPCs";
        case TargetFilter::Party:   return "Party";
        default:                    return "All";
    }
}

const char* KindTag(EntityKind k) {
    switch (k) {
        case EntityKind::Enemy:  return "ENEMY";
        case EntityKind::Npc:    return "NPC";
        case EntityKind::Party:  return "PARTY";
        case EntityKind::Self:   return "SELF";
        case EntityKind::Player: return "PLAYER";
        default:                 return "ENTITY";
    }
}

ImU32 KindColorU32(EntityKind k, int alpha = 255) {
    switch (k) {
        case EntityKind::Enemy:  return IM_COL32(255, 78, 72, alpha);
        case EntityKind::Npc:    return IM_COL32(56, 224, 255, alpha);
        case EntityKind::Party:  return IM_COL32(76, 255, 136, alpha);
        case EntityKind::Self:   return IM_COL32(76, 255, 136, alpha);
        case EntityKind::Player: return IM_COL32(102, 178, 255, alpha);
        default:                 return IM_COL32(220, 220, 220, alpha);
    }
}

ImVec4 KindColorVec(EntityKind k) {
    switch (k) {
        case EntityKind::Enemy:  return ImVec4(1.00f, 0.31f, 0.28f, 1.0f);
        case EntityKind::Npc:    return ImVec4(0.22f, 0.88f, 1.00f, 1.0f);
        case EntityKind::Party:  return ImVec4(0.30f, 1.00f, 0.53f, 1.0f);
        case EntityKind::Self:   return ImVec4(0.30f, 1.00f, 0.53f, 1.0f);
        case EntityKind::Player: return ImVec4(0.40f, 0.70f, 1.00f, 1.0f);
        default:                 return ImVec4(0.86f, 0.86f, 0.86f, 1.0f);
    }
}

int WrapIndex(int val, int count) {
    if (count <= 0) return 0;
    val %= count;
    if (val < 0) val += count;
    return val;
}

bool IsGameWindowForeground() {
    if (!g_host || !g_host->input_get_hwnd) return false;
    HWND hwnd = g_host->input_get_hwnd();
    return hwnd && GetForegroundWindow() == hwnd;
}

void MulRowVecMat(const float v[4], const D3DMATRIX& m, float out[4]) {
    for (int c = 0; c < 4; ++c) {
        out[c] = v[0] * m.m[0][c] +
                 v[1] * m.m[1][c] +
                 v[2] * m.m[2][c] +
                 v[3] * m.m[3][c];
    }
}

bool WorldToScreen(float wx, float wy, float wz,
                   const QuetzCameraSnapshot& cam,
                   float disp_w, float disp_h,
                   float& out_sx, float& out_sy, bool& out_behind) {
    out_sx = disp_w * 0.5f;
    out_sy = disp_h * 0.5f;
    out_behind = true;
    if (!cam.valid || disp_w <= 1.0f || disp_h <= 1.0f) return false;

    const float up_sign = (cam.view._22 * cam.proj._22 >= 0.0f) ? 1.0f : -1.0f;
    const float base_y = g_invert_y ? -wz : wz;
    const float vx = wx;
    const float vy = base_y + up_sign * g_height_offset;
    const float vz = wy;

    const float world_v[4] = { vx, vy, vz, 1.0f };
    float view_v[4]{};
    float clip_v[4]{};
    MulRowVecMat(world_v, cam.view, view_v);
    MulRowVecMat(view_v, cam.proj, clip_v);

    const float cw = clip_v[3];
    if (cw <= 0.001f) {
        out_behind = true;
        float rx = -clip_v[0];
        float ry = -clip_v[1];
        float inv = 1.0f / std::max(0.001f, std::fabs(cw));
        out_sx = (rx * inv * 0.5f + 0.5f) * disp_w;
        out_sy = (0.5f - ry * inv * 0.5f) * disp_h;
        return true;
    }

    out_sx = ((clip_v[0] / cw) * 0.5f + 0.5f) * disp_w;
    out_sy = (0.5f - (clip_v[1] / cw) * 0.5f) * disp_h;
    out_behind = false;
    return true;
}

uint32_t EffectiveTargetIdLocked() {
    return g_selected_target_id;
}

bool GetLockedTarget(EntityInfo& out) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    const uint32_t tid = EffectiveTargetIdLocked();
    if (tid == 0) return false;
    for (const auto& e : g_entities) {
        if (e.id == tid) {
            out = e;
            return true;
        }
    }
    return false;
}

bool MatchesFilter(const EntityInfo& e, TargetFilter filter) {
    if (e.kind == EntityKind::Enemy && e.hpp <= 0) return false;
    switch (filter) {
        case TargetFilter::All:     return e.kind != EntityKind::Self;
        case TargetFilter::Enemies: return e.kind == EntityKind::Enemy;
        case TargetFilter::Npcs:    return e.kind == EntityKind::Npc;
        case TargetFilter::Party:   return e.in_party || e.kind == EntityKind::Party || e.kind == EntityKind::Self;
        default:                    return e.kind != EntityKind::Self;
    }
}

void QueueLockTarget(uint32_t id) {
    bool was_locked = false;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        g_selected_target_id = id;
        was_locked = g_player.target_locked;
    }
    g_has_target_flag.store(id != 0 ? 1 : 0, std::memory_order_relaxed);
    // Soft-target ONLY: never inject incoming 0x058 (Lock Target) on browse/cycle/click.
    if (id == 0) {
        g_action_menu_open.store(false, std::memory_order_relaxed);
        if (was_locked) {
            PushCommand("quetz unlock");
        }
    }
}

void QueueAssignToActiveSlot(const std::string& kind, const std::string& name, const std::string& target) {
    int set_1 = g_active_set + 1;
    int pal = g_active_palette;
    int slot_1 = g_selected_slot[pal] + 1;
    std::string macro_kind = (kind == "trust") ? "spell" : kind;
    char buf[512];
    std::snprintf(buf, sizeof(buf), "quetz assign %d %s %d %s \"%s\" %s",
                  set_1, PaletteName(pal), slot_1,
                  macro_kind.c_str(), name.c_str(), target.c_str());
    PushCommand(buf);

    char toast[256];
    std::snprintf(toast, sizeof(toast), "Saved %s (%s) -> Set %d %s %s",
                  name.c_str(), target.c_str(), set_1, pal == 0 ? "CTRL" : "ALT", SlotKeyLabel(slot_1 - 1));
    ShowToast(toast);
}

// Compute context-appropriate execution command for an action chosen from the Target Action Menu.
std::string BuildImmediateCommand(const ActionEntry& a, const EntityInfo& tgt) {
    // Respect self-only actions & Trusts (<me>); otherwise target the exact selected mob.id for GearSwap.
    const std::string exec_tgt = (a.kind == "trust" || a.target == "<me>" || tgt.kind == EntityKind::Self)
                                     ? std::string("<me>")
                                     : std::to_string(tgt.id);
    if (!a.command.empty()) {
        // Preserve actual FFXI slash prefix (/song, /ninjutsu, /pet, /magic, /jobability, /weaponskill).
        const size_t sp = a.command.rfind(" <");
        if (sp != std::string::npos && a.command.back() == '>') {
            return a.command.substr(0, sp + 1) + exec_tgt;
        }
        return a.command;
    }
    const char* prefix = "/magic";
    if (a.kind == "ja") prefix = "/jobability";
    else if (a.kind == "ws") prefix = "/weaponskill";
    else if (a.kind == "item") prefix = "/item";

    char buf[256];
    std::snprintf(buf, sizeof(buf), "input %s \"%s\" %s", prefix, a.name.c_str(), exec_tgt.c_str());
    return buf;
}

struct RootMenuItem {
    std::string label;
    std::string command;     // direct command (if !is_submenu)
    ActionMenuPage submenu = ActionMenuPage::Root;
    bool is_submenu = false;
};

std::vector<RootMenuItem> BuildRootMenuItems(const EntityInfo& tgt) {
    std::vector<RootMenuItem> items;
    int player_status = 0;
    uint32_t player_target_index = 0;
    bool player_locked = false;
    size_t n_sp = 0, n_ja = 0, n_ws = 0, n_it = 0, n_tr = 0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        player_status = g_player.status;
        player_target_index = g_player.target_index;
        player_locked = g_player.target_locked;
        n_sp = g_learned.spells.size();
        n_ja = g_learned.job_abilities.size();
        n_ws = g_learned.weapon_skills.size();
        n_it = g_learned.items.size();
        n_tr = g_learned.trusts.size();
    }

    auto add_sub = [&](const char* name, size_t cnt, ActionMenuPage page) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s  (%zu)  >", name, cnt);
        items.push_back({ buf, "", page, true });
    };

    const std::string id_str = std::to_string(tgt.id);

    if (tgt.kind == EntityKind::Enemy) {
        if (player_status == 1) {
            if (tgt.index != player_target_index) {
                items.push_back({ "Switch Target", "quetz engage " + id_str, ActionMenuPage::Root, false });
            }
            items.push_back({ "Disengage", "input /attackoff", ActionMenuPage::Root, false });
        } else {
            items.push_back({ "Attack", "quetz engage " + id_str, ActionMenuPage::Root, false });
        }
        add_sub("Magic", n_sp, ActionMenuPage::Magic);
        add_sub("Job Abilities", n_ja, ActionMenuPage::JobAbilities);
        add_sub("Weapon Skills", n_ws, ActionMenuPage::WeaponSkills);
        add_sub("Items", n_it, ActionMenuPage::Items);
        items.push_back({ "Ranged Attack", "input /ra " + id_str, ActionMenuPage::Root, false });
        items.push_back({ "Check", "quetz check " + id_str, ActionMenuPage::Root, false });
        add_sub("Trust Magic", n_tr, ActionMenuPage::Trusts);
    } else if (tgt.kind == EntityKind::Npc) {
        items.push_back({ "Interact / Talk", "quetz interact " + id_str, ActionMenuPage::Root, false });
        items.push_back({ "Check", "quetz check " + id_str, ActionMenuPage::Root, false });
        add_sub("Magic", n_sp, ActionMenuPage::Magic);
        add_sub("Items", n_it, ActionMenuPage::Items);
        add_sub("Trust Magic", n_tr, ActionMenuPage::Trusts);
    } else {
        // Party / Self / Player
        add_sub("Magic", n_sp, ActionMenuPage::Magic);
        add_sub("Job Abilities", n_ja, ActionMenuPage::JobAbilities);
        add_sub("Items", n_it, ActionMenuPage::Items);
        add_sub("Trust Magic", n_tr, ActionMenuPage::Trusts);
        items.push_back({ "Check", "quetz check " + id_str, ActionMenuPage::Root, false });
        if (tgt.kind != EntityKind::Self) {
            items.push_back({ "Follow", "input /follow " + tgt.name, ActionMenuPage::Root, false });
            items.push_back({ "Assist", "input /assist " + tgt.name, ActionMenuPage::Root, false });
        }
        if (tgt.kind == EntityKind::Player && !tgt.in_party) {
            items.push_back({ "Party Invite", "input /pcmd add " + tgt.name, ActionMenuPage::Root, false });
        }
    }
    if (player_locked) {
        items.push_back({ "Unlock Camera", "quetz unlock", ActionMenuPage::Root, false });
    }
    return items;
}

int CtxMagicTypeRank(const std::string& t) {
    static const char* kOrder[] = {
        "Blue Magic", "Healing", "Enhancing", "Enfeebling", "Elemental",
        "Dark", "Divine", "Ninjutsu", "Song", "Summoning", "Geomancy",
    };
    for (int i = 0; i < static_cast<int>(sizeof(kOrder) / sizeof(kOrder[0])); ++i) {
        if (t == kOrder[i]) return i;
    }
    return 100;
}

std::vector<std::string> GetCtxMagicTypes(const std::vector<ActionEntry>& spells) {
    std::vector<std::string> present;
    for (const auto& s : spells) {
        const std::string ty = s.tooltip.empty() ? std::string("Spell") : s.tooltip;
        if (std::find(present.begin(), present.end(), ty) == present.end()) {
            present.push_back(ty);
        }
    }
    std::sort(present.begin(), present.end(), [](const std::string& a, const std::string& b) {
        const int ra = CtxMagicTypeRank(a);
        const int rb = CtxMagicTypeRank(b);
        if (ra != rb) return ra < rb;
        return a < b;
    });
    std::vector<std::string> out;
    out.reserve(present.size() + 1);
    out.push_back("All");
    for (auto& ty : present) out.push_back(std::move(ty));
    return out;
}

std::vector<ActionEntry> BuildSubmenuEntries(ActionMenuPage page) {
    std::vector<ActionEntry> src;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        switch (page) {
            case ActionMenuPage::Magic:        src = g_learned.spells; break;
            case ActionMenuPage::JobAbilities: src = g_learned.job_abilities; break;
            case ActionMenuPage::WeaponSkills: src = g_learned.weapon_skills; break;
            case ActionMenuPage::Items:        src = g_learned.items; break;
            case ActionMenuPage::Trusts:       src = g_learned.trusts; break;
            default: break;
        }
    }
    if (page == ActionMenuPage::Magic) {
        auto types = GetCtxMagicTypes(src);
        g_ctx_magic_type_idx = std::max(0, std::min(static_cast<int>(types.size()) - 1, g_ctx_magic_type_idx));
        const bool filter_type = (g_ctx_magic_type_idx > 0);
        const std::string want_type = filter_type ? types[g_ctx_magic_type_idx] : std::string();

        std::vector<ActionEntry> out;
        out.reserve(src.size());
        for (const auto& e : src) {
            const std::string ty = e.tooltip.empty() ? std::string("Spell") : e.tooltip;
            if (filter_type && ty != want_type) continue;
            out.push_back(e);
        }
        std::sort(out.begin(), out.end(), [](const ActionEntry& a, const ActionEntry& b) {
            if (g_ctx_magic_sort_mode == 1) {
                return a.name < b.name;
            }
            if (g_ctx_magic_sort_mode == 2) {
                if (a.mp_cost != b.mp_cost) return a.mp_cost < b.mp_cost;
                return a.name < b.name;
            }
            const std::string ta = a.tooltip.empty() ? std::string("Spell") : a.tooltip;
            const std::string tb = b.tooltip.empty() ? std::string("Spell") : b.tooltip;
            const int ra = CtxMagicTypeRank(ta);
            const int rb = CtxMagicTypeRank(tb);
            if (ra != rb) return ra < rb;
            if (ta != tb) return ta < tb;
            return a.name < b.name;
        });
        return out;
    }

    const std::string fl = ToLower(g_menu_search);
    if (fl.empty()) return src;

    std::vector<ActionEntry> out;
    out.reserve(src.size());
    for (const auto& e : src) {
        if (ToLower(e.name).find(fl) != std::string::npos) {
            out.push_back(e);
        }
    }
    return out;
}

void ExecuteRootItem(const RootMenuItem& item) {
    if (item.is_submenu) {
        g_menu_page = item.submenu;
        g_menu_cursor = 0;
        g_menu_scroll_to_cursor = true;
        g_menu_search[0] = '\0';
        if (g_menu_page == ActionMenuPage::Magic) {
            g_ctx_magic_focus_bar = false;
            g_ctx_magic_type_idx = 0;
            g_ctx_magic_bar_cursor = 0;
        }
    } else if (!item.command.empty()) {
        PushCommand(item.command);
        g_action_menu_open.store(false, std::memory_order_relaxed);
    }
}

void HandleActionMenuInput(WORD pressed, WORD hold_dpad, WORD confirm_btn, WORD cancel_btn) {
    EntityInfo tgt{};
    if (!GetLockedTarget(tgt)) {
        g_action_menu_open.store(false, std::memory_order_relaxed);
        return;
    }

    const WORD dpad_up_edge    = (pressed & kBtnDpadUp);
    const WORD dpad_down_edge  = (pressed & kBtnDpadDown);
    const WORD dpad_left_edge  = (pressed & kBtnDpadLeft);
    const WORD dpad_right_edge = (pressed & kBtnDpadRight);
    const WORD dpad_up_hold    = (hold_dpad & kBtnDpadUp);
    const WORD dpad_down_hold  = (hold_dpad & kBtnDpadDown);
    const WORD dpad_left_hold  = (hold_dpad & kBtnDpadLeft);
    const WORD dpad_right_hold = (hold_dpad & kBtnDpadRight);

    if (g_menu_page == ActionMenuPage::Root) {
        auto items = BuildRootMenuItems(tgt);
        const int count = static_cast<int>(items.size());
        if (count > 0) g_menu_cursor = WrapIndex(g_menu_cursor, count);

        if (count > 0) {
            if (dpad_up_edge) {
                g_menu_cursor = WrapIndex(g_menu_cursor - 1, count);
                g_menu_scroll_to_cursor = true;
            } else if (dpad_up_hold) {
                g_menu_cursor = std::max(0, g_menu_cursor - 1);
                g_menu_scroll_to_cursor = true;
            }
            if (dpad_down_edge) {
                g_menu_cursor = WrapIndex(g_menu_cursor + 1, count);
                g_menu_scroll_to_cursor = true;
            } else if (dpad_down_hold) {
                g_menu_cursor = std::min(count - 1, g_menu_cursor + 1);
                g_menu_scroll_to_cursor = true;
            }
        }
        if ((pressed & confirm_btn) && count > 0) {
            ExecuteRootItem(items[g_menu_cursor]);
        }
        if (pressed & cancel_btn) {
            g_action_menu_open.store(false, std::memory_order_relaxed);
        }
    } else {
        if (g_menu_page == ActionMenuPage::Magic) {
            std::vector<ActionEntry> spells_copy;
            {
                std::lock_guard<std::mutex> lock(g_data_mutex);
                spells_copy = g_learned.spells;
            }
            auto types = GetCtxMagicTypes(spells_copy);
            const int num_types = static_cast<int>(types.size());
            if (pressed & kBtnX) {
                g_ctx_magic_focus_bar = !g_ctx_magic_focus_bar;
                if (g_ctx_magic_focus_bar) {
                    g_ctx_magic_bar_cursor = std::max(0, std::min(num_types - 1, g_ctx_magic_type_idx));
                }
                return;
            }
            if ((pressed & kBtnLeftShoulder) || (pressed & kBtnRightShoulder)) {
                const int delta = (pressed & kBtnRightShoulder) ? 1 : -1;
                g_ctx_magic_type_idx = WrapIndex(g_ctx_magic_type_idx + delta, num_types);
                g_ctx_magic_bar_cursor = g_ctx_magic_type_idx;
                g_menu_cursor = 0;
                g_menu_scroll_to_cursor = true;
                return;
            }
            if (g_ctx_magic_focus_bar) {
                if (dpad_left_edge || dpad_left_hold) {
                    g_ctx_magic_bar_cursor = WrapIndex(g_ctx_magic_bar_cursor - 1, num_types + 1);
                    if (g_ctx_magic_bar_cursor < num_types) {
                        g_ctx_magic_type_idx = g_ctx_magic_bar_cursor;
                        g_menu_cursor = 0;
                        g_menu_scroll_to_cursor = true;
                    }
                }
                if (dpad_right_edge || dpad_right_hold) {
                    g_ctx_magic_bar_cursor = WrapIndex(g_ctx_magic_bar_cursor + 1, num_types + 1);
                    if (g_ctx_magic_bar_cursor < num_types) {
                        g_ctx_magic_type_idx = g_ctx_magic_bar_cursor;
                        g_menu_cursor = 0;
                        g_menu_scroll_to_cursor = true;
                    }
                }
                if (dpad_down_edge) {
                    g_ctx_magic_focus_bar = false;
                }
                if (pressed & confirm_btn) {
                    if (g_ctx_magic_bar_cursor == num_types) {
                        g_ctx_magic_sort_mode = (g_ctx_magic_sort_mode + 1) % 3;
                        g_menu_cursor = 0;
                        g_menu_scroll_to_cursor = true;
                    } else {
                        g_ctx_magic_type_idx = g_ctx_magic_bar_cursor;
                        g_ctx_magic_focus_bar = false;
                    }
                }
                if (pressed & cancel_btn) {
                    g_ctx_magic_focus_bar = false;
                }
                return;
            }
        }
        auto entries = BuildSubmenuEntries(g_menu_page);
        const int count = static_cast<int>(entries.size());
        if (count > 0) g_menu_cursor = WrapIndex(g_menu_cursor, count);

        if (count > 0) {
            if (dpad_up_edge) {
                g_menu_cursor = WrapIndex(g_menu_cursor - 1, count);
                g_menu_scroll_to_cursor = true;
            } else if (dpad_up_hold) {
                g_menu_cursor = std::max(0, g_menu_cursor - 1);
                g_menu_scroll_to_cursor = true;
            }
            if (dpad_down_edge) {
                g_menu_cursor = WrapIndex(g_menu_cursor + 1, count);
                g_menu_scroll_to_cursor = true;
            } else if (dpad_down_hold) {
                g_menu_cursor = std::min(count - 1, g_menu_cursor + 1);
                g_menu_scroll_to_cursor = true;
            }
            if (dpad_right_edge || dpad_right_hold) {
                if (dpad_right_edge && g_menu_cursor >= count - 1) {
                    g_menu_cursor = 0;
                } else {
                    g_menu_cursor = std::min(count - 1, g_menu_cursor + kMenuPageSize);
                }
                g_menu_scroll_to_cursor = true;
            }
            if (dpad_left_edge || dpad_left_hold) {
                if (dpad_left_edge && g_menu_cursor <= 0) {
                    g_menu_cursor = count - 1;
                } else {
                    g_menu_cursor = std::max(0, g_menu_cursor - kMenuPageSize);
                }
                g_menu_scroll_to_cursor = true;
            }
        }
        if ((pressed & confirm_btn) && count > 0) {
            PushCommand(BuildImmediateCommand(entries[g_menu_cursor], tgt));
            g_action_menu_open.store(false, std::memory_order_relaxed);
        }
        if ((pressed & kBtnY) && count > 0) {
            const auto& e = entries[g_menu_cursor];
            QueueAssignToActiveSlot(e.kind, e.name, e.target);
        }
        if (pressed & cancel_btn) {
            g_menu_page = ActionMenuPage::Root;
            g_menu_cursor = 0;
            g_menu_scroll_to_cursor = true;
            g_menu_search[0] = '\0';
        }
    }
}

inline void PaintCurrentWindowBackdrop(ImU32 tint = IM_COL32(255, 255, 255, 236)) {
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 ws = ImGui::GetWindowSize();
    ui_assets::DrawPanelBackground(ImGui::GetWindowDrawList(), wp,
                                   ImVec2(wp.x + ws.x, wp.y + ws.y), tint);
}

inline void DecorateCurrentWindow(ImU32 tint = IM_COL32(255, 245, 224, 248),
                                  float border = 20.0f, float outset = 4.0f) {
    const ImVec2 wp = ImGui::GetWindowPos();
    const ImVec2 ws = ImGui::GetWindowSize();
    ui_assets::DrawPanelFrame(ImGui::GetWindowDrawList(), wp,
                              ImVec2(wp.x + ws.x, wp.y + ws.y), tint, border, outset);
}

void DrawCornerBrackets(ImDrawList* dl, float cx, float cy, float half_w, float half_h, float arm,
                        ImU32 color, float thickness) {
    const float x0 = cx - half_w, y0 = cy - half_h;
    const float x1 = cx + half_w, y1 = cy + half_h;
    const ImU32 shadow = IM_COL32(0, 0, 0, 210);
    auto seg = [&](ImVec2 a, ImVec2 b) {
        dl->AddLine(a, b, shadow, thickness + 2.5f);
        dl->AddLine(a, b, color, thickness);
    };
    seg(ImVec2(x0, y0), ImVec2(x0 + arm, y0));
    seg(ImVec2(x0, y0), ImVec2(x0, y0 + arm));
    seg(ImVec2(x1, y0), ImVec2(x1 - arm, y0));
    seg(ImVec2(x1, y0), ImVec2(x1, y0 + arm));
    seg(ImVec2(x0, y1), ImVec2(x0 + arm, y1));
    seg(ImVec2(x0, y1), ImVec2(x0, y1 - arm));
    seg(ImVec2(x1, y1), ImVec2(x1 - arm, y1));
    seg(ImVec2(x1, y1), ImVec2(x1, y1 - arm));
}

void DrawEntityReticle(ImDrawList* dl, const EntityInfo& e,
                       const QuetzCameraSnapshot& cam,
                       float disp_w, float disp_h, bool is_preview) {
    float sx = 0.0f, sy = 0.0f;
    bool behind = false;
    if (!WorldToScreen(e.x, e.y, e.z, cam, disp_w, disp_h, sx, sy, behind)) return;

    const int alpha = is_preview ? 155 : 255;
    ImU32 color = is_preview ? IM_COL32(255, 255, 255, alpha) : KindColorU32(e.kind, alpha);
    const bool on_screen = !behind && sx >= 0.0f && sx <= disp_w && sy >= 0.0f && sy <= disp_h;

    if (on_screen) {
        const float dist = std::max(1.0f, e.distance);
        const float base = std::max(24.0f, std::min(68.0f, 64.0f - (dist - 3.0f) * 1.15f));
        const float hw = base;
        const float hh = base * 1.12f;
        DrawCornerBrackets(dl, sx, sy, hw, hh, std::max(10.0f, hw * 0.36f), color, is_preview ? 2.0f : 3.4f);
        if (!is_preview) {
            // Static antique-gold corner pips to complement Aht Urhgan framing without motion.
            const ImU32 pip_col = IM_COL32(240, 204, 118, alpha);
            const float xs[2] = { sx - hw, sx + hw };
            const float ys[2] = { sy - hh, sy + hh };
            for (float px : xs) {
                for (float py : ys) {
                    dl->AddCircleFilled(ImVec2(px, py), 3.2f, IM_COL32(0, 0, 0, 220), 8);
                    dl->AddCircleFilled(ImVec2(px, py), 2.1f, pip_col, 8);
                }
            }
        }

        const float chev_y = sy - hh - 8.0f;
        dl->AddTriangleFilled(ImVec2(sx - 8.0f, chev_y - 9.0f), ImVec2(sx + 8.0f, chev_y - 9.0f), ImVec2(sx, chev_y), IM_COL32(0, 0, 0, 200));
        dl->AddTriangleFilled(ImVec2(sx - 6.5f, chev_y - 8.0f), ImVec2(sx + 6.5f, chev_y - 8.0f), ImVec2(sx, chev_y - 1.5f), color);

        char pill[128];
        std::snprintf(pill, sizeof(pill), "%s  %.1fy", e.name.c_str(), e.distance);
        const ImVec2 ts = ImGui::CalcTextSize(pill);
        const float pw = std::max(ts.x + 16.0f, 106.0f);
        const float ph = ts.y + 11.0f;
        const float px0 = sx - pw * 0.5f;
        const float py0 = chev_y - 14.0f - ph;

        dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph), IM_COL32(12, 16, 24, is_preview ? 150 : 215), 4.0f);
        dl->AddRect(ImVec2(px0, py0), ImVec2(px0 + pw, py0 + ph), color, 4.0f, 0, 1.0f);
        dl->AddText(ImVec2(sx - ts.x * 0.5f, py0 + 2.0f), IM_COL32(245, 248, 255, alpha), pill);

        const float frac = std::max(0.0f, std::min(1.0f, e.hpp / 100.0f));
        dl->AddRectFilled(ImVec2(px0 + 6.0f, py0 + ts.y + 4.0f), ImVec2(px0 + pw - 6.0f, py0 + ts.y + 8.0f), IM_COL32(30, 36, 48, alpha), 2.0f);
        if (frac > 0.0f) {
            dl->AddRectFilled(ImVec2(px0 + 6.0f, py0 + ts.y + 4.0f),
                              ImVec2(px0 + 6.0f + (pw - 12.0f) * frac, py0 + ts.y + 8.0f), color, 2.0f);
        }
    } else if (!is_preview) {
        const float cx = disp_w * 0.5f, cy = disp_h * 0.5f;
        float dx = sx - cx, dy = sy - cy;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 0.001f) { dx = 0.0f; dy = 1.0f; }
        else { dx /= len; dy /= len; }
        const float pad = 44.0f;
        const float tx = (std::fabs(dx) > 0.001f) ? ((cx - pad) / std::fabs(dx)) : 1e9f;
        const float ty = (std::fabs(dy) > 0.001f) ? ((cy - pad) / std::fabs(dy)) : 1e9f;
        const float s = std::min(tx, ty);
        const float ax = cx + dx * s, ay = cy + dy * s;
        const float nx = -dy, ny = dx;

        dl->AddTriangleFilled(ImVec2(ax + dx * 16.0f, ay + dy * 16.0f),
                              ImVec2(ax - dx * 8.0f + nx * 10.0f, ay - dy * 8.0f + ny * 10.0f),
                              ImVec2(ax - dx * 8.0f - nx * 10.0f, ay - dy * 8.0f - ny * 10.0f),
                              IM_COL32(0, 0, 0, 210));
        dl->AddTriangleFilled(ImVec2(ax + dx * 13.0f, ay + dy * 13.0f),
                              ImVec2(ax - dx * 6.0f + nx * 7.5f, ay - dy * 6.0f + ny * 7.5f),
                              ImVec2(ax - dx * 6.0f - nx * 7.5f, ay - dy * 6.0f - ny * 7.5f),
                              color);

        char pill[128];
        std::snprintf(pill, sizeof(pill), "%s  %.1fy", e.name.c_str(), e.distance);
        const ImVec2 ts = ImGui::CalcTextSize(pill);
        const float px0 = std::max(8.0f, std::min(disp_w - ts.x - 18.0f, ax - dx * 34.0f - ts.x * 0.5f - 6.0f));
        const float py0 = std::max(8.0f, std::min(disp_h - ts.y - 12.0f, ay - dy * 28.0f - ts.y * 0.5f - 3.0f));
        dl->AddRectFilled(ImVec2(px0, py0), ImVec2(px0 + ts.x + 12.0f, py0 + ts.y + 6.0f), IM_COL32(12, 16, 24, 220), 4.0f);
        dl->AddRect(ImVec2(px0, py0), ImVec2(px0 + ts.x + 12.0f, py0 + ts.y + 6.0f), color, 4.0f, 0, 1.0f);
        dl->AddText(ImVec2(px0 + 6.0f, py0 + 3.0f), IM_COL32(245, 248, 255, 255), pill);
    }
}

void RenderTargetReticles() {
    if (!g_show_target_hud.load(std::memory_order_relaxed) || !g_host || !g_host->get_camera_matrices) return;
    QuetzCameraSnapshot cam{};
    g_host->get_camera_matrices(&cam);
    if (!cam.valid) return;

    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;

    bool has_locked = false, has_preview = false;
    EntityInfo locked{}, preview{};
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        const uint32_t tid = EffectiveTargetIdLocked();
        const uint32_t hid = g_hovered_entity_id;
        for (const auto& e : g_entities) {
            if (tid != 0 && e.id == tid) { locked = e; has_locked = true; }
            if (hid != 0 && hid != tid && e.id == hid) { preview = e; has_preview = true; }
        }
    }
    if (has_preview) DrawEntityReticle(dl, preview, cam, io.DisplaySize.x, io.DisplaySize.y, true);
    if (has_locked) DrawEntityReticle(dl, locked, cam, io.DisplaySize.x, io.DisplaySize.y, false);
}

void RenderTargetPlate() {
    if (!g_show_target_hud.load(std::memory_order_relaxed)) {
        g_target_plate_right_x = 0.0f;
        g_target_plate_bottom_y = 0.0f;
        return;
    }
    EntityInfo e{};
    if (!GetLockedTarget(e)) {
        g_target_plate_right_x = 0.0f;
        g_target_plate_bottom_y = 0.0f;
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    const float fallback_left = std::max(16.0f, io.DisplaySize.x - 16.0f - 1134.0f);
    const float bar_left = (g_bar_open_this_frame && g_bar_left_x > 16.0f) ? g_bar_left_x : fallback_left;
    const float y_pos = (g_bar_open_this_frame && g_bar_bottom_y > 40.0f) ? (g_bar_bottom_y + 10.0f) : 14.0f;
    const float plate_w = std::min(840.0f, std::max(520.0f, io.DisplaySize.x - bar_left - 16.0f));
    ImGui::SetNextWindowPos(ImVec2(bar_left, y_pos),
                            ImGuiCond_Always, ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(plate_w, 0.0f), ImGuiCond_Always);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;

    const ImVec4 col = KindColorVec(e.kind);
    ImGui::PushStyleColor(ImGuiCol_Border, col);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));

    int player_status = 0;
    uint32_t player_target_index = 0;
    bool player_locked = false;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        player_status = g_player.status;
        player_target_index = g_player.target_index;
        player_locked = g_player.target_locked;
    }

    if (ImGui::Begin("##QuetzTargetPlate", nullptr, flags)) {
        PaintCurrentWindowBackdrop();
        {
            const ImVec2 twp = ImGui::GetWindowPos();
            const ImVec2 tws = ImGui::GetWindowSize();
            g_target_plate_right_x = twp.x + tws.x;
            g_target_plate_bottom_y = twp.y + tws.y;
        }

        ImFont* active_font = g_macro_font;
        if (active_font) {
            ImGui::PushFont(active_font);
        } else {
            ImGui::SetWindowFontScale(1.15f);
        }

        ImDrawList* tdl = ImGui::GetWindowDrawList();
        const ImVec2 hpos = ImGui::GetCursorScreenPos();
        std::string hdr = std::string("[") + KindTag(e.kind) + "]  " + e.name;
        const ImU32 kind_u32 = KindColorU32(e.kind, 255);
        AddTextStrongOutlined(tdl, hpos, kind_u32, hdr.c_str());
        float hx = hpos.x + ImGui::CalcTextSize(hdr.c_str()).x + 16.0f;

        char dist_buf[32];
        std::snprintf(dist_buf, sizeof(dist_buf), "%.1fy", e.distance);
        AddTextStrongOutlined(tdl, ImVec2(hx, hpos.y), IM_COL32(246, 242, 232, 255), dist_buf);
        hx += ImGui::CalcTextSize(dist_buf).x + 14.0f;

        if (e.claim_id != 0) {
            AddTextStrongOutlined(tdl, ImVec2(hx, hpos.y), IM_COL32(255, 145, 76, 255), "[CLAIMED]");
            hx += ImGui::CalcTextSize("[CLAIMED]").x + 10.0f;
        }
        if (e.status == 1) {
            AddTextStrongOutlined(tdl, ImVec2(hx, hpos.y), IM_COL32(255, 72, 72, 255), "[ENGAGED]");
            hx += ImGui::CalcTextSize("[ENGAGED]").x + 10.0f;
        }
        if (player_locked) {
            AddTextStrongOutlined(tdl, ImVec2(hx, hpos.y), IM_COL32(255, 178, 56, 255), "[LOCK-ON]");
            hx += ImGui::CalcTextSize("[LOCK-ON]").x + 10.0f;
        }
        const uint32_t marked_id_tp = g_marked_target_id.load(std::memory_order_relaxed);
        if (marked_id_tp != 0 && e.id == marked_id_tp) {
            AddTextStrongOutlined(tdl, ImVec2(hx, hpos.y), IM_COL32(255, 224, 96, 255), "[MARKED]");
        }
        ImGui::Dummy(ImVec2(plate_w - 24.0f, ImGui::GetTextLineHeight()));

        // Row 2: Crystalline HP bar + compact action buttons on the same line (~53px total window height)
        const char* act_lbl = nullptr;
        int act_mode = 0; // 0=none, 1=disengage, 2=engage, 3=talk
        if (e.kind == EntityKind::Enemy) {
            if (player_status == 1 && e.index == player_target_index) { act_lbl = "Disengage"; act_mode = 1; }
            else if (player_status == 1) { act_lbl = "Switch"; act_mode = 2; }
            else { act_lbl = "Attack"; act_mode = 2; }
        } else if (e.kind == EntityKind::Npc) {
            act_lbl = "Talk";
            act_mode = 3;
        }

        const float btn_pad_x = 7.0f;
        float btn_reserve = ImGui::CalcTextSize("Actions").x + btn_pad_x * 2.0f +
                            ImGui::CalcTextSize("Clear").x + btn_pad_x * 2.0f + 14.0f;
        if (act_lbl) btn_reserve += ImGui::CalcTextSize(act_lbl).x + btn_pad_x * 2.0f + 6.0f;
        if (player_locked) btn_reserve += ImGui::CalcTextSize("Unlock").x + btn_pad_x * 2.0f + 6.0f;

        char hp_overlay[32];
        std::snprintf(hp_overlay, sizeof(hp_overlay), "%d%%", e.hpp);
        {
            const float hp_w = std::max(180.0f, plate_w - 24.0f - btn_reserve);
            const float hp_h = 18.0f;
            const float hp_frac = std::max(0.0f, std::min(1.0f, e.hpp / 100.0f));
            const ImVec2 bp0 = ImGui::GetCursorScreenPos();
            const ImVec2 bp1(bp0.x + hp_w, bp0.y + hp_h);
            ui_assets::DrawBar(tdl, bp0, bp1, hp_frac, KindColorU32(e.kind, 245));
            const ImVec2 ts = ImGui::CalcTextSize(hp_overlay);
            AddTextStrongOutlined(tdl,
                                  ImVec2(bp0.x + (hp_w - ts.x) * 0.5f, bp0.y + (hp_h - ts.y) * 0.5f),
                                  IM_COL32(250, 246, 232, 255), hp_overlay);
            ImGui::Dummy(ImVec2(hp_w, hp_h));
        }

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(btn_pad_x, 1.0f));
        ImGui::SameLine(0.0f, 8.0f);
        if (ImGui::SmallButton("Actions")) {
            OpenTargetMenu();
        }
        if (act_lbl) {
            ImGui::SameLine();
            if (ImGui::SmallButton(act_lbl)) {
                if (act_mode == 1) PushCommand("input /attackoff");
                else if (act_mode == 2) PushCommand("quetz engage " + std::to_string(e.id));
                else if (act_mode == 3) PushCommand("quetz interact " + std::to_string(e.id));
            }
        }
        if (player_locked) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Unlock")) PushCommand("quetz unlock");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) ClearTarget();
        ImGui::PopStyleVar();

        if (active_font) ImGui::PopFont();
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 16.0f, 4.0f);
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

void RenderTargetActionMenu() {
    if (!g_action_menu_open.load(std::memory_order_relaxed)) {
        g_action_menu_top_y = 0.0f;
        return;
    }

    EntityInfo tgt{};
    if (!GetLockedTarget(tgt)) {
        g_action_menu_open.store(false, std::memory_order_relaxed);
        g_action_menu_top_y = 0.0f;
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    // Anchor bottom-left like FFXI's classic action menu; expand upward when submenus open.
    ImGui::SetNextWindowPos(ImVec2(20.0f, io.DisplaySize.y - 24.0f),
                            ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    const float menu_w = (g_menu_page == ActionMenuPage::Root)
                             ? 290.0f
                             : ((g_menu_page == ActionMenuPage::Magic) ? 470.0f : 360.0f);
    ImGui::SetNextWindowSize(ImVec2(menu_w, 0.0f), ImGuiCond_Always);

    const ImVec4 col = KindColorVec(tgt.kind);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize;

    bool want_close = false;
    ImGui::PushStyleColor(ImGuiCol_Border, col);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2.0f);

    if (ImGui::Begin("##QuetzTargetActionMenu", nullptr, flags)) {
        PaintCurrentWindowBackdrop();
        g_action_menu_top_y = ImGui::GetWindowPos().y;
        ImGui::TextColored(col, "[%s] %s", KindTag(tgt.kind), tgt.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%.1fy", tgt.distance);
        ImGui::SameLine(ImGui::GetWindowWidth() - 56.0f);
        if (ImGui::SmallButton("Close")) want_close = true;
        ImGui::Separator();

        const bool allow_kb = !io.WantTextInput && (ImGui::GetFrameCount() > g_menu_open_frame);

        if (g_menu_page == ActionMenuPage::Root) {
            auto items = BuildRootMenuItems(tgt);
            const int count = static_cast<int>(items.size());
            if (count > 0) g_menu_cursor = WrapIndex(g_menu_cursor, count);

            if (allow_kb && count > 0) {
                if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) {
                    g_menu_cursor = WrapIndex(g_menu_cursor - 1, count);
                    g_menu_scroll_to_cursor = true;
                }
                if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) {
                    g_menu_cursor = WrapIndex(g_menu_cursor + 1, count);
                    g_menu_scroll_to_cursor = true;
                }
                if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
                    ExecuteRootItem(items[g_menu_cursor]);
                } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
                    want_close = true;
                }
            }

            for (int i = 0; i < count; ++i) {
                const bool sel = (i == g_menu_cursor);
                ImGui::PushID(i);
                if (sel) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(col.x * 0.45f, col.y * 0.45f, col.z * 0.45f, 0.92f));
                if (ImGui::Selectable(items[i].label.c_str(), sel, 0, ImVec2(0.0f, 22.0f))) {
                    g_menu_cursor = i;
                    ExecuteRootItem(items[i]);
                }
                if (sel) ImGui::PopStyleColor();
                ImGui::PopID();
            }

            ImGui::Separator();
            const bool cib = (g_host && g_host->controller_get_confirm_is_b) ? (g_host->controller_get_confirm_is_b() != 0) : false;
            ImGui::TextDisabled("D-Pad U/D: Move | %s/Enter: Use | %s/Esc: Close", cib ? "B" : "A", cib ? "A" : "B");
        } else {
            const char* page_name = "Actions";
            switch (g_menu_page) {
                case ActionMenuPage::Magic:        page_name = "Magic"; break;
                case ActionMenuPage::JobAbilities: page_name = "Job Abilities"; break;
                case ActionMenuPage::WeaponSkills: page_name = "Weapon Skills"; break;
                case ActionMenuPage::Items:        page_name = "Items"; break;
                case ActionMenuPage::Trusts:       page_name = "Trust Magic"; break;
                default: break;
            }
            if (ImGui::SmallButton("< Back")) {
                g_menu_page = ActionMenuPage::Root;
                g_menu_cursor = 0;
                g_menu_search[0] = '\0';
            }
            ImGui::SameLine();
            ImGui::TextColored(col, "%s", page_name);
            const bool is_magic = (g_menu_page == ActionMenuPage::Magic);
            if (!is_magic) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputTextWithHint("##MenuSearch", "Filter...", g_menu_search, sizeof(g_menu_search));
                ImGui::Separator();
            } else {
                std::vector<ActionEntry> all_spells;
                {
                    std::lock_guard<std::mutex> lock(g_data_mutex);
                    all_spells = g_learned.spells;
                }
                auto types = GetCtxMagicTypes(all_spells);
                const int num_types = static_cast<int>(types.size());
                g_ctx_magic_type_idx = std::max(0, std::min(num_types - 1, g_ctx_magic_type_idx));
                g_ctx_magic_bar_cursor = std::max(0, std::min(num_types, g_ctx_magic_bar_cursor));

                static const char* kSortLabels[3] = { "Sort: Type", "Sort: A-Z", "Sort: MP" };
                const ImVec4 kFocusBorder(0.42f, 0.88f, 1.0f, 1.0f);
                const ImVec4 kIdleBorder(0.76f, 0.60f, 0.28f, 0.55f);

                ImGui::PushStyleColor(ImGuiCol_Border, g_ctx_magic_focus_bar ? kFocusBorder : kIdleBorder);
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, g_ctx_magic_focus_bar ? 2.0f : 1.0f);
                ImGui::BeginChild("##CtxMagicFilterBar", ImVec2(0.0f, 0.0f),
                                  ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                                  ImGuiWindowFlags_NoScrollbar);
                const float max_x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
                for (int i = 0; i < num_types; ++i) {
                    const bool is_active = (i == g_ctx_magic_type_idx);
                    const bool is_bfoc = (g_ctx_magic_focus_bar && i == g_ctx_magic_bar_cursor);
                    if (i > 0) {
                        const float next_w = ImGui::CalcTextSize(types[i].c_str()).x + 18.0f;
                        const float last_x = ImGui::GetItemRectMax().x;
                        if (last_x + ImGui::GetStyle().ItemSpacing.x + next_w < max_x) {
                            ImGui::SameLine();
                        }
                    }
                    ImGui::PushID(i);
                    if (is_active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.42f, 0.68f, 0.96f));
                    if (is_bfoc) {
                        ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
                        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
                    }
                    if (ImGui::SmallButton(types[i].c_str())) {
                        g_ctx_magic_type_idx = i;
                        g_ctx_magic_bar_cursor = i;
                        g_ctx_magic_focus_bar = false;
                        g_menu_cursor = 0;
                        g_menu_scroll_to_cursor = true;
                    }
                    if (is_bfoc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
                    if (is_active) ImGui::PopStyleColor();
                    ImGui::PopID();
                }
                {
                    const char* slbl = kSortLabels[g_ctx_magic_sort_mode % 3];
                    const float next_w = ImGui::CalcTextSize(slbl).x + 18.0f;
                    const float last_x = ImGui::GetItemRectMax().x;
                    if (last_x + ImGui::GetStyle().ItemSpacing.x + next_w < max_x) {
                        ImGui::SameLine();
                    }
                    const bool is_bfoc = (g_ctx_magic_focus_bar && g_ctx_magic_bar_cursor == num_types);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.34f, 0.28f, 0.95f));
                    if (is_bfoc) {
                        ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
                        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
                    }
                    if (ImGui::SmallButton(slbl)) {
                        g_ctx_magic_sort_mode = (g_ctx_magic_sort_mode + 1) % 3;
                        g_ctx_magic_bar_cursor = num_types;
                        g_menu_cursor = 0;
                        g_menu_scroll_to_cursor = true;
                    }
                    if (is_bfoc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
                    ImGui::PopStyleColor();
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
            }

            auto entries = BuildSubmenuEntries(g_menu_page);
            const int count = static_cast<int>(entries.size());
            if (count > 0) g_menu_cursor = WrapIndex(g_menu_cursor, count);

            if (allow_kb && !(is_magic && g_ctx_magic_focus_bar)) {
                if (count > 0) {
                    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) {
                        g_menu_cursor = std::max(0, g_menu_cursor - 1);
                        g_menu_scroll_to_cursor = true;
                    }
                    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) {
                        g_menu_cursor = std::min(count - 1, g_menu_cursor + 1);
                        g_menu_scroll_to_cursor = true;
                    }
                    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true) || ImGui::IsKeyPressed(ImGuiKey_PageDown, true)) {
                        g_menu_cursor = (g_menu_cursor >= count - 1) ? 0 : std::min(count - 1, g_menu_cursor + kMenuPageSize);
                        g_menu_scroll_to_cursor = true;
                    }
                    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true) || ImGui::IsKeyPressed(ImGuiKey_PageUp, true)) {
                        g_menu_cursor = (g_menu_cursor <= 0) ? (count - 1) : std::max(0, g_menu_cursor - kMenuPageSize);
                        g_menu_scroll_to_cursor = true;
                    }
                    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
                        PushCommand(BuildImmediateCommand(entries[g_menu_cursor], tgt));
                        want_close = true;
                    }
                }
                if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
                    g_menu_page = ActionMenuPage::Root;
                    g_menu_cursor = 0;
                    g_menu_scroll_to_cursor = true;
                    g_menu_search[0] = '\0';
                }
            }

            const bool list_focused = !is_magic || !g_ctx_magic_focus_bar;
            const ImVec4 kListFocusBorder(0.42f, 0.88f, 1.0f, 1.0f);
            const ImVec4 kListIdleBorder(0.76f, 0.60f, 0.28f, 0.55f);
            ImGui::PushStyleColor(ImGuiCol_Border, list_focused ? kListFocusBorder : kListIdleBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, (is_magic && list_focused) ? 2.0f : 1.0f);
            ImGui::BeginChild("##ActionSubList", ImVec2(0.0f, 256.0f), true);
            const float row_w = is_magic ? 370.0f : 248.0f;
            const float btn_x = is_magic ? 386.0f : 262.0f;
            for (int i = 0; i < count; ++i) {
                const auto& e = entries[i];
                const bool sel = (list_focused && i == g_menu_cursor);
                ImGui::PushID(i);

                const ImTextureID elem_icon = is_magic ? ui_assets::GetElementIcon(e.element) : static_cast<ImTextureID>(0);
                const char* pad = elem_icon ? "      " : "";
                char row[176];
                if (e.kind == "item") {
                    if (e.tooltip == "Equipped") std::snprintf(row, sizeof(row), "%s  [Eq]", e.name.c_str());
                    else if (e.tooltip == "Temporary") std::snprintf(row, sizeof(row), "%s  [Temp] x%d", e.name.c_str(), e.count);
                    else if (e.count > 0) std::snprintf(row, sizeof(row), "%s  (x%d)", e.name.c_str(), e.count);
                    else std::snprintf(row, sizeof(row), "%s", e.name.c_str());
                } else if (is_magic && g_ctx_magic_type_idx == 0 && !e.tooltip.empty()) {
                    if (e.mp_cost > 0) std::snprintf(row, sizeof(row), "%s%s  [%s]  (%d MP)", pad, e.name.c_str(), e.tooltip.c_str(), e.mp_cost);
                    else std::snprintf(row, sizeof(row), "%s%s  [%s]", pad, e.name.c_str(), e.tooltip.c_str());
                } else if (e.mp_cost > 0) std::snprintf(row, sizeof(row), "%s%s  (%d MP)", pad, e.name.c_str(), e.mp_cost);
                else if (e.tp_cost > 0) std::snprintf(row, sizeof(row), "%s%s  (%d TP)", pad, e.name.c_str(), e.tp_cost);
                else std::snprintf(row, sizeof(row), "%s%s", pad, e.name.c_str());

                const float row_h = elem_icon ? 22.0f : 20.0f;
                if (sel) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(col.x * 0.45f, col.y * 0.45f, col.z * 0.45f, 0.92f));
                if (ImGui::Selectable(row, sel, 0, ImVec2(row_w, row_h))) {
                    g_menu_cursor = i;
                    g_ctx_magic_focus_bar = false;
                    PushCommand(BuildImmediateCommand(e, tgt));
                    want_close = true;
                }
                if (sel) ImGui::PopStyleColor();
                if (elem_icon) {
                    const ImVec2 rmin = ImGui::GetItemRectMin();
                    ImGui::GetWindowDrawList()->AddImage(elem_icon,
                                                         ImVec2(rmin.x + 3.0f, rmin.y + 2.0f),
                                                         ImVec2(rmin.x + 21.0f, rmin.y + 20.0f));
                }
                if (sel && g_menu_scroll_to_cursor) {
                    ImGui::SetScrollHereY(0.5f);
                    g_menu_scroll_to_cursor = false;
                }

                ImGui::SameLine(btn_x);
                if (ImGui::SmallButton("+Bar")) {
                    QueueAssignToActiveSlot(e.kind, e.name, e.target);
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Add to Set %d %s slot %s with %s",
                                      g_active_set + 1, PaletteName(g_active_palette),
                                      SlotKeyLabel(g_selected_slot[g_active_palette]), e.target.c_str());
                }
                ImGui::PopID();
            }
            if (count == 0) {
                ImGui::TextDisabled("(no learned/available actions match)");
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();

            const bool cib = (g_host && g_host->controller_get_confirm_is_b) ? (g_host->controller_get_confirm_is_b() != 0) : false;
            if (is_magic) {
                ImGui::TextDisabled("X: Filter/Sort | LB/RB: Type | L/R: Page | %s: Cast | Y/+Bar: Macro | %s: Back", cib ? "B" : "A", cib ? "A" : "B");
            } else {
                ImGui::TextDisabled("D-Pad U/D: Scroll (hold) | L/R: Page | %s: Use | Y/+Bar: Macro | %s: Back", cib ? "B" : "A", cib ? "A" : "B");
            }
        }
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 20.0f, 4.0f);
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    if (want_close) {
        g_action_menu_open.store(false, std::memory_order_relaxed);
    }
}

void RenderToast() {
    if (g_toast_text.empty()) return;
    if (ImGui::GetTime() > g_toast_until) {
        g_toast_text.clear();
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 70.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.35f, 1.0f, 0.55f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
    if (ImGui::Begin("##QuetzToast", nullptr, flags)) {
        ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.65f, 1.0f), "%s", g_toast_text.c_str());
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void RenderTargetList() {
    if (!g_target_list_visible.load(std::memory_order_relaxed)) return;

    const ImGuiIO& io = ImGui::GetIO();
    const float list_w = 280.0f;
    const float list_x = std::max(16.0f, io.DisplaySize.x - 16.0f - list_w);
    float list_y = (g_bar_open_this_frame && g_bar_bottom_y > 40.0f) ? (g_bar_bottom_y + 10.0f) : 14.0f;
    if (g_target_plate_bottom_y > 0.0f && g_target_plate_right_x > list_x - 8.0f) {
        list_y = std::max(list_y, g_target_plate_bottom_y + 8.0f);
    }
    ImGui::SetNextWindowSize(ImVec2(list_w, 340.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(list_x, list_y), ImGuiCond_Always);

    bool open = true;
    uint32_t new_hovered = 0;

    if (ImGui::Begin("Nearby Targets [F7]##QuetzTargetList", &open)) {
        PaintCurrentWindowBackdrop();
        const TargetFilter cur_filter = static_cast<TargetFilter>(g_target_filter);
        for (int f = 0; f < 4; ++f) {
            if (f > 0) ImGui::SameLine(0.0f, 3.0f);
            const bool active = (f == g_target_filter);
            if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.45f, 0.68f, 1.0f));
            if (ImGui::SmallButton(FilterName(static_cast<TargetFilter>(f)))) g_target_filter = f;
            if (active) ImGui::PopStyleColor();
        }
        ImGui::Separator();

        std::vector<EntityInfo> filtered;
        uint32_t tid = 0;
        {
            std::lock_guard<std::mutex> lock(g_data_mutex);
            tid = EffectiveTargetIdLocked();
            filtered.reserve(g_entities.size());
            for (const auto& e : g_entities) {
                if (MatchesFilter(e, cur_filter)) filtered.push_back(e);
            }
        }

        ImGui::TextDisabled("%zu nearby  |  LB/RB cycle  |  X filter", filtered.size());
        ImGui::BeginChild("##TargetRows", ImVec2(0.0f, 0.0f), true);

        for (size_t i = 0; i < filtered.size(); ++i) {
            const auto& e = filtered[i];
            const bool is_sel = (tid != 0 && e.id == tid);
            const ImVec4 col = KindColorVec(e.kind);

            ImGui::PushID(static_cast<int>(e.id));
            if (is_sel) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(col.x * 0.45f, col.y * 0.45f, col.z * 0.45f, 0.90f));
            char row_label[128];
            std::snprintf(row_label, sizeof(row_label), "%-18.18s %3d%% %4.1fy",
                          e.name.c_str(), e.hpp, e.distance);
            if (ImGui::Selectable(row_label, is_sel)) {
                QueueLockTarget(e.id);
            }
            if (ImGui::BeginPopupContextItem("##RowCtx")) {
                if (ImGui::MenuItem("Lock Target")) QueueLockTarget(e.id);
                if (ImGui::MenuItem("Lock & Open Actions")) {
                    QueueLockTarget(e.id);
                    OpenTargetMenu();
                }
                if (e.kind == EntityKind::Npc && ImGui::MenuItem("Interact / Talk")) {
                    QueueLockTarget(e.id);
                    PushCommand("quetz interact " + std::to_string(e.id));
                }
                ImGui::EndPopup();
            }
            if (ImGui::IsItemHovered()) new_hovered = e.id;
            if (is_sel) ImGui::PopStyleColor();

            const ImVec2 rmin = ImGui::GetItemRectMin();
            const ImVec2 rmax = ImGui::GetItemRectMax();
            const float frac = std::max(0.0f, std::min(1.0f, e.hpp / 100.0f));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(ImVec2(rmin.x, rmax.y - 2.0f), ImVec2(rmax.x, rmax.y), IM_COL32(25, 30, 40, 180));
            dl->AddRectFilled(ImVec2(rmin.x, rmax.y - 2.0f), ImVec2(rmin.x + (rmax.x - rmin.x) * frac, rmax.y), KindColorU32(e.kind, 220));
            ImGui::PopID();
        }
        if (filtered.empty()) ImGui::TextDisabled("(no matching entities nearby)");
        ImGui::EndChild();
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 20.0f, 4.0f);
    }
    ImGui::End();

    if (new_hovered != 0) g_frame_hover_id = new_hovered;
    if (!open) g_target_list_visible.store(false, std::memory_order_relaxed);
}

void RenderPartyList() {
    if (!g_party_list_visible.load(std::memory_order_relaxed)) return;

    std::vector<PartyMember> party;
    uint32_t tid = 0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        party = g_party;
        tid = EffectiveTargetIdLocked();
        if (party.empty() && !g_player.name.empty()) {
            PartyMember self;
            self.name = g_player.name;
            self.hp = g_player.hp;
            self.hpp = (g_player.max_hp > 0) ? std::max(0, std::min(100, (g_player.hp * 100) / g_player.max_hp)) : 100;
            self.mp = g_player.mp;
            self.mpp = (g_player.max_mp > 0) ? std::max(0, std::min(100, (g_player.mp * 100) / g_player.max_mp)) : 0;
            self.tp = g_player.tp;
            self.in_zone = true;
            self.is_self = true;
            party.push_back(std::move(self));
        }
    }
    if (party.empty()) return;

    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 20.0f, io.DisplaySize.y - 24.0f),
                            ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(540.0f, 0.0f), ImGuiCond_Always);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.32f, 0.50f, 0.72f, 0.80f));

    if (ImGui::Begin("##QuetzPartyList", nullptr, flags)) {
        PaintCurrentWindowBackdrop();
        ImFont* active_font = nullptr;
        if (!g_party_fonts.empty()) {
            const int fi = std::max(0, std::min(static_cast<int>(g_party_fonts.size()) - 1,
                                                g_party_font_idx.load(std::memory_order_relaxed)));
            active_font = g_party_fonts[fi].font;
        }
        if (active_font) ImGui::PushFont(active_font);
        else ImGui::SetWindowFontScale(1.35f);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float pad_x = 11.0f;
        const float gap = 6.0f;
        const float win_x0 = ImGui::GetWindowPos().x;
        const float content_x0 = win_x0 + ImGui::GetStyle().WindowPadding.x;
        const float content_w = std::max(120.0f, ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x * 2.0f);
        const float inner_w = std::max(60.0f, content_w - pad_x * 2.0f);
        const float avail_w = inner_w - gap * 2.0f;
        const float hp_w = avail_w * 0.54f;
        const float mp_w = avail_w * 0.24f;
        const float tp_w = avail_w * 0.22f;
        const float hdr_hx0 = content_x0 + pad_x;
        const float hdr_mx0 = hdr_hx0 + hp_w + gap;
        const float hdr_tx0 = hdr_mx0 + mp_w + gap;

        const ImVec2 hdr_cursor = ImGui::GetCursorScreenPos();
        AddTextStrongOutlined(dl, hdr_cursor, IM_COL32(238, 204, 122, 255), "PARTY");
        char cnt_buf[16];
        std::snprintf(cnt_buf, sizeof(cnt_buf), "%zu/6", party.size());
        AddTextStrongOutlined(dl, ImVec2(hdr_cursor.x + ImGui::CalcTextSize("PARTY").x + 10.0f, hdr_cursor.y),
                              IM_COL32(215, 206, 182, 220), cnt_buf);

        const ImU32 lbl_col = IM_COL32(212, 200, 172, 210);
        AddTextStrongOutlined(dl, ImVec2(hdr_hx0 + hp_w - ImGui::CalcTextSize("HP").x, hdr_cursor.y), lbl_col, "HP");
        AddTextStrongOutlined(dl, ImVec2(hdr_mx0 + mp_w - ImGui::CalcTextSize("MP").x, hdr_cursor.y), lbl_col, "MP");
        AddTextStrongOutlined(dl, ImVec2(hdr_tx0 + tp_w - ImGui::CalcTextSize("TP").x, hdr_cursor.y), lbl_col, "TP");
        ImGui::Dummy(ImVec2(content_w, ImGui::GetTextLineHeight()));
        ImGui::Separator();

        const uint32_t marked_id_pl = g_marked_target_id.load(std::memory_order_relaxed);
        for (size_t i = 0; i < party.size(); ++i) {
            const auto& m = party[i];
            const bool is_sel = (tid != 0 && m.id != 0 && m.id == tid);
            const bool is_marked = (marked_id_pl != 0 && m.id != 0 && m.id == marked_id_pl);
            const bool can_target = (m.in_zone && m.id != 0);

            ImGui::PushID(static_cast<int>(i));
            if (is_sel) {
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.16f, 0.36f, 0.24f, 0.88f));
            }
            if (ImGui::Selectable("##prow", is_sel, 0, ImVec2(0.0f, 56.0f))) {
                if (can_target) QueueLockTarget(m.id);
            }
            if (can_target && ImGui::BeginPopupContextItem("##PartyRowCtx")) {
                if (ImGui::MenuItem("Lock Target")) QueueLockTarget(m.id);
                if (ImGui::MenuItem("Lock & Open Actions")) {
                    QueueLockTarget(m.id);
                    OpenTargetMenu();
                }
                ImGui::EndPopup();
            }
            if (can_target && ImGui::IsItemHovered()) {
                g_frame_hover_id = m.id;
            }
            if (is_sel) {
                ImGui::PopStyleColor();
            }

            const ImVec2 rmin = ImGui::GetItemRectMin();
            const ImVec2 rmax = ImGui::GetItemRectMax();
            const float rw = rmax.x - rmin.x;

            if (is_sel) {
                dl->AddRectFilled(rmin, ImVec2(rmin.x + 4.0f, rmax.y), IM_COL32(76, 255, 136, 255));
                dl->AddRect(rmin, rmax, IM_COL32(76, 255, 136, 150), 2.5f, 0, 1.5f);
            }
            if (is_marked) {
                dl->AddRectFilled(ImVec2(rmax.x - 4.0f, rmin.y + 2.0f), ImVec2(rmax.x, rmax.y - 2.0f),
                                  IM_COL32(255, 214, 78, 255), 1.5f);
            }

            // Build prefix + name
            std::string label;
            if (is_sel) label += "> ";
            if (m.is_leader) label += "* ";
            if (m.is_trust) label += "[T] ";
            label += m.name;

            ImU32 name_col = IM_COL32(238, 244, 255, 255);
            if (!m.in_zone) name_col = IM_COL32(150, 160, 175, 210);
            else if (m.hpp <= 0) name_col = IM_COL32(255, 85, 80, 255);
            else if (is_sel) name_col = IM_COL32(165, 255, 195, 255);

            const float top_y = rmin.y + 5.0f;

            // Compute exact bar X spans first so HP/MP/TP numbers sit directly above their own bars.
            const float r_inner_w = std::max(60.0f, rw - pad_x * 2.0f);
            const float r_avail_w = r_inner_w - gap * 2.0f;
            const float r_hp_w = r_avail_w * 0.54f;
            const float r_mp_w = r_avail_w * 0.24f;
            const float r_tp_w = r_avail_w * 0.22f;
            const float hx0 = rmin.x + pad_x;
            const float mx0 = hx0 + r_hp_w + gap;
            const float tx0 = mx0 + r_mp_w + gap;

            if (!m.in_zone) {
                AddTextStrongOutlined(dl, ImVec2(rmin.x + pad_x, top_y), name_col, label.c_str());
                const char* ooz = "Out of zone";
                const float ow = ImGui::CalcTextSize(ooz).x;
                AddTextStrongOutlined(dl, ImVec2(rmax.x - pad_x - ow, top_y), IM_COL32(150, 160, 175, 210), ooz);
            } else {
                // HP color tiers
                ImU32 hp_col = IM_COL32(246, 250, 255, 255);
                ImU32 hp_bar_col = IM_COL32(90, 225, 130, 240);
                if (m.hpp < 25) {
                    hp_col = IM_COL32(255, 90, 85, 255);
                    hp_bar_col = IM_COL32(255, 78, 72, 245);
                } else if (m.hpp < 50) {
                    hp_col = IM_COL32(255, 168, 65, 255);
                    hp_bar_col = IM_COL32(255, 155, 55, 240);
                } else if (m.hpp < 75) {
                    hp_col = IM_COL32(255, 232, 95, 255);
                    hp_bar_col = IM_COL32(245, 215, 80, 240);
                }

                char hp_buf[24], mp_buf[24], tp_buf[24];
                if (m.hp > 0) std::snprintf(hp_buf, sizeof(hp_buf), "%d", m.hp);
                else std::snprintf(hp_buf, sizeof(hp_buf), "%d%%", m.hpp);
                std::snprintf(mp_buf, sizeof(mp_buf), "%d", m.mp);
                std::snprintf(tp_buf, sizeof(tp_buf), "%d", m.tp);

                const ImU32 mp_col = (m.mp > 0) ? IM_COL32(125, 200, 255, 255) : IM_COL32(130, 145, 165, 190);
                const ImU32 tp_col = (m.tp >= 1000) ? IM_COL32(255, 218, 75, 255) : IM_COL32(115, 232, 245, 245);

                const float hp_x = (hx0 + r_hp_w) - ImGui::CalcTextSize(hp_buf).x;
                const float mp_x = (mx0 + r_mp_w) - ImGui::CalcTextSize(mp_buf).x;
                const float tp_x = (tx0 + r_tp_w) - ImGui::CalcTextSize(tp_buf).x;

                // Clip member name so long names never overlap HP value
                float name_x = rmin.x + pad_x;
                if (is_marked) {
                    // Luminous Aht Urhgan 4-point golden-turquoise mark emblem
                    const ImVec2 sc(name_x + 8.0f, top_y + ImGui::GetTextLineHeight() * 0.50f);
                    const ImU32 sc_gold = IM_COL32(255, 214, 78, 255);
                    const ImU32 sc_core = IM_COL32(96, 248, 238, 255);
                    const float ro = 8.0f, ri = 3.0f;
                    const ImVec2 pts[8] = {
                        { sc.x,      sc.y - ro }, { sc.x + ri, sc.y - ri },
                        { sc.x + ro, sc.y      }, { sc.x + ri, sc.y + ri },
                        { sc.x,      sc.y + ro }, { sc.x - ri, sc.y + ri },
                        { sc.x - ro, sc.y      }, { sc.x - ri, sc.y - ri },
                    };
                    dl->AddConvexPolyFilled(pts, 8, sc_gold);
                    dl->AddPolyline(pts, 8, IM_COL32(0, 0, 0, 220), ImDrawFlags_Closed, 1.0f);
                    dl->AddCircleFilled(sc, 2.2f, sc_core, 8);
                    name_x += 20.0f;
                }
                dl->PushClipRect(ImVec2(name_x - 2.0f, rmin.y), ImVec2(std::max(name_x, hp_x - 8.0f), rmax.y), true);
                AddTextStrongOutlined(dl, ImVec2(name_x, top_y), name_col, label.c_str());
                dl->PopClipRect();

                AddTextStrongOutlined(dl, ImVec2(hp_x, top_y), hp_col, hp_buf);
                AddTextStrongOutlined(dl, ImVec2(mp_x, top_y), mp_col, mp_buf);
                AddTextStrongOutlined(dl, ImVec2(tp_x, top_y), tp_col, tp_buf);

                // Segmented HP / MP / TP bars with Aht Urhgan crystalline fill & gilded bezel (9px tall)
                const float bar_y0 = rmax.y - 14.0f;
                const float bar_y1 = rmax.y - 5.0f;

                const float hp_frac = std::max(0.0f, std::min(1.0f, m.hpp / 100.0f));
                const float mp_frac = std::max(0.0f, std::min(1.0f, m.mpp / 100.0f));
                const float tp_frac = std::max(0.0f, std::min(1.0f, m.tp / 1000.0f));

                const ImU32 track = IM_COL32(12, 18, 30, 232);
                ui_assets::DrawBar(dl, ImVec2(hx0, bar_y0), ImVec2(hx0 + r_hp_w, bar_y1), hp_frac, hp_bar_col, track);
                ui_assets::DrawBar(dl, ImVec2(mx0, bar_y0), ImVec2(mx0 + r_mp_w, bar_y1), mp_frac, IM_COL32(78, 178, 255, 240), track);
                const ImU32 tp_bar_col = (m.tp >= 1000) ? IM_COL32(255, 212, 76, 255) : IM_COL32(66, 224, 228, 235);
                ui_assets::DrawBar(dl, ImVec2(tx0, bar_y0), ImVec2(tx0 + r_tp_w, bar_y1), tp_frac, tp_bar_col, track);
            }

            ImGui::PopID();
        }
        if (active_font) ImGui::PopFont();
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 22.0f, 5.0f);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void RenderCastBar() {
    g_castbar_visible_this_frame = false;
    if (!g_show_castbar.load(std::memory_order_relaxed)) return;

    const double now = ImGui::GetTime();
    CastState cs;
    double start_t = 0.0, end_t = 0.0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        if (g_cast.state == 1 && now > g_cast_start_time + std::max(0.5, static_cast<double>(g_cast.duration)) + 1.5) {
            g_cast.state = 0;
        } else if (g_cast.state == 2 && (now - g_cast_end_time) > 0.45) {
            g_cast.state = 0;
        } else if (g_cast.state == 3 && (now - g_cast_end_time) > 0.85) {
            g_cast.state = 0;
        }
        cs = g_cast;
        start_t = g_cast_start_time;
        end_t = g_cast_end_time;
    }
    if (cs.state == 0) return;
    (void)end_t;

    g_castbar_visible_this_frame = true;
    const float w = 290.0f;
    const float h = 40.0f;
    ImGui::SetNextWindowPos(ImVec2(20.0f, 18.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);

    ImU32 accent = IM_COL32(72, 185, 255, 240);
    ImVec4 border_col(0.32f, 0.72f, 1.0f, 0.90f);
    float frac = 0.0f;
    char right_buf[48] = {};

    if (cs.state == 1) {
        const float dur = std::max(0.1f, cs.duration);
        const float elapsed = static_cast<float>(std::max(0.0, now - start_t));
        frac = std::max(0.0f, std::min(1.0f, elapsed / dur));
        std::snprintf(right_buf, sizeof(right_buf), "%.1f / %.1fs", std::min(elapsed, dur), dur);
    } else if (cs.state == 2) {
        accent = IM_COL32(76, 235, 130, 245);
        border_col = ImVec4(0.30f, 0.92f, 0.50f, 0.95f);
        frac = 1.0f;
        std::snprintf(right_buf, sizeof(right_buf), "COMPLETE");
    } else if (cs.state == 3) {
        accent = IM_COL32(255, 78, 72, 245);
        border_col = ImVec4(1.0f, 0.30f, 0.28f, 0.95f);
        frac = 1.0f;
        std::snprintf(right_buf, sizeof(right_buf), "INTERRUPTED");
    }

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleColor(ImGuiCol_Border, border_col);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    if (ImGui::Begin("##QuetzCastBar", nullptr, flags)) {
        PaintCurrentWindowBackdrop();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 wp = ImGui::GetWindowPos();
        const float pad_x = 8.0f;
        const float bw = w - pad_x * 2.0f;

        char left_buf[128];
        if (!cs.target.empty()) std::snprintf(left_buf, sizeof(left_buf), "%s -> %s", cs.name.c_str(), cs.target.c_str());
        else std::snprintf(left_buf, sizeof(left_buf), "%s", cs.name.c_str());

        const float ty = wp.y + 5.0f;
        const float rw = ImGui::CalcTextSize(right_buf).x;
        dl->PushClipRect(ImVec2(wp.x + pad_x, wp.y), ImVec2(wp.x + w - pad_x - rw - 6.0f, wp.y + h), true);
        AddTextOutlined(dl, ImVec2(wp.x + pad_x, ty), IM_COL32(246, 250, 255, 255), left_buf);
        dl->PopClipRect();
        AddTextOutlined(dl, ImVec2(wp.x + w - pad_x - rw, ty),
                        cs.state == 3 ? IM_COL32(255, 130, 125, 255) :
                        cs.state == 2 ? IM_COL32(140, 255, 175, 255) :
                                        IM_COL32(190, 225, 255, 255),
                        right_buf);

        const float by0 = wp.y + h - 15.0f;
        const float by1 = wp.y + h - 5.0f;
        ui_assets::DrawBar(dl, ImVec2(wp.x + pad_x, by0), ImVec2(wp.x + pad_x + bw, by1), frac, accent);
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 14.0f, 3.0f);
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

ImU32 ElementBorderColor(int elem) {
    switch (elem) {
        case 0: return IM_COL32(255, 74, 46, 255);   // Fire
        case 1: return IM_COL32(115, 228, 255, 255); // Ice
        case 2: return IM_COL32(62, 228, 108, 255);  // Wind
        case 3: return IM_COL32(218, 154, 42, 255);  // Earth
        case 4: return IM_COL32(218, 112, 255, 255); // Lightning
        case 5: return IM_COL32(46, 138, 255, 255);  // Water
        case 6: return IM_COL32(255, 248, 200, 255); // Light
        case 7: return IM_COL32(138, 42, 168, 255);  // Dark
        default: return IM_COL32(135, 145, 160, 225);
    }
}

const char* ElementName(int elem) {
    switch (elem) {
        case 0: return "Fire";
        case 1: return "Ice";
        case 2: return "Wind";
        case 3: return "Earth";
        case 4: return "Lightning";
        case 5: return "Water";
        case 6: return "Light";
        case 7: return "Dark";
        default: return nullptr;
    }
}

void RenderBuffBar() {
    if (!g_show_buffs.load(std::memory_order_relaxed)) return;

    std::vector<BuffEntry> buffs;
    double sync_t = 0.0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        buffs = g_buffs;
        sync_t = g_buffs_sync_time;
    }
    if (buffs.empty()) return;

    // Arrange longest/permanent on the left, shortest remaining time on the rightmost.
    std::stable_sort(buffs.begin(), buffs.end(), [](const BuffEntry& a, const BuffEntry& b) {
        const float ra = (a.remaining >= 0.0f) ? a.remaining : 1e9f;
        const float rb = (b.remaining >= 0.0f) ? b.remaining : 1e9f;
        if (ra != rb) return ra > rb;
        return a.id < b.id;
    });

    const ImGuiIO& io = ImGui::GetIO();
    const double now = ImGui::GetTime();
    const float elapsed = static_cast<float>(std::max(0.0, now - sync_t));
    const float y_pos = g_castbar_visible_this_frame ? 66.0f : 18.0f;
    const float bar_left = (g_bar_open_this_frame && g_bar_left_x > 100.0f)
                               ? g_bar_left_x
                               : (io.DisplaySize.x - 16.0f - 1134.0f);
    const float max_w = std::max(260.0f, std::min(920.0f, bar_left - 36.0f));

    ImFont* buff_font = ImGui::GetFont();
    if (!g_party_fonts.empty()) {
        const int fi = std::max(0, std::min(static_cast<int>(g_party_fonts.size()) - 1,
                                            g_party_font_idx.load(std::memory_order_relaxed)));
        if (g_party_fonts[fi].font) buff_font = g_party_fonts[fi].font;
    }
    const float font_sz = 22.0f;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;

    float cx = 20.0f;
    float cy = y_pos;
    const float pill_h = 48.0f;
    const float gap_x = 8.0f;
    const float gap_y = 8.0f;
    const float mouse_x = io.MousePos.x;
    const float mouse_y = io.MousePos.y;

    for (size_t i = 0; i < buffs.size(); ++i) {
        const auto& b = buffs[i];
        float rem = (b.remaining >= 0.0f) ? std::max(0.0f, b.remaining - elapsed) : -1.0f;
        char tbuf[24] = {};
        if (rem >= 0.0f) FormatShortTimer(rem, tbuf, sizeof(tbuf));

        char label[96];
        if (tbuf[0]) std::snprintf(label, sizeof(label), "%s %s", b.name.c_str(), tbuf);
        else std::snprintf(label, sizeof(label), "%s", b.name.c_str());

        const ImVec2 ts = buff_font->CalcTextSizeA(font_sz, FLT_MAX, 0.0f, label);
        ImTextureID elem_tex = ui_assets::GetElementIcon(b.element);
        const float icon_sz = 30.0f;
        const float icon_pad_l = 9.0f;
        const float icon_gap = 6.0f;
        const float pw = elem_tex
                             ? std::max(124.0f, icon_pad_l + icon_sz + icon_gap + ts.x + 14.0f)
                             : std::max(108.0f, ts.x + 28.0f);

        if (cx > 20.0f && cx + pw > 20.0f + max_w) {
            cx = 20.0f;
            cy += pill_h + gap_y;
        }

        const ImVec2 p0(cx, cy);
        const ImVec2 p1(cx + pw, cy + pill_h);

        const ImU32 border = ElementBorderColor(b.element);
        ImU32 bg;
        ImU32 fill = border;
        const ImU32 txt_col = IM_COL32(246, 242, 232, 255);
        int sheen_alpha = 26;

        if (b.is_debuff) {
            bg = IM_COL32(14, 14, 18, 246);     // Debuff: Obsidian Black
            sheen_alpha = 16;
        } else if (rem >= 0.0f && rem < 30.0f) {
            bg = IM_COL32(168, 28, 30, 234);    // < 30s: Crimson Red
        } else if (rem >= 0.0f && rem < 90.0f) {
            bg = IM_COL32(194, 152, 20, 236);   // < 1m30s: Amber Gold
        } else if (rem >= 0.0f && rem < 180.0f) {
            bg = IM_COL32(26, 134, 62, 234);    // < 3m: Emerald Green
        } else if (rem >= 0.0f && rem < 300.0f) {
            bg = IM_COL32(36, 108, 204, 234);   // < 5m: Azure Blue
        } else {
            bg = IM_COL32(14, 34, 78, 242);     // >= 5m or permanent: Deep Royal Sapphire
        }

        // Stylized gemstone pill: drop shadow, jewel base, top sheen, crystal facets, crest, filigree frame.
        dl->AddRectFilled(ImVec2(p0.x + 2.0f, p0.y + 2.0f), ImVec2(p1.x + 2.0f, p1.y + 2.0f),
                          IM_COL32(0, 0, 0, 125), 5.0f);
        dl->AddRectFilled(p0, p1, bg, 5.0f);
        dl->AddRectFilled(ImVec2(p0.x + 3.0f, p0.y + 2.0f),
                          ImVec2(p1.x - 3.0f, p0.y + pill_h * 0.44f),
                          IM_COL32(255, 255, 255, sheen_alpha), 4.0f);
        ui_assets::DrawGemSheen(dl,
                                ImVec2(p0.x + 2.0f, p0.y + 2.0f),
                                ImVec2(p1.x - 2.0f, p1.y - 2.0f),
                                IM_COL32(255, 255, 255, b.is_debuff ? 85 : 108));

        if (elem_tex) {
            const float iy = p0.y + (pill_h - icon_sz) * 0.5f + 1.5f;
            dl->AddImage(elem_tex,
                         ImVec2(p0.x + icon_pad_l, iy),
                         ImVec2(p0.x + icon_pad_l + icon_sz, iy + icon_sz));
        }

        const float text_x = elem_tex
                                 ? (p0.x + icon_pad_l + icon_sz + icon_gap)
                                 : (p0.x + (pw - ts.x) * 0.5f);
        const ImVec2 tpos(text_x, p0.y + (pill_h - ts.y) * 0.5f + 3.0f);
        const ImU32 outline = IM_COL32(0, 0, 0, 235);
        dl->AddText(buff_font, font_sz, ImVec2(tpos.x - 1.5f, tpos.y), outline, label);
        dl->AddText(buff_font, font_sz, ImVec2(tpos.x + 1.5f, tpos.y), outline, label);
        dl->AddText(buff_font, font_sz, ImVec2(tpos.x, tpos.y - 1.5f), outline, label);
        dl->AddText(buff_font, font_sz, ImVec2(tpos.x, tpos.y + 1.5f), outline, label);
        dl->AddText(buff_font, font_sz, ImVec2(tpos.x + 1.5f, tpos.y + 1.5f), outline, label);
        dl->AddText(buff_font, font_sz, tpos, txt_col, label);

        if (rem >= 0.0f && b.duration > 0.5f) {
            const float frac = std::max(0.0f, std::min(1.0f, rem / b.duration));
            const ImVec2 bp0(p0.x + 6.0f, p1.y - 6.5f);
            const ImVec2 bp1(p1.x - 6.0f, p1.y - 2.5f);
            dl->AddRectFilled(bp0, bp1, IM_COL32(10, 14, 22, 220), 2.0f);
            if (frac > 0.0f) {
                const float fx1 = bp0.x + (bp1.x - bp0.x) * frac;
                if (ImTextureID ftex = ui_assets::GetTexture(ui_assets::AssetId::BarFill)) {
                    dl->AddImage(ftex, bp0, ImVec2(fx1, bp1.y),
                                 ImVec2(0.0f, 0.0f), ImVec2(frac, 1.0f), fill);
                } else {
                    dl->AddRectFilled(bp0, ImVec2(fx1, bp1.y), fill, 2.0f);
                }
            }
        }

        if (ui_assets::HasAsset(ui_assets::AssetId::PillFrame)) {
            ui_assets::DrawPillFrame(dl, p0, p1, border);
        } else {
            dl->AddRect(ImVec2(p0.x + 2.0f, p0.y + 2.0f), ImVec2(p1.x - 2.0f, p1.y - 2.0f),
                        IM_COL32(0, 0, 0, 110), 4.0f, 0, 1.0f);
            dl->AddRect(p0, p1, border, 6.0f, 0, 3.0f);
        }

        if (mouse_x >= p0.x && mouse_x <= p1.x && mouse_y >= p0.y && mouse_y <= p1.y) {
            const char* en = ElementName(b.element);
            if (tbuf[0] && en) ImGui::SetTooltip("%s (%s remaining) [%s]", b.name.c_str(), tbuf, en);
            else if (tbuf[0]) ImGui::SetTooltip("%s (%s remaining)", b.name.c_str(), tbuf);
            else if (en) ImGui::SetTooltip("%s [%s]", b.name.c_str(), en);
            else ImGui::SetTooltip("%s", b.name.c_str());
        }

        cx += pw + gap_x;
    }
}

void RenderRecastBars() {
    if (!g_show_recasts.load(std::memory_order_relaxed)) return;

    std::vector<RecastEntry> active;
    double sync_t = 0.0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        sync_t = g_recasts_sync_time;
        const double elapsed = std::max(0.0, ImGui::GetTime() - sync_t);
        for (auto r : g_recasts) {
            r.remaining -= static_cast<float>(elapsed);
            if (r.remaining > 0.05f) {
                active.push_back(std::move(r));
            }
        }
    }
    if (active.empty()) return;

    std::sort(active.begin(), active.end(), [](const RecastEntry& a, const RecastEntry& b) {
        return a.remaining < b.remaining;
    });
    if (active.size() > 10) active.resize(10);

    const ImGuiIO& io = ImGui::GetIO();
    const bool menu_open = g_action_menu_open.load(std::memory_order_relaxed);
    const float bottom_y = (menu_open && g_action_menu_top_y > 120.0f)
                               ? (g_action_menu_top_y - 12.0f)
                               : (io.DisplaySize.y - 260.0f);
    const float w = 260.0f;

    ImGui::SetNextWindowPos(ImVec2(20.0f, bottom_y), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(w, 0.0f), ImGuiCond_Always);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 3.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.32f, 0.48f, 0.68f, 0.72f));

    if (ImGui::Begin("##QuetzRecasts", nullptr, flags)) {
        PaintCurrentWindowBackdrop();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 hpos = ImGui::GetCursorScreenPos();
        AddTextOutlined(dl, hpos, IM_COL32(238, 204, 122, 240), "RECASTS");
        ImGui::Dummy(ImVec2(w - 16.0f, ImGui::GetTextLineHeight()));

        // Shortest remaining sits at the bottom (closest to Action Menu).
        for (int i = static_cast<int>(active.size()) - 1; i >= 0; --i) {
            const auto& r = active[i];
            const float bar_h = 22.0f;
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const float bw = w - 16.0f;
            const ImVec2 p1(p0.x + bw, p0.y + bar_h);

            const float denom = std::max(r.total, std::max(1.0f, r.remaining));
            const float frac = std::max(0.0f, std::min(1.0f, r.remaining / denom));
            const bool is_ja = (r.kind == "ja");
            const ImU32 fill_col = is_ja ? IM_COL32(220, 152, 48, 210) : IM_COL32(52, 168, 225, 210);
            const ImU32 edge_col = is_ja ? IM_COL32(255, 222, 148, 235) : IM_COL32(180, 238, 248, 235);

            ui_assets::DrawBar(dl, p0, p1, frac, fill_col, IM_COL32(12, 18, 30, 228), edge_col);

            char tbuf[24];
            FormatShortTimer(r.remaining, tbuf, sizeof(tbuf));
            const float tw = ImGui::CalcTextSize(tbuf).x;

            dl->PushClipRect(ImVec2(p0.x + 6.0f, p0.y), ImVec2(p1.x - tw - 10.0f, p1.y), true);
            AddTextOutlined(dl, ImVec2(p0.x + 6.0f, p0.y + 4.0f), IM_COL32(246, 242, 232, 255), r.name.c_str());
            dl->PopClipRect();
            AddTextOutlined(dl, ImVec2(p1.x - tw - 6.0f, p0.y + 4.0f), IM_COL32(255, 236, 178, 255), tbuf);

            ImGui::Dummy(ImVec2(bw, bar_h));
        }
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 16.0f, 3.0f);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void RenderBattleLog() {
    if (!g_show_battle_log.load(std::memory_order_relaxed)) return;

    const double now = ImGui::GetTime();
    std::vector<BattleLogItem> items;
    float hold_sec = 2.0f;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        hold_sec = g_battle_log_hold_sec;
        auto it = g_battle_log.begin();
        while (it != g_battle_log.end()) {
            const bool expired = (it->ev.phase == 0)
                                     ? ((now - it->started_at) > 15.0)
                                     : ((now - it->resolved_at) > static_cast<double>(hold_sec));
            if (expired) it = g_battle_log.erase(it);
            else ++it;
        }
        items = g_battle_log;
    }
    if (items.empty()) return;

    const ImGuiIO& io = ImGui::GetIO();
    const float w = 500.0f;
    float center_x = io.DisplaySize.x * 0.5f;
    if (g_minimap_visible.load(std::memory_order_relaxed) && g_minimap_dock == 0) {
        // Sit neatly in the open space between bottom-left menu (~290px) and minimap left edge
        const float left_edge = 300.0f;
        const float right_edge = io.DisplaySize.x - 540.0f - 20.0f - 16.0f - 224.0f - 14.0f;
        if (right_edge - left_edge > 280.0f) {
            center_x = (left_edge + right_edge) * 0.5f;
        }
    }
    ImGui::SetNextWindowPos(ImVec2(center_x, io.DisplaySize.y - 24.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(w, 0.0f), ImGuiCond_Always);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs |
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 3.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.32f, 0.45f, 0.62f, 0.68f));

    if (ImGui::Begin("##QuetzBattleLog", nullptr, flags)) {
        PaintCurrentWindowBackdrop();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float bw = w - 16.0f;

        for (size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            const auto& ev = item.ev;

            float alpha = 1.0f;
            if (ev.phase != 0) {
                const float rem = hold_sec - static_cast<float>(now - item.resolved_at);
                if (rem < 0.35f) alpha = std::max(0.0f, std::min(1.0f, rem / 0.35f));
            }
            const int a255 = static_cast<int>(alpha * 255.0f);
            const ImU32 outline = IM_COL32(0, 0, 0, static_cast<int>(alpha * 235.0f));

            const float row_h = 26.0f;
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const ImVec2 p1(p0.x + bw, p0.y + row_h);

            const ImU32 bg = ev.is_enemy ? IM_COL32(42, 18, 20, static_cast<int>(alpha * 205.0f))
                                         : IM_COL32(16, 26, 38, static_cast<int>(alpha * 205.0f));
            const ImU32 bar_col = ev.is_enemy
                                      ? (ev.phase == 0 ? IM_COL32(255, 165, 55, a255) : IM_COL32(255, 82, 76, a255))
                                      : (ev.phase == 0 ? IM_COL32(85, 195, 255, a255) : IM_COL32(76, 235, 145, a255));

            dl->AddRectFilled(p0, p1, bg, 3.0f);
            dl->AddRectFilled(p0, ImVec2(p0.x + 3.0f, p1.y), bar_col, 1.5f);

            std::string left;
            left += ev.actor;
            if (ev.phase == 0) left += " > ";
            else if (ev.phase == 2) left += " X ";
            else left += " - ";
            left += ev.action;
            if (!ev.target.empty()) {
                left += " -> ";
                left += ev.target;
            }

            std::string right;
            ImU32 right_col = IM_COL32(220, 230, 245, a255);
            if (ev.phase == 0) {
                const bool pulse = (static_cast<int>(now * 4.0) % 2) == 0;
                right = "READYING";
                right_col = ev.is_enemy
                                ? IM_COL32(255, pulse ? 215 : 155, 75, a255)
                                : IM_COL32(120, pulse ? 235 : 190, 255, a255);
            } else if (ev.phase == 2) {
                right = "INTERRUPTED";
                right_col = IM_COL32(255, 95, 90, a255);
            } else {
                right = ev.effect;
                if (right.find("HP") != std::string::npos) right_col = IM_COL32(105, 255, 145, a255);
                else if (right.find("dmg") != std::string::npos || right.find("MB ") != std::string::npos) right_col = IM_COL32(255, 130, 95, a255);
                else if (right.find("Miss") != std::string::npos || right.find("Resisted") != std::string::npos || right.find("No effect") != std::string::npos) right_col = IM_COL32(225, 215, 135, a255);
                else right_col = IM_COL32(120, 225, 255, a255);
            }

            const float rw = right.empty() ? 0.0f : ImGui::CalcTextSize(right.c_str()).x;
            const float ty = p0.y + 6.0f;

            dl->PushClipRect(ImVec2(p0.x + 8.0f, p0.y), ImVec2(p1.x - rw - 14.0f, p1.y), true);
            AddTextOutlined(dl, ImVec2(p0.x + 8.0f, ty), IM_COL32(244, 248, 255, a255), left.c_str(), outline);
            dl->PopClipRect();

            if (!right.empty()) {
                AddTextOutlined(dl, ImVec2(p1.x - rw - 8.0f, ty), right_col, right.c_str(), outline);
            }

            ImGui::Dummy(ImVec2(bw, row_h));
        }
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 16.0f, 3.0f);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void RenderMinimap() {
    if (!g_minimap_visible.load(std::memory_order_relaxed)) return;

    MapState ms;
    std::vector<EntityInfo> entities;
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    uint32_t tid = 0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        ms = g_map_state;
        entities = g_entities;
        px = g_player_x;
        py = g_player_y;
        pz = g_player_z;
        tid = EffectiveTargetIdLocked();
    }
    if (ms.zone_id <= 0 && entities.empty()) return;

    // Live 60 FPS exact projection using map.ini (with fallback to Lua state)
    ffxi_map::MapProjection proj;
    const bool has_proj = ffxi_map::ProjectPlayer(ms.zone_id, ms.map_id, px, py, pz, proj);
    const int active_map_id = has_proj ? proj.map_id : ms.map_id;
    const float player_u = has_proj ? proj.player_u : ms.player_u;
    const float player_v = has_proj ? proj.player_v : ms.player_v;
    const float uv_yalm_x = has_proj ? proj.uv_per_yalm_x : ms.uv_per_yalm_x;
    const float uv_yalm_y = has_proj ? proj.uv_per_yalm_y : ms.uv_per_yalm_y;

    const ImGuiIO& io = ImGui::GetIO();
    const float map_sz = std::max(140.0f, std::min(360.0f, g_minimap_size));
    const float pad = 6.0f;
    const float win_sz = map_sz + pad * 2.0f;
    const float radius = map_sz * 0.5f;

    ImVec2 anchor(io.DisplaySize.x - 18.0f, 18.0f);
    ImVec2 pivot(1.0f, 0.0f);
    if (g_minimap_dock == 0) {
        anchor = ImVec2(io.DisplaySize.x - 540.0f - 20.0f - 16.0f, io.DisplaySize.y - 24.0f);
        pivot = ImVec2(1.0f, 1.0f);
    } else if (g_minimap_dock == 1) {
        anchor = ImVec2(io.DisplaySize.x - 20.0f, io.DisplaySize.y - 24.0f - 390.0f);
        pivot = ImVec2(1.0f, 1.0f);
    } else if (g_minimap_dock == 3 && g_minimap_pos_x >= 0.0f && g_minimap_pos_y >= 0.0f) {
        anchor = ImVec2(std::min(io.DisplaySize.x - 40.0f, std::max(0.0f, g_minimap_pos_x)),
                        std::min(io.DisplaySize.y - 40.0f, std::max(0.0f, g_minimap_pos_y)));
        pivot = ImVec2(0.0f, 0.0f);
    }

    ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, pivot);
    ImGui::SetNextWindowSize(ImVec2(win_sz, win_sz), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;

    if (ImGui::Begin("##QuetzMinimap", nullptr, flags)) {
        const ImVec2 win_pos = ImGui::GetWindowPos();
        const ImVec2 p0(win_pos.x + pad, win_pos.y + pad);
        const ImVec2 p1(p0.x + map_sz, p0.y + map_sz);
        const ImVec2 ctr(p0.x + radius, p0.y + radius);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // Reserve interactive area first (drag, scroll zoom, click dot, double-click -> Full Map)
        ImGui::SetCursorScreenPos(p0);
        ImGui::InvisibleButton("##MmCanvas", ImVec2(map_sz, map_sz));
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        const bool canvas_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        if (hovered) {
            if (io.MouseWheel != 0.0f) {
                g_minimap_zoom = std::max(1.0f, std::min(8.0f, g_minimap_zoom + io.MouseWheel * 0.35f));
            }
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                ui_main_menu::OpenPanel("map");
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 4.0f)) {
                g_minimap_dock = 3;
                g_minimap_pos_x = win_pos.x + io.MouseDelta.x;
                g_minimap_pos_y = win_pos.y + io.MouseDelta.y;
            }
        }

        const int alpha_u8 = static_cast<int>(std::max(0.25f, std::min(1.0f, g_minimap_opacity)) * 255.0f);
        const float half_span = 0.5f / std::max(1.0f, g_minimap_zoom);
        const float fx = std::cos(ms.heading);
        const float fy = -std::sin(ms.heading);
        const float rx = -fy;
        const float ry = fx;

        int tw = 0, th = 0;
        void* tex = ffxi_map::GetMapTexture(ms.zone_id, active_map_id, &tw, &th);
        const ImU32 map_tint = IM_COL32(255, 255, 255, alpha_u8);
        const ImU32 bg_col = IM_COL32(10, 15, 24, std::min(245, alpha_u8));

        if (g_minimap_circular) {
            // Subtle outer shadow bezel
            dl->AddCircleFilled(ctr, radius + 3.0f, IM_COL32(0, 0, 0, 165), 48);
            dl->AddCircleFilled(ctr, radius, bg_col, 48);

            if (tex) {
                constexpr int kSegs = 48;
                constexpr float kTwoPi = 6.28318530718f;
                dl->PushTextureID(reinterpret_cast<ImTextureID>(tex));
                const ImDrawIdx base_idx = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
                dl->PrimReserve(kSegs * 3, kSegs + 1);
                dl->PrimWriteVtx(ctr, ImVec2(player_u, player_v), map_tint);
                for (int i = 0; i < kSegs; ++i) {
                    const float a = (static_cast<float>(i) / static_cast<float>(kSegs)) * kTwoPi;
                    const float ca = std::cos(a);
                    const float sa = std::sin(a);
                    const ImVec2 pos(ctr.x + ca * radius, ctr.y + sa * radius);
                    float du = ca * half_span;
                    float dv = sa * half_span;
                    if (g_minimap_rotate) {
                        const float rdu = (rx * ca - fx * sa) * half_span;
                        const float rdv = (ry * ca - fy * sa) * half_span;
                        du = rdu;
                        dv = rdv;
                    }
                    dl->PrimWriteVtx(pos, ImVec2(player_u + du, player_v + dv), map_tint);
                }
                for (int i = 0; i < kSegs; ++i) {
                    dl->PrimWriteIdx(base_idx);
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(base_idx + 1 + i));
                    dl->PrimWriteIdx(static_cast<ImDrawIdx>(base_idx + 1 + ((i + 1) % kSegs)));
                }
                dl->PopTextureID();
            } else {
                const float px_per_yalm = map_sz / (100.0f / std::max(1.0f, g_minimap_zoom * 0.5f));
                for (float r_y : { 15.0f, 30.0f, 50.0f }) {
                    const float rr = r_y * px_per_yalm;
                    if (rr < radius) dl->AddCircle(ctr, rr, IM_COL32(75, 125, 175, 95), 40, 1.0f);
                }
                dl->AddLine(ImVec2(ctr.x - radius, ctr.y), ImVec2(ctr.x + radius, ctr.y), IM_COL32(75, 125, 175, 70), 1.0f);
                dl->AddLine(ImVec2(ctr.x, ctr.y - radius), ImVec2(ctr.x, ctr.y + radius), IM_COL32(75, 125, 175, 70), 1.0f);
            }
        } else {
            dl->PushClipRect(p0, p1, true);
            dl->AddRectFilled(p0, p1, bg_col, 4.0f);
            if (tex) {
                if (!g_minimap_rotate) {
                    dl->AddImage(reinterpret_cast<ImTextureID>(tex), p0, p1,
                                 ImVec2(player_u - half_span, player_v - half_span),
                                 ImVec2(player_u + half_span, player_v + half_span),
                                 map_tint);
                } else {
                    const float corners[4][2] = { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
                    ImVec2 uvs[4];
                    for (int k = 0; k < 4; ++k) {
                        const float sx = corners[k][0];
                        const float sy = corners[k][1];
                        uvs[k] = ImVec2(player_u + (rx * sx - fx * sy) * half_span,
                                        player_v + (ry * sx - fy * sy) * half_span);
                    }
                    dl->AddImageQuad(reinterpret_cast<ImTextureID>(tex),
                                     p0, ImVec2(p1.x, p0.y), p1, ImVec2(p0.x, p1.y),
                                     uvs[0], uvs[1], uvs[2], uvs[3], map_tint);
                }
            } else {
                const float px_per_yalm = map_sz / (100.0f / std::max(1.0f, g_minimap_zoom * 0.5f));
                for (float r_y : { 15.0f, 30.0f, 50.0f }) {
                    dl->AddCircle(ctr, r_y * px_per_yalm, IM_COL32(75, 125, 175, 95), 40, 1.0f);
                }
                dl->AddLine(ImVec2(p0.x, ctr.y), ImVec2(p1.x, ctr.y), IM_COL32(75, 125, 175, 70), 1.0f);
                dl->AddLine(ImVec2(ctr.x, p0.y), ImVec2(ctr.x, p1.y), IM_COL32(75, 125, 175, 70), 1.0f);
            }
            dl->PopClipRect();
        }

        auto world_to_mm = [&](float ex, float ey) -> ImVec2 {
            const float du = (ex - px) * uv_yalm_x;
            const float dv = (ey - py) * uv_yalm_y;
            float ox = (du / half_span) * radius;
            float oy = (dv / half_span) * radius;
            if (g_minimap_rotate) {
                const float rox = ox * rx + oy * ry;
                const float roy = -(ox * fx + oy * fy);
                ox = rox;
                oy = roy;
            }
            return ImVec2(ctr.x + ox, ctr.y + oy);
        };

        // Entity dots (layer-filtered + floor-filtered via map.ini AABBs)
        const ImVec2 mouse_pos = io.MousePos;
        uint32_t click_id = 0;
        float best_d2 = 10.0f * 10.0f;
        const float max_r2 = (radius - 4.0f) * (radius - 4.0f);

        for (const auto& e : entities) {
            if (e.kind == EntityKind::Self) continue;
            if ((e.kind == EntityKind::Party || e.kind == EntityKind::Player) && !g_minimap_show_pc) continue;
            if (e.kind == EntityKind::Npc && !g_minimap_show_npc) continue;
            if (e.kind == EntityKind::Enemy && !g_minimap_show_mob) continue;
            if (!ffxi_map::IsEntityOnMap(ms.zone_id, active_map_id, e.x, e.y, e.z, pz)) continue;

            const ImVec2 pt = world_to_mm(e.x, e.y);
            if (g_minimap_circular) {
                const float dx = pt.x - ctr.x;
                const float dy = pt.y - ctr.y;
                if (dx * dx + dy * dy > max_r2) continue;
            } else {
                if (pt.x < p0.x + 3.0f || pt.x > p1.x - 3.0f || pt.y < p0.y + 3.0f || pt.y > p1.y - 3.0f) continue;
            }

            ImU32 col = IM_COL32(130, 232, 130, 245);
            float rad = 3.0f;
            if (e.kind == EntityKind::Party) { col = IM_COL32(80, 225, 255, 255); rad = 3.8f; }
            else if (e.kind == EntityKind::Enemy) {
                col = (e.claim_id != 0) ? IM_COL32(255, 165, 50, 255) : IM_COL32(255, 78, 78, 250);
                rad = 3.4f;
            } else if (e.kind == EntityKind::Player) {
                col = IM_COL32(225, 235, 255, 230);
                rad = 2.8f;
            }

            dl->AddCircleFilled(pt, rad + 1.1f, IM_COL32(0, 0, 0, 215), 10);
            dl->AddCircleFilled(pt, rad, col, 10);
            if (tid != 0 && e.id == tid) {
                const float pulse = 6.2f + 1.4f * std::sin(static_cast<float>(ImGui::GetTime() * 5.0));
                dl->AddCircle(pt, pulse, IM_COL32(255, 232, 75, 255), 16, 1.8f);
            }
            if (canvas_clicked) {
                const float dx = mouse_pos.x - pt.x;
                const float dy = mouse_pos.y - pt.y;
                const float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) { best_d2 = d2; click_id = e.id; }
            }
        }
        if (click_id != 0) QueueLockTarget(click_id);

        // Player facing chevron at center
        const float afx = g_minimap_rotate ? 0.0f : fx;
        const float afy = g_minimap_rotate ? -1.0f : fy;
        const float arx = g_minimap_rotate ? 1.0f : rx;
        const float ary = g_minimap_rotate ? 0.0f : ry;
        const ImVec2 tip(ctr.x + afx * 8.0f, ctr.y + afy * 8.0f);
        const ImVec2 b_l(ctr.x - afx * 5.5f + arx * 4.8f, ctr.y - afy * 5.5f + ary * 4.8f);
        const ImVec2 b_r(ctr.x - afx * 5.5f - arx * 4.8f, ctr.y - afy * 5.5f - ary * 4.8f);
        dl->AddTriangleFilled(tip, b_l, b_r, IM_COL32(255, 255, 255, 255));
        dl->AddTriangle(tip, b_l, b_r, IM_COL32(10, 14, 22, 255), 1.5f);

        // Ornate Aht Urhgan brass astrolabe rim bezel & compass labels
        const bool has_bezel = g_minimap_circular && ui_assets::HasAsset(ui_assets::AssetId::MinimapBezel);
        if (has_bezel) {
            ui_assets::DrawMinimapBezel(dl, ctr, radius, IM_COL32(255, 248, 232, 252));
        } else if (g_minimap_circular) {
            dl->AddCircle(ctr, radius, IM_COL32(198, 162, 84, 225), 48, 2.0f);
            dl->AddCircle(ctr, radius + 2.0f, IM_COL32(12, 18, 28, 210), 48, 1.5f);
        } else {
            dl->AddRect(p0, p1, IM_COL32(198, 162, 84, 225), 4.0f, 0, 1.8f);
        }

        const char* c_lbl[4] = { "N", "E", "S", "W" };
        const float c_dir[4][2] = { { 0.0f, -1.0f }, { 1.0f, 0.0f }, { 0.0f, 1.0f }, { -1.0f, 0.0f } };
        for (int i = 0; i < 4; ++i) {
            float ox = c_dir[i][0];
            float oy = c_dir[i][1];
            if (g_minimap_rotate) {
                const float rox = ox * rx + oy * ry;
                const float roy = -(ox * fx + oy * fy);
                ox = rox;
                oy = roy;
            }
            const float rr = has_bezel ? (radius - 14.0f) : (g_minimap_circular ? (radius - 9.0f) : (radius - 10.0f));
            const ImVec2 lp(ctr.x + ox * rr - 3.5f, ctr.y + oy * rr - 6.5f);
            const ImU32 lcol = (i == 0) ? IM_COL32(255, 222, 118, 255) : IM_COL32(228, 216, 186, 215);
            AddTextOutlined(dl, lp, lcol, c_lbl[i]);
        }

        // Compact position pill at bottom center of rim
        char pos_lbl[32];
        if (!ms.pos_text.empty()) {
            std::snprintf(pos_lbl, sizeof(pos_lbl), "%s", ms.pos_text.c_str());
        } else if (!ms.zone_name.empty()) {
            std::snprintf(pos_lbl, sizeof(pos_lbl), "%.12s", ms.zone_name.c_str());
        } else {
            std::snprintf(pos_lbl, sizeof(pos_lbl), "Zone %d", ms.zone_id);
        }
        const ImVec2 tsz = ImGui::CalcTextSize(pos_lbl);
        const ImVec2 pill_c(ctr.x, p1.y - 8.0f);
        dl->AddRectFilled(ImVec2(pill_c.x - tsz.x * 0.5f - 6.0f, pill_c.y - tsz.y * 0.5f - 2.0f),
                          ImVec2(pill_c.x + tsz.x * 0.5f + 6.0f, pill_c.y + tsz.y * 0.5f + 2.0f),
                          IM_COL32(8, 12, 20, 215), 6.0f);
        dl->AddRect(ImVec2(pill_c.x - tsz.x * 0.5f - 6.0f, pill_c.y - tsz.y * 0.5f - 2.0f),
                    ImVec2(pill_c.x + tsz.x * 0.5f + 6.0f, pill_c.y + tsz.y * 0.5f + 2.0f),
                    IM_COL32(95, 145, 205, 175), 6.0f, 0, 1.0f);
        dl->AddText(ImVec2(pill_c.x - tsz.x * 0.5f, pill_c.y - tsz.y * 0.5f),
                    IM_COL32(180, 228, 255, 255), pos_lbl);

        // Hover-only micro control strip at top
        if (hovered || ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
            ImGui::SetCursorScreenPos(ImVec2(ctr.x - 56.0f, p0.y + 18.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.10f, 0.16f, 0.85f));
            if (ImGui::SmallButton("-##MmZmDn")) g_minimap_zoom = std::max(1.0f, g_minimap_zoom - 0.5f);
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::SmallButton("+##MmZmUp")) g_minimap_zoom = std::min(8.0f, g_minimap_zoom + 0.5f);
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::SmallButton(g_minimap_circular ? "[]##MmShp" : "O##MmShp")) g_minimap_circular = !g_minimap_circular;
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::SmallButton("Map##MmFull")) ui_main_menu::OpenPanel("map");
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void AppendLogLine(const char* line, void* user) {
    auto* lines = reinterpret_cast<std::vector<std::string>*>(user);
    if (line && lines) lines->emplace_back(line);
}

void RenderDiagnosticsWindow() {
    if (!g_visible.load(std::memory_order_relaxed)) return;

    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(540.0f, 540.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(32.0f, 115.0f), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("QuetzUI Control & Diagnostics##QuetzDiag", &open)) {
        PaintCurrentWindowBackdrop();
        QuetzHookSnapshot hs{};
        QuetzDiagSnapshot fd{};
        QuetzCameraSnapshot cam{};
        if (g_host) {
            if (g_host->get_hook_status) g_host->get_hook_status(&hs);
            if (g_host->get_ffxi_diag) g_host->get_ffxi_diag(&fd);
            if (g_host->get_camera_matrices) g_host->get_camera_matrices(&cam);
        }
        const ImGuiIO& io = ImGui::GetIO();

        ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f),
                           "QuetzUI M3.5 (Hot-Reload)  |  FPS: %.1f", io.Framerate);
        ImGui::SameLine(ImGui::GetWindowWidth() - 140.0f);
        if (ImGui::SmallButton("Hot-Reload UI DLL")) {
            if (g_host && g_host->request_hotreload) g_host->request_hotreload();
        }
        ImGui::Separator();

        bool qmode = g_quetz_mode.load(std::memory_order_relaxed);
        if (qmode) ImGui::PushStyleColor(ImGuiCol_CheckMark, ImVec4(0.35f, 1.0f, 0.55f, 1.0f));
        if (ImGui::Checkbox("QuetzUI Mode [F10]  (Hide Native UI + Intercept Controller)", &qmode)) {
            SetQuetzMode(qmode);
        }
        if (qmode) ImGui::PopStyleColor();
        if (g_in_event.load(std::memory_order_relaxed)) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.30f, 1.0f), "[Event Pause]");
        }
        ImGui::TextDisabled("F10: Mode | F9: Diag | F8: Pin Bar | F7: Targets | F6: Party | Enter/Confirm: Target Menu");

        if (ImGui::CollapsingHeader("Targeting & Camera Projection", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool tl = g_target_list_visible.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Nearby Targets [F7]", &tl)) g_target_list_visible.store(tl, std::memory_order_relaxed);
            ImGui::SameLine();
            bool pl = g_party_list_visible.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Party List [F6]", &pl)) g_party_list_visible.store(pl, std::memory_order_relaxed);
            ImGui::SameLine();
            bool th = g_show_target_hud.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Reticle & Plate", &th)) g_show_target_hud.store(th, std::memory_order_relaxed);
            ImGui::SameLine();
            if (ImGui::SmallButton("Open Target Menu") && HasTarget()) OpenTargetMenu();
            ImGui::SameLine();
            if (ImGui::SmallButton("Main Menu [- / F5]")) ui_main_menu::Toggle();

            float px = 0, py = 0, pz = 0;
            size_t ent_cnt = 0, n_sp = 0, n_ja = 0, n_ws = 0, n_it = 0, n_tr = 0;
            {
                std::lock_guard<std::mutex> lock(g_data_mutex);
                px = g_player_x; py = g_player_y; pz = g_player_z;
                ent_cnt = g_entities.size();
                n_sp = g_learned.spells.size();
                n_ja = g_learned.job_abilities.size();
                n_ws = g_learned.weapon_skills.size();
                n_it = g_learned.items.size();
                n_tr = g_learned.trusts.size();
            }
            float sx = 0, sy = 0; bool behind = false;
            WorldToScreen(px, py, pz, cam, io.DisplaySize.x, io.DisplaySize.y, sx, sy, behind);
            ImGui::Text("Cam: %s (%llu) | Entities: %zu | Learned: %zu Sp, %zu JA, %zu WS, %zu Item, %zu Trust",
                        cam.valid ? "VALID" : "waiting",
                        static_cast<unsigned long long>(cam.update_count),
                        ent_cnt, n_sp, n_ja, n_ws, n_it, n_tr);
            if (cam.valid) {
                ImGui::Text("Player (%.1f, %.1f, %.1f) -> screen (%.0f, %.0f) %s | v22=%.2f p22=%.2f",
                            px, py, pz, sx, sy, behind ? "[BEHIND]" : "", cam.view._22, cam.proj._22);
            }
            ImGui::Checkbox("Invert Y", &g_invert_y);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130.0f);
            ImGui::SliderFloat("Height Offset", &g_height_offset, -3.0f, 4.0f, "%.2f");

            if (!g_party_fonts.empty()) {
                int cur_fi = std::max(0, std::min(static_cast<int>(g_party_fonts.size()) - 1,
                                                  g_party_font_idx.load(std::memory_order_relaxed)));
                ImGui::SetNextItemWidth(220.0f);
                if (ImGui::BeginCombo("Party Font", g_party_fonts[cur_fi].name.c_str())) {
                    for (int i = 0; i < static_cast<int>(g_party_fonts.size()); ++i) {
                        const bool is_sel = (i == cur_fi);
                        if (ImGui::Selectable(g_party_fonts[i].name.c_str(), is_sel)) {
                            g_party_font_idx.store(i, std::memory_order_relaxed);
                        }
                        if (is_sel) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("(//quetz partyfont 1-%zu)", g_party_fonts.size());
            }
        }

        if (ImGui::CollapsingHeader("Controller Intercept (xinput1_3.dll)")) {
            ImGui::Text("Hook: %s | Connected: %s | Polls: %llu | Raw: 0x%04X LT:%u RT:%u",
                        g_pad.hooked ? "ACTIVE" : "inactive",
                        g_pad.connected ? "YES" : "no",
                        static_cast<unsigned long long>(g_pad.call_count),
                        g_pad.raw.buttons, g_pad.raw.left_trigger, g_pad.raw.right_trigger);

            if (g_host) {
                bool cb = (g_host->controller_get_confirm_is_b && g_host->controller_get_confirm_is_b() != 0);
                if (ImGui::Checkbox("Swap A/B (Confirm = B, Cancel = A)", &cb) && g_host->controller_set_confirm_is_b) {
                    g_host->controller_set_confirm_is_b(cb ? 1 : 0);
                }
                ImGui::SameLine();
                bool pt = (g_host->controller_get_pass_thumbs && g_host->controller_get_pass_thumbs() != 0);
                if (ImGui::Checkbox("Pass L3/R3", &pt) && g_host->controller_set_pass_thumbs) {
                    g_host->controller_set_pass_thumbs(pt ? 1 : 0);
                }
            }
        }

        if (ImGui::CollapsingHeader("Combat & Status HUD", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool sb = g_show_buffs.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Buffs & Timers", &sb)) g_show_buffs.store(sb, std::memory_order_relaxed);
            ImGui::SameLine();
            bool sr = g_show_recasts.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Recast Bars", &sr)) g_show_recasts.store(sr, std::memory_order_relaxed);
            ImGui::SameLine();
            bool sc = g_show_castbar.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Cast Bar", &sc)) g_show_castbar.store(sc, std::memory_order_relaxed);
            ImGui::SameLine();
            bool sl = g_show_battle_log.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Battle Log", &sl)) g_show_battle_log.store(sl, std::memory_order_relaxed);

            float hold = GetBattleLogHoldSeconds();
            ImGui::SetNextItemWidth(160.0f);
            if (ImGui::SliderFloat("Battle Log Hold (sec)", &hold, 0.5f, 10.0f, "%.1fs")) {
                SetBattleLogHoldSeconds(hold);
            }

            ImGui::Separator();
            bool mm = g_minimap_visible.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Show Minimap [F4]", &mm)) g_minimap_visible.store(mm, std::memory_order_relaxed);
            ImGui::SameLine();
            ImGui::Checkbox("Circle", &g_minimap_circular);
            ImGui::SameLine();
            ImGui::Checkbox("Rotate", &g_minimap_rotate);
            ImGui::SameLine();
            ImGui::Checkbox("PC", &g_minimap_show_pc);
            ImGui::SameLine();
            ImGui::Checkbox("NPC", &g_minimap_show_npc);
            ImGui::SameLine();
            ImGui::Checkbox("Mob", &g_minimap_show_mob);

            ImGui::RadioButton("Top-Right", &g_minimap_dock, 2);
            ImGui::SameLine();
            ImGui::RadioButton("Left of Party", &g_minimap_dock, 0);
            ImGui::SameLine();
            ImGui::RadioButton("Above Party", &g_minimap_dock, 1);
            ImGui::SameLine();
            ImGui::RadioButton("Free Drag", &g_minimap_dock, 3);

            ImGui::SetNextItemWidth(130.0f);
            ImGui::SliderFloat("Size##MmSz", &g_minimap_size, 140.0f, 360.0f, "%.0fpx");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("Zoom##MmZm", &g_minimap_zoom, 1.0f, 8.0f, "%.1fx");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f);
            ImGui::SliderFloat("Alpha##MmOp", &g_minimap_opacity, 0.30f, 1.0f, "%.2f");
            {
                MapState ms_d;
                {
                    std::lock_guard<std::mutex> lock(g_data_mutex);
                    ms_d = g_map_state;
                }
                const bool has_tex = (ffxi_map::GetMapTexture(ms_d.zone_id, ms_d.map_id) != nullptr);
                ImGui::TextDisabled("Map: %s | z=%d m=%d %s | src=%s",
                                    ffxi_map::GetStatusText().c_str(),
                                    ms_d.zone_id, ms_d.map_id, ms_d.pos_text.c_str(),
                                    has_tex ? ffxi_map::GetCurrentMapSource() : "Radar");
            }
        }

        if (ImGui::CollapsingHeader("Macro Bar Controls", ImGuiTreeNodeFlags_DefaultOpen)) {
            bool pinned = g_bar_pinned.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Pin Top Macro Bar [F8]", &pinned)) g_bar_pinned.store(pinned, std::memory_order_relaxed);
            ImGui::SameLine();
            bool direct = g_pinned_bar_direct_dpad.load(std::memory_order_relaxed);
            if (ImGui::Checkbox("Pinned Bar Direct D-Pad", &direct)) g_pinned_bar_direct_dpad.store(direct, std::memory_order_relaxed);

            if (ImGui::Button("<##PrevSet")) CycleSet(-1);
            ImGui::SameLine();
            ImGui::Text("Set %d / %d", g_active_set + 1, kNumSets);
            ImGui::SameLine();
            if (ImGui::Button(">##NextSet")) CycleSet(1);
            ImGui::SameLine(0.0f, 18.0f);
            ImGui::RadioButton("CTRL (LT)", &g_active_palette, 0);
            ImGui::SameLine();
            ImGui::RadioButton("ALT (RT)", &g_active_palette, 1);

            if (ImGui::Button("Assign Action...")) g_picker_open = true;
            ImGui::SameLine();
            if (ImGui::Button("Refresh Learned")) PushCommand("quetz refreshactions");
            ImGui::SameLine();
            if (ImGui::Button("Reload bars.lua")) PushCommand("quetz reloadbars");
        }

        if (ImGui::CollapsingHeader("Renderer & FFXiMain.dll")) {
            char menu_buf[32] = {};
            if (g_host && g_host->get_active_menu) g_host->get_active_menu(menu_buf, sizeof(menu_buf));
            ImGui::Text("Device: 0x%08X | XIris: %s | WndProc: %s",
                        static_cast<unsigned>(hs.device_addr),
                        fd.xiris_loaded ? "YES" : "no",
                        (g_host && g_host->input_is_installed && g_host->input_is_installed()) ? "Active" : "Inactive");
            ImGui::Text("pGameMenu: 0x%08X (%s) | pHideUI: 0x%08X (%s)",
                        static_cast<unsigned>(fd.p_game_menu),
                        menu_buf[0] ? menu_buf : "none",
                        static_cast<unsigned>(fd.p_interface_hidden),
                        (g_host && g_host->is_native_ui_hidden && g_host->is_native_ui_hidden()) ? "HIDDEN" : "VISIBLE");
        }

        if (ImGui::CollapsingHeader("Log (data/quetzui.log)")) {
            ImGui::BeginChild("##LogScroll", ImVec2(0.0f, 110.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
            std::vector<std::string> lines;
            if (g_host && g_host->get_recent_logs) g_host->get_recent_logs(AppendLogLine, &lines);
            for (const auto& l : lines) ImGui::TextUnformatted(l.c_str());
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
        }
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 20.0f, 4.0f);
    }
    ImGui::End();

    if (!open) g_visible.store(false, std::memory_order_relaxed);
}

void RenderActionBar() {
    if (!g_bar_open_this_frame) {
        g_bar_left_x = 0.0f;
        g_bar_bottom_y = 0.0f;
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 16.0f, 10.0f),
                            ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;

    std::array<BarSlot, kNumSlots> slots;
    int book_idx = 0;
    std::string book_name;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        slots = g_book[g_active_set].palettes[g_active_palette];
        book_idx = g_books_meta.active_book;
        if (book_idx >= 0 && book_idx < kNumBooks) book_name = g_books_meta.names[book_idx];
    }
    if (book_name.empty()) book_name = "Book " + std::to_string(book_idx + 1);

    const int pal = g_active_palette;
    const int sel = g_selected_slot[pal];
    const ImVec4 accent = (pal == 0) ? ImVec4(0.35f, 0.72f, 1.00f, 1.0f) : ImVec4(1.00f, 0.78f, 0.30f, 1.0f);
    const ImU32 accent_u32 = (pal == 0) ? IM_COL32(115, 212, 255, 255) : IM_COL32(255, 212, 92, 255);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
    if (ImGui::Begin("##QuetzTopMacroBar", nullptr, flags)) {
        if (g_macro_font) {
            ImGui::PushFont(g_macro_font);
        } else {
            ImGui::SetWindowFontScale(1.0f);
        }
        {
            const ImVec2 bwp = ImGui::GetWindowPos();
            const ImVec2 bws = ImGui::GetWindowSize();
            g_bar_left_x = bwp.x;
            g_bar_bottom_y = bwp.y + bws.y;
        }
        PaintCurrentWindowBackdrop();
        ImDrawList* bdl = ImGui::GetWindowDrawList();
        ImGui::TextColored(accent, pal == 0 ? "[CTRL / LT]" : "[ALT / RT]");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.94f, 0.82f, 0.48f, 1.0f), "[Book %d: %s]", book_idx + 1, book_name.c_str());
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.95f, 0.92f, 0.84f, 1.0f), "Set %d/%d", g_active_set + 1, kNumSets);
        ImGui::SameLine();
        if (g_bar_dpad_active) {
            ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.55f, 1.0f), "| [D-PAD ACTIVE]");
        } else if (g_quetz_mode.load(std::memory_order_relaxed)) {
            ImGui::TextDisabled("| [Hold LT/RT for D-Pad]");
        } else {
            ImGui::TextDisabled("| Pinned (Standby)");
        }

        for (int i = 0; i < kNumSlots; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 5.0f);
            const auto& slot = slots[i];
            const bool is_sel = (i == sel);

            ImGui::PushID(i);
            if (is_sel) {
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
                ImGui::PushStyleColor(ImGuiCol_Border, accent);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.36f, 0.56f, 0.96f));
            } else if (slot.command.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.10f, 0.18f, 0.72f));
            }

            if (ImGui::Button("##slot", ImVec2(102.0f, 54.0f))) {
                g_selected_slot[pal] = i;
                if (!slot.command.empty()) PushCommand(slot.command);
            }
            const ImVec2 bmin = ImGui::GetItemRectMin();
            const ImVec2 bmax = ImGui::GetItemRectMax();
            const float bw = bmax.x - bmin.x;

            // Draw subtle gemstone facet sheen UNDERNEATH the text so labels stay razor-sharp.
            if (!slot.command.empty() || is_sel) {
                ui_assets::DrawGemSheen(bdl, bmin, bmax,
                                        IM_COL32(255, 255, 255, is_sel ? 85 : 48));
            }

            const char* key_lbl = SlotKeyLabel(i);
            const char* act_lbl = slot.label.empty() ? "-" : slot.label.c_str();
            const ImVec2 ksz = ImGui::CalcTextSize(key_lbl);
            const ImVec2 asz = ImGui::CalcTextSize(act_lbl);

            bdl->PushClipRect(ImVec2(bmin.x + 4.0f, bmin.y + 2.0f),
                              ImVec2(bmax.x - 4.0f, bmax.y - 2.0f), true);
            const ImU32 key_col = is_sel ? accent_u32 : IM_COL32(236, 206, 134, 245);
            AddTextStrongOutlined(bdl,
                                  ImVec2(bmin.x + (bw - ksz.x) * 0.5f, bmin.y + 6.0f),
                                  key_col, key_lbl);
            const float act_x = (asz.x <= bw - 10.0f)
                                    ? (bmin.x + (bw - asz.x) * 0.5f)
                                    : (bmin.x + 5.0f);
            const ImU32 act_col = slot.command.empty()
                                      ? IM_COL32(165, 175, 195, 190)
                                      : IM_COL32(250, 246, 236, 255);
            AddTextStrongOutlined(bdl, ImVec2(act_x, bmin.y + 27.0f), act_col, act_lbl);
            bdl->PopClipRect();

            if (is_sel) { ImGui::PopStyleColor(2); ImGui::PopStyleVar(); }
            else if (slot.command.empty()) { ImGui::PopStyleColor(); }

            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
                ImGui::BeginTooltip();
                ImGui::Text("%s %s (Set %d)", pal == 0 ? "CTRL+" : "ALT+", SlotKeyLabel(i), g_active_set + 1);
                if (!slot.command.empty()) ImGui::TextColored(accent, "%s", slot.command.c_str());
                else ImGui::TextDisabled("(empty - right-click to assign)");
                ImGui::EndTooltip();
            }
            if (ImGui::BeginPopupContextItem("##SlotCtx")) {
                g_selected_slot[pal] = i;
                if (ImGui::MenuItem("Run", nullptr, false, !slot.command.empty())) PushCommand(slot.command);
                if (ImGui::MenuItem("Assign Action...")) g_picker_open = true;
                if (ImGui::MenuItem("Clear Slot", nullptr, false, !slot.command.empty())) {
                    char buf[64];
                    std::snprintf(buf, sizeof(buf), "quetz clear %d %s %d", g_active_set + 1, PaletteName(pal), i + 1);
                    PushCommand(buf);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::SameLine(0.0f, 7.0f);
        if (ImGui::Button("+##AssignBtn", ImVec2(38.0f, 54.0f))) g_picker_open = true;
        if (g_macro_font) ImGui::PopFont();
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 18.0f, 4.0f);
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void RenderActionPicker() {
    if (!g_picker_open) return;

    ImGui::SetNextWindowSize(ImVec2(480.0f, 380.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Assign Action to Macro Slot##QuetzPicker", &g_picker_open)) {
        PaintCurrentWindowBackdrop();
        const int pal = g_active_palette;
        const int slot = g_selected_slot[pal];
        ImGui::TextColored(pal == 0 ? ImVec4(0.35f, 0.72f, 1.0f, 1.0f) : ImVec4(1.0f, 0.78f, 0.30f, 1.0f),
                           "Target: Set %d  |  %s  |  Slot %s",
                           g_active_set + 1, pal == 0 ? "CTRL" : "ALT", SlotKeyLabel(slot));

        const char* kinds[] = { "All", "spell", "ja", "ws" };
        ImGui::SetNextItemWidth(100.0f);
        ImGui::Combo("Type", &g_picker_kind, kinds, IM_ARRAYSIZE(kinds));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##Filter", "Search spells, abilities, WS...", g_picker_filter, sizeof(g_picker_filter));
        ImGui::Separator();

        std::vector<ActionEntry> catalog;
        {
            std::lock_guard<std::mutex> lock(g_data_mutex);
            catalog = g_action_catalog;
        }
        const std::string fl = ToLower(g_picker_filter);
        const char* wanted = (g_picker_kind > 0) ? kinds[g_picker_kind] : nullptr;

        ImGui::BeginChild("##ActionList", ImVec2(0.0f, 0.0f), true);
        int shown = 0;
        for (size_t i = 0; i < catalog.size(); ++i) {
            const auto& e = catalog[i];
            if (wanted && e.kind != wanted) continue;
            if (!fl.empty() && ToLower(e.name).find(fl) == std::string::npos) continue;
            if (shown >= 250) { ImGui::TextDisabled("... refine search ..."); break; }
            ++shown;
            ImGui::PushID(static_cast<int>(i));
            std::string row = "[" + e.kind + "] " + e.name + "  ->  " + e.target;
            if (ImGui::Selectable(row.c_str())) {
                QueueAssignToActiveSlot(e.kind, e.name, e.target);
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        DecorateCurrentWindow(IM_COL32(255, 245, 224, 248), 20.0f, 4.0f);
    }
    ImGui::End();
}

} // namespace

void SetHostAPI(const QuetzHostAPI* host) {
    g_host = host;
}

void SetPartyFonts(const std::vector<PartyFontOption>& fonts) {
    g_party_fonts = fonts;
    if (g_party_fonts.empty()) {
        g_party_font_idx.store(0, std::memory_order_relaxed);
    } else {
        const int cur = g_party_font_idx.load(std::memory_order_relaxed);
        if (cur < 0 || cur >= static_cast<int>(g_party_fonts.size())) {
            g_party_font_idx.store(0, std::memory_order_relaxed);
        }
    }
}

void SetMacroFont(ImFont* font) {
    g_macro_font = font;
}

ImFont* GetMacroFont() {
    return g_macro_font;
}

void SetMarkedTargetId(uint32_t id) {
    g_marked_target_id.store(id, std::memory_order_relaxed);
}

uint32_t GetMarkedTargetId() {
    return g_marked_target_id.load(std::memory_order_relaxed);
}

void SetPartyFontIndex(int idx) {
    if (g_party_fonts.empty()) return;
    const int clamped = std::max(0, std::min(static_cast<int>(g_party_fonts.size()) - 1, idx));
    g_party_font_idx.store(clamped, std::memory_order_relaxed);
}

int GetPartyFontIndex() {
    return g_party_font_idx.load(std::memory_order_relaxed);
}

void UpdateInputFlags() {
    if (g_host && g_host->controller_consume_frame) {
        g_host->controller_consume_frame(&g_pad);
    }

    if (ImGui::GetCurrentContext()) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.DisplaySize.x > 1.0f && io.DisplaySize.y > 1.0f) {
            g_last_disp_w = io.DisplaySize.x;
            g_last_disp_h = io.DisplaySize.y;
        }
    }

    const bool fg = IsGameWindowForeground();
    const bool qmode = g_quetz_mode.load(std::memory_order_relaxed);
    const bool pinned = g_bar_pinned.load(std::memory_order_relaxed);
    const bool direct_pinned = g_pinned_bar_direct_dpad.load(std::memory_order_relaxed);
    const bool diag_or_picker = g_visible.load(std::memory_order_relaxed) || g_picker_open;
    const bool menu_open = g_action_menu_open.load(std::memory_order_relaxed);
    const bool main_open = ui_main_menu::IsOpen();

    int player_status = 0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        player_status = g_player.status;
    }

    // Auto-pause QuetzMode during NPC events/cutscenes (player.status == 4).
    const bool in_event = qmode && (player_status == 4);
    g_in_event.store(in_event, std::memory_order_relaxed);
    if (in_event != g_prev_event_pause) {
        g_prev_event_pause = in_event;
        if (g_host) {
            if (g_host->controller_set_intercept) g_host->controller_set_intercept((qmode && !in_event) ? 1 : 0);
            if (g_host->set_native_ui_hidden) g_host->set_native_ui_hidden((qmode && !in_event) ? 1 : 0);
        }
        HostLog(in_event ? "Auto-paused QuetzMode for NPC event/cutscene" : "Resumed QuetzMode after NPC event");
        if (in_event) {
            g_action_menu_open.store(false, std::memory_order_relaxed);
            ui_main_menu::Close();
        }
    }

    g_ctrl_held = fg && ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0);
    g_alt_held  = fg && ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0);

    const bool active_intercept = qmode && !in_event;
    const double now_time = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;

    if (ImGui::GetCurrentContext()) {
        ImGuiIO& io = ImGui::GetIO();
        if (active_intercept && fg) {
            POINT pt{};
            HWND hwnd = GetForegroundWindow();
            if (hwnd && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
                const float mx = static_cast<float>(pt.x);
                const float my = static_cast<float>(pt.y);
                if (g_last_mouse_pos.x < 0.0f ||
                    std::fabs(mx - g_last_mouse_pos.x) > 1.0f ||
                    std::fabs(my - g_last_mouse_pos.y) > 1.0f) {
                    if (g_last_mouse_pos.x >= 0.0f) g_last_mouse_move_time = now_time;
                    g_last_mouse_pos = ImVec2(mx, my);
                }
                if (io.MousePos.x < -1000.0f || io.MousePos.y < -1000.0f) {
                    io.AddMousePosEvent(mx, my);
                }
            }
        }
        const bool show_sw_cursor = active_intercept && fg &&
            (main_open || menu_open || diag_or_picker || g_bar_open_this_frame || (now_time - g_last_mouse_move_time < 4.0));
        io.MouseDrawCursor = show_sw_cursor;
    }

    if (active_intercept) {
        if (g_pad.lt_held) g_active_palette = 0;
        else if (g_pad.rt_held) g_active_palette = 1;
        else if (g_ctrl_held && !g_alt_held) g_active_palette = 0;
        else if (g_alt_held && !g_ctrl_held) g_active_palette = 1;
    }

    const bool pad_bar_held = active_intercept && (g_pad.lt_held || g_pad.rt_held);
    const bool kb_bar_held = active_intercept && (g_ctrl_held || g_alt_held);
    g_bar_open_this_frame = pinned || pad_bar_held || kb_bar_held;

    // Pinned bar captures D-Pad unless a modal menu (Main Menu / Action Menu / Diag / Picker) is open.
    g_bar_dpad_active = pad_bar_held || (active_intercept && pinned && direct_pinned && !diag_or_picker && !menu_open && !main_open);

    const WORD edge_dpad = static_cast<WORD>(g_pad.pressed_buttons & (kBtnDpadUp | kBtnDpadDown | kBtnDpadLeft | kBtnDpadRight));
    const WORD hold_dpad = g_dpad_repeat.Update(active_intercept, g_pad.raw.buttons, now_time);
    const WORD bar_dpad  = static_cast<WORD>(edge_dpad | hold_dpad);

    if (g_autorun_active) {
        const int mag = std::max(std::abs(static_cast<int>(g_pad.raw.thumb_lx)),
                                 std::abs(static_cast<int>(g_pad.raw.thumb_ly)));
        const bool stick_grace_done = (now_time - g_autorun_start_t) > 0.35;
        if (stick_grace_done && mag < 8000) {
            g_autorun_stick_centered = true;
        }
        const bool cancel_by_stick = stick_grace_done &&
                                     ((g_autorun_stick_centered && mag > 16000) || g_pad.raw.thumb_ly < -18000);
        if (in_event || !active_intercept || cancel_by_stick) {
            g_autorun_active = false;
            PushCommand("quetz autorun off");
            if (cancel_by_stick) ShowToast("Autorun OFF", 1.2);
        }
    }

    auto trigger_lb = [&]() {
        if (HasTarget()) {
            if (g_autorun_active) {
                g_autorun_active = false;
                PushCommand("quetz autorun off");
            }
            const uint32_t tid = GetEffectiveTargetIdCopy();
            PushCommand("quetz togglelock " + std::to_string(tid));
        } else {
            g_autorun_active = !g_autorun_active;
            if (g_autorun_active) {
                g_autorun_start_t = now_time;
                g_autorun_stick_centered = false;
                PushCommand("quetz autorun on");
                ShowToast("Autorun ON", 1.4);
            } else {
                PushCommand("quetz autorun off");
                ShowToast("Autorun OFF", 1.4);
            }
        }
    };

    const bool qb_open = ui_quick_bar::IsOpen();
    if (active_intercept && ui_quick_bar::IsHoldMode() && !main_open && !menu_open && !pad_bar_held && !diag_or_picker) {
        const bool rb_now = (g_pad.raw.buttons & kBtnRightShoulder) != 0;
        if (rb_now != qb_open) ui_quick_bar::SetOpen(rb_now);
    }

    if (active_intercept && (g_pad.pressed_buttons != 0 || hold_dpad != 0)) {
        const WORD p = g_pad.pressed_buttons;
        const bool confirm_is_b = (g_host && g_host->controller_get_confirm_is_b)
                                      ? (g_host->controller_get_confirm_is_b() != 0)
                                      : false;
        const WORD confirm_btn = confirm_is_b ? kBtnB : kBtnA;
        const WORD cancel_btn  = confirm_is_b ? kBtnA : kBtnB;
        const bool rb_held     = (g_pad.raw.buttons & kBtnRightShoulder) != 0;

        if (pad_bar_held) {
            // Triggers held: always drive macro bar immediately (even if Action Menu is open).
            const int pal = g_active_palette;
            if (bar_dpad & kBtnDpadLeft)  g_selected_slot[pal] = WrapIndex(g_selected_slot[pal] - 1, kNumSlots);
            if (bar_dpad & kBtnDpadRight) g_selected_slot[pal] = WrapIndex(g_selected_slot[pal] + 1, kNumSlots);
            if (bar_dpad & kBtnDpadUp)    g_active_set = WrapIndex(g_active_set - 1, kNumSets);
            if (bar_dpad & kBtnDpadDown)  g_active_set = WrapIndex(g_active_set + 1, kNumSets);
            if (p & confirm_btn)          FireMacroSlot(pal, g_selected_slot[pal]);
        } else if (main_open) {
            ui_main_menu::HandleGamepadInput(p, hold_dpad, confirm_btn, cancel_btn);
        } else if (menu_open) {
            HandleActionMenuInput(p, hold_dpad, confirm_btn, cancel_btn);
        } else if (ui_quick_bar::IsOpen()) {
            if (!ui_quick_bar::IsHoldMode() && (p & kBtnRightShoulder)) {
                ui_quick_bar::SetOpen(false);
            } else {
                ui_quick_bar::HandleCrossBarGamepad(p, g_pad.raw.buttons, rb_held);
            }
        } else if (g_bar_dpad_active) {
            const int pal = g_active_palette;
            if (bar_dpad & kBtnDpadLeft)  g_selected_slot[pal] = WrapIndex(g_selected_slot[pal] - 1, kNumSlots);
            if (bar_dpad & kBtnDpadRight) g_selected_slot[pal] = WrapIndex(g_selected_slot[pal] + 1, kNumSlots);
            if (bar_dpad & kBtnDpadUp)    g_active_set = WrapIndex(g_active_set - 1, kNumSets);
            if (bar_dpad & kBtnDpadDown)  g_active_set = WrapIndex(g_active_set + 1, kNumSets);
            if (p & confirm_btn)          FireMacroSlot(pal, g_selected_slot[pal]);
            if (p & kBtnX)                CycleTargetFilter();
            if (p & kBtnLeftShoulder)     trigger_lb();
            if ((p & kBtnRightShoulder) && !ui_quick_bar::IsHoldMode()) ui_quick_bar::ToggleOpen();
            if ((p & kBtnStart) || (p & kBtnY)) ui_main_menu::Toggle();
        } else if (!diag_or_picker) {
            if (p & kBtnRightShoulder) {
                if (!ui_quick_bar::IsHoldMode()) ui_quick_bar::ToggleOpen();
            } else if (p & kBtnLeftShoulder) {
                trigger_lb();
            } else {
                if (p & kBtnDpadLeft)  CycleTarget(-1);
                if (p & kBtnDpadRight) CycleTarget(1);
                if (p & kBtnDpadUp)    CyclePartyTarget(-1);
                if (p & kBtnDpadDown)  CyclePartyTarget(1);
                if (p & kBtnX)         CycleTargetFilter();
                if ((p & kBtnStart) || (p & kBtnY)) {
                    ui_main_menu::Toggle();
                } else if ((p & confirm_btn) && HasTarget()) {
                    OpenTargetMenu();
                } else if ((p & cancel_btn) && HasTarget()) {
                    ClearTarget();
                }
            }
        }
    }

    if (ImGui::GetCurrentContext()) {
        ImGuiIO& io = ImGui::GetIO();
        if (active_intercept && diag_or_picker && !pad_bar_held && !menu_open) {
            io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        } else {
            io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableGamepad;
        }
    }
}

void Render() {
    g_frame_hover_id = 0;
    if (g_quetz_mode.load(std::memory_order_relaxed) && !g_in_event.load(std::memory_order_relaxed)) {
        RenderTargetReticles();
        RenderActionBar();
        RenderCastBar();
        RenderBuffBar();
        RenderTargetPlate();
        RenderTargetActionMenu();
        RenderRecastBars();
        RenderTargetList();
        RenderPartyList();
        RenderMinimap();
        RenderBattleLog();
        ui_quick_bar::RenderCrossBar();
        ui_main_menu::Render();
    }
    RenderDiagnosticsWindow();
    RenderActionPicker();
    RenderToast();
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        g_hovered_entity_id = g_frame_hover_id;
    }
}

void SetVisible(bool v) { g_visible.store(v, std::memory_order_relaxed); }
bool IsVisible() { return g_visible.load(std::memory_order_relaxed); }
void ToggleVisible() { g_visible.store(!g_visible.load(std::memory_order_relaxed), std::memory_order_relaxed); }

void SetBarPinned(bool p) { g_bar_pinned.store(p, std::memory_order_relaxed); }
bool IsBarPinned() { return g_bar_pinned.load(std::memory_order_relaxed); }
void ToggleBarPinned() { g_bar_pinned.store(!g_bar_pinned.load(std::memory_order_relaxed), std::memory_order_relaxed); }

void SetQuetzMode(bool enabled) {
    g_quetz_mode.store(enabled, std::memory_order_relaxed);
    g_prev_event_pause = false;
    if (!enabled) {
        g_in_event.store(false, std::memory_order_relaxed);
        g_action_menu_open.store(false, std::memory_order_relaxed);
        g_picker_open = false;
        ui_quick_bar::SetOpen(false);
        ui_main_menu::Close();
    }
    if (g_host) {
        if (g_host->controller_set_intercept) g_host->controller_set_intercept(enabled ? 1 : 0);
        if (g_host->set_native_ui_hidden) g_host->set_native_ui_hidden(enabled ? 1 : 0);
    }
    ShowToast(enabled ? "QuetzUI ON (F10 for Legacy UI)" : "QuetzUI OFF - Legacy UI Active (F10 to restore)", 2.0);
    HostLog(enabled ? "QuetzMode -> ON" : "QuetzMode -> OFF");
}

bool IsQuetzMode() { return g_quetz_mode.load(std::memory_order_relaxed); }
void ToggleQuetzMode() { SetQuetzMode(!g_quetz_mode.load(std::memory_order_relaxed)); }
bool IsInEvent() { return g_in_event.load(std::memory_order_relaxed); }

bool IsAnyVisible() {
    if (!g_quetz_mode.load(std::memory_order_relaxed) || g_in_event.load(std::memory_order_relaxed)) {
        return g_visible.load(std::memory_order_relaxed) || g_picker_open;
    }
    return g_visible.load(std::memory_order_relaxed) ||
           g_bar_open_this_frame ||
           g_picker_open ||
           g_action_menu_open.load(std::memory_order_relaxed) ||
           g_target_list_visible.load(std::memory_order_relaxed) ||
           g_party_list_visible.load(std::memory_order_relaxed) ||
           g_minimap_visible.load(std::memory_order_relaxed) ||
           ui_quick_bar::IsOpen() ||
           ui_main_menu::IsOpen();
}

void SetPlayerState(const PlayerState& state) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_player = state;
}

void SetMacroBook(const std::array<MacroSet, kNumSets>& book) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_book = book;
    ++g_book_version;
}

void SetMacroBooksMeta(const MacroBooksMeta& meta) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_books_meta = meta;
    if (g_books_meta.active_book < 0 || g_books_meta.active_book >= kNumBooks) {
        g_books_meta.active_book = 0;
    }
    ++g_book_version;
}

MacroBooksMeta GetMacroBooksMetaCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_books_meta;
}

uint32_t GetMacroBookVersion() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_book_version;
}

void SetActionCatalog(const std::vector<ActionEntry>& catalog) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_action_catalog = catalog;
}

void SetLearnedActions(const LearnedActions& learned) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    auto keep_items = std::move(g_learned.items);
    g_learned = learned;
    if (g_learned.items.empty()) {
        g_learned.items = std::move(keep_items);
    }
}

void SetUsableItems(const std::vector<ActionEntry>& items) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_learned.items = items;
}

void SetEntities(const std::vector<EntityInfo>& entities,
                 uint32_t current_target_id,
                 float player_x, float player_y, float player_z) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_entities = entities;
    g_server_target_id = current_target_id;
    if (current_target_id != g_prev_server_target_id) {
        if (current_target_id != 0) {
            g_selected_target_id = current_target_id;
        } else if (g_selected_target_id == g_prev_server_target_id) {
            g_selected_target_id = 0;
        }
        g_prev_server_target_id = current_target_id;
    }
    if (g_selected_target_id != 0) {
        bool still_present = false;
        for (const auto& e : g_entities) {
            if (e.id == g_selected_target_id) {
                still_present = true;
                break;
            }
        }
        if (!still_present) {
            g_selected_target_id = 0;
            g_action_menu_open.store(false, std::memory_order_relaxed);
        }
    }
    g_player_x = player_x;
    g_player_y = player_y;
    g_player_z = player_z;
    g_has_target_flag.store(g_selected_target_id != 0 ? 1 : 0, std::memory_order_relaxed);
}

void SetParty(const std::vector<PartyMember>& party) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_party = party;
}

void SetPartyListVisible(bool v) { g_party_list_visible.store(v, std::memory_order_relaxed); }
bool IsPartyListVisible() { return g_party_list_visible.load(std::memory_order_relaxed); }
void TogglePartyList() { g_party_list_visible.store(!g_party_list_visible.load(std::memory_order_relaxed), std::memory_order_relaxed); }

void SetBuffs(const std::vector<BuffEntry>& buffs) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_buffs = buffs;
    g_buffs_sync_time = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

void SetRecasts(const std::vector<RecastEntry>& recasts) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_recasts = recasts;
    g_recasts_sync_time = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

void SetCastState(const CastState& cast) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
    if (cast.state == 1) {
        g_cast = cast;
        g_cast_start_time = now;
        g_cast_end_time = 0.0;
    } else if (cast.state == 2 || cast.state == 3) {
        if (!cast.name.empty()) g_cast.name = cast.name;
        if (!cast.target.empty()) g_cast.target = cast.target;
        g_cast.state = cast.state;
        g_cast_end_time = now;
    } else {
        g_cast.state = 0;
    }
}

void PushBattleEvent(const BattleEvent& ev) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;

    if (ev.phase == 0) {
        for (int i = static_cast<int>(g_battle_log.size()) - 1; i >= 0; --i) {
            if (g_battle_log[i].ev.phase == 0 && ev.actor_id != 0 && g_battle_log[i].ev.actor_id == ev.actor_id) {
                g_battle_log[i].ev = ev;
                g_battle_log[i].started_at = now;
                return;
            }
        }
        BattleLogItem item;
        item.ev = ev;
        item.started_at = now;
        g_battle_log.push_back(std::move(item));
    } else {
        for (int i = static_cast<int>(g_battle_log.size()) - 1; i >= 0; --i) {
            if (g_battle_log[i].ev.phase == 0 && ev.actor_id != 0 && g_battle_log[i].ev.actor_id == ev.actor_id) {
                g_battle_log[i].ev.phase = ev.phase;
                if (!ev.action.empty()) g_battle_log[i].ev.action = ev.action;
                if (!ev.target.empty()) g_battle_log[i].ev.target = ev.target;
                if (!ev.effect.empty()) g_battle_log[i].ev.effect = ev.effect;
                g_battle_log[i].resolved_at = now;
                return;
            }
        }
        BattleLogItem item;
        item.ev = ev;
        item.started_at = now;
        item.resolved_at = now;
        g_battle_log.push_back(std::move(item));
    }

    if (g_battle_log.size() > 16) {
        g_battle_log.erase(g_battle_log.begin(), g_battle_log.begin() + (g_battle_log.size() - 16));
    }
}

void SetBattleLogHoldSeconds(float seconds) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_battle_log_hold_sec = std::max(0.5f, std::min(15.0f, seconds));
}

float GetBattleLogHoldSeconds() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_battle_log_hold_sec;
}

void SetEquipment(const std::array<EquipItem, 16>& equipped, const std::vector<EquipItem>& bag_gear) {
    ui_main_menu::SetEquipment(equipped, bag_gear);
}

void SetMounts(const std::vector<MountEntry>& mounts) {
    ui_main_menu::SetMounts(mounts);
}

void SetGsSetCatalog(const GsSetCatalog& catalog) {
    ui_main_menu::SetGsSetCatalog(catalog);
}

void SetGsCommands(const GsCommandCatalog& catalog) {
    ui_main_menu::SetGsCommands(catalog);
}

void SetGsActiveMode(const std::string& mode) {
    ui_main_menu::SetGsActiveMode(mode);
}

void SetGsWeaponsLocked(bool locked) {
    ui_main_menu::SetGsWeaponsLocked(locked);
}

void SetMapState(const MapState& state) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    g_map_state = state;
}

void SetMinimapVisible(bool visible) {
    g_minimap_visible.store(visible, std::memory_order_relaxed);
}

bool IsMinimapVisible() {
    return g_minimap_visible.load(std::memory_order_relaxed);
}

bool ToggleMinimap() {
    const bool next = !g_minimap_visible.load(std::memory_order_relaxed);
    g_minimap_visible.store(next, std::memory_order_relaxed);
    return next;
}

MapState GetMapStateCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_map_state;
}

std::vector<EntityInfo> GetEntitiesCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_entities;
}

void GetPlayerPosCopy(float& out_x, float& out_y, float& out_z) {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    out_x = g_player_x;
    out_y = g_player_y;
    out_z = g_player_z;
}

uint32_t GetEffectiveTargetIdCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return EffectiveTargetIdLocked();
}

void SetMainMenuItems(const std::vector<MainMenuItem>& items) {
    ui_main_menu::SetMenuItems(items);
}

void ToggleMainMenu() {
    ui_main_menu::Toggle();
}

void OpenMainMenuPanel(const char* panel_id) {
    ui_main_menu::OpenPanel(panel_id);
}

void CloseMainMenu() {
    ui_main_menu::Close();
}

bool IsMainMenuOpen() {
    return ui_main_menu::IsOpen();
}

void OpenActionPickerForSlot(int set_0based, int pal_0based, int slot_0based) {
    g_active_set = WrapIndex(set_0based, kNumSets);
    g_active_palette = (pal_0based == 1) ? 1 : 0;
    g_selected_slot[g_active_palette] = WrapIndex(slot_0based, kNumSlots);
    g_picker_open = true;
}

PlayerState GetPlayerStateCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_player;
}

LearnedActions GetLearnedActionsCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_learned;
}

std::array<MacroSet, kNumSets> GetMacroBookCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_book;
}

std::vector<PartyMember> GetPartyCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_party;
}

std::vector<BuffEntry> GetBuffsCopy() {
    std::lock_guard<std::mutex> lock(g_data_mutex);
    return g_buffs;
}

void ShowToastMsg(const std::string& msg, double seconds) {
    ShowToast(msg, seconds);
}

void QueueAssignAction(const std::string& kind, const std::string& name, const std::string& target) {
    QueueAssignToActiveSlot(kind, name, target);
}

bool GetCurrentTargetInfo(EntityInfo& out) {
    return GetLockedTarget(out);
}

void SelectTargetById(uint32_t id) {
    QueueLockTarget(id);
}

void CycleTarget(int direction) {
    QuetzCameraSnapshot cam{};
    if (g_host && g_host->get_camera_matrices) g_host->get_camera_matrices(&cam);
    const float disp_w = g_last_disp_w, disp_h = g_last_disp_h;
    const TargetFilter filter = static_cast<TargetFilter>(g_target_filter);
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;

    struct Cand { uint32_t id; float sx; float dist; bool on_screen; };
    std::vector<Cand> cands;
    uint32_t cur_id = 0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        cur_id = EffectiveTargetIdLocked();
        for (const auto& e : g_entities) {
            if (!MatchesFilter(e, filter)) continue;
            float sx = disp_w * 0.5f, sy = disp_h * 0.5f;
            bool behind = true;
            WorldToScreen(e.x, e.y, e.z, cam, disp_w, disp_h, sx, sy, behind);
            const bool on = cam.valid && !behind && sx >= 0.0f && sx <= disp_w && sy >= 0.0f && sy <= disp_h;
            cands.push_back({ e.id, sx, e.distance, on });
        }
    }
    if (cands.empty()) return;

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
        if (a.on_screen != b.on_screen) return a.on_screen > b.on_screen;
        if (a.on_screen && a.sx != b.sx) return a.sx < b.sx;
        if (!a.on_screen && a.dist != b.dist) return a.dist < b.dist;
        return a.id < b.id;
    });

    auto find_cand = [&](uint32_t id) -> int {
        for (int i = 0; i < static_cast<int>(cands.size()); ++i) {
            if (cands[i].id == id) return i;
        }
        return -1;
    };

    std::vector<uint32_t> order;
    if (!g_cycle_order.empty() && g_cycle_filter == g_target_filter && (now - g_cycle_last_time) < 2.5) {
        order.reserve(cands.size());
        for (uint32_t id : g_cycle_order) {
            if (find_cand(id) >= 0) order.push_back(id);
        }
        for (const auto& c : cands) {
            if (std::find(order.begin(), order.end(), c.id) == order.end()) {
                order.push_back(c.id);
            }
        }
    } else {
        order.reserve(cands.size());
        for (const auto& c : cands) order.push_back(c.id);
    }

    g_cycle_order = order;
    g_cycle_filter = g_target_filter;
    g_cycle_last_time = now;

    int cur_idx = -1;
    for (int i = 0; i < static_cast<int>(order.size()); ++i) {
        if (order[i] == cur_id) { cur_idx = i; break; }
    }

    uint32_t chosen_id = order[0];
    if (cur_idx < 0) {
        float best = 1e9f;
        int chosen = 0;
        for (int i = 0; i < static_cast<int>(cands.size()); ++i) {
            float score = cands[i].on_screen
                              ? (std::fabs(cands[i].sx - disp_w * 0.5f) + cands[i].dist * 6.0f)
                              : (10000.0f + cands[i].dist);
            if (score < best) { best = score; chosen = i; }
        }
        chosen_id = cands[chosen].id;
    } else {
        const int next_idx = WrapIndex(cur_idx + (direction >= 0 ? 1 : -1), static_cast<int>(order.size()));
        chosen_id = order[next_idx];
    }
    QueueLockTarget(chosen_id);
}

void CyclePartyTarget(int direction) {
    std::vector<uint32_t> pids;
    uint32_t cur_id = 0;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        cur_id = EffectiveTargetIdLocked();
        for (const auto& m : g_party) {
            if (m.in_zone && m.id != 0) pids.push_back(m.id);
        }
        if (pids.empty()) {
            for (const auto& e : g_entities) {
                if (e.in_party || e.kind == EntityKind::Party || e.kind == EntityKind::Self) pids.push_back(e.id);
            }
        }
    }
    if (pids.empty()) return;
    int cur_idx = -1;
    for (int i = 0; i < static_cast<int>(pids.size()); ++i) {
        if (pids[i] == cur_id) { cur_idx = i; break; }
    }
    const int chosen = (cur_idx < 0) ? 0 : WrapIndex(cur_idx + (direction >= 0 ? 1 : -1), static_cast<int>(pids.size()));
    QueueLockTarget(pids[chosen]);
}

void ClearTarget() {
    g_cycle_order.clear();
    QueueLockTarget(0);
}
void SetTargetFilter(TargetFilter f) {
    g_target_filter = static_cast<int>(f);
    g_cycle_order.clear();
}
void CycleTargetFilter() {
    g_target_filter = (g_target_filter + 1) % 4;
    g_cycle_order.clear();
}
void SetTargetListVisible(bool v) { g_target_list_visible.store(v, std::memory_order_relaxed); }
bool IsTargetListVisible() { return g_target_list_visible.load(std::memory_order_relaxed); }
void ToggleTargetList() { g_target_list_visible.store(!g_target_list_visible.load(std::memory_order_relaxed), std::memory_order_relaxed); }
bool HasTarget() { return g_has_target_flag.load(std::memory_order_relaxed) != 0; }

void OpenTargetMenu() {
    if (!HasTarget()) return;
    g_menu_page = ActionMenuPage::Root;
    g_menu_cursor = 0;
    g_menu_scroll_to_cursor = true;
    g_menu_open_frame = ImGui::GetCurrentContext() ? ImGui::GetFrameCount() : 0;
    g_menu_search[0] = '\0';
    g_action_menu_open.store(true, std::memory_order_relaxed);
}

void CloseTargetMenu() {
    g_action_menu_open.store(false, std::memory_order_relaxed);
}

bool IsTargetMenuOpen() {
    return g_action_menu_open.load(std::memory_order_relaxed);
}

void SetActiveSet(int set_0based) { g_active_set = WrapIndex(set_0based, kNumSets); }
int GetActiveSet() { return g_active_set; }
void CycleSet(int delta) { g_active_set = WrapIndex(g_active_set + delta, kNumSets); }

void GetSelectedSlot(int& out_set_1based, int& out_palette, int& out_slot_1based) {
    out_set_1based = g_active_set + 1;
    out_palette = g_active_palette;
    out_slot_1based = g_selected_slot[g_active_palette] + 1;
}

bool FireMacroSlot(int palette_0based, int slot_0based) {
    if (palette_0based < 0 || palette_0based >= kNumPalettes) return false;
    if (slot_0based < 0 || slot_0based >= kNumSlots) return false;
    g_active_palette = palette_0based;
    g_selected_slot[palette_0based] = slot_0based;
    std::string cmd;
    {
        std::lock_guard<std::mutex> lock(g_data_mutex);
        cmd = g_book[g_active_set].palettes[palette_0based][slot_0based].command;
    }
    if (!cmd.empty()) {
        EntityInfo tgt{};
        const bool has_tgt = GetLockedTarget(tgt);
        const std::string id_str = has_tgt ? std::to_string(tgt.id) : "";

        const size_t t_pos = cmd.find(" <t>");
        if (t_pos != std::string::npos && has_tgt) {
            if (cmd.rfind("input /attack ", 0) == 0 || cmd.rfind("input /a ", 0) == 0) {
                cmd = "quetz engage " + id_str;
            } else if (cmd.rfind("input /check ", 0) == 0 || cmd.rfind("input /c ", 0) == 0) {
                cmd = "quetz check " + id_str;
            } else {
                cmd.replace(t_pos + 1, 3, id_str);
            }
        }
        const size_t stpc_pos = cmd.find(" <stpc>");
        if (stpc_pos != std::string::npos) {
            const bool is_friendly = has_tgt && (tgt.kind == EntityKind::Self ||
                                                 tgt.kind == EntityKind::Party ||
                                                 tgt.kind == EntityKind::Player);
            cmd.replace(stpc_pos + 1, 6, is_friendly ? id_str : std::string("<me>"));
        }

        PushCommand(cmd);
        return true;
    }
    return false;
}

void PushCommand(const std::string& cmd) {
    std::lock_guard<std::mutex> lock(g_cmd_mutex);
    g_cmd_queue.push_back(cmd);
}

std::vector<std::string> PollCommands() {
    std::lock_guard<std::mutex> lock(g_cmd_mutex);
    std::vector<std::string> out;
    out.swap(g_cmd_queue);
    return out;
}

} // namespace ui_overlay
