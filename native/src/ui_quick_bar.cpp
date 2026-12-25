#include "ui_quick_bar.h"
#include "ui_overlay.h"
#include "ui_main_menu.h"
#include "ui_assets.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace ui_quick_bar {

namespace {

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

constexpr const char* kSlotNames[kNumSlots]  = { "D-Up", "D-Right", "D-Down", "D-Left", "Y", "B", "A", "X" };
constexpr const char* kSlotGlyphs[kNumSlots] = { "▲", "►", "▼", "◄", "Y", "B", "A", "X" };

constexpr const char* kResolvers[] = { "none", "smart_heal", "smart_dispel", "smart_stun", "mark_target" };
constexpr const char* kResolverLabels[] = { "Custom / Action", "Smart Heal (Efficient)", "Smart Dispel", "Smart Stun", "Mark Target" };

constexpr const char* kResolverTargets[] = { "lowest_party", "marked", "target", "self" };
constexpr const char* kResolverTargetLabels[] = { "Lowest Party", "Marked Target", "Current Target", "Self" };

constexpr const char* kAdvanceOns[] = { "action_success", "on_press", "buff_gained", "recast_down" };
constexpr const char* kAdvanceLabels[] = { "On Action Success", "On Button Press", "On Buff Gained", "On Recast Down" };

constexpr const char* kConditions[] = {
    "always",
    "enemy_readying_tp",
    "enemy_casting",
    "enemy_has_buff",
    "party_hp_below",
    "marked_not_set",
    "marked_is_set",
    "marked_hp_below",
    "has_buff",
    "missing_buff",
    "recast_ready",
    "recast_down",
    "tp_at_least",
    "mp_at_least",
    "in_combat",
    "target_is_enemy",
    "target_is_party",
};

constexpr const char* kConditionLabels[] = {
    "Always (Fallback)",
    "Enemy Readying TP Move",
    "Enemy Casting Spell",
    "Enemy Has Buff",
    "Party Member HP <= %",
    "No Marked Target",
    "Marked Target Is Set",
    "Marked Target HP <= %",
    "Player Has Buff",
    "Player Missing Buff",
    "Action Recast Ready",
    "Action On Cooldown",
    "TP >= Value",
    "MP >= Value",
    "In Combat (Engaged)",
    "Target Is Enemy",
    "Target Is Party / Self",
};

constexpr const char* kTemplates[] = {
    "blu_chain",
    "smart_healer",
    "mark_and_heal",
    "reactive_counter",
    "buff_cycle",
    "clear",
};

constexpr const char* kTemplateLabels[] = {
    "BLU Chain (Chain Aff -> Efflux -> WS)",
    "Smart Party Healer (Lowest HP)",
    "Mark & Heal Tank (Auto-Mark -> Heal)",
    "Reactive Counter (Stun TP / Dispel / WS)",
    "Buff Cycle (Haste -> Phalanx -> Refresh)",
    "Clear Slot (Blank Static)",
};

std::mutex g_mutex;
QuickBarState g_state;
std::atomic<bool> g_open{ false };
std::atomic<bool> g_hold_mode{ false };
std::atomic<bool> g_text_active{ false };
std::atomic<bool> g_cancel_text{ false };

double g_flash_until[kNumSlots] = {};

// Editor state
int g_ed_set = 0;
int g_ed_slot = 0;
int g_ed_step_idx = 0;
int g_ed_rule_idx = 0;
int g_ed_tpl_idx = 0;
int g_ed_learned_idx = 0;
bool g_ed_focus_right = false;
int g_ed_row = 0;
int g_ed_btn = 0;
int g_req_kbd_focus = -1; // 0=Label, 1=Command, 2=CondParam, 3=RstRecast, 4=RstBuff
int g_loaded_ver = -1;
int g_loaded_set = -1;
int g_loaded_slot = -1;
int g_loaded_step = -1;
int g_loaded_rule = -1;

// Editable buffers (synced when selection or version changes)
char g_buf_label[32] = {};
char g_buf_cmd[256] = {};
char g_buf_action[64] = {};
int  g_buf_kind = 0; // 0=cmd, 1=spell, 2=ja, 3=ws, 4=trust
int  g_buf_resolver = 0;
int  g_buf_rtgt = 0;
int  g_buf_thresh = 90;
int  g_buf_elem = -1;

// Step-specific buffers
int  g_buf_adv_on = 0;
char g_buf_adv_param[64] = {};

// Reset-specific buffers
int  g_buf_rst_timeout = 12;
char g_buf_rst_recast[64] = {};
char g_buf_rst_buff[64] = {};
bool g_buf_rst_tgt_chg = false;
bool g_buf_rst_complete = true;

// Rule-specific buffers
int  g_buf_cond = 0;
char g_buf_cond_param[64] = {};
bool g_buf_req_ready = true;

std::string CleanPipe(const char* s) {
    std::string out = s ? s : "";
    for (char& c : out) {
        if (c == '|') c = '/';
        if (c == '\n' || c == '\r') c = ' ';
    }
    return out;
}

int FindIndex(const char* const* list, int n, const std::string& val) {
    for (int i = 0; i < n; ++i) {
        if (val == list[i]) return i;
    }
    return 0;
}

int KindToIdx(const std::string& k) {
    if (k == "spell") return 1;
    if (k == "ja")    return 2;
    if (k == "ws")    return 3;
    if (k == "trust") return 4;
    return 0;
}

const char* IdxToKind(int idx) {
    switch (idx) {
        case 1: return "spell";
        case 2: return "ja";
        case 3: return "ws";
        case 4: return "trust";
        default: return "cmd";
    }
}

void LoadActionIntoBuffers(const QuickActionConfig& a) {
    std::snprintf(g_buf_label, sizeof(g_buf_label), "%s", a.label.c_str());
    std::snprintf(g_buf_cmd, sizeof(g_buf_cmd), "%s", a.command.c_str());
    std::snprintf(g_buf_action, sizeof(g_buf_action), "%s", a.action_name.c_str());
    g_buf_kind     = KindToIdx(a.kind);
    g_buf_resolver = FindIndex(kResolvers, IM_ARRAYSIZE(kResolvers), a.resolver);
    g_buf_rtgt     = FindIndex(kResolverTargets, IM_ARRAYSIZE(kResolverTargets), a.resolver_target);
    g_buf_thresh   = std::max(10, std::min(100, a.threshold));
    g_buf_elem     = a.element;
}

void SyncEditorBuffers(const QuickBarState& st) {
    const auto& sl = st.sets[g_ed_set][g_ed_slot];
    const int n_steps = static_cast<int>(sl.steps.size());
    const int n_rules = static_cast<int>(sl.rules.size());
    if (g_ed_step_idx >= n_steps) g_ed_step_idx = std::max(0, n_steps - 1);
    if (g_ed_rule_idx >= n_rules) g_ed_rule_idx = std::max(0, n_rules - 1);

    const bool changed = (g_loaded_ver != static_cast<int>(st.version)) ||
                         (g_loaded_set != g_ed_set) ||
                         (g_loaded_slot != g_ed_slot) ||
                         (g_loaded_step != g_ed_step_idx) ||
                         (g_loaded_rule != g_ed_rule_idx);
    if (!changed) return;

    g_loaded_ver  = static_cast<int>(st.version);
    g_loaded_set  = g_ed_set;
    g_loaded_slot = g_ed_slot;
    g_loaded_step = g_ed_step_idx;
    g_loaded_rule = g_ed_rule_idx;

    g_buf_rst_timeout  = sl.reset_cfg.timeout_sec;
    std::snprintf(g_buf_rst_recast, sizeof(g_buf_rst_recast), "%s", sl.reset_cfg.on_recast_ready.c_str());
    std::snprintf(g_buf_rst_buff,   sizeof(g_buf_rst_buff),   "%s", sl.reset_cfg.on_buff_lost.c_str());
    g_buf_rst_tgt_chg  = sl.reset_cfg.on_target_change;
    g_buf_rst_complete = sl.reset_cfg.on_complete;

    if (sl.mode == "sequence" && n_steps > 0) {
        const auto& step = sl.steps[g_ed_step_idx];
        LoadActionIntoBuffers(step);
        g_buf_adv_on = FindIndex(kAdvanceOns, IM_ARRAYSIZE(kAdvanceOns), step.advance_on);
        std::snprintf(g_buf_adv_param, sizeof(g_buf_adv_param), "%s", step.advance_param.c_str());
    } else if (sl.mode == "adaptive" && n_rules > 0) {
        const auto& rule = sl.rules[g_ed_rule_idx];
        LoadActionIntoBuffers(rule);
        g_buf_cond = FindIndex(kConditions, IM_ARRAYSIZE(kConditions), rule.condition);
        std::snprintf(g_buf_cond_param, sizeof(g_buf_cond_param), "%s", rule.cond_param.c_str());
        g_buf_req_ready = rule.require_ready;
    } else {
        LoadActionIntoBuffers(sl.static_cfg);
    }
}

void FireSlotInternal(int slot_0based) {
    if (slot_0based < 0 || slot_0based >= kNumSlots) return;
    if (ImGui::GetCurrentContext()) {
        g_flash_until[slot_0based] = ImGui::GetTime() + 0.24;
    }
    ui_overlay::PushCommand("quetz qb fire " + std::to_string(slot_0based + 1));

    bool auto_close = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto_close = g_state.auto_close_on_fire;
    }
    if (auto_close && !IsHoldMode()) {
        g_open.store(false, std::memory_order_relaxed);
    }
}

ImU32 SlotKeyAccent(int slot_0based) {
    switch (slot_0based) {
        case 4: return IM_COL32(255, 212, 82, 255);  // Y - Amber Gold
        case 5: return IM_COL32(255, 108, 102, 255); // B - Crimson
        case 6: return IM_COL32(98, 236, 138, 255);  // A - Emerald
        case 7: return IM_COL32(98, 198, 255, 255);  // X - Azure
        default: return IM_COL32(238, 206, 128, 255); // D-Pad - Sultanate Gold
    }
}

void DrawSlotCard(ImDrawList* dl, int slot_idx, const QuickSlotState& sl,
                  ImVec2 pos, ImVec2 size, ImFont* font) {
    const ImVec2 p1(pos.x + size.x, pos.y + size.y);
    const auto& r = sl.resolved;
    const double now = ImGui::GetTime();
    const bool flashing = now < g_flash_until[slot_idx];

    ImGui::SetCursorScreenPos(pos);
    ImGui::PushID(slot_idx);
    const bool clicked = ImGui::InvisibleButton("##qbslot", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool rclicked = ImGui::IsItemClicked(ImGuiMouseButton_Right);
    ImGui::PopID();

    if (clicked) FireSlotInternal(slot_idx);
    if (rclicked) {
        int cur_set = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            cur_set = g_state.active_set;
        }
        g_ed_set = cur_set;
        g_ed_slot = slot_idx;
        g_open.store(false, std::memory_order_relaxed);
        ui_overlay::OpenMainMenuPanel("quickbar");
    }

    const ImU32 key_col = SlotKeyAccent(slot_idx);
    ImU32 bg = IM_COL32(14, 26, 48, 224);
    ImU32 border = IM_COL32(198, 162, 84, 185);
    if (flashing) {
        bg = IM_COL32(92, 74, 28, 240);
        border = IM_COL32(255, 232, 130, 255);
    } else if (r.reactive && r.ready) {
        bg = IM_COL32(28, 48, 78, 238);
        border = IM_COL32(72, 232, 224, 245); // Astral turquoise reactive highlight!
    } else if (!r.ready && !r.command.empty()) {
        bg = IM_COL32(18, 20, 28, 220);
        border = IM_COL32(130, 120, 100, 160);
    } else if (r.command.empty() && r.label.empty()) {
        bg = IM_COL32(10, 16, 28, 185);
        border = IM_COL32(115, 102, 76, 120);
    }
    if (hovered) border = IM_COL32(255, 232, 152, 255);

    dl->AddRectFilled(ImVec2(pos.x + 2, pos.y + 2), ImVec2(p1.x + 2, p1.y + 2), IM_COL32(0, 0, 0, 125), 5.0f);
    dl->AddRectFilled(pos, p1, bg, 5.0f);
    ui_assets::DrawGemSheen(dl, ImVec2(pos.x + 2, pos.y + 2), ImVec2(p1.x - 2, p1.y - 2),
                            IM_COL32(255, 255, 255, (r.reactive && r.ready) ? 95 : 54));
    dl->AddRect(pos, p1, border, 5.0f, 0, (r.reactive && r.ready) ? 2.0f : 1.3f);

    if (font) ImGui::PushFont(font);
    const float fs = font ? font->FontSize : 13.0f;

    // Top-left key badge
    const char* key_txt = (slot_idx < 4) ? kSlotNames[slot_idx] : kSlotGlyphs[slot_idx];
    dl->AddText(ImVec2(pos.x + 7.0f, pos.y + 3.0f), IM_COL32(0, 0, 0, 235), key_txt);
    dl->AddText(ImVec2(pos.x + 6.0f, pos.y + 2.0f), key_col, key_txt);

    // Top-right mode/state badge
    std::string badge = r.badge;
    if (badge.empty()) {
        if (sl.mode == "sequence") badge = "SEQ";
        else if (sl.mode == "adaptive") badge = "ADAPT";
    }
    if (!badge.empty()) {
        const ImVec2 bsz = ImGui::CalcTextSize(badge.c_str());
        const ImU32 bcol = r.reactive ? IM_COL32(102, 248, 236, 255) : IM_COL32(226, 206, 152, 225);
        const float bx = p1.x - bsz.x - 6.0f;
        dl->AddText(ImVec2(bx + 1.0f, pos.y + 3.0f), IM_COL32(0, 0, 0, 230), badge.c_str());
        dl->AddText(ImVec2(bx, pos.y + 2.0f), bcol, badge.c_str());
    }

    // Element crest + main resolved action label
    const ImTextureID elem_tex = ui_assets::GetElementIcon(r.element);
    float text_x = pos.x + 7.0f;
    if (elem_tex) {
        const float isz = 20.0f;
        dl->AddImage(elem_tex, ImVec2(pos.x + 6.0f, pos.y + 23.0f), ImVec2(pos.x + 6.0f + isz, pos.y + 23.0f + isz));
        text_x = pos.x + 30.0f;
    }

    const std::string main_lbl = r.label.empty() ? "-" : r.label;
    dl->PushClipRect(ImVec2(text_x, pos.y + 18.0f), ImVec2(p1.x - 5.0f, p1.y - 2.0f), true);
    const ImU32 txt_col = r.ready ? IM_COL32(250, 246, 236, 255) : IM_COL32(175, 182, 198, 215);
    dl->AddText(ImVec2(text_x + 1.0f, pos.y + 20.0f), IM_COL32(0, 0, 0, 235), main_lbl.c_str());
    dl->AddText(ImVec2(text_x, pos.y + 19.0f), txt_col, main_lbl.c_str());

    if (!r.sublabel.empty()) {
        const float sub_y = pos.y + 20.0f + fs * 0.88f;
        const ImU32 sub_col = (r.recast > 0.1f) ? IM_COL32(255, 196, 112, 245) : IM_COL32(170, 216, 240, 225);
        dl->AddText(ImVec2(text_x + 1.0f, sub_y + 1.0f), IM_COL32(0, 0, 0, 220), r.sublabel.c_str());
        dl->AddText(ImVec2(text_x, sub_y), sub_col, r.sublabel.c_str());
    }
    dl->PopClipRect();

    if (font) ImGui::PopFont();

    if (hovered) {
        ImGui::BeginTooltip();
        ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.45f, 1.0f), "[%s] %s (%s)",
                           kSlotNames[slot_idx], main_lbl.c_str(), sl.mode.c_str());
        if (!r.command.empty()) ImGui::TextDisabled("%s", r.command.c_str());
        ImGui::TextDisabled("Left-Click: Fire  |  Right-Click: Edit Slot");
        ImGui::EndTooltip();
    }
}

void SendSaveStatic(int set_idx, int slot_idx) {
    char cmd[512];
    std::snprintf(cmd, sizeof(cmd), "quetz qb setstatic %d|%d|%s|%s|%s|%s|%s|%s|%d|%d",
                  set_idx + 1, slot_idx + 1,
                  CleanPipe(g_buf_label).c_str(),
                  CleanPipe(g_buf_cmd).c_str(),
                  IdxToKind(g_buf_kind),
                  CleanPipe(g_buf_action).c_str(),
                  kResolvers[g_buf_resolver],
                  kResolverTargets[g_buf_rtgt],
                  g_buf_thresh,
                  g_buf_elem);
    ui_overlay::PushCommand(cmd);
}

void SendSaveStep(int set_idx, int slot_idx, int step_idx) {
    char cmd[640];
    std::snprintf(cmd, sizeof(cmd), "quetz qb setstep %d|%d|%d|%s|%s|%s|%s|%s|%s|%d|%d|%s|%s",
                  set_idx + 1, slot_idx + 1, step_idx + 1,
                  CleanPipe(g_buf_label).c_str(),
                  CleanPipe(g_buf_cmd).c_str(),
                  IdxToKind(g_buf_kind),
                  CleanPipe(g_buf_action).c_str(),
                  kResolvers[g_buf_resolver],
                  kResolverTargets[g_buf_rtgt],
                  g_buf_thresh,
                  g_buf_elem,
                  kAdvanceOns[g_buf_adv_on],
                  CleanPipe(g_buf_adv_param).c_str());
    ui_overlay::PushCommand(cmd);
}

void SendSaveReset(int set_idx, int slot_idx) {
    char cmd[320];
    std::snprintf(cmd, sizeof(cmd), "quetz qb setreset %d|%d|%d|%s|%s|%d|%d",
                  set_idx + 1, slot_idx + 1,
                  g_buf_rst_timeout,
                  CleanPipe(g_buf_rst_recast).c_str(),
                  CleanPipe(g_buf_rst_buff).c_str(),
                  g_buf_rst_tgt_chg ? 1 : 0,
                  g_buf_rst_complete ? 1 : 0);
    ui_overlay::PushCommand(cmd);
}

void SendSaveRule(int set_idx, int slot_idx, int rule_idx) {
    char cmd[640];
    std::snprintf(cmd, sizeof(cmd), "quetz qb setrule %d|%d|%d|%s|%s|%d|%s|%s|%s|%s|%s|%s|%d|%d",
                  set_idx + 1, slot_idx + 1, rule_idx + 1,
                  kConditions[g_buf_cond],
                  CleanPipe(g_buf_cond_param).c_str(),
                  g_buf_req_ready ? 1 : 0,
                  CleanPipe(g_buf_label).c_str(),
                  CleanPipe(g_buf_cmd).c_str(),
                  IdxToKind(g_buf_kind),
                  CleanPipe(g_buf_action).c_str(),
                  kResolvers[g_buf_resolver],
                  kResolverTargets[g_buf_rtgt],
                  g_buf_thresh,
                  g_buf_elem);
    ui_overlay::PushCommand(cmd);
}

void RenderActionFields(bool is_step, int row_resolver, int row_pick, int row_label, int row_cmd, int row_adv) {
    bool any_active = false;
    const ImVec4 kFoc(0.42f, 0.88f, 1.0f, 1.0f);
    auto begin_foc = [&](int r) -> bool {
        const bool f = (g_ed_focus_right && g_ed_row == r);
        if (f) {
            ImGui::PushStyleColor(ImGuiCol_Border, kFoc);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.16f, 0.34f, 0.54f, 0.94f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        return f;
    };
    auto end_foc = [&](bool f) {
        if (f) { ImGui::PopStyleVar(); ImGui::PopStyleColor(2); }
    };

    bool f_res = begin_foc(row_resolver);
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::Combo("Resolver", &g_buf_resolver, kResolverLabels, IM_ARRAYSIZE(kResolverLabels))) {
        g_ed_focus_right = true; g_ed_row = row_resolver;
    }
    end_foc(f_res);

    if (g_buf_resolver == 1) { // smart_heal
        ImGui::SameLine();
        bool f_ht = begin_foc(row_pick);
        ImGui::SetNextItemWidth(150.0f);
        if (ImGui::Combo("Target##HealTgt", &g_buf_rtgt, kResolverTargetLabels, IM_ARRAYSIZE(kResolverTargetLabels))) {
            g_ed_focus_right = true; g_ed_row = row_pick;
        }
        end_foc(f_ht);
    } else if (g_buf_resolver == 0) {
        // Quick learned-action picker that auto-fills fields!
        auto la = ui_overlay::GetLearnedActionsCopy();
        std::vector<ui_overlay::ActionEntry> all;
        all.reserve(la.spells.size() + la.job_abilities.size() + la.weapon_skills.size() + la.trusts.size());
        for (const auto& e : la.job_abilities) all.push_back(e);
        for (const auto& e : la.spells) all.push_back(e);
        for (const auto& e : la.weapon_skills) all.push_back(e);
        for (const auto& e : la.trusts) all.push_back(e);

        if (!all.empty()) {
            g_ed_learned_idx = std::max(0, std::min(static_cast<int>(all.size()) - 1, g_ed_learned_idx));
            ImGui::SameLine();
            bool f_pk = begin_foc(row_pick);
            ImGui::SetNextItemWidth(210.0f);
            const char* cur = all[g_ed_learned_idx].name.c_str();
            if (ImGui::BeginCombo("##PickLearned", cur)) {
                for (int i = 0; i < static_cast<int>(all.size()); ++i) {
                    const auto& e = all[i];
                    char row[128];
                    std::snprintf(row, sizeof(row), "[%s] %s", e.kind.c_str(), e.name.c_str());
                    if (ImGui::Selectable(row, i == g_ed_learned_idx)) {
                        g_ed_learned_idx = i;
                        std::snprintf(g_buf_label, sizeof(g_buf_label), "%s", e.label.c_str());
                        std::snprintf(g_buf_action, sizeof(g_buf_action), "%s", e.name.c_str());
                        std::snprintf(g_buf_cmd, sizeof(g_buf_cmd), "%s", e.command.c_str());
                        g_buf_kind = KindToIdx(e.kind);
                        g_buf_elem = e.element;
                    }
                }
                ImGui::EndCombo();
            }
            end_foc(f_pk);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Pick any learned spell/JA/WS/trust to auto-fill (L/R on pad)");
        }

        bool f_lbl = begin_foc(row_label);
        if (g_req_kbd_focus == 0) {
            ImGui::SetKeyboardFocusHere();
            g_req_kbd_focus = -1;
        }
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::InputText("Label##QBLbl", g_buf_label, sizeof(g_buf_label), ImGuiInputTextFlags_EnterReturnsTrue)) {
            g_ed_row = row_cmd;
        }
        any_active |= ImGui::IsItemActive();
        if (ImGui::IsItemClicked()) { g_ed_focus_right = true; g_ed_row = row_label; }
        end_foc(f_lbl);

        ImGui::SameLine();
        ImGui::SetNextItemWidth(220.0f);
        ImGui::InputText("Action Name##QBAct", g_buf_action, sizeof(g_buf_action));
        any_active |= ImGui::IsItemActive();

        bool f_cmd = begin_foc(row_cmd);
        if (g_req_kbd_focus == 1) {
            ImGui::SetKeyboardFocusHere();
            g_req_kbd_focus = -1;
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputText("Command##QBCmd", g_buf_cmd, sizeof(g_buf_cmd), ImGuiInputTextFlags_EnterReturnsTrue)) {
            g_ed_row = is_step ? row_adv : (row_cmd + 1);
        }
        any_active |= ImGui::IsItemActive();
        if (ImGui::IsItemClicked()) { g_ed_focus_right = true; g_ed_row = row_cmd; }
        end_foc(f_cmd);
        ImGui::TextDisabled("Tokens: {t} target ID | {marked} marked ID | {lowest} lowest HP party ID");
    }

    if (is_step) {
        bool f_adv = begin_foc(row_adv);
        ImGui::SetNextItemWidth(190.0f);
        ImGui::Combo("Advance Trigger", &g_buf_adv_on, kAdvanceLabels, IM_ARRAYSIZE(kAdvanceLabels));
        end_foc(f_adv);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(190.0f);
        ImGui::InputTextWithHint("##AdvParam", "Param (blank = Action)", g_buf_adv_param, sizeof(g_buf_adv_param));
        any_active |= ImGui::IsItemActive();
    }

    if (any_active) g_text_active.store(true, std::memory_order_release);
}

void ApplyLearnedByIndex(int idx) {
    auto la = ui_overlay::GetLearnedActionsCopy();
    std::vector<ui_overlay::ActionEntry> all;
    all.reserve(la.spells.size() + la.job_abilities.size() + la.weapon_skills.size() + la.trusts.size());
    for (const auto& e : la.job_abilities) all.push_back(e);
    for (const auto& e : la.spells) all.push_back(e);
    for (const auto& e : la.weapon_skills) all.push_back(e);
    for (const auto& e : la.trusts) all.push_back(e);
    if (all.empty()) return;
    const int n = static_cast<int>(all.size());
    idx %= n; if (idx < 0) idx += n;
    g_ed_learned_idx = idx;
    const auto& e = all[idx];
    std::snprintf(g_buf_label, sizeof(g_buf_label), "%s", e.label.c_str());
    std::snprintf(g_buf_action, sizeof(g_buf_action), "%s", e.name.c_str());
    std::snprintf(g_buf_cmd, sizeof(g_buf_cmd), "%s", e.command.c_str());
    g_buf_kind = KindToIdx(e.kind);
    g_buf_elem = e.element;
}

} // namespace

void SetState(const QuickBarState& state) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_state = state;
    g_hold_mode.store(state.hold_mode, std::memory_order_relaxed);
    if (g_state.active_set < 0 || g_state.active_set >= kNumSets) g_state.active_set = 0;
}

bool IsOpen() { return g_open.load(std::memory_order_relaxed); }
void SetOpen(bool open) { g_open.store(open, std::memory_order_relaxed); }
void ToggleOpen() { g_open.store(!g_open.load(std::memory_order_relaxed), std::memory_order_relaxed); }
bool IsHoldMode() { return g_hold_mode.load(std::memory_order_relaxed); }

void SelectEditorSlot(int set_0based, int slot_0based) {
    g_ed_set = std::max(0, std::min(kNumSets - 1, set_0based));
    g_ed_slot = std::max(0, std::min(kNumSlots - 1, slot_0based));
    g_loaded_slot = -1;
}

void HandleCrossBarGamepad(WORD pressed, WORD raw_buttons, bool rb_held) {
    (void)raw_buttons;
    if (!IsOpen()) return;
    if (IsHoldMode() && !rb_held) {
        SetOpen(false);
        return;
    }

    if (pressed & kBtnDpadUp)    FireSlotInternal(0);
    if (pressed & kBtnDpadRight) FireSlotInternal(1);
    if (pressed & kBtnDpadDown)  FireSlotInternal(2);
    if (pressed & kBtnDpadLeft)  FireSlotInternal(3);
    if (pressed & kBtnY)         FireSlotInternal(4);
    if (pressed & kBtnB)         FireSlotInternal(5);
    if (pressed & kBtnA)         FireSlotInternal(6);
    if (pressed & kBtnX)         FireSlotInternal(7);

    if (pressed & kBtnLeftShoulder) {
        int next_set = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            next_set = (g_state.active_set + 1) % kNumSets;
        }
        ui_overlay::PushCommand("quetz qb setset " + std::to_string(next_set + 1));
    }
    if (pressed & kBtnStart) {
        SetOpen(false);
        ui_overlay::OpenMainMenuPanel("quickbar");
    }
}

void RenderCrossBar() {
    if (!IsOpen()) return;

    QuickBarState st;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        st = g_state;
    }
    const auto& slots = st.sets[st.active_set];
    ImFont* font = ui_overlay::GetMacroFont();

    const ImGuiIO& io = ImGui::GetIO();
    const float card_w = 132.0f;
    const float card_h = 54.0f;
    const float dx_step = 138.0f;
    const float dy_step = 56.0f;
    const float cluster_w = dx_step * 2.0f + card_w;
    const float cluster_h = dy_step * 2.0f + card_h;
    const float gap_mid = 34.0f;
    const float hdr_h = 26.0f;
    const float pad_x = 16.0f;
    const float pad_y = 12.0f;
    const float win_w = pad_x * 2.0f + cluster_w * 2.0f + gap_mid;
    const float win_h = pad_y * 2.0f + hdr_h + cluster_h;

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 28.0f),
                            ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(win_w, win_h), ImGuiCond_Always);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad_x, pad_y));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.84f, 0.66f, 0.30f, 0.92f));

    if (ImGui::Begin("##QuetzQuickCrossBar", nullptr, flags)) {
        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ui_assets::DrawPanelBackground(dl, wp, ImVec2(wp.x + ws.x, wp.y + ws.y), IM_COL32(255, 255, 255, 240));

        if (font) ImGui::PushFont(font);
        const std::string sname = st.set_names[st.active_set].empty()
                                      ? ("Set " + std::to_string(st.active_set + 1))
                                      : st.set_names[st.active_set];
        ImGui::TextColored(ImVec4(0.95f, 0.82f, 0.44f, 1.0f), "[RB] CROSS-BAR");
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::TextColored(ImVec4(0.45f, 0.92f, 0.95f, 1.0f), "Set %d: %s", st.active_set + 1, sname.c_str());
        if (st.marked_id != 0 && !st.marked_name.empty()) {
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "★ %s", st.marked_name.c_str());
        }
        ImGui::SameLine(win_w - 290.0f);
        ImGui::TextDisabled("LB: Set | Start: Edit | RB: Close");
        if (font) ImGui::PopFont();

        const float y0 = wp.y + pad_y + hdr_h;
        const float lx = wp.x + pad_x;
        const float rx = lx + cluster_w + gap_mid;

        // Left Diamond (D-Pad: 0=Up, 1=Right, 2=Down, 3=Left)
        DrawSlotCard(dl, 0, slots[0], ImVec2(lx + dx_step, y0),                 ImVec2(card_w, card_h), font);
        DrawSlotCard(dl, 1, slots[1], ImVec2(lx + dx_step * 2.0f, y0 + dy_step), ImVec2(card_w, card_h), font);
        DrawSlotCard(dl, 2, slots[2], ImVec2(lx + dx_step, y0 + dy_step * 2.0f), ImVec2(card_w, card_h), font);
        DrawSlotCard(dl, 3, slots[3], ImVec2(lx, y0 + dy_step),                  ImVec2(card_w, card_h), font);

        // Center hub emblem (D-Pad)
        const ImVec2 lctr(lx + cluster_w * 0.5f, y0 + cluster_h * 0.5f);
        dl->AddCircleFilled(lctr, 15.0f, IM_COL32(14, 24, 42, 225), 16);
        dl->AddCircle(lctr, 15.0f, IM_COL32(212, 174, 92, 220), 16, 1.5f);
        dl->AddRectFilled(ImVec2(lctr.x - 3.0f, lctr.y - 8.5f), ImVec2(lctr.x + 3.0f, lctr.y + 8.5f), IM_COL32(236, 206, 134, 235), 1.0f);
        dl->AddRectFilled(ImVec2(lctr.x - 8.5f, lctr.y - 3.0f), ImVec2(lctr.x + 8.5f, lctr.y + 3.0f), IM_COL32(236, 206, 134, 235), 1.0f);

        // Right Diamond (Face Buttons: 4=Y, 5=B, 6=A, 7=X)
        DrawSlotCard(dl, 4, slots[4], ImVec2(rx + dx_step, y0),                 ImVec2(card_w, card_h), font);
        DrawSlotCard(dl, 5, slots[5], ImVec2(rx + dx_step * 2.0f, y0 + dy_step), ImVec2(card_w, card_h), font);
        DrawSlotCard(dl, 6, slots[6], ImVec2(rx + dx_step, y0 + dy_step * 2.0f), ImVec2(card_w, card_h), font);
        DrawSlotCard(dl, 7, slots[7], ImVec2(rx, y0 + dy_step),                  ImVec2(card_w, card_h), font);

        // Center hub emblem (Face diamond)
        const ImVec2 rctr(rx + cluster_w * 0.5f, y0 + cluster_h * 0.5f);
        dl->AddCircleFilled(rctr, 15.0f, IM_COL32(14, 24, 42, 225), 16);
        dl->AddCircle(rctr, 15.0f, IM_COL32(212, 174, 92, 220), 16, 1.5f);
        dl->AddQuadFilled(ImVec2(rctr.x, rctr.y - 8.0f), ImVec2(rctr.x + 8.0f, rctr.y),
                          ImVec2(rctr.x, rctr.y + 8.0f), ImVec2(rctr.x - 8.0f, rctr.y),
                          IM_COL32(72, 228, 224, 225));

        ui_assets::DrawPanelFrame(dl, wp, ImVec2(wp.x + ws.x, wp.y + ws.y), IM_COL32(255, 245, 224, 248), 22.0f, 5.0f);
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void RenderEditorPanel() {
    g_text_active.store(false, std::memory_order_release);
    if (g_cancel_text.exchange(false, std::memory_order_acq_rel)) {
        ImGui::ClearActiveID();
    }

    QuickBarState st;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        st = g_state;
    }
    g_ed_set = std::max(0, std::min(kNumSets - 1, g_ed_set));
    g_ed_slot = std::max(0, std::min(kNumSlots - 1, g_ed_slot));
    SyncEditorBuffers(st);

    // Top bar: Set selector, RB mode, Auto-Close, Mark status, Template loader
    for (int s = 0; s < kNumSets; ++s) {
        if (s > 0) ImGui::SameLine(0.0f, 4.0f);
        const bool cur = (s == g_ed_set);
        if (cur) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.44f, 0.62f, 0.96f));
        char slbl[24];
        std::snprintf(slbl, sizeof(slbl), "Set %d", s + 1);
        if (ImGui::SmallButton(slbl)) {
            g_ed_set = s;
            ui_overlay::PushCommand("quetz qb setset " + std::to_string(s + 1));
        }
        if (cur) ImGui::PopStyleColor();
    }
    ImGui::SameLine(0.0f, 14.0f);
    bool hm = st.hold_mode;
    if (ImGui::Checkbox("Hold RB", &hm)) {
        ui_overlay::PushCommand(hm ? "quetz qb holdmode 1" : "quetz qb holdmode 0");
    }
    ImGui::SameLine(0.0f, 10.0f);
    bool ac = st.auto_close_on_fire;
    if (ImGui::Checkbox("Auto-Close", &ac)) {
        ui_overlay::PushCommand(ac ? "quetz qb autoclose 1" : "quetz qb autoclose 0");
    }
    ImGui::SameLine(0.0f, 14.0f);
    if (st.marked_id != 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.34f, 1.0f), "★ %s", st.marked_name.c_str());
        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::SmallButton("Clear Mark")) ui_overlay::PushCommand("quetz clearmark");
    } else {
        ImGui::TextDisabled("No Mark");
    }

    const ImVec4 kFocusBorder(0.42f, 0.88f, 1.0f, 1.0f);
    const ImVec4 kIdleBorder(0.76f, 0.60f, 0.28f, 0.50f);

    auto begin_rfoc = [&](int r) -> bool {
        const bool f = (g_ed_focus_right && g_ed_row == r);
        if (f) {
            ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.16f, 0.34f, 0.54f, 0.94f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        return f;
    };
    auto end_rfoc = [&](bool f) {
        if (f) { ImGui::PopStyleVar(); ImGui::PopStyleColor(2); }
    };
    auto render_action_btn = [&](int btn_row, int bidx, const char* lbl, bool accent, auto on_click) {
        if (bidx > 0) ImGui::SameLine();
        const bool bf = (g_ed_focus_right && g_ed_row == btn_row && g_ed_btn == bidx);
        if (accent) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.44f, 0.30f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.56f, 0.38f, 1.0f));
        }
        if (bf) {
            ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        if (ImGui::SmallButton(lbl)) {
            g_ed_focus_right = true;
            g_ed_row = btn_row;
            g_ed_btn = bidx;
            on_click();
        }
        if (bf) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
        if (accent) ImGui::PopStyleColor(2);
    };

    bool f_tpl = begin_rfoc(1);
    ImGui::SetNextItemWidth(300.0f);
    ImGui::Combo("Template##QBTpl", &g_ed_tpl_idx, kTemplateLabels, IM_ARRAYSIZE(kTemplateLabels));
    end_rfoc(f_tpl);
    ImGui::SameLine();
    if (ImGui::SmallButton("Apply Template")) {
        char cmd[128];
        std::snprintf(cmd, sizeof(cmd), "quetz qb template %d|%d|%s",
                      g_ed_set + 1, g_ed_slot + 1, kTemplates[g_ed_tpl_idx]);
        ui_overlay::PushCommand(cmd);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Open Cross-Bar [RB]")) {
        ui_main_menu::Close();
        SetOpen(true);
    }
    ImGui::Separator();

    // Left column: 8 slot buttons (Zone 0)
    ImGui::PushStyleColor(ImGuiCol_Border, !g_ed_focus_right ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, !g_ed_focus_right ? 2.0f : 1.0f);
    ImGui::BeginChild("##QBSlotList", ImVec2(215.0f, 385.0f), true);
    for (int i = 0; i < kNumSlots; ++i) {
        const auto& sl = st.sets[g_ed_set][i];
        const bool sel = (i == g_ed_slot);
        ImGui::PushID(i);
        char row[128];
        const char* mtag = (sl.mode == "sequence") ? "SEQ" : ((sl.mode == "adaptive") ? "ADAPT" : "STAT");
        std::snprintf(row, sizeof(row), "[%-7s] %-5s %s", kSlotNames[i], mtag,
                      sl.resolved.label.empty() ? "-" : sl.resolved.label.c_str());
        if (ImGui::Selectable(row, sel, 0, ImVec2(0.0f, 30.0f))) {
            g_ed_slot = i;
            g_ed_step_idx = 0;
            g_ed_rule_idx = 0;
            g_ed_focus_right = false;
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    if (ImGui::SmallButton("Test Fire Slot")) FireSlotInternal(g_ed_slot);
    ImGui::SameLine();
    if (ImGui::SmallButton("Reload")) ui_overlay::PushCommand("quetz qb reload");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, 10.0f);

    // Right column: Slot editor (Zone 1)
    auto& cur_sl = st.sets[g_ed_set][g_ed_slot];
    ImGui::PushStyleColor(ImGuiCol_Border, g_ed_focus_right ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, g_ed_focus_right ? 2.0f : 1.0f);
    ImGui::BeginChild("##QBSlotInspector", ImVec2(0.0f, 385.0f), true);
    ImGui::TextColored(g_ed_focus_right ? ImVec4(0.45f, 0.92f, 1.0f, 1.0f) : ImVec4(0.95f, 0.82f, 0.44f, 1.0f),
                       "%sSLOT [%s]  —  Now: %s",
                       g_ed_focus_right ? "> " : "", kSlotNames[g_ed_slot], cur_sl.resolved.label.c_str());
    ImGui::SameLine(0.0f, 12.0f);
    bool f_mode = (g_ed_focus_right && g_ed_row == 0);
    if (f_mode) { ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder); ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f); }
    auto mode_btn = [&](const char* lbl, const char* id) {
        const bool active = (cur_sl.mode == id);
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.50f, 0.56f, 1.0f));
        if (ImGui::SmallButton(lbl)) {
            char cmd[64];
            std::snprintf(cmd, sizeof(cmd), "quetz qb mode %d|%d|%s", g_ed_set + 1, g_ed_slot + 1, id);
            ui_overlay::PushCommand(cmd);
            g_ed_focus_right = true; g_ed_row = 0;
        }
        if (active) ImGui::PopStyleColor();
    };
    mode_btn("Static", "static");
    ImGui::SameLine();
    mode_btn("Sequence (DAG)", "sequence");
    ImGui::SameLine();
    mode_btn("Adaptive Rules", "adaptive");
    if (f_mode) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
    ImGui::Separator();

    if (cur_sl.mode == "static") {
        RenderActionFields(false, 2, 3, 4, 5, -1);
        ImGui::Spacing();
        render_action_btn(6, 0, "Save Static Slot", true, [&]() { SendSaveStatic(g_ed_set, g_ed_slot); });
        render_action_btn(6, 1, "Test Fire", false, [&]() { FireSlotInternal(g_ed_slot); });
    } else if (cur_sl.mode == "sequence") {
        const int n_steps = static_cast<int>(cur_sl.steps.size());
        bool f_stp = (g_ed_focus_right && g_ed_row == 2);
        if (f_stp) ImGui::TextColored(kFocusBorder, "> Steps (%d/10)  [Editing: #%d  Active: #%d] <L/R>",
                                      n_steps, n_steps > 0 ? g_ed_step_idx + 1 : 0, cur_sl.active_step);
        else ImGui::Text("Steps (%d/10)  [Editing: #%d  Active: #%d]",
                         n_steps, n_steps > 0 ? g_ed_step_idx + 1 : 0, cur_sl.active_step);
        ImGui::SameLine();
        if (ImGui::SmallButton("+ Add") && n_steps < 10) {
            char cmd[64];
            std::snprintf(cmd, sizeof(cmd), "quetz qb addstep %d|%d", g_ed_set + 1, g_ed_slot + 1);
            ui_overlay::PushCommand(cmd);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Reset Seq")) {
            char cmd[64];
            std::snprintf(cmd, sizeof(cmd), "quetz qb resetseq %d|%d", g_ed_set + 1, g_ed_slot + 1);
            ui_overlay::PushCommand(cmd);
        }

        if (n_steps > 0) {
            ImGui::BeginChild("##QBStepList", ImVec2(0.0f, 78.0f), true);
            for (int i = 0; i < n_steps; ++i) {
                const auto& stp = cur_sl.steps[i];
                const bool is_sel = (i == g_ed_step_idx);
                const bool is_act = (i + 1 == cur_sl.active_step);
                ImGui::PushID(i);
                char row[140];
                std::snprintf(row, sizeof(row), "%s#%d  %s  [%s]",
                              is_act ? "> " : "  ", i + 1,
                              stp.label.empty() ? (stp.action_name.empty() ? stp.resolver.c_str() : stp.action_name.c_str()) : stp.label.c_str(),
                              stp.advance_on.c_str());
                if (ImGui::Selectable(row, is_sel, 0, ImVec2(390.0f, 18.0f))) g_ed_step_idx = i;
                ImGui::SameLine(400.0f);
                if (ImGui::SmallButton("^") && i > 0) {
                    char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb movestep %d|%d|%d|-1", g_ed_set + 1, g_ed_slot + 1, i + 1);
                    ui_overlay::PushCommand(cmd);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("v") && i + 1 < n_steps) {
                    char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb movestep %d|%d|%d|1", g_ed_set + 1, g_ed_slot + 1, i + 1);
                    ui_overlay::PushCommand(cmd);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Del")) {
                    char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb delstep %d|%d|%d", g_ed_set + 1, g_ed_slot + 1, i + 1);
                    ui_overlay::PushCommand(cmd);
                }
                ImGui::PopID();
            }
            ImGui::EndChild();

            RenderActionFields(true, 3, 4, 5, 6, 7);
        }

        ImGui::Separator();
        bool f_to = begin_rfoc(8);
        ImGui::SetNextItemWidth(100.0f);
        ImGui::InputInt("Timeout(s)", &g_buf_rst_timeout);
        if (g_buf_rst_timeout < 0) g_buf_rst_timeout = 0;
        end_rfoc(f_to);
        ImGui::SameLine();
        ImGui::Checkbox("On Target Change", &g_buf_rst_tgt_chg);
        ImGui::SameLine();
        ImGui::Checkbox("On Complete", &g_buf_rst_complete);

        bool rst_txt = false;
        bool f_rr = begin_rfoc(9);
        if (g_req_kbd_focus == 3) { ImGui::SetKeyboardFocusHere(); g_req_kbd_focus = -1; }
        ImGui::SetNextItemWidth(185.0f);
        ImGui::InputText("Recast Ready##RstRec", g_buf_rst_recast, sizeof(g_buf_rst_recast));
        rst_txt |= ImGui::IsItemActive();
        end_rfoc(f_rr);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(185.0f);
        ImGui::InputText("Buff Lost##RstBuff", g_buf_rst_buff, sizeof(g_buf_rst_buff));
        rst_txt |= ImGui::IsItemActive();
        if (rst_txt) g_text_active.store(true, std::memory_order_release);

        render_action_btn(10, 0, "Save Step", true, [&]() { if (n_steps > 0) SendSaveStep(g_ed_set, g_ed_slot, g_ed_step_idx); });
        render_action_btn(10, 1, "Save Reset", false, [&]() { SendSaveReset(g_ed_set, g_ed_slot); });
        render_action_btn(10, 2, "+ Add Step", false, [&]() {
            if (n_steps < 10) {
                char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb addstep %d|%d", g_ed_set + 1, g_ed_slot + 1);
                ui_overlay::PushCommand(cmd);
            }
        });
        render_action_btn(10, 3, "Del Step", false, [&]() {
            if (n_steps > 0) {
                char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb delstep %d|%d|%d", g_ed_set + 1, g_ed_slot + 1, g_ed_step_idx + 1);
                ui_overlay::PushCommand(cmd);
            }
        });
        render_action_btn(10, 4, "Reset Seq", false, [&]() {
            char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb resetseq %d|%d", g_ed_set + 1, g_ed_slot + 1);
            ui_overlay::PushCommand(cmd);
        });
        render_action_btn(10, 5, "Test Fire", false, [&]() { FireSlotInternal(g_ed_slot); });
    } else { // adaptive
        const int n_rules = static_cast<int>(cur_sl.rules.size());
        bool f_ru = (g_ed_focus_right && g_ed_row == 2);
        if (f_ru) ImGui::TextColored(kFocusBorder, "> Priority Rules (%d/10)  [Editing: #%d  Matched: #%d] <L/R>",
                                     n_rules, n_rules > 0 ? g_ed_rule_idx + 1 : 0, cur_sl.active_rule);
        else ImGui::Text("Priority Rules (%d/10)  [Editing: #%d  Matched: #%d]",
                         n_rules, n_rules > 0 ? g_ed_rule_idx + 1 : 0, cur_sl.active_rule);
        ImGui::SameLine();
        if (ImGui::SmallButton("+ Add Rule") && n_rules < 10) {
            char cmd[64];
            std::snprintf(cmd, sizeof(cmd), "quetz qb addrule %d|%d", g_ed_set + 1, g_ed_slot + 1);
            ui_overlay::PushCommand(cmd);
        }

        if (n_rules > 0) {
            ImGui::BeginChild("##QBRuleList", ImVec2(0.0f, 96.0f), true);
            for (int i = 0; i < n_rules; ++i) {
                const auto& ru = cur_sl.rules[i];
                const bool is_sel = (i == g_ed_rule_idx);
                const bool is_act = (i + 1 == cur_sl.active_rule);
                ImGui::PushID(i);
                char row[180];
                std::snprintf(row, sizeof(row), "%s#%d IF %s(%s) -> %s",
                              is_act ? "* " : "  ", i + 1,
                              ru.condition.c_str(), ru.cond_param.c_str(),
                              ru.label.empty() ? ru.resolver.c_str() : ru.label.c_str());
                if (ImGui::Selectable(row, is_sel, 0, ImVec2(410.0f, 18.0f))) g_ed_rule_idx = i;
                ImGui::SameLine(420.0f);
                if (ImGui::SmallButton("^") && i > 0) {
                    char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb moverule %d|%d|%d|-1", g_ed_set + 1, g_ed_slot + 1, i + 1);
                    ui_overlay::PushCommand(cmd);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("v") && i + 1 < n_rules) {
                    char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb moverule %d|%d|%d|1", g_ed_set + 1, g_ed_slot + 1, i + 1);
                    ui_overlay::PushCommand(cmd);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Del")) {
                    char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb delrule %d|%d|%d", g_ed_set + 1, g_ed_slot + 1, i + 1);
                    ui_overlay::PushCommand(cmd);
                }
                ImGui::PopID();
            }
            ImGui::EndChild();

            bool f_cond = begin_rfoc(3);
            ImGui::SetNextItemWidth(220.0f);
            ImGui::Combo("Condition##QBCond", &g_buf_cond, kConditionLabels, IM_ARRAYSIZE(kConditionLabels));
            end_rfoc(f_cond);
            ImGui::SameLine();
            bool f_cp = begin_rfoc(4);
            if (g_req_kbd_focus == 2) { ImGui::SetKeyboardFocusHere(); g_req_kbd_focus = -1; }
            ImGui::SetNextItemWidth(140.0f);
            ImGui::InputTextWithHint("##CondParam", "HP% / Name", g_buf_cond_param, sizeof(g_buf_cond_param));
            if (ImGui::IsItemActive()) g_text_active.store(true, std::memory_order_release);
            end_rfoc(f_cp);
            ImGui::SameLine();
            bool f_rq = begin_rfoc(5);
            ImGui::Checkbox("Ready", &g_buf_req_ready);
            end_rfoc(f_rq);

            RenderActionFields(false, 6, 7, 8, 9, -1);
        }

        render_action_btn(10, 0, "Save Rule", true, [&]() { if (n_rules > 0) SendSaveRule(g_ed_set, g_ed_slot, g_ed_rule_idx); });
        render_action_btn(10, 1, "+ Add Rule", false, [&]() {
            if (n_rules < 10) {
                char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb addrule %d|%d", g_ed_set + 1, g_ed_slot + 1);
                ui_overlay::PushCommand(cmd);
            }
        });
        render_action_btn(10, 2, "Del Rule", false, [&]() {
            if (n_rules > 0) {
                char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb delrule %d|%d|%d", g_ed_set + 1, g_ed_slot + 1, g_ed_rule_idx + 1);
                ui_overlay::PushCommand(cmd);
            }
        });
        render_action_btn(10, 3, "Test Fire", false, [&]() { FireSlotInternal(g_ed_slot); });
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (g_ed_focus_right) {
        ImGui::TextDisabled("U/D: Field | L/R: Change Value / Button | A: Edit / Apply / Save | B: Back to Slots");
    } else {
        ImGui::TextDisabled("U/D: Select Slot | A: Edit Slot | LB/RB: Set | X: Hold RB | Y: Open Cross-Bar | B: Back");
    }
}

bool HandleEditorGamepad(WORD pressed, WORD hold_dpad, WORD confirm_btn, WORD cancel_btn) {
    const bool up = ((pressed | hold_dpad) & kBtnDpadUp) != 0;
    const bool dn = ((pressed | hold_dpad) & kBtnDpadDown) != 0;
    const bool lt = ((pressed | hold_dpad) & kBtnDpadLeft) != 0;
    const bool rt = ((pressed | hold_dpad) & kBtnDpadRight) != 0;

    if (pressed & kBtnLeftShoulder) {
        g_ed_set = (g_ed_set + kNumSets - 1) % kNumSets;
        ui_overlay::PushCommand("quetz qb setset " + std::to_string(g_ed_set + 1));
        return true;
    }
    if (pressed & kBtnRightShoulder) {
        g_ed_set = (g_ed_set + 1) % kNumSets;
        ui_overlay::PushCommand("quetz qb setset " + std::to_string(g_ed_set + 1));
        return true;
    }

    if (!g_ed_focus_right) {
        if (up) { g_ed_slot = (g_ed_slot + kNumSlots - 1) % kNumSlots; g_ed_step_idx = 0; g_ed_rule_idx = 0; }
        if (dn) { g_ed_slot = (g_ed_slot + 1) % kNumSlots; g_ed_step_idx = 0; g_ed_rule_idx = 0; }
        if (pressed & confirm_btn) {
            g_ed_focus_right = true;
            g_ed_row = 0;
            g_ed_btn = 0;
            return true;
        }
        if (pressed & kBtnX) {
            const bool next_hm = !IsHoldMode();
            ui_overlay::PushCommand(next_hm ? "quetz qb holdmode 1" : "quetz qb holdmode 0");
            return true;
        }
        if (pressed & kBtnY) {
            ui_main_menu::Close();
            SetOpen(true);
            return true;
        }
        if (pressed & cancel_btn) {
            return false; // exit Panel::QuickBar back to Main Menu drawer
        }
        return true;
    }

    // Zone 1: Right-hand slot inspector
    QuickBarState st;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        st = g_state;
    }
    const auto& sl = st.sets[g_ed_set][g_ed_slot];
    const int n_steps = static_cast<int>(sl.steps.size());
    const int n_rules = static_cast<int>(sl.rules.size());
    const int max_row = (sl.mode == "static") ? 6 : 10;

    auto wrap = [](int v, int n) -> int {
        if (n <= 0) return 0;
        v %= n;
        if (v < 0) v += n;
        return v;
    };
    auto cycle_mode = [&](int delta) {
        static const char* kModes[3] = { "static", "sequence", "adaptive" };
        int cur = (sl.mode == "sequence") ? 1 : ((sl.mode == "adaptive") ? 2 : 0);
        int nxt = wrap(cur + delta, 3);
        char cmd[64];
        std::snprintf(cmd, sizeof(cmd), "quetz qb mode %d|%d|%s", g_ed_set + 1, g_ed_slot + 1, kModes[nxt]);
        ui_overlay::PushCommand(cmd);
    };

    if (up) g_ed_row = wrap(g_ed_row - 1, max_row + 1);
    if (dn) g_ed_row = wrap(g_ed_row + 1, max_row + 1);

    if (pressed & cancel_btn) {
        if (IsEditorTextInputActive()) {
            CancelEditorTextInput();
        } else {
            g_ed_focus_right = false;
        }
        return true;
    }

    const int delta = rt ? 1 : (lt ? -1 : 0);
    if (g_ed_row == 0) {
        if (delta != 0) cycle_mode(delta);
        else if (pressed & confirm_btn) cycle_mode(1);
    } else if (g_ed_row == 1) {
        if (delta != 0) g_ed_tpl_idx = wrap(g_ed_tpl_idx + delta, IM_ARRAYSIZE(kTemplates));
        if (pressed & confirm_btn) {
            char cmd[128];
            std::snprintf(cmd, sizeof(cmd), "quetz qb template %d|%d|%s",
                          g_ed_set + 1, g_ed_slot + 1, kTemplates[g_ed_tpl_idx]);
            ui_overlay::PushCommand(cmd);
        }
    } else if (sl.mode == "static") {
        if (g_ed_row == 2 && delta != 0) g_buf_resolver = wrap(g_buf_resolver + delta, IM_ARRAYSIZE(kResolvers));
        else if (g_ed_row == 3 && delta != 0) {
            if (g_buf_resolver == 1) g_buf_rtgt = wrap(g_buf_rtgt + delta, IM_ARRAYSIZE(kResolverTargets));
            else if (g_buf_resolver == 0) ApplyLearnedByIndex(g_ed_learned_idx + delta);
        } else if (g_ed_row == 4 && (pressed & confirm_btn)) g_req_kbd_focus = 0;
        else if (g_ed_row == 5 && (pressed & confirm_btn)) g_req_kbd_focus = 1;
        else if (g_ed_row == 6) {
            if (delta != 0) g_ed_btn = wrap(g_ed_btn + delta, 2);
            if (pressed & confirm_btn) {
                if (g_ed_btn == 0) SendSaveStatic(g_ed_set, g_ed_slot);
                else FireSlotInternal(g_ed_slot);
            }
        }
    } else if (sl.mode == "sequence") {
        if (g_ed_row == 2) {
            if (delta != 0 && n_steps > 0) g_ed_step_idx = wrap(g_ed_step_idx + delta, n_steps);
            if ((pressed & confirm_btn) && n_steps == 0) {
                char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb addstep %d|%d", g_ed_set + 1, g_ed_slot + 1);
                ui_overlay::PushCommand(cmd);
            }
        } else if (g_ed_row == 3 && delta != 0) g_buf_resolver = wrap(g_buf_resolver + delta, IM_ARRAYSIZE(kResolvers));
        else if (g_ed_row == 4 && delta != 0) {
            if (g_buf_resolver == 1) g_buf_rtgt = wrap(g_buf_rtgt + delta, IM_ARRAYSIZE(kResolverTargets));
            else if (g_buf_resolver == 0) ApplyLearnedByIndex(g_ed_learned_idx + delta);
        } else if (g_ed_row == 5 && (pressed & confirm_btn)) g_req_kbd_focus = 0;
        else if (g_ed_row == 6 && (pressed & confirm_btn)) g_req_kbd_focus = 1;
        else if (g_ed_row == 7 && delta != 0) g_buf_adv_on = wrap(g_buf_adv_on + delta, IM_ARRAYSIZE(kAdvanceOns));
        else if (g_ed_row == 8 && delta != 0) {
            static constexpr int kTimeouts[] = { 0, 5, 8, 12, 20, 30 };
            int ci = 3;
            for (int i = 0; i < 6; ++i) if (kTimeouts[i] == g_buf_rst_timeout) ci = i;
            g_buf_rst_timeout = kTimeouts[wrap(ci + delta, 6)];
        } else if (g_ed_row == 9 && (pressed & confirm_btn)) g_req_kbd_focus = 3;
        else if (g_ed_row == 10) {
            if (delta != 0) g_ed_btn = wrap(g_ed_btn + delta, 6);
            if (pressed & confirm_btn) {
                switch (g_ed_btn) {
                    case 0: if (n_steps > 0) SendSaveStep(g_ed_set, g_ed_slot, g_ed_step_idx); break;
                    case 1: SendSaveReset(g_ed_set, g_ed_slot); break;
                    case 2: if (n_steps < 10) { char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb addstep %d|%d", g_ed_set + 1, g_ed_slot + 1); ui_overlay::PushCommand(cmd); } break;
                    case 3: if (n_steps > 0) { char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb delstep %d|%d|%d", g_ed_set + 1, g_ed_slot + 1, g_ed_step_idx + 1); ui_overlay::PushCommand(cmd); } break;
                    case 4: { char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb resetseq %d|%d", g_ed_set + 1, g_ed_slot + 1); ui_overlay::PushCommand(cmd); break; }
                    case 5: FireSlotInternal(g_ed_slot); break;
                }
            }
        }
    } else { // adaptive
        if (g_ed_row == 2) {
            if (delta != 0 && n_rules > 0) g_ed_rule_idx = wrap(g_ed_rule_idx + delta, n_rules);
            if ((pressed & confirm_btn) && n_rules == 0) {
                char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb addrule %d|%d", g_ed_set + 1, g_ed_slot + 1);
                ui_overlay::PushCommand(cmd);
            }
        } else if (g_ed_row == 3 && delta != 0) g_buf_cond = wrap(g_buf_cond + delta, IM_ARRAYSIZE(kConditions));
        else if (g_ed_row == 4) {
            if (pressed & confirm_btn) g_req_kbd_focus = 2;
            else if (delta != 0) {
                const std::string c = kConditions[g_buf_cond];
                if (c == "party_hp_below" || c == "marked_hp_below") {
                    static constexpr const char* kHp[] = { "50", "65", "75", "80", "85", "90", "92", "95" };
                    int ci = 5; for (int i = 0; i < 8; ++i) if (std::strcmp(g_buf_cond_param, kHp[i]) == 0) ci = i;
                    std::snprintf(g_buf_cond_param, sizeof(g_buf_cond_param), "%s", kHp[wrap(ci + delta, 8)]);
                } else if (c == "tp_at_least") {
                    static constexpr const char* kTp[] = { "1000", "1500", "2000", "3000" };
                    int ci = 0; for (int i = 0; i < 4; ++i) if (std::strcmp(g_buf_cond_param, kTp[i]) == 0) ci = i;
                    std::snprintf(g_buf_cond_param, sizeof(g_buf_cond_param), "%s", kTp[wrap(ci + delta, 4)]);
                }
            }
        } else if (g_ed_row == 5 && (delta != 0 || (pressed & confirm_btn))) g_buf_req_ready = !g_buf_req_ready;
        else if (g_ed_row == 6 && delta != 0) g_buf_resolver = wrap(g_buf_resolver + delta, IM_ARRAYSIZE(kResolvers));
        else if (g_ed_row == 7 && delta != 0) {
            if (g_buf_resolver == 1) g_buf_rtgt = wrap(g_buf_rtgt + delta, IM_ARRAYSIZE(kResolverTargets));
            else if (g_buf_resolver == 0) ApplyLearnedByIndex(g_ed_learned_idx + delta);
        } else if (g_ed_row == 8 && (pressed & confirm_btn)) g_req_kbd_focus = 0;
        else if (g_ed_row == 9 && (pressed & confirm_btn)) g_req_kbd_focus = 1;
        else if (g_ed_row == 10) {
            if (delta != 0) g_ed_btn = wrap(g_ed_btn + delta, 4);
            if (pressed & confirm_btn) {
                switch (g_ed_btn) {
                    case 0: if (n_rules > 0) SendSaveRule(g_ed_set, g_ed_slot, g_ed_rule_idx); break;
                    case 1: if (n_rules < 10) { char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb addrule %d|%d", g_ed_set + 1, g_ed_slot + 1); ui_overlay::PushCommand(cmd); } break;
                    case 2: if (n_rules > 0) { char cmd[64]; std::snprintf(cmd, sizeof(cmd), "quetz qb delrule %d|%d|%d", g_ed_set + 1, g_ed_slot + 1, g_ed_rule_idx + 1); ui_overlay::PushCommand(cmd); } break;
                    case 3: FireSlotInternal(g_ed_slot); break;
                }
            }
        }
    }
    return true;
}

bool IsEditorTextInputActive() {
    return g_text_active.load(std::memory_order_acquire) || (g_req_kbd_focus >= 0);
}

void CancelEditorTextInput() {
    g_cancel_text.store(true, std::memory_order_release);
    g_req_kbd_focus = -1;
}

} // namespace ui_quick_bar
