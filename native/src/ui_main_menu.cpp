#include "ui_main_menu.h"
#include "ui_quick_bar.h"
#include "ui_assets.h"
#include "ffxi_map.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace ui_main_menu {

namespace {

constexpr WORD kBtnDpadUp        = 0x0001;
constexpr WORD kBtnDpadDown      = 0x0002;
constexpr WORD kBtnDpadLeft      = 0x0004;
constexpr WORD kBtnDpadRight     = 0x0008;
constexpr WORD kBtnStart         = 0x0010;
constexpr WORD kBtnLeftShoulder  = 0x0100;
constexpr WORD kBtnRightShoulder = 0x0200;
constexpr WORD kBtnX             = 0x4000;
constexpr WORD kBtnY             = 0x8000;

enum class Panel {
    None = 0,
    Equipment,
    Macros,
    QuickBar,
    Items,
    Magic,
    Abilities,
    Status,
    Trusts,
    Mounts,
    GearSwap,
    Map,
};

enum class EquipFocus {
    Grid = 0,
    Picker = 1,
    Architect = 2,
};

constexpr int kNumArchButtons = 8;

struct SlotMeta {
    int slot_id;
    const char* short_label;
    const char* gs_name;
};

// Exact FFXI 4x4 visual equipment grid layout (row-major)
constexpr SlotMeta kGridSlots[16] = {
    { 0,  "MAIN",   "main" },
    { 1,  "SUB",    "sub" },
    { 2,  "RANGE",  "range" },
    { 3,  "AMMO",   "ammo" },
    { 4,  "HEAD",   "head" },
    { 9,  "NECK",   "neck" },
    { 11, "L.EAR",  "left_ear" },
    { 12, "R.EAR",  "right_ear" },
    { 5,  "BODY",   "body" },
    { 6,  "HANDS",  "hands" },
    { 13, "L.RING", "left_ring" },
    { 14, "R.RING", "right_ring" },
    { 15, "BACK",   "back" },
    { 10, "WAIST",  "waist" },
    { 7,  "LEGS",   "legs" },
    { 8,  "FEET",   "feet" },
};

const SlotMeta& MetaForSlotId(int slot_id) {
    for (const auto& m : kGridSlots) {
        if (m.slot_id == slot_id) return m;
    }
    return kGridSlots[0];
}

int GridIndexForSlotId(int slot_id) {
    for (int i = 0; i < 16; ++i) {
        if (kGridSlots[i].slot_id == slot_id) return i;
    }
    return 0;
}

std::string ToLower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string EscapeQuoted(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c != '\n' && c != '\r') out.push_back(c);
    }
    return out;
}

int WrapIndex(int v, int n) {
    if (n <= 0) return 0;
    v %= n;
    if (v < 0) v += n;
    return v;
}

std::vector<ui_overlay::MainMenuItem> BuildDefaultMenuItems() {
    return {
        { "equip",     "Equipment",            "",                     true },
        { "macros",    "Macros",               "",                     true },
        { "quickbar",  "Quick Bar [RB]",       "",                     true },
        { "items",     "Items",                "",                     true },
        { "magic",     "Magic",                "",                     true },
        { "abilities", "Abilities",            "",                     true },
        { "status",    "Status",               "",                     true },
        { "trusts",    "Trusts",               "",                     true },
        { "heal",      "Heal / Rest",          "input /heal",          true },
        { "mount",     "Mount / Dismount",     "quetz mount",          true },
        { "map",       "Map",                  "",                     true },
        { "gearswap",  "GearSwap",             "",                     true },
        { "settings",  "QuetzUI Settings [F9]","",                     true },
        { "native_ui", "Toggle Native UI [F10]","",                    true },
    };
}

std::atomic<bool> g_open{ false };
std::atomic<bool> g_gs_weapons_locked{ false };
std::mutex g_mutex;

std::vector<ui_overlay::MainMenuItem> g_menu_items = BuildDefaultMenuItems();
std::array<ui_overlay::EquipItem, 16> g_equipped{};
std::vector<ui_overlay::EquipItem> g_bag_gear;
std::vector<ui_overlay::MountEntry> g_mounts;
ui_overlay::GsSetCatalog g_gs_catalog;
ui_overlay::GsCommandCatalog g_gs_commands;

// GearSwap Modes Panel state
int g_gs_cmd_cursor = 0;
bool g_gs_cmd_scroll = false;
int g_gs_stance_idx = 0; // 0=off, 1=def, 2=hyb
int g_gs_tier_idx = 0;   // 0=high, 1=med, 2=low, 3=meva

// Full Map Panel state
int g_map_floor_idx = -1; // -1 = follow player's current map_id
float g_fullmap_zoom = 1.0f;
float g_fullmap_pan_u = 0.0f;
float g_fullmap_pan_v = 0.0f;

Panel g_active_panel = Panel::None;
int g_menu_cursor = 0;
int g_edit_cursor = 0;
bool g_edit_mode = false;
char g_custom_label[64] = {};
char g_custom_cmd[192] = {};

// Equipment panel state
int g_equip_grid_idx = 0;         // 0..15 into kGridSlots
EquipFocus g_equip_focus = EquipFocus::Grid;
int g_equip_picker_cursor = 0;
int g_equip_hover_idx = -1;
bool g_equip_picker_scroll = false;
char g_equip_filter[64] = {};

// GearSwap Set Architect selector state
int g_gs_cat_idx = 0;
int g_gs_entry_idx = 0;
int g_arch_row = 0;               // 0=Category, 1=Entry, 2=Action Buttons
int g_arch_btn = 0;               // 0..7 action buttons
std::string g_gs_selected_id;

// Mounts panel state
int g_mount_cursor = 0;
bool g_mount_scroll = false;

// Macro Manager state
int g_macro_set = 0;              // 0..9
int g_macro_pal = 0;              // 0=ctrl, 1=alt
int g_macro_slot = 0;             // 0..9
int g_loaded_set = -1;
int g_loaded_pal = -1;
int g_loaded_slot = -1;
uint32_t g_loaded_book_ver = 0;
char g_macro_label[32] = {};
char g_macro_cmd[256] = {};
bool g_macro_focus_editor = false;
bool g_macro_focus_book = false;
int g_macro_ed_cursor = 0;        // 0=Label, 1=Command, 2=Save, 3=Fire, 4=Clear
int g_macro_request_kbd_focus = -1;
bool g_macro_typing = false;
bool g_macro_clear_active = false;
char g_book_name_buf[32] = {};
int g_loaded_book_idx = -1;
bool g_book_rename_req = false;
bool g_book_typing = false;

// List panels state (Items / Magic / Abilities / Trusts)
int g_abil_tab = 0;               // 0=Job Abilities, 1=Weapon Skills
int g_list_cursor = 0;
bool g_list_scroll = false;
int g_trust_cursor = 0;
bool g_trust_scroll = false;

// Magic filter & sort state (controller X toggles Bar <-> List)
int g_magic_type_idx = 0;         // 0=All, 1..N=distinct types present
int g_magic_sort_mode = 0;        // 0=Type+A-Z, 1=A-Z, 2=MP Cost
bool g_magic_focus_bar = false;
int g_magic_bar_cursor = 0;       // 0..N-1=type pills, N=Sort pill

Panel PanelFromId(const std::string& id) {
    if (id == "equip" || id == "equipment") return Panel::Equipment;
    if (id == "macros" || id == "macro") return Panel::Macros;
    if (id == "quickbar" || id == "qb") return Panel::QuickBar;
    if (id == "items" || id == "item") return Panel::Items;
    if (id == "magic" || id == "spells") return Panel::Magic;
    if (id == "abilities" || id == "ja" || id == "ws") return Panel::Abilities;
    if (id == "status") return Panel::Status;
    if (id == "trusts" || id == "trust" || id == "party") return Panel::Trusts;
    if (id == "mount" || id == "mounts") return Panel::Mounts;
    if (id == "gearswap" || id == "gs" || id == "gs_reload") return Panel::GearSwap;
    if (id == "map" || id == "minimap") return Panel::Map;
    return Panel::None;
}

std::vector<int> VisibleMenuIndices(const std::vector<ui_overlay::MainMenuItem>& items) {
    std::vector<int> idx;
    for (int i = 0; i < static_cast<int>(items.size()); ++i) {
        if (items[i].visible) idx.push_back(i);
    }
    return idx;
}

std::vector<ui_overlay::EquipItem> FilteredBagGearForSlot(int slot_id) {
    std::vector<ui_overlay::EquipItem> out;
    const std::string fl = ToLower(g_equip_filter);
    const uint32_t bit = (slot_id >= 0 && slot_id < 16) ? (1u << slot_id) : 0u;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const auto& g : g_bag_gear) {
        if ((g.slot_mask & bit) == 0) continue;
        if (!fl.empty() && ToLower(g.name).find(fl) == std::string::npos) continue;
        out.push_back(g);
    }
    return out;
}

std::string BuildImmediateActionCmd(const ui_overlay::ActionEntry& a) {
    ui_overlay::EntityInfo tgt{};
    const bool has_tgt = ui_overlay::GetCurrentTargetInfo(tgt);
    const std::string exec_tgt = (a.kind == "trust" || a.kind == "item" || a.target == "<me>" ||
                                  !has_tgt || tgt.kind == ui_overlay::EntityKind::Self)
                                     ? std::string("<me>")
                                     : std::to_string(tgt.id);
    if (!a.command.empty()) {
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

int MagicTypeRank(const std::string& t) {
    static const char* kOrder[] = {
        "Blue Magic", "Healing", "Enhancing", "Enfeebling", "Elemental",
        "Dark", "Divine", "Ninjutsu", "Song", "Summoning", "Geomancy",
    };
    for (int i = 0; i < static_cast<int>(sizeof(kOrder) / sizeof(kOrder[0])); ++i) {
        if (t == kOrder[i]) return i;
    }
    return 100;
}

std::vector<std::string> GetMagicTypes(const std::vector<ui_overlay::ActionEntry>& spells) {
    std::vector<std::string> present;
    for (const auto& s : spells) {
        const std::string ty = s.tooltip.empty() ? std::string("Spell") : s.tooltip;
        if (std::find(present.begin(), present.end(), ty) == present.end()) {
            present.push_back(ty);
        }
    }
    std::sort(present.begin(), present.end(), [](const std::string& a, const std::string& b) {
        const int ra = MagicTypeRank(a);
        const int rb = MagicTypeRank(b);
        if (ra != rb) return ra < rb;
        return a < b;
    });
    std::vector<std::string> out;
    out.reserve(present.size() + 1);
    out.push_back("All");
    for (auto& ty : present) out.push_back(std::move(ty));
    return out;
}

std::vector<ui_overlay::ActionEntry> BuildActiveListEntries() {
    auto la = ui_overlay::GetLearnedActionsCopy();
    if (g_active_panel == Panel::Magic) {
        auto types = GetMagicTypes(la.spells);
        g_magic_type_idx = std::max(0, std::min(static_cast<int>(types.size()) - 1, g_magic_type_idx));
        const bool filter_type = (g_magic_type_idx > 0);
        const std::string want_type = filter_type ? types[g_magic_type_idx] : std::string();

        std::vector<ui_overlay::ActionEntry> out;
        out.reserve(la.spells.size());
        for (const auto& e : la.spells) {
            const std::string ty = e.tooltip.empty() ? std::string("Spell") : e.tooltip;
            if (filter_type && ty != want_type) continue;
            out.push_back(e);
        }
        std::sort(out.begin(), out.end(), [](const ui_overlay::ActionEntry& a, const ui_overlay::ActionEntry& b) {
            if (g_magic_sort_mode == 1) {
                return a.name < b.name;
            }
            if (g_magic_sort_mode == 2) {
                if (a.mp_cost != b.mp_cost) return a.mp_cost < b.mp_cost;
                return a.name < b.name;
            }
            const std::string ta = a.tooltip.empty() ? std::string("Spell") : a.tooltip;
            const std::string tb = b.tooltip.empty() ? std::string("Spell") : b.tooltip;
            const int ra = MagicTypeRank(ta);
            const int rb = MagicTypeRank(tb);
            if (ra != rb) return ra < rb;
            if (ta != tb) return ta < tb;
            return a.name < b.name;
        });
        return out;
    }

    if (g_active_panel == Panel::Items) return la.items;
    if (g_active_panel == Panel::Abilities) return (g_abil_tab == 0) ? la.job_abilities : la.weapon_skills;
    return {};
}

std::vector<ui_overlay::ActionEntry> FilteredTrusts() {
    return ui_overlay::GetLearnedActionsCopy().trusts;
}

std::vector<ui_overlay::MountEntry> FilteredMounts() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_mounts;
}

std::vector<std::string> GetGsCategories(const ui_overlay::GsSetCatalog& cat) {
    std::vector<std::string> out;
    for (const auto& e : cat.entries) {
        if (std::find(out.begin(), out.end(), e.category) == out.end()) {
            out.push_back(e.category);
        }
    }
    return out;
}

std::vector<int> GetGsEntriesForCategory(const ui_overlay::GsSetCatalog& cat, const std::string& category) {
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(cat.entries.size()); ++i) {
        if (cat.entries[i].category == category) out.push_back(i);
    }
    return out;
}

void ActivateMenuItem(const ui_overlay::MainMenuItem& item) {
    if (item.id == "settings") {
        ui_overlay::ToggleVisible();
        return;
    }
    if (item.id == "native_ui") {
        ui_overlay::ToggleQuetzMode();
        return;
    }
    if (item.id == "mount") {
        auto ps = ui_overlay::GetPlayerStateCopy();
        if (ps.status == 85) {
            ui_overlay::PushCommand("input /dismount");
            ui_overlay::ShowToastMsg("Dismounting...", 1.8);
            Close();
            return;
        }
        g_active_panel = Panel::Mounts;
        g_mount_cursor = 0;
        g_mount_scroll = true;
        ui_overlay::PushCommand("quetz refreshmounts");
        return;
    }
    Panel p = PanelFromId(item.id);
    if (p != Panel::None) {
        g_active_panel = p;
        g_list_cursor = 0;
        g_list_scroll = true;
        if (p == Panel::Magic) {
            g_magic_focus_bar = false;
            g_magic_type_idx = 0;
            g_magic_bar_cursor = 0;
        }
        if (p == Panel::Equipment) {
            g_equip_focus = EquipFocus::Grid;
            g_equip_picker_cursor = 0;
            g_equip_hover_idx = -1;
            ui_overlay::PushCommand("quetz refreshequip");
        } else if (p == Panel::Macros) {
            g_macro_set = ui_overlay::GetActiveSet();
            g_loaded_set = -1; // Force reload of editor buffers
            g_loaded_book_idx = -1;
            g_macro_focus_editor = false;
            g_macro_focus_book = false;
            g_macro_ed_cursor = 0;
            g_macro_request_kbd_focus = -1;
            g_macro_typing = false;
            g_book_rename_req = false;
            g_book_typing = false;
        } else if (p == Panel::Trusts) {
            g_trust_cursor = 0;
            g_trust_scroll = true;
        } else if (p == Panel::Mounts) {
            g_mount_cursor = 0;
            g_mount_scroll = true;
            ui_overlay::PushCommand("quetz refreshmounts");
        } else if (p == Panel::GearSwap) {
            g_gs_cmd_cursor = 0;
            g_gs_cmd_scroll = true;
            ui_overlay::PushCommand("quetz refreshgs");
        } else if (p == Panel::Map) {
            g_map_floor_idx = -1;
            g_fullmap_pan_u = 0.0f;
            g_fullmap_pan_v = 0.0f;
        }
        return;
    }
    if (!item.command.empty()) {
        ui_overlay::PushCommand(item.command);
        ui_overlay::ShowToastMsg("Ran: " + item.label, 1.8);
    }
}

std::string BuildGearSwapLuaSet() {
    std::array<ui_overlay::EquipItem, 16> eq;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        eq = g_equipped;
    }
    std::string out = "sets.exported = {\n";
    for (const auto& m : kGridSlots) {
        const auto& it = eq[m.slot_id];
        if (it.id == 0 || it.name.empty()) continue;
        out += "    ";
        out += m.gs_name;
        out += " = ";
        if (!it.augments.empty()) {
            out += "{ name=\"" + EscapeQuoted(it.name) + "\", augments={ ";
            // Split comma-separated augments cleanly
            size_t start = 0;
            bool first = true;
            while (start < it.augments.size()) {
                size_t comma = it.augments.find(", ", start);
                std::string aug = (comma == std::string::npos)
                                      ? it.augments.substr(start)
                                      : it.augments.substr(start, comma - start);
                if (!aug.empty()) {
                    if (!first) out += ", ";
                    out += "\"" + EscapeQuoted(aug) + "\"";
                    first = false;
                }
                if (comma == std::string::npos) break;
                start = comma + 2;
            }
            out += " } },\n";
        } else {
            out += "\"" + EscapeQuoted(it.name) + "\",\n";
        }
    }
    out += "}\n";
    return out;
}

void SyncMacroEditorBuffers(const std::array<ui_overlay::MacroSet, ui_overlay::kNumSets>& book) {
    const uint32_t ver = ui_overlay::GetMacroBookVersion();
    if (g_loaded_book_ver == ver && g_loaded_set == g_macro_set && g_loaded_pal == g_macro_pal && g_loaded_slot == g_macro_slot) return;
    g_loaded_book_ver = ver;
    g_loaded_set = g_macro_set;
    g_loaded_pal = g_macro_pal;
    g_loaded_slot = g_macro_slot;
    const auto& sl = book[g_macro_set].palettes[g_macro_pal][g_macro_slot];
    std::snprintf(g_macro_label, sizeof(g_macro_label), "%s", sl.label.c_str());
    std::snprintf(g_macro_cmd, sizeof(g_macro_cmd), "%s", sl.command.c_str());
}

void UseEquippedItem(int slot_id) {
    ui_overlay::EquipItem it;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (slot_id >= 0 && slot_id < 16) it = g_equipped[slot_id];
    }
    if (it.id == 0 || !it.usable || it.name.empty()) {
        ui_overlay::ShowToastMsg("Selected slot has no usable enchanted item", 2.0);
        return;
    }
    ui_overlay::PushCommand("input /item \"" + it.name + "\" <me>");
    ui_overlay::ShowToastMsg("Using: " + it.name, 2.0);
}

void RenderItemStatsInspector(const ui_overlay::EquipItem& insp,
                              const ui_overlay::EquipItem& equipped_in_slot,
                              const SlotMeta& sel_meta,
                              bool is_preview,
                              float pane_w,
                              float pane_h) {
    ImGui::BeginChild("##EquipStatsPane", ImVec2(pane_w, pane_h), true);

    if (is_preview) {
        ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, 1.0f), "[PREVIEW]");
    } else {
        ImGui::TextColored(ImVec4(0.45f, 0.88f, 1.0f, 1.0f), "[EQUIPPED]");
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", sel_meta.short_label);
    if (!insp.bag_short.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("[%s]", insp.bag_short.c_str());
    }

    if (insp.id == 0 || insp.name.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("(empty slot)");
        ImGui::EndChild();
        return;
    }

    ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
    ImGui::TextColored(is_preview ? ImVec4(1.0f, 0.94f, 0.72f, 1.0f) : ImVec4(0.95f, 0.98f, 1.0f, 1.0f),
                       "%s", insp.name.c_str());
    ImGui::PopTextWrapPos();

    if (insp.rare || insp.ex) {
        std::string tags;
        if (insp.rare) tags += "[Rare] ";
        if (insp.ex) tags += "[Ex]";
        ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 0.90f), "%s", tags.c_str());
    }

    if (is_preview && equipped_in_slot.id != 0 && !equipped_in_slot.name.empty()) {
        ImGui::TextDisabled("Equipped: %s", equipped_in_slot.name.c_str());
    }

    // Level / iLvl / Weapon DMG+Delay header
    std::string lv_line;
    char tmp[64];
    if (insp.level > 0) {
        std::snprintf(tmp, sizeof(tmp), "Lv.%d", insp.level);
        lv_line += tmp;
    }
    if (insp.item_level > 0) {
        std::snprintf(tmp, sizeof(tmp), "%siLvl %d", lv_line.empty() ? "" : "  ", insp.item_level);
        lv_line += tmp;
    }
    const bool desc_has_dmg = (insp.desc.rfind("DMG:", 0) == 0);
    if (insp.damage > 0 && !desc_has_dmg) {
        std::snprintf(tmp, sizeof(tmp), "%sDMG:%d Delay:%d", lv_line.empty() ? "" : "  ", insp.damage, insp.delay);
        lv_line += tmp;
    }
    if (!lv_line.empty()) {
        ImGui::TextColored(ImVec4(0.75f, 0.88f, 0.98f, 1.0f), "%s", lv_line.c_str());
    }

    ImGui::Separator();

    // Full item description / stats
    if (!insp.desc.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
        ImGui::TextUnformatted(insp.desc.c_str());
        ImGui::PopTextWrapPos();
    } else {
        ImGui::TextDisabled("(no stat description)");
    }

    // Decoded Augments
    if (!insp.augments.empty()) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.38f, 1.0f), "Augments:");
        size_t start = 0;
        while (start < insp.augments.size()) {
            size_t comma = insp.augments.find(", ", start);
            std::string aug = (comma == std::string::npos)
                                  ? insp.augments.substr(start)
                                  : insp.augments.substr(start, comma - start);
            if (!aug.empty()) {
                ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
                ImGui::TextColored(ImVec4(1.0f, 0.90f, 0.56f, 1.0f), "  + %s", aug.c_str());
                ImGui::PopTextWrapPos();
            }
            if (comma == std::string::npos) break;
            start = comma + 2;
        }
    }

    // Enchantment charges / cast & recast delay
    if (insp.usable || insp.max_charges > 0) {
        ImGui::Separator();
        char chg_line[160];
        if (insp.charges >= 0 && insp.max_charges > 0) {
            std::snprintf(chg_line, sizeof(chg_line), "Charges: %d/%d", insp.charges, insp.max_charges);
        } else if (insp.max_charges > 0) {
            std::snprintf(chg_line, sizeof(chg_line), "Max Charges: %d", insp.max_charges);
        } else {
            std::snprintf(chg_line, sizeof(chg_line), "Enchanted / Usable");
        }
        ImGui::TextColored(ImVec4(0.42f, 1.0f, 0.82f, 1.0f), "%s", chg_line);
        if (insp.cast_delay > 0 || insp.recast_delay > 0) {
            if (insp.recast_delay >= 60) {
                ImGui::TextDisabled("Use Delay: %ds | Recast: %dm %ds",
                                    insp.cast_delay, insp.recast_delay / 60, insp.recast_delay % 60);
            } else {
                ImGui::TextDisabled("Use Delay: %ds | Recast: %ds",
                                    insp.cast_delay, insp.recast_delay);
            }
        }
    }

    // Equippable Jobs
    if (!insp.jobs_str.empty()) {
        ImGui::Separator();
        ImGui::PushTextWrapPos(ImGui::GetContentRegionAvail().x);
        ImGui::TextDisabled("Jobs: %s", insp.jobs_str.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::EndChild();
}

void RenderEquipmentPanel() {
    std::array<ui_overlay::EquipItem, 16> eq;
    ui_overlay::GsSetCatalog gs_cat;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        eq = g_equipped;
        gs_cat = g_gs_catalog;
    }

    const SlotMeta& sel_meta = kGridSlots[g_equip_grid_idx];
    const auto& sel_item = eq[sel_meta.slot_id];
    auto candidates = FilteredBagGearForSlot(sel_meta.slot_id);
    const int count = static_cast<int>(candidates.size());
    if (count > 0) g_equip_picker_cursor = WrapIndex(g_equip_picker_cursor, count);

    const float total_w = ImGui::GetContentRegionAvail().x;
    constexpr float kGridW = 364.0f;
    constexpr float kGap = 8.0f;
    constexpr float kPaneH = 310.0f;
    const float rem_w = std::max(380.0f, total_w - kGridW - kGap * 2.0f);
    const float stats_w = std::max(240.0f, std::min(340.0f, rem_w * 0.50f));

    // Determine which item the middle inspector shows BEFORE rendering the right picker,
    // using the previous frame's hovered candidate index (for zero-flicker live preview).
    const ui_overlay::EquipItem* insp_ptr = &sel_item;
    bool insp_is_preview = false;
    if (g_equip_hover_idx >= 0 && g_equip_hover_idx < count) {
        insp_ptr = &candidates[g_equip_hover_idx];
        insp_is_preview = true;
    } else if (g_equip_focus == EquipFocus::Picker && count > 0) {
        insp_ptr = &candidates[g_equip_picker_cursor];
        insp_is_preview = true;
    }

    const bool focus_grid = (g_equip_focus == EquipFocus::Grid);
    const bool focus_picker = (g_equip_focus == EquipFocus::Picker);
    const bool focus_arch = (g_equip_focus == EquipFocus::Architect);
    const ImVec4 kFocusBorder(0.42f, 0.88f, 1.0f, 1.0f);
    const ImVec4 kIdleBorder(0.28f, 0.42f, 0.62f, 0.55f);

    // Column 1: 4x4 Equipment Grid
    ImGui::PushStyleColor(ImGuiCol_Border, focus_grid ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, focus_grid ? 2.0f : 1.0f);
    ImGui::BeginChild("##EquipGridPane", ImVec2(kGridW, kPaneH), true);
    ImGui::TextColored(focus_grid ? ImVec4(0.45f, 0.92f, 1.0f, 1.0f) : ImVec4(0.55f, 0.72f, 0.88f, 0.85f),
                       focus_grid ? "> EQUIPPED (4x4)" : "EQUIPPED (4x4)");
    ImGui::SameLine(0.0f, 10.0f);
    ImGui::TextColored(ImVec4(0.85f, 0.92f, 1.0f, 0.75f),
                       "[%s]", focus_grid ? "GRID" : (focus_picker ? "PICKER" : "GEARSWAP"));

    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            if (col > 0) ImGui::SameLine(0.0f, 4.0f);
            const int idx = row * 4 + col;
            const SlotMeta& m = kGridSlots[idx];
            const auto& it = eq[m.slot_id];
            const bool is_sel = (idx == g_equip_grid_idx);

            ImGui::PushID(idx);
            ImGui::PushStyleColor(ImGuiCol_Button,
                is_sel ? ImVec4(0.20f, 0.38f, 0.62f, 0.96f) :
                it.usable ? ImVec4(0.14f, 0.28f, 0.34f, 0.92f) :
                            ImVec4(0.12f, 0.16f, 0.23f, 0.92f));
            ImGui::PushStyleColor(ImGuiCol_Border,
                is_sel ? ImVec4(0.50f, 0.88f, 1.0f, 1.0f) : ImVec4(0.28f, 0.38f, 0.52f, 0.65f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, is_sel ? 2.0f : 1.0f);

            if (ImGui::Button("##slotcard", ImVec2(82.0f, 62.0f))) {
                g_equip_grid_idx = idx;
                g_equip_focus = EquipFocus::Picker;
                g_equip_picker_cursor = 0;
                g_equip_hover_idx = -1;
            }
            const ImVec2 bmin = ImGui::GetItemRectMin();
            const ImVec2 bmax = ImGui::GetItemRectMax();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ui_assets::DrawGemSheen(dl, bmin, bmax,
                                    IM_COL32(255, 255, 255, is_sel ? 115 : (it.id != 0 ? 72 : 35)));

            dl->AddText(ImVec2(bmin.x + 5.0f, bmin.y + 4.0f),
                        is_sel ? IM_COL32(150, 225, 255, 255) : IM_COL32(155, 175, 200, 210),
                        m.short_label);
            if (it.usable) {
                dl->AddText(ImVec2(bmax.x - 32.0f, bmin.y + 4.0f), IM_COL32(95, 255, 215, 255), "USE");
            }

            const std::string disp = (it.id != 0 && !it.name.empty()) ? it.name : "(empty)";
            dl->PushClipRect(ImVec2(bmin.x + 4.0f, bmin.y + 20.0f), ImVec2(bmax.x - 4.0f, bmax.y - 4.0f), true);
            dl->AddText(ImVec2(bmin.x + 5.0f, bmin.y + 22.0f),
                        (it.id != 0) ? IM_COL32(242, 246, 255, 255) : IM_COL32(115, 125, 140, 170),
                        disp.c_str());
            if (!it.augments.empty()) {
                dl->AddText(ImVec2(bmin.x + 5.0f, bmin.y + 42.0f), IM_COL32(255, 218, 120, 215), "+Aug");
            } else if (it.usable && it.charges >= 0) {
                char cb[20];
                std::snprintf(cb, sizeof(cb), "%d chg", it.charges);
                dl->AddText(ImVec2(bmin.x + 5.0f, bmin.y + 42.0f), IM_COL32(120, 235, 220, 215), cb);
            } else if (it.item_level > 0) {
                char ib[20];
                std::snprintf(ib, sizeof(ib), "i%d", it.item_level);
                dl->AddText(ImVec2(bmin.x + 5.0f, bmin.y + 42.0f), IM_COL32(150, 195, 240, 185), ib);
            }
            dl->PopClipRect();

            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, kGap);

    // Column 2: Full Item Stats Inspector
    RenderItemStatsInspector(*insp_ptr, sel_item, sel_meta, insp_is_preview, stats_w, kPaneH);

    ImGui::SameLine(0.0f, kGap);

    // Column 3: Bag Gear Picker for Selected Slot
    ImGui::PushStyleColor(ImGuiCol_Border, focus_picker ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, focus_picker ? 2.0f : 1.0f);
    ImGui::BeginChild("##EquipPickerPane", ImVec2(0.0f, kPaneH), true);
    ImGui::TextColored(focus_picker ? ImVec4(0.45f, 0.92f, 1.0f, 1.0f) : ImVec4(0.55f, 0.72f, 0.88f, 0.85f),
                       focus_picker ? "> %s" : "%s", sel_meta.short_label);
    ImGui::SameLine();
    ImGui::TextDisabled("(%d found)", count);

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 68.0f);
    ImGui::InputTextWithHint("##EquipFilter", "Filter Inv + W1-W8...", g_equip_filter, sizeof(g_equip_filter));
    ImGui::SameLine();
    if (ImGui::SmallButton("Unequip")) {
        char cmd[64];
        std::snprintf(cmd, sizeof(cmd), "quetz equip %d 0 0", sel_meta.slot_id);
        ui_overlay::PushCommand(cmd);
        g_equip_focus = EquipFocus::Grid;
        g_equip_hover_idx = -1;
    }
    ImGui::Separator();

    int next_hover_idx = -1;
    ImGui::BeginChild("##EquipCandList", ImVec2(0.0f, 0.0f), false);
    for (int i = 0; i < count; ++i) {
        const auto& g = candidates[i];
        const bool sel = (focus_picker && i == g_equip_picker_cursor);
        ImGui::PushID(i);
        char row[160];
        std::snprintf(row, sizeof(row), "%s  [%s]%s%s",
                      g.name.c_str(),
                      g.bag_short.c_str(),
                      !g.augments.empty() ? " *" : "",
                      g.usable ? " [U]" : "");
        if (ImGui::Selectable(row, sel)) {
            g_equip_picker_cursor = i;
            char cmd[64];
            std::snprintf(cmd, sizeof(cmd), "quetz equip %d %d %d", sel_meta.slot_id, g.bag_id, g.bag_index);
            ui_overlay::PushCommand(cmd);
            g_equip_focus = EquipFocus::Grid;
            g_equip_hover_idx = -1;
        }
        if (ImGui::IsItemHovered()) {
            next_hover_idx = i;
        }
        if (sel && g_equip_picker_scroll) {
            ImGui::SetScrollHereY(0.5f);
            g_equip_picker_scroll = false;
        }
        ImGui::PopID();
    }
    if (count == 0) ImGui::TextDisabled("(no matching gear in Inv / W1-W8)");
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    g_equip_hover_idx = next_hover_idx;

    // Bottom GearSwap Set Architect Strip (controller zone 2)
    auto trigger_arch_btn = [&](int btn_idx, const ui_overlay::GsSetEntry* entry) {
        switch (btn_idx) {
            case 0:
                if (entry) {
                    ui_overlay::PushCommand("quetz gsexport " + entry->id);
                    ui_overlay::ShowToastMsg("Saved equipped gear -> " + entry->label, 2.4);
                }
                break;
            case 1:
                if (entry) {
                    char cmd[320];
                    std::snprintf(cmd, sizeof(cmd), "quetz gsexportslot %d %s", sel_meta.slot_id, entry->id.c_str());
                    ui_overlay::PushCommand(cmd);
                    ui_overlay::ShowToastMsg(std::string("Saved ") + sel_meta.short_label + " -> " + entry->label, 2.2);
                }
                break;
            case 2:
                if (entry && entry->saved_count > 0) {
                    ui_overlay::PushCommand("quetz gsequip " + entry->id);
                    ui_overlay::ShowToastMsg("Equipping " + entry->label + "...", 2.0);
                }
                break;
            case 3:
                UseEquippedItem(sel_meta.slot_id);
                break;
            case 4:
                ui_overlay::PushCommand(std::string("gs disable ") + sel_meta.gs_name);
                ui_overlay::ShowToastMsg(std::string("GS locked slot: ") + sel_meta.short_label, 2.0);
                break;
            case 5:
                ui_overlay::PushCommand(std::string("gs enable ") + sel_meta.gs_name);
                ui_overlay::ShowToastMsg(std::string("GS unlocked slot: ") + sel_meta.short_label, 2.0);
                break;
            case 6: {
                const std::string lua_tbl = BuildGearSwapLuaSet();
                ImGui::SetClipboardText(lua_tbl.c_str());
                ui_overlay::PushCommand("quetz saveset");
                ui_overlay::ShowToastMsg("Copied Lua set & saved data/saved_sets.lua", 2.4);
                break;
            }
            case 7:
                ui_overlay::PushCommand("quetz refreshequip");
                break;
            default:
                break;
        }
    };

    ImGui::PushStyleColor(ImGuiCol_Border, focus_arch ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, focus_arch ? 2.0f : 1.0f);
    ImGui::BeginChild("##EquipArchPane", ImVec2(0.0f, 114.0f), true);
    ImGui::TextColored(focus_arch ? ImVec4(0.45f, 0.92f, 1.0f, 1.0f) : ImVec4(0.55f, 0.78f, 0.95f, 0.90f),
                       focus_arch ? "> GEARSWAP SET ARCHITECT" : "GEARSWAP SET ARCHITECT");
    ImGui::SameLine(0.0f, 12.0f);
    if (!gs_cat.source_label.empty()) {
        ImGui::TextColored(gs_cat.is_live_gs ? ImVec4(0.42f, 1.0f, 0.62f, 1.0f)
                                             : ImVec4(0.75f, 0.82f, 0.92f, 0.90f),
                           "[%s]", gs_cat.source_label.c_str());
    } else {
        ImGui::TextDisabled("(loading sets...)");
    }

    auto cats = GetGsCategories(gs_cat);
    const ui_overlay::GsSetEntry* active_entry = nullptr;
    if (!cats.empty()) {
        g_gs_cat_idx = std::max(0, std::min(static_cast<int>(cats.size()) - 1, g_gs_cat_idx));
        const std::string& cur_cat = cats[g_gs_cat_idx];
        auto cat_entries = GetGsEntriesForCategory(gs_cat, cur_cat);

        const bool cat_foc = (focus_arch && g_arch_row == 0);
        if (cat_foc) {
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.18f, 0.36f, 0.56f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        ImGui::SetNextItemWidth(165.0f);
        std::string cat_disp = cat_foc ? ("< " + cur_cat + " >") : cur_cat;
        if (ImGui::BeginCombo("##GsCatCombo", cat_disp.c_str())) {
            for (int i = 0; i < static_cast<int>(cats.size()); ++i) {
                const bool is_sel = (i == g_gs_cat_idx);
                if (ImGui::Selectable(cats[i].c_str(), is_sel)) {
                    g_gs_cat_idx = i;
                    g_gs_entry_idx = 0;
                    cat_entries = GetGsEntriesForCategory(gs_cat, cats[i]);
                }
                if (is_sel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (cat_foc) {
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
        }

        if (!cat_entries.empty()) {
            g_gs_entry_idx = std::max(0, std::min(static_cast<int>(cat_entries.size()) - 1, g_gs_entry_idx));
            active_entry = &gs_cat.entries[cat_entries[g_gs_entry_idx]];
            g_gs_selected_id = active_entry->id;

            const bool ent_foc = (focus_arch && g_arch_row == 1);
            char cur_lbl[210];
            if (active_entry->saved_count > 0) {
                std::snprintf(cur_lbl, sizeof(cur_lbl), "%s%s  [%d/16]%s",
                              ent_foc ? "< " : "", active_entry->label.c_str(),
                              active_entry->saved_count, ent_foc ? " >" : "");
            } else {
                std::snprintf(cur_lbl, sizeof(cur_lbl), "%s%s  [empty]%s",
                              ent_foc ? "< " : "", active_entry->label.c_str(), ent_foc ? " >" : "");
            }

            if (ent_foc) {
                ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.18f, 0.36f, 0.56f, 0.95f));
                ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
            }
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##GsEntryCombo", cur_lbl)) {
                for (int i = 0; i < static_cast<int>(cat_entries.size()); ++i) {
                    const auto& e = gs_cat.entries[cat_entries[i]];
                    const bool is_sel = (i == g_gs_entry_idx);
                    char row[192];
                    if (e.saved_count > 0) {
                        std::snprintf(row, sizeof(row), "%s  [%d/16]", e.label.c_str(), e.saved_count);
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.68f, 1.0f, 0.76f, 1.0f));
                    } else {
                        std::snprintf(row, sizeof(row), "%s  [empty]", e.label.c_str());
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.76f, 0.80f, 0.86f, 0.82f));
                    }
                    if (ImGui::Selectable(row, is_sel)) {
                        g_gs_entry_idx = i;
                        active_entry = &e;
                        g_gs_selected_id = e.id;
                    }
                    ImGui::PopStyleColor();
                    if (is_sel) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (ent_foc) {
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(2);
            }

            if (active_entry->saved_count > 0) {
                ImGui::TextColored(ImVec4(0.72f, 0.92f, 0.78f, 0.90f), "Saved (%d/16): %s",
                                   active_entry->saved_count, active_entry->summary.c_str());
            } else {
                ImGui::TextDisabled("Saved: (empty)");
            }
        }
    }

    auto render_arch_btn = [&](int idx, const char* lbl, bool disabled, bool accent) {
        const bool bfoc = (focus_arch && g_arch_row == 2 && g_arch_btn == idx);
        if (idx > 0) ImGui::SameLine();
        ImGui::BeginDisabled(disabled);
        if (accent) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.44f, 0.30f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.56f, 0.38f, 1.0f));
        }
        if (bfoc) {
            ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        if (ImGui::Button(lbl)) {
            g_equip_focus = EquipFocus::Architect;
            g_arch_row = 2;
            g_arch_btn = idx;
            trigger_arch_btn(idx, active_entry);
        }
        if (bfoc) {
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
        }
        if (accent) ImGui::PopStyleColor(2);
        ImGui::EndDisabled();
    };

    char slot_btn[48];
    std::snprintf(slot_btn, sizeof(slot_btn), "Save %s -> Set", sel_meta.short_label);
    render_arch_btn(0, "Save Equipped -> Set", active_entry == nullptr, true);
    render_arch_btn(1, slot_btn, active_entry == nullptr, false);
    render_arch_btn(2, "Equip Set", active_entry == nullptr || active_entry->saved_count == 0, false);
    render_arch_btn(3, "Use Item [Y]", !sel_item.usable, false);
    render_arch_btn(4, "Lock", false, false);
    render_arch_btn(5, "Unlock", false, false);
    render_arch_btn(6, "Copy Lua", false, false);
    render_arch_btn(7, "Refresh", false, false);

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::TextDisabled("LB/RB: Switch Zone (Grid/Picker/GearSwap) | A: Confirm | B: Back | X: GearSwap/Unequip | Y: Use Item");
}

void RenderMountsPanel() {
    auto ps = ui_overlay::GetPlayerStateCopy();
    if (ps.status == 85) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.24f, 0.20f, 0.95f));
        if (ImGui::Button("Dismount Now", ImVec2(-1.0f, 30.0f))) {
            ui_overlay::PushCommand("input /dismount");
            ui_overlay::ShowToastMsg("Dismounting...", 1.8);
            Close();
        }
        ImGui::PopStyleColor();
        ImGui::Separator();
    }

    auto mounts = FilteredMounts();
    const int count = static_cast<int>(mounts.size());
    if (count > 0) g_mount_cursor = WrapIndex(g_mount_cursor, count);

    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 0.90f), "Owned Mounts (%d)", count);
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 62.0f);
    if (ImGui::SmallButton("Refresh")) {
        ui_overlay::PushCommand("quetz refreshmounts");
    }
    ImGui::Separator();

    ImGui::BeginChild("##MountListScroll", ImVec2(0.0f, 250.0f), true);
    for (int i = 0; i < count; ++i) {
        const auto& m = mounts[i];
        const bool sel = (i == g_mount_cursor);
        ImGui::PushID(static_cast<int>(m.id));
        if (ImGui::Selectable(m.name.c_str(), sel, 0, ImVec2(390.0f, 22.0f))) {
            g_mount_cursor = i;
            ui_overlay::PushCommand("input /mount \"" + m.name + "\"");
            ui_overlay::ShowToastMsg("Calling mount: " + m.name, 2.0);
            Close();
        }
        if (sel && g_mount_scroll) {
            ImGui::SetScrollHereY(0.5f);
            g_mount_scroll = false;
        }
        if (ImGui::IsItemHovered() && !m.desc.empty()) {
            ImGui::SetTooltip("%s", m.desc.c_str());
        }
        ImGui::SameLine(406.0f);
        if (ImGui::SmallButton("+Bar")) {
            ui_overlay::QueueAssignAction("mount", m.name, "");
        }
        ImGui::PopID();
    }
    if (count == 0) ImGui::TextDisabled("(no owned mounts found — click Refresh)");
    ImGui::EndChild();
    ImGui::TextDisabled("A/Click: Call Mount | Y/+Bar: Macro | L/R: Page | B: Back");
}

void RenderGearSwapPanel() {
    ui_overlay::GsCommandCatalog cat;
    std::string main_name, sub_name;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        cat = g_gs_commands;
        main_name = g_equipped[0].name;
        sub_name  = g_equipped[1].name;
    }
    const bool wlocked = g_gs_weapons_locked.load(std::memory_order_relaxed);

    ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s",
                       cat.source_label.empty() ? "GearSwap" : cat.source_label.c_str());
    if (!cat.active_mode.empty()) {
        ImGui::SameLine(0.0f, 12.0f);
        ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.65f, 1.0f), "[%s]", cat.active_mode.c_str());
    }
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 62.0f);
    if (ImGui::SmallButton("Refresh")) ui_overlay::PushCommand("quetz refreshgs");
    ImGui::Separator();

    // Main / Sub weapon lock toggle bar
    if (wlocked) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.44f, 0.10f, 0.96f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.76f, 0.54f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.82f, 0.30f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
    }
    if (ImGui::SmallButton(wlocked ? "LOCKED: Main / Sub [X]" : "UNLOCKED: Main / Sub [X]")) {
        ui_overlay::PushCommand("quetz weaponlock");
    }
    if (wlocked) {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(3);
    }
    ImGui::SameLine(0.0f, 10.0f);
    const char* m_disp = main_name.empty() ? "(none)" : main_name.c_str();
    const char* s_disp = sub_name.empty() ? "(none)" : sub_name.c_str();
    if (wlocked) {
        ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.36f, 1.0f), "%s / %s", m_disp, s_disp);
    } else {
        ImGui::TextDisabled("%s / %s", m_disp, s_disp);
    }
    ImGui::Separator();

    if (cat.has_stance || cat.has_tier) {
        if (cat.has_stance) {
            if (ImGui::SmallButton("Offense")) { g_gs_stance_idx = 0; ui_overlay::PushCommand("gs c off"); }
            ImGui::SameLine();
            if (ImGui::SmallButton("Defense")) { g_gs_stance_idx = 1; ui_overlay::PushCommand("gs c def"); }
            ImGui::SameLine();
            if (ImGui::SmallButton("Hybrid"))  { g_gs_stance_idx = 2; ui_overlay::PushCommand("gs c hyb"); }
        }
        if (cat.has_stance && cat.has_tier) ImGui::SameLine(0.0f, 16.0f);
        if (cat.has_tier) {
            if (ImGui::SmallButton("High")) { g_gs_tier_idx = 0; ui_overlay::PushCommand("gs c high"); }
            ImGui::SameLine();
            if (ImGui::SmallButton("Med"))  { g_gs_tier_idx = 1; ui_overlay::PushCommand("gs c med"); }
            ImGui::SameLine();
            if (ImGui::SmallButton("Low"))  { g_gs_tier_idx = 2; ui_overlay::PushCommand("gs c low"); }
            ImGui::SameLine();
            if (ImGui::SmallButton("MEVA")) { g_gs_tier_idx = 3; ui_overlay::PushCommand("gs c meva"); }
        }
        ImGui::Separator();
    }

    const int count = static_cast<int>(cat.commands.size());
    if (count > 0) g_gs_cmd_cursor = WrapIndex(g_gs_cmd_cursor, count);

    ImGui::BeginChild("##GsCmdList", ImVec2(0.0f, 224.0f), true);
    std::string last_group;
    for (int i = 0; i < count; ++i) {
        const auto& c = cat.commands[i];
        if (c.group != last_group) {
            last_group = c.group;
            ImGui::TextColored(ImVec4(0.60f, 0.78f, 0.98f, 0.90f), "-- %s --", c.group.c_str());
        }
        const bool sel = (i == g_gs_cmd_cursor);
        ImGui::PushID(i);
        char row[180];
        std::snprintf(row, sizeof(row), "%s  (%s)", c.label.c_str(), c.command.c_str());
        if (ImGui::Selectable(row, sel, 0, ImVec2(390.0f, 20.0f))) {
            g_gs_cmd_cursor = i;
            ui_overlay::PushCommand(c.command);
            ui_overlay::ShowToastMsg("GS: " + c.label, 1.8);
        }
        if (sel && g_gs_cmd_scroll) {
            ImGui::SetScrollHereY(0.5f);
            g_gs_cmd_scroll = false;
        }
        if (ImGui::IsItemHovered() && !c.desc.empty()) {
            ImGui::SetTooltip("%s", c.desc.c_str());
        }
        ImGui::SameLine(406.0f);
        if (ImGui::SmallButton("+Bar")) {
            ui_overlay::QueueAssignAction("cmd", c.label, c.command);
        }
        ImGui::PopID();
    }
    if (count == 0) ImGui::TextDisabled("(no GearSwap commands loaded — click Refresh)");
    ImGui::EndChild();

    if (cat.has_stance || cat.has_tier) {
        ImGui::TextDisabled("LB: Stance | RB: Tier | X: Lock Main/Sub | A: Run | Y/+Bar: Macro | B: Back");
    } else {
        ImGui::TextDisabled("X: Lock Main/Sub | A/Click: Run | Y/+Bar: Macro | L/R: Page | B: Back");
    }
}

void RenderMapPanel() {
    auto ms = ui_overlay::GetMapStateCopy();
    auto entities = ui_overlay::GetEntitiesCopy();
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    ui_overlay::GetPlayerPosCopy(px, py, pz);
    const uint32_t tid = ui_overlay::GetEffectiveTargetIdCopy();

    ffxi_map::MapProjection proj;
    const bool has_proj = ffxi_map::ProjectPlayer(ms.zone_id, ms.map_id, px, py, pz, proj);
    const float player_u = has_proj ? proj.player_u : ms.player_u;
    const float player_v = has_proj ? proj.player_v : ms.player_v;
    const float uv_yalm_x = has_proj ? proj.uv_per_yalm_x : ms.uv_per_yalm_x;
    const float uv_yalm_y = has_proj ? proj.uv_per_yalm_y : ms.uv_per_yalm_y;

    auto floors = ffxi_map::GetAvailableMapIds(ms.zone_id);
    int display_map_id = has_proj ? proj.map_id : ms.map_id;
    if (g_map_floor_idx >= 0 && g_map_floor_idx < static_cast<int>(floors.size())) {
        display_map_id = floors[g_map_floor_idx];
    }

    int tw = 0, th = 0;
    void* tex = ffxi_map::GetMapTexture(ms.zone_id, display_map_id, &tw, &th);
    const char* src_badge = tex ? ffxi_map::GetCurrentMapSource() : "Radar";

    // Header controls
    ImGui::TextColored(ImVec4(0.55f, 0.88f, 1.0f, 1.0f), "%s",
                       ms.zone_name.empty() ? ("Zone " + std::to_string(ms.zone_id)).c_str() : ms.zone_name.c_str());
    if (!ms.pos_text.empty()) {
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.90f, 0.55f, 1.0f), "%s", ms.pos_text.c_str());
    }
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::TextColored(ImVec4(0.48f, 0.95f, 0.65f, 1.0f), "[%s]", src_badge);
    ImGui::SameLine(0.0f, 12.0f);
    if (floors.size() > 1) {
        if (ImGui::SmallButton("<##FloorPrev")) {
            if (g_map_floor_idx < 0) g_map_floor_idx = 0;
            g_map_floor_idx = WrapIndex(g_map_floor_idx - 1, static_cast<int>(floors.size()));
        }
        ImGui::SameLine();
        ImGui::Text("F%d (%zu)", display_map_id, floors.size());
        ImGui::SameLine();
        if (ImGui::SmallButton(">##FloorNext")) {
            if (g_map_floor_idx < 0) g_map_floor_idx = 0;
            g_map_floor_idx = WrapIndex(g_map_floor_idx + 1, static_cast<int>(floors.size()));
        }
        ImGui::SameLine(0.0f, 10.0f);
    }
    if (ImGui::SmallButton("-##MapZmDn")) g_fullmap_zoom = std::max(1.0f, g_fullmap_zoom - 0.5f);
    ImGui::SameLine();
    ImGui::Text("%.1fx", g_fullmap_zoom);
    ImGui::SameLine();
    if (ImGui::SmallButton("+##MapZmUp")) g_fullmap_zoom = std::min(6.0f, g_fullmap_zoom + 0.5f);
    ImGui::SameLine();
    if (ImGui::SmallButton("Center")) { g_fullmap_pan_u = 0.0f; g_fullmap_pan_v = 0.0f; }
    ImGui::SameLine();
    if (ImGui::SmallButton(ui_overlay::IsMinimapVisible() ? "Hide Mini" : "Show Mini")) {
        ui_overlay::ToggleMinimap();
    }

    const float map_sz = 520.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + map_sz, p0.y + map_sz);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, IM_COL32(10, 15, 24, 245), 4.0f);

    const float span = 1.0f / std::max(1.0f, g_fullmap_zoom);
    const float half = span * 0.5f;
    float cx = (g_fullmap_zoom > 1.01f) ? (player_u + g_fullmap_pan_u) : 0.5f;
    float cy = (g_fullmap_zoom > 1.01f) ? (player_v + g_fullmap_pan_v) : 0.5f;
    cx = std::max(half, std::min(1.0f - half, cx));
    cy = std::max(half, std::min(1.0f - half, cy));
    const float u0 = cx - half;
    const float v0 = cy - half;

    if (tex) {
        dl->AddImage(reinterpret_cast<ImTextureID>(tex), p0, p1,
                     ImVec2(u0, v0), ImVec2(u0 + span, v0 + span),
                     IM_COL32(255, 255, 255, 255));
    } else {
        const ImVec2 ctr(p0.x + map_sz * 0.5f, p0.y + map_sz * 0.5f);
        for (int i = 1; i <= 4; ++i) {
            dl->AddCircle(ctr, map_sz * 0.11f * static_cast<float>(i), IM_COL32(75, 115, 155, 95), 48, 1.0f);
        }
    }

    auto uv_to_px = [&](float u, float v) -> ImVec2 {
        return ImVec2(p0.x + ((u - u0) / span) * map_sz,
                      p0.y + ((v - v0) / span) * map_sz);
    };

    // Subtle A-O / 1-15 FFXI grid overlay
    const ImU32 grid_col = IM_COL32(160, 200, 240, tex ? 46 : 62);
    for (int i = 1; i < 15; ++i) {
        const float f = static_cast<float>(i) / 15.0f;
        const ImVec2 vx = uv_to_px(f, v0);
        const ImVec2 vy = uv_to_px(u0, f);
        dl->AddLine(ImVec2(vx.x, p0.y), ImVec2(vx.x, p1.y), grid_col, 1.0f);
        dl->AddLine(ImVec2(p0.x, vy.y), ImVec2(p1.x, vy.y), grid_col, 1.0f);
    }
    for (int i = 0; i < 15; ++i) {
        char lbl[8];
        std::snprintf(lbl, sizeof(lbl), "%c", static_cast<char>('A' + i));
        const ImVec2 top_pt = uv_to_px((i + 0.5f) / 15.0f, v0);
        dl->AddText(ImVec2(top_pt.x - 3.0f, p0.y + 3.0f), IM_COL32(235, 245, 255, 185), lbl);
        std::snprintf(lbl, sizeof(lbl), "%d", i + 1);
        const ImVec2 left_pt = uv_to_px(u0, (i + 0.5f) / 15.0f);
        dl->AddText(ImVec2(p0.x + 3.0f, left_pt.y - 6.0f), IM_COL32(235, 245, 255, 185), lbl);
    }

    ImGui::InvisibleButton("##FullMapCanvas", ImVec2(map_sz, map_sz));
    const bool canvas_clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const bool canvas_hovered = ImGui::IsItemHovered();
    const ImVec2 mouse_pos = ImGui::GetIO().MousePos;

    // Mouse-wheel zoom & drag to pan when zoomed > 1.0x
    if (canvas_hovered && ImGui::GetIO().MouseWheel != 0.0f) {
        g_fullmap_zoom = std::max(1.0f, std::min(6.0f, g_fullmap_zoom + ImGui::GetIO().MouseWheel * 0.5f));
    }
    if (canvas_hovered && g_fullmap_zoom > 1.01f && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        g_fullmap_pan_u = std::max(-0.5f, std::min(0.5f, g_fullmap_pan_u - (delta.x / map_sz) * span));
        g_fullmap_pan_v = std::max(-0.5f, std::min(0.5f, g_fullmap_pan_v - (delta.y / map_sz) * span));
    }

    uint32_t click_id = 0;
    float best_d2 = 12.0f * 12.0f;
    const ui_overlay::EntityInfo* hovered_ent = nullptr;
    float best_h2 = 12.0f * 12.0f;

    // Draw entity dots (floor-filtered via map.ini AABBs)
    for (const auto& e : entities) {
        if (e.kind == ui_overlay::EntityKind::Self) continue;
        if (!ffxi_map::IsEntityOnMap(ms.zone_id, display_map_id, e.x, e.y, e.z, pz)) continue;
        const float eu = player_u + (e.x - px) * uv_yalm_x;
        const float ev = player_v + (e.y - py) * uv_yalm_y;
        const ImVec2 pt = uv_to_px(eu, ev);
        if (pt.x < p0.x - 6.0f || pt.x > p1.x + 6.0f || pt.y < p0.y - 6.0f || pt.y > p1.y + 6.0f) continue;

        ImU32 col = IM_COL32(140, 225, 140, 240);
        float rad = 4.0f;
        if (e.kind == ui_overlay::EntityKind::Party) { col = IM_COL32(85, 225, 255, 255); rad = 4.8f; }
        else if (e.kind == ui_overlay::EntityKind::Enemy) {
            col = (e.claim_id != 0) ? IM_COL32(255, 145, 55, 255) : IM_COL32(255, 82, 82, 245);
            rad = 4.3f;
        } else if (e.kind == ui_overlay::EntityKind::Player) {
            col = IM_COL32(220, 228, 245, 220);
            rad = 3.5f;
        }
        dl->AddCircleFilled(pt, rad + 1.2f, IM_COL32(0, 0, 0, 210), 12);
        dl->AddCircleFilled(pt, rad, col, 12);
        if (tid != 0 && e.id == tid) {
            dl->AddCircle(pt, rad + 4.5f, IM_COL32(255, 232, 75, 255), 16, 2.0f);
        }

        const float dx = mouse_pos.x - pt.x;
        const float dy = mouse_pos.y - pt.y;
        const float d2 = dx * dx + dy * dy;
        if (canvas_hovered && d2 < best_h2) { best_h2 = d2; hovered_ent = &e; }
        if (canvas_clicked && d2 < best_d2) { best_d2 = d2; click_id = e.id; }
    }
    if (click_id != 0) ui_overlay::SelectTargetById(click_id);
    if (hovered_ent) {
        ImGui::SetTooltip("%s  (%d%% HP, %.1fy)", hovered_ent->name.c_str(), hovered_ent->hpp, hovered_ent->distance);
    }

    // Player arrow
    const ImVec2 pc = uv_to_px(player_u, player_v);
    const float fwd_x = std::cos(ms.heading);
    const float fwd_y = -std::sin(ms.heading);
    const float rgt_x = -fwd_y;
    const float rgt_y = fwd_x;
    const ImVec2 tip(pc.x + fwd_x * 9.5f, pc.y + fwd_y * 9.5f);
    const ImVec2 b_l(pc.x - fwd_x * 6.0f + rgt_x * 5.5f, pc.y - fwd_y * 6.0f + rgt_y * 5.5f);
    const ImVec2 b_r(pc.x - fwd_x * 6.0f - rgt_x * 5.5f, pc.y - fwd_y * 6.0f - rgt_y * 5.5f);
    dl->AddTriangleFilled(tip, b_l, b_r, IM_COL32(255, 255, 255, 255));
    dl->AddTriangle(tip, b_l, b_r, IM_COL32(10, 14, 22, 255), 1.6f);

    dl->PopClipRect();
    dl->AddRect(p0, p1, IM_COL32(105, 155, 215, 210), 4.0f, 0, 1.5f);

    ImGui::TextDisabled("LB/RB: Floor | D-Pad: Pan | A: Zoom | X: Center | Y: Minimap | B: Back");
}

void RenderMacroPanel() {
    auto book = ui_overlay::GetMacroBookCopy();
    auto bmeta = ui_overlay::GetMacroBooksMetaCopy();
    const uint32_t bver = ui_overlay::GetMacroBookVersion();
    if (g_loaded_book_idx != bmeta.active_book || (g_loaded_book_ver != bver && !g_book_typing)) {
        g_loaded_book_idx = bmeta.active_book;
        const std::string& nm = bmeta.names[bmeta.active_book];
        std::snprintf(g_book_name_buf, sizeof(g_book_name_buf), "%s",
                      nm.empty() ? ("Book " + std::to_string(bmeta.active_book + 1)).c_str() : nm.c_str());
    }
    SyncMacroEditorBuffers(book);

    const ImVec4 kFocusBorder(0.42f, 0.88f, 1.0f, 1.0f);
    const ImVec4 kIdleBorder(0.28f, 0.42f, 0.62f, 0.55f);

    // Book Switcher & Rename Bar
    ImGui::PushStyleColor(ImGuiCol_Border, g_macro_focus_book ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, g_macro_focus_book ? 2.0f : 1.0f);
    if (ImGui::BeginChild("##MacroBookBar", ImVec2(0.0f, 34.0f), true, ImGuiWindowFlags_NoScrollbar)) {
        if (g_macro_clear_active) {
            ImGui::ClearActiveID();
            g_macro_clear_active = false;
        }
        if (ImGui::SmallButton("<##MBkPrev")) {
            ui_overlay::PushCommand("quetz book prev");
        }
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.42f, 1.0f), "%sBook %d/%d:",
                           g_macro_focus_book ? "> " : "", bmeta.active_book + 1, ui_overlay::kNumBooks);
        ImGui::SameLine(0.0f, 6.0f);
        ImGui::SetNextItemWidth(156.0f);
        if (g_book_rename_req) {
            ImGui::SetWindowFocus();
            ImGui::SetKeyboardFocusHere();
            g_book_rename_req = false;
        }
        if (ImGui::InputText("##BookName", g_book_name_buf, sizeof(g_book_name_buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
            ui_overlay::PushCommand(std::string("quetz renamebook \"") + EscapeQuoted(g_book_name_buf) + "\"");
        }
        g_book_typing = ImGui::IsItemActive();
        if (ImGui::IsItemClicked()) { g_macro_focus_book = true; g_macro_focus_editor = false; }
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::SmallButton("Rename")) {
            ui_overlay::PushCommand(std::string("quetz renamebook \"") + EscapeQuoted(g_book_name_buf) + "\"");
        }
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::SmallButton(">##MBkNext")) {
            ui_overlay::PushCommand("quetz book next");
        }
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::SetNextItemWidth(190.0f);
        const std::string& cur_bn = bmeta.names[bmeta.active_book];
        char preview[64];
        std::snprintf(preview, sizeof(preview), "Jump: %d - %s", bmeta.active_book + 1,
                      cur_bn.empty() ? ("Book " + std::to_string(bmeta.active_book + 1)).c_str() : cur_bn.c_str());
        if (ImGui::BeginCombo("##BookPick", preview)) {
            for (int b = 0; b < ui_overlay::kNumBooks; ++b) {
                const bool bsel = (b == bmeta.active_book);
                const std::string& bn = bmeta.names[b];
                char opt[64];
                std::snprintf(opt, sizeof(opt), "%2d: %s", b + 1,
                              bn.empty() ? ("Book " + std::to_string(b + 1)).c_str() : bn.c_str());
                if (ImGui::Selectable(opt, bsel)) {
                    ui_overlay::PushCommand("quetz book " + std::to_string(b + 1));
                }
                if (bsel) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::TextColored(ImVec4(0.55f, 0.82f, 1.0f, 1.0f), "SET:");
    ImGui::SameLine(0.0f, 8.0f);
    if (ImGui::SmallButton("<##MSetPrev")) { g_macro_set = WrapIndex(g_macro_set - 1, ui_overlay::kNumSets); g_loaded_set = -1; }
    ImGui::SameLine();
    ImGui::Text("%d / %d", g_macro_set + 1, ui_overlay::kNumSets);
    ImGui::SameLine();
    if (ImGui::SmallButton(">##MSetNext")) { g_macro_set = WrapIndex(g_macro_set + 1, ui_overlay::kNumSets); g_loaded_set = -1; }
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::RadioButton("CTRL (LT)", &g_macro_pal, 0)) g_loaded_pal = -1;
    ImGui::SameLine();
    if (ImGui::RadioButton("ALT (RT)", &g_macro_pal, 1)) g_loaded_pal = -1;
    ImGui::SameLine(0.0f, 16.0f);
    if (ImGui::SmallButton("Set Active Bar")) {
        ui_overlay::SetActiveSet(g_macro_set);
        ui_overlay::ShowToastMsg("Active bar set to " + std::to_string(g_macro_set + 1), 1.8);
    }
    ImGui::Separator();

    // Left: 10 slots list
    const bool slots_foc = (!g_macro_focus_editor && !g_macro_focus_book);
    ImGui::PushStyleColor(ImGuiCol_Border, slots_foc ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, slots_foc ? 2.0f : 1.0f);
    ImGui::BeginChild("##MacroSlotsPane", ImVec2(320.0f, 224.0f), true);
    static const char* kKeys[10] = { "1","2","3","4","5","6","7","8","9","0" };
    for (int i = 0; i < ui_overlay::kNumSlots; ++i) {
        const auto& sl = book[g_macro_set].palettes[g_macro_pal][i];
        const bool sel = (i == g_macro_slot);
        char row[160];
        if (!sl.label.empty() || !sl.command.empty()) {
            std::snprintf(row, sizeof(row), "[%s] %-10.10s  %s", kKeys[i], sl.label.c_str(), sl.command.c_str());
        } else {
            std::snprintf(row, sizeof(row), "[%s] (empty)", kKeys[i]);
        }
        ImGui::PushID(i);
        if (ImGui::Selectable(row, sel)) {
            g_macro_slot = i;
            g_macro_focus_editor = false;
            SyncMacroEditorBuffers(book);
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    ImGui::SameLine(0.0f, 10.0f);

    // Right: Slot editor (Label / Command / Save / Fire / Clear)
    ImGui::PushStyleColor(ImGuiCol_Border, g_macro_focus_editor ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, g_macro_focus_editor ? 2.0f : 1.0f);
    ImGui::BeginChild("##MacroEditorPane", ImVec2(0.0f, 224.0f), true);
    if (g_macro_clear_active) {
        ImGui::ClearActiveID();
        g_macro_clear_active = false;
    }

    ImGui::TextColored(g_macro_pal == 0 ? ImVec4(0.35f, 0.72f, 1.0f, 1.0f) : ImVec4(1.0f, 0.78f, 0.30f, 1.0f),
                       "%sEditing Set %d  %s + %s",
                       g_macro_focus_editor ? "> " : "",
                       g_macro_set + 1, g_macro_pal == 0 ? "CTRL" : "ALT", kKeys[g_macro_slot]);
    ImGui::Spacing();

    const bool lbl_foc = (g_macro_focus_editor && g_macro_ed_cursor == 0);
    if (lbl_foc) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.18f, 0.34f, 0.54f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
    }
    if (g_macro_request_kbd_focus == 0) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        g_macro_request_kbd_focus = -1;
    }
    if (ImGui::InputText("Label##MacroLbl", g_macro_label, sizeof(g_macro_label), ImGuiInputTextFlags_EnterReturnsTrue)) {
        g_macro_ed_cursor = 1;
        g_macro_request_kbd_focus = 1;
    }
    const bool lbl_active = ImGui::IsItemActive();
    if (ImGui::IsItemClicked()) { g_macro_focus_editor = true; g_macro_ed_cursor = 0; }
    if (lbl_foc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(2); }

    const bool cmd_foc = (g_macro_focus_editor && g_macro_ed_cursor == 1);
    if (cmd_foc) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.18f, 0.34f, 0.54f, 0.95f));
        ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
    }
    if (g_macro_request_kbd_focus == 1) {
        ImGui::SetWindowFocus();
        ImGui::SetKeyboardFocusHere();
        g_macro_request_kbd_focus = -1;
    }
    if (ImGui::InputText("Command##MacroCmd", g_macro_cmd, sizeof(g_macro_cmd), ImGuiInputTextFlags_EnterReturnsTrue)) {
        g_macro_ed_cursor = 2;
        g_macro_request_kbd_focus = -1;
    }
    const bool cmd_active = ImGui::IsItemActive();
    if (ImGui::IsItemClicked()) { g_macro_focus_editor = true; g_macro_ed_cursor = 1; }
    if (cmd_foc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(2); }

    g_macro_typing = (lbl_active || cmd_active);

    if (g_macro_typing) {
        ImGui::TextColored(ImVec4(1.0f, 0.88f, 0.40f, 1.0f), "Typing with keyboard... (Enter: Next | B/Esc: Stop)");
    } else {
        ImGui::TextDisabled("Examples: input /magic \"Cure IV\" <stpc>  |  input /ws \"Savage Blade\" <t>");
    }
    ImGui::Spacing();

    auto render_med_btn = [&](int idx, const char* lbl, bool accent, auto on_click) {
        if (idx > 2) ImGui::SameLine();
        const bool bfoc = (g_macro_focus_editor && g_macro_ed_cursor == idx);
        if (accent) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.44f, 0.30f, 0.95f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.56f, 0.38f, 1.0f));
        }
        if (bfoc) {
            ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
        }
        if (ImGui::Button(lbl)) {
            g_macro_focus_editor = true;
            g_macro_ed_cursor = idx;
            on_click();
        }
        if (bfoc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
        if (accent) ImGui::PopStyleColor(2);
    };

    render_med_btn(2, "Save Slot", true, [&]() {
        char cmd[512];
        std::snprintf(cmd, sizeof(cmd), "quetz setslot %d %s %d \"%s\" \"%s\"",
                      g_macro_set + 1, g_macro_pal == 0 ? "ctrl" : "alt", g_macro_slot + 1,
                      EscapeQuoted(g_macro_label).c_str(), EscapeQuoted(g_macro_cmd).c_str());
        ui_overlay::PushCommand(cmd);
        ui_overlay::ShowToastMsg("Saved macro slot!", 1.8);
    });
    render_med_btn(3, "Fire / Test", false, [&]() {
        ui_overlay::SetActiveSet(g_macro_set);
        ui_overlay::FireMacroSlot(g_macro_pal, g_macro_slot);
    });
    render_med_btn(4, "Clear Slot", false, [&]() {
        char cmd[64];
        std::snprintf(cmd, sizeof(cmd), "quetz clear %d %s %d",
                      g_macro_set + 1, g_macro_pal == 0 ? "ctrl" : "alt", g_macro_slot + 1);
        ui_overlay::PushCommand(cmd);
        g_macro_label[0] = '\0';
        g_macro_cmd[0] = '\0';
    });

    ImGui::Spacing();
    ImGui::Separator();
    if (ImGui::Button("Reload bars.lua")) {
        ui_overlay::PushCommand("quetz reloadbars");
        g_loaded_set = -1;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    if (g_macro_focus_book) {
        ImGui::TextDisabled("L/R or LB/RB: Switch Book | A: Rename Book | D/X/B: Back to Slots");
    } else if (g_macro_focus_editor) {
        ImGui::TextDisabled("U/D: Select Field/Btn | A: Edit/Run | Y or B: Back to Slots");
    } else {
        ImGui::TextDisabled("A: Edit Slot | X: Switch Book | LB/RB: Set | U/D: Slot | L/R: CTRL/ALT | B: Back");
    }
}

void RenderActionListPanel() {
    const ImVec4 kFocusBorder(0.42f, 0.88f, 1.0f, 1.0f);
    const ImVec4 kIdleBorder(0.28f, 0.42f, 0.62f, 0.55f);

    if (g_active_panel == Panel::Magic) {
        auto la = ui_overlay::GetLearnedActionsCopy();
        auto types = GetMagicTypes(la.spells);
        const int num_types = static_cast<int>(types.size());
        g_magic_type_idx = std::max(0, std::min(num_types - 1, g_magic_type_idx));
        g_magic_bar_cursor = std::max(0, std::min(num_types, g_magic_bar_cursor));

        static const char* kSortLabels[3] = { "Sort: Type", "Sort: A-Z", "Sort: MP" };

        // Zone 0: Magic Type & Sort bar (controller X toggles focus between Bar and List)
        ImGui::PushStyleColor(ImGuiCol_Border, g_magic_focus_bar ? kFocusBorder : kIdleBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, g_magic_focus_bar ? 2.0f : 1.0f);
        ImGui::BeginChild("##MagicFilterBar", ImVec2(0.0f, 0.0f),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                          ImGuiWindowFlags_NoScrollbar);
        const float max_x = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        for (int i = 0; i < num_types; ++i) {
            const bool is_active = (i == g_magic_type_idx);
            const bool is_bfoc = (g_magic_focus_bar && i == g_magic_bar_cursor);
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
                g_magic_type_idx = i;
                g_magic_bar_cursor = i;
                g_magic_focus_bar = false;
                g_list_cursor = 0;
                g_list_scroll = true;
            }
            if (is_bfoc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
            if (is_active) ImGui::PopStyleColor();
            ImGui::PopID();
        }
        // Sort pill at end of bar
        {
            const char* slbl = kSortLabels[g_magic_sort_mode % 3];
            const float next_w = ImGui::CalcTextSize(slbl).x + 18.0f;
            const float last_x = ImGui::GetItemRectMax().x;
            if (last_x + ImGui::GetStyle().ItemSpacing.x + next_w < max_x) {
                ImGui::SameLine();
            }
            const bool is_bfoc = (g_magic_focus_bar && g_magic_bar_cursor == num_types);
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.34f, 0.28f, 0.95f));
            if (is_bfoc) {
                ImGui::PushStyleColor(ImGuiCol_Border, kFocusBorder);
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 2.0f);
            }
            if (ImGui::SmallButton(slbl)) {
                g_magic_sort_mode = (g_magic_sort_mode + 1) % 3;
                g_magic_bar_cursor = num_types;
                g_list_cursor = 0;
                g_list_scroll = true;
            }
            if (is_bfoc) { ImGui::PopStyleVar(); ImGui::PopStyleColor(); }
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    } else if (g_active_panel == Panel::Abilities) {
        if (ImGui::RadioButton("Job Abilities", &g_abil_tab, 0)) { g_list_cursor = 0; g_list_scroll = true; }
        ImGui::SameLine();
        if (ImGui::RadioButton("Weapon Skills", &g_abil_tab, 1)) { g_list_cursor = 0; g_list_scroll = true; }
        ImGui::Separator();
    }

    auto entries = BuildActiveListEntries();
    const int count = static_cast<int>(entries.size());
    if (count > 0) g_list_cursor = WrapIndex(g_list_cursor, count);

    const bool list_focused = (g_active_panel != Panel::Magic) || !g_magic_focus_bar;
    ImGui::PushStyleColor(ImGuiCol_Border, list_focused ? kFocusBorder : kIdleBorder);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, (g_active_panel == Panel::Magic && list_focused) ? 2.0f : 1.0f);
    ImGui::BeginChild("##MainActionScroll", ImVec2(0.0f, 250.0f), true);
    for (int i = 0; i < count; ++i) {
        const auto& e = entries[i];
        const bool sel = (list_focused && i == g_list_cursor);
        ImGui::PushID(i);

        const ImTextureID elem_icon = (g_active_panel == Panel::Magic) ? ui_assets::GetElementIcon(e.element) : static_cast<ImTextureID>(0);
        char row[176];
        const char* pad = elem_icon ? "      " : "";
        if (e.kind == "item") {
            if (e.tooltip == "Equipped") std::snprintf(row, sizeof(row), "%s  [Eq]", e.name.c_str());
            else if (e.tooltip == "Temporary") std::snprintf(row, sizeof(row), "%s  [Temp] x%d", e.name.c_str(), e.count);
            else if (e.count > 0) std::snprintf(row, sizeof(row), "%s  (x%d)", e.name.c_str(), e.count);
            else std::snprintf(row, sizeof(row), "%s", e.name.c_str());
        } else if (g_active_panel == Panel::Magic && g_magic_type_idx == 0 && !e.tooltip.empty()) {
            if (e.mp_cost > 0) std::snprintf(row, sizeof(row), "%s%s  [%s]  (%d MP)", pad, e.name.c_str(), e.tooltip.c_str(), e.mp_cost);
            else std::snprintf(row, sizeof(row), "%s%s  [%s]", pad, e.name.c_str(), e.tooltip.c_str());
        } else if (e.mp_cost > 0) std::snprintf(row, sizeof(row), "%s%s  (%d MP)", pad, e.name.c_str(), e.mp_cost);
        else if (e.tp_cost > 0) std::snprintf(row, sizeof(row), "%s%s  (%d TP)", pad, e.name.c_str(), e.tp_cost);
        else std::snprintf(row, sizeof(row), "%s%s", pad, e.name.c_str());

        const float row_h = elem_icon ? 22.0f : 20.0f;
        if (ImGui::Selectable(row, sel, 0, ImVec2(390.0f, row_h))) {
            g_list_cursor = i;
            g_magic_focus_bar = false;
            ui_overlay::PushCommand(BuildImmediateActionCmd(e));
        }
        if (elem_icon) {
            const ImVec2 rmin = ImGui::GetItemRectMin();
            ImGui::GetWindowDrawList()->AddImage(elem_icon,
                                                 ImVec2(rmin.x + 3.0f, rmin.y + 2.0f),
                                                 ImVec2(rmin.x + 21.0f, rmin.y + 20.0f));
        }
        if (sel && g_list_scroll) {
            ImGui::SetScrollHereY(0.5f);
            g_list_scroll = false;
        }
        ImGui::SameLine(406.0f);
        if (ImGui::SmallButton("+Bar")) {
            ui_overlay::QueueAssignAction(e.kind, e.name, e.target);
        }
        ImGui::PopID();
    }
    if (count == 0) ImGui::TextDisabled("(no matching entries)");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    if (g_active_panel == Panel::Magic) {
        ImGui::TextDisabled("X: Bar/List | A: Cast | Y/+Bar: Macro | L/R: Page | LB/RB: Type | B: Back");
    } else if (g_active_panel == Panel::Abilities) {
        ImGui::TextDisabled("A/Click: Use | Y/+Bar: Macro | L/R: Page | X or LB/RB: Tab | B: Back");
    } else {
        ImGui::TextDisabled("A/Click: Use | Y/+Bar: Macro | L/R: Page | B: Back");
    }
}

void RenderStatusPanel() {
    auto ps = ui_overlay::GetPlayerStateCopy();
    auto buffs = ui_overlay::GetBuffsCopy();

    ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "%s", ps.name.empty() ? "(Unknown)" : ps.name.c_str());
    ImGui::SameLine(0.0f, 16.0f);
    ImGui::Text("%s %d / %s %d", ps.main_job.c_str(), ps.main_job_level, ps.sub_job.c_str(), ps.sub_job_level);
    ImGui::Separator();

    ImGui::Text("HP: %d / %d", ps.hp, ps.max_hp);
    ImGui::SameLine(180.0f);
    ImGui::Text("MP: %d / %d", ps.mp, ps.max_mp);
    ImGui::SameLine(340.0f);
    ImGui::Text("TP: %d", ps.tp);

    ImGui::Text("Zone: %s", ps.zone.empty() ? "(unknown)" : ps.zone.c_str());
    ImGui::Text("Gil: %u", ps.gil);
    ImGui::Text("Camera Lock-On: %s", ps.target_locked ? "LOCKED" : "Free");
    if (!ps.target_name.empty()) {
        ImGui::Text("Native <t>: %s (%d%%)", ps.target_name.c_str(), ps.target_hpp);
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("Active Buffs (%zu):", buffs.size());
    ImGui::BeginChild("##StatusBuffs", ImVec2(0.0f, 110.0f), true);
    for (const auto& b : buffs) {
        if (b.remaining >= 0.0f) ImGui::Text("%s  (%.0fs)", b.name.c_str(), b.remaining);
        else ImGui::TextUnformatted(b.name.c_str());
    }
    if (buffs.empty()) ImGui::TextDisabled("(none)");
    ImGui::EndChild();
    ImGui::Spacing();
    if (ImGui::Button("Heal / Rest")) ui_overlay::PushCommand("input /heal");
    ImGui::SameLine();
    if (ImGui::Button("Unlock Camera")) ui_overlay::PushCommand("quetz unlock");
    ImGui::Spacing();
    ImGui::TextDisabled("A: Heal / Rest | X: Unlock Camera | B: Back");
}

void RenderTrustsPanel() {
    auto party = ui_overlay::GetPartyCopy();
    std::string active_names;
    int active_count = 0;
    for (const auto& m : party) {
        if (!m.is_trust) continue;
        if (!active_names.empty()) active_names += ", ";
        active_names += m.name;
        ++active_count;
    }

    if (active_count > 0) {
        ImGui::TextColored(ImVec4(0.55f, 0.90f, 1.0f, 1.0f), "Active (%d): %s", active_count, active_names.c_str());
    } else {
        ImGui::TextDisabled("Active Trusts: None");
    }
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 108.0f);
    ImGui::BeginDisabled(active_count == 0);
    if (ImGui::SmallButton("Dismiss All [X]")) {
        ui_overlay::PushCommand("input /refa all");
        ui_overlay::ShowToastMsg("Dismissed all Trusts", 1.8);
    }
    ImGui::EndDisabled();
    ImGui::Separator();

    auto trusts = FilteredTrusts();
    const int count = static_cast<int>(trusts.size());
    if (count > 0) g_trust_cursor = WrapIndex(g_trust_cursor, count);

    ImGui::BeginChild("##TrustSummonList", ImVec2(0.0f, 250.0f), true);
    for (int i = 0; i < count; ++i) {
        const auto& t = trusts[i];
        const bool sel = (i == g_trust_cursor);
        ImGui::PushID(i);
        if (ImGui::Selectable(t.name.c_str(), sel, 0, ImVec2(390.0f, 22.0f))) {
            g_trust_cursor = i;
            ui_overlay::PushCommand("input /magic \"" + t.name + "\" <me>");
            ui_overlay::ShowToastMsg("Summoning: " + t.name, 1.8);
        }
        if (sel && g_trust_scroll) {
            ImGui::SetScrollHereY(0.5f);
            g_trust_scroll = false;
        }
        ImGui::SameLine(406.0f);
        if (ImGui::SmallButton("+Bar")) {
            ui_overlay::QueueAssignAction(t.kind, t.name, t.target);
        }
        ImGui::PopID();
    }
    if (count == 0) ImGui::TextDisabled("(no matching Trusts)");
    ImGui::EndChild();
    ImGui::TextDisabled("A/Click: Summon | Y/+Bar: Macro | X: Dismiss All | L/R: Page | B: Back");
}

} // namespace

void SetEquipment(const std::array<ui_overlay::EquipItem, 16>& equipped,
                  const std::vector<ui_overlay::EquipItem>& bag_gear) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_equipped = equipped;
    g_bag_gear = bag_gear;
}

void SetMounts(const std::vector<ui_overlay::MountEntry>& mounts) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_mounts = mounts;
}

void SetGsSetCatalog(const ui_overlay::GsSetCatalog& catalog) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_gs_catalog = catalog;
    // Restore previous selection by ID if present
    if (!g_gs_selected_id.empty()) {
        std::vector<std::string> cats;
        for (const auto& e : g_gs_catalog.entries) {
            if (std::find(cats.begin(), cats.end(), e.category) == cats.end()) {
                cats.push_back(e.category);
            }
        }
        for (const auto& e : g_gs_catalog.entries) {
            if (e.id == g_gs_selected_id) {
                auto cit = std::find(cats.begin(), cats.end(), e.category);
                if (cit != cats.end()) {
                    g_gs_cat_idx = static_cast<int>(cit - cats.begin());
                    int local_idx = 0;
                    for (const auto& e2 : g_gs_catalog.entries) {
                        if (e2.category == e.category) {
                            if (e2.id == e.id) { g_gs_entry_idx = local_idx; break; }
                            ++local_idx;
                        }
                    }
                }
                break;
            }
        }
    }
}

void SetGsCommands(const ui_overlay::GsCommandCatalog& catalog) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::string prev_mode = g_gs_commands.active_mode;
    g_gs_commands = catalog;
    if (g_gs_commands.active_mode.empty() && !prev_mode.empty()) {
        g_gs_commands.active_mode = prev_mode;
    }
}

void SetGsActiveMode(const std::string& mode) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_gs_commands.active_mode = mode;
}

void SetGsWeaponsLocked(bool locked) {
    g_gs_weapons_locked.store(locked, std::memory_order_relaxed);
}

bool IsGsWeaponsLocked() {
    return g_gs_weapons_locked.load(std::memory_order_relaxed);
}

void SetMenuItems(const std::vector<ui_overlay::MainMenuItem>& items) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!items.empty()) g_menu_items = items;
}

void Toggle() {
    const bool next = !g_open.load(std::memory_order_relaxed);
    g_open.store(next, std::memory_order_relaxed);
    if (!next) {
        g_macro_typing = false;
        g_macro_request_kbd_focus = -1;
        g_macro_clear_active = false;
        g_macro_focus_book = false;
        g_book_rename_req = false;
        g_book_typing = false;
    } else if (g_active_panel == Panel::Equipment) {
        ui_overlay::PushCommand("quetz refreshequip");
    }
}

void OpenPanel(const char* panel_id) {
    g_open.store(true, std::memory_order_relaxed);
    if (panel_id && *panel_id) {
        Panel p = PanelFromId(panel_id);
        if (p != Panel::None) {
            g_active_panel = p;
            if (p == Panel::Equipment) ui_overlay::PushCommand("quetz refreshequip");
            else if (p == Panel::Macros) {
                g_macro_set = ui_overlay::GetActiveSet();
                g_loaded_set = -1;
                g_loaded_book_idx = -1;
                g_macro_focus_editor = false;
                g_macro_focus_book = false;
                g_macro_ed_cursor = 0;
                g_macro_request_kbd_focus = -1;
                g_macro_typing = false;
                g_book_rename_req = false;
                g_book_typing = false;
            }
            else if (p == Panel::Mounts) {
                g_mount_cursor = 0;
                g_mount_scroll = true;
                ui_overlay::PushCommand("quetz refreshmounts");
            }
            else if (p == Panel::GearSwap) {
                g_gs_cmd_cursor = 0;
                g_gs_cmd_scroll = true;
                ui_overlay::PushCommand("quetz refreshgs");
            }
            else if (p == Panel::Map) {
                g_map_floor_idx = -1;
                g_fullmap_pan_u = 0.0f;
                g_fullmap_pan_v = 0.0f;
            }
        }
    }
}

void Close() {
    g_open.store(false, std::memory_order_relaxed);
    g_macro_typing = false;
    g_macro_request_kbd_focus = -1;
    g_macro_clear_active = false;
    g_macro_focus_book = false;
    g_book_rename_req = false;
    g_book_typing = false;
}

bool IsOpen() {
    return g_open.load(std::memory_order_relaxed);
}

bool IsTextInputActive() {
    if (!g_open.load(std::memory_order_relaxed)) return false;
    if (g_active_panel == Panel::Macros) {
        return (g_macro_typing || g_macro_request_kbd_focus >= 0 || g_book_typing || g_book_rename_req);
    }
    if (g_active_panel == Panel::QuickBar) {
        return ui_quick_bar::IsEditorTextInputActive();
    }
    return false;
}

void CancelTextInput() {
    g_macro_clear_active = true;
    g_macro_request_kbd_focus = -1;
    g_book_rename_req = false;
    g_book_typing = false;
    ui_quick_bar::CancelEditorTextInput();
}

void HandleGamepadInput(WORD pressed, WORD hold_dpad, WORD confirm_btn, WORD cancel_btn) {
    if (!IsOpen()) return;
    if (pressed & kBtnStart) {
        Close();
        return;
    }

    const WORD up = (pressed & kBtnDpadUp) | (hold_dpad & kBtnDpadUp);
    const WORD dn = (pressed & kBtnDpadDown) | (hold_dpad & kBtnDpadDown);
    const WORD lt = (pressed & kBtnDpadLeft) | (hold_dpad & kBtnDpadLeft);
    const WORD rt = (pressed & kBtnDpadRight) | (hold_dpad & kBtnDpadRight);

    if (g_active_panel == Panel::Equipment) {
        const SlotMeta& m = kGridSlots[g_equip_grid_idx];
        if (pressed & kBtnY) {
            UseEquippedItem(m.slot_id);
            return;
        }
        if (pressed & kBtnRightShoulder) {
            g_equip_focus = static_cast<EquipFocus>((static_cast<int>(g_equip_focus) + 1) % 3);
            return;
        }
        if (pressed & kBtnLeftShoulder) {
            g_equip_focus = static_cast<EquipFocus>((static_cast<int>(g_equip_focus) + 2) % 3);
            return;
        }
        if (g_equip_focus == EquipFocus::Picker) {
            auto cands = FilteredBagGearForSlot(m.slot_id);
            const int cnt = static_cast<int>(cands.size());
            if (cnt > 0) {
                g_equip_picker_cursor = WrapIndex(g_equip_picker_cursor, cnt);
                if (up) { g_equip_picker_cursor = std::max(0, g_equip_picker_cursor - 1); g_equip_picker_scroll = true; }
                if (dn) { g_equip_picker_cursor = std::min(cnt - 1, g_equip_picker_cursor + 1); g_equip_picker_scroll = true; }
                if (lt) { g_equip_picker_cursor = std::max(0, g_equip_picker_cursor - 10); g_equip_picker_scroll = true; }
                if (rt) { g_equip_picker_cursor = std::min(cnt - 1, g_equip_picker_cursor + 10); g_equip_picker_scroll = true; }
                if (pressed & confirm_btn) {
                    const auto& g = cands[g_equip_picker_cursor];
                    char cmd[64];
                    std::snprintf(cmd, sizeof(cmd), "quetz equip %d %d %d", m.slot_id, g.bag_id, g.bag_index);
                    ui_overlay::PushCommand(cmd);
                    g_equip_focus = EquipFocus::Grid;
                    g_equip_hover_idx = -1;
                }
            }
            if (pressed & kBtnX) {
                char cmd[64];
                std::snprintf(cmd, sizeof(cmd), "quetz equip %d 0 0", m.slot_id);
                ui_overlay::PushCommand(cmd);
                g_equip_focus = EquipFocus::Grid;
                g_equip_hover_idx = -1;
            }
            if (pressed & cancel_btn) g_equip_focus = EquipFocus::Grid;
        } else if (g_equip_focus == EquipFocus::Architect) {
            ui_overlay::GsSetCatalog gs_cat;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                gs_cat = g_gs_catalog;
            }
            auto cats = GetGsCategories(gs_cat);
            if (up) g_arch_row = (g_arch_row + 2) % 3;
            if (dn) g_arch_row = (g_arch_row + 1) % 3;

            if (g_arch_row == 0 && !cats.empty()) {
                if (lt) { g_gs_cat_idx = WrapIndex(g_gs_cat_idx - 1, static_cast<int>(cats.size())); g_gs_entry_idx = 0; }
                if (rt) { g_gs_cat_idx = WrapIndex(g_gs_cat_idx + 1, static_cast<int>(cats.size())); g_gs_entry_idx = 0; }
                if (pressed & confirm_btn) g_arch_row = 1;
            } else if (g_arch_row == 1 && !cats.empty()) {
                g_gs_cat_idx = std::max(0, std::min(static_cast<int>(cats.size()) - 1, g_gs_cat_idx));
                auto ce = GetGsEntriesForCategory(gs_cat, cats[g_gs_cat_idx]);
                if (!ce.empty()) {
                    if (lt) g_gs_entry_idx = WrapIndex(g_gs_entry_idx - 1, static_cast<int>(ce.size()));
                    if (rt) g_gs_entry_idx = WrapIndex(g_gs_entry_idx + 1, static_cast<int>(ce.size()));
                    g_gs_entry_idx = std::max(0, std::min(static_cast<int>(ce.size()) - 1, g_gs_entry_idx));
                    g_gs_selected_id = gs_cat.entries[ce[g_gs_entry_idx]].id;
                }
                if (pressed & confirm_btn) { g_arch_row = 2; g_arch_btn = 0; }
            } else if (g_arch_row == 2) {
                if (lt) g_arch_btn = WrapIndex(g_arch_btn - 1, kNumArchButtons);
                if (rt) g_arch_btn = WrapIndex(g_arch_btn + 1, kNumArchButtons);
                if (pressed & confirm_btn) {
                    const ui_overlay::GsSetEntry* entry = nullptr;
                    if (!cats.empty()) {
                        g_gs_cat_idx = std::max(0, std::min(static_cast<int>(cats.size()) - 1, g_gs_cat_idx));
                        auto ce = GetGsEntriesForCategory(gs_cat, cats[g_gs_cat_idx]);
                        if (!ce.empty()) {
                            g_gs_entry_idx = std::max(0, std::min(static_cast<int>(ce.size()) - 1, g_gs_entry_idx));
                            entry = &gs_cat.entries[ce[g_gs_entry_idx]];
                        }
                    }
                    switch (g_arch_btn) {
                        case 0:
                            if (entry) {
                                ui_overlay::PushCommand("quetz gsexport " + entry->id);
                                ui_overlay::ShowToastMsg("Saved equipped gear -> " + entry->label, 2.4);
                            }
                            break;
                        case 1:
                            if (entry) {
                                char cmd[320];
                                std::snprintf(cmd, sizeof(cmd), "quetz gsexportslot %d %s", m.slot_id, entry->id.c_str());
                                ui_overlay::PushCommand(cmd);
                                ui_overlay::ShowToastMsg(std::string("Saved ") + m.short_label + " -> " + entry->label, 2.2);
                            }
                            break;
                        case 2:
                            if (entry && entry->saved_count > 0) {
                                ui_overlay::PushCommand("quetz gsequip " + entry->id);
                                ui_overlay::ShowToastMsg("Equipping " + entry->label + "...", 2.0);
                            }
                            break;
                        case 3:
                            UseEquippedItem(m.slot_id);
                            break;
                        case 4:
                            ui_overlay::PushCommand(std::string("gs disable ") + m.gs_name);
                            ui_overlay::ShowToastMsg(std::string("GS locked slot: ") + m.short_label, 2.0);
                            break;
                        case 5:
                            ui_overlay::PushCommand(std::string("gs enable ") + m.gs_name);
                            ui_overlay::ShowToastMsg(std::string("GS unlocked slot: ") + m.short_label, 2.0);
                            break;
                        case 6: {
                            const std::string lua_tbl = BuildGearSwapLuaSet();
                            if (ImGui::GetCurrentContext()) ImGui::SetClipboardText(lua_tbl.c_str());
                            ui_overlay::PushCommand("quetz saveset");
                            ui_overlay::ShowToastMsg("Copied Lua set & saved data/saved_sets.lua", 2.4);
                            break;
                        }
                        case 7:
                            ui_overlay::PushCommand("quetz refreshequip");
                            break;
                        default:
                            break;
                    }
                }
            }
            if (pressed & cancel_btn) g_equip_focus = EquipFocus::Grid;
        } else {
            int row = g_equip_grid_idx / 4;
            int col = g_equip_grid_idx % 4;
            if (up) row = (row + 3) % 4;
            if (dn) row = (row + 1) % 4;
            if (lt) col = (col + 3) % 4;
            if (rt) col = (col + 1) % 4;
            const int next = row * 4 + col;
            if (next != g_equip_grid_idx) { g_equip_grid_idx = next; g_equip_picker_cursor = 0; }
            if (pressed & confirm_btn) g_equip_focus = EquipFocus::Picker;
            if (pressed & kBtnX) { g_equip_focus = EquipFocus::Architect; g_arch_row = 2; g_arch_btn = 0; }
            if (pressed & cancel_btn) g_active_panel = Panel::None;
        }
        return;
    }

    if (g_active_panel == Panel::Macros) {
        if (g_macro_typing || g_book_typing) {
            if (pressed & cancel_btn) g_macro_clear_active = true;
            return;
        }
        if (g_macro_focus_book) {
            if (lt || (pressed & kBtnLeftShoulder))  { ui_overlay::PushCommand("quetz book prev"); return; }
            if (rt || (pressed & kBtnRightShoulder)) { ui_overlay::PushCommand("quetz book next"); return; }
            if (pressed & confirm_btn) { g_book_rename_req = true; return; }
            if (dn || (pressed & kBtnX) || (pressed & cancel_btn)) { g_macro_focus_book = false; return; }
            if (pressed & kBtnY) { g_macro_focus_book = false; g_macro_focus_editor = true; return; }
            return;
        }
        if (pressed & kBtnY) {
            g_macro_focus_editor = !g_macro_focus_editor;
            return;
        }
        if (g_macro_focus_editor) {
            if (up) g_macro_ed_cursor = WrapIndex(g_macro_ed_cursor - 1, 5);
            if (dn) g_macro_ed_cursor = WrapIndex(g_macro_ed_cursor + 1, 5);
            if (g_macro_ed_cursor >= 2) {
                if (lt) g_macro_ed_cursor = 2 + WrapIndex(g_macro_ed_cursor - 2 - 1, 3);
                if (rt) g_macro_ed_cursor = 2 + WrapIndex(g_macro_ed_cursor - 2 + 1, 3);
            }
            if (pressed & confirm_btn) {
                switch (g_macro_ed_cursor) {
                    case 0: g_macro_request_kbd_focus = 0; break;
                    case 1: g_macro_request_kbd_focus = 1; break;
                    case 2: {
                        char cmd[512];
                        std::snprintf(cmd, sizeof(cmd), "quetz setslot %d %s %d \"%s\" \"%s\"",
                                      g_macro_set + 1, g_macro_pal == 0 ? "ctrl" : "alt", g_macro_slot + 1,
                                      EscapeQuoted(g_macro_label).c_str(), EscapeQuoted(g_macro_cmd).c_str());
                        ui_overlay::PushCommand(cmd);
                        ui_overlay::ShowToastMsg("Saved macro slot!", 1.8);
                        break;
                    }
                    case 3:
                        ui_overlay::SetActiveSet(g_macro_set);
                        ui_overlay::FireMacroSlot(g_macro_pal, g_macro_slot);
                        break;
                    case 4: {
                        char cmd[64];
                        std::snprintf(cmd, sizeof(cmd), "quetz clear %d %s %d",
                                      g_macro_set + 1, g_macro_pal == 0 ? "ctrl" : "alt", g_macro_slot + 1);
                        ui_overlay::PushCommand(cmd);
                        g_macro_label[0] = '\0';
                        g_macro_cmd[0] = '\0';
                        break;
                    }
                    default: break;
                }
            }
            if (pressed & cancel_btn) g_macro_focus_editor = false;
            return;
        }
        if (pressed & kBtnLeftShoulder)  { g_macro_set = WrapIndex(g_macro_set - 1, ui_overlay::kNumSets); g_loaded_set = -1; }
        if (pressed & kBtnRightShoulder) { g_macro_set = WrapIndex(g_macro_set + 1, ui_overlay::kNumSets); g_loaded_set = -1; }
        if (up) g_macro_slot = WrapIndex(g_macro_slot - 1, ui_overlay::kNumSlots);
        if (dn) g_macro_slot = WrapIndex(g_macro_slot + 1, ui_overlay::kNumSlots);
        if (lt || rt) { g_macro_pal = 1 - g_macro_pal; g_loaded_pal = -1; }
        if (pressed & confirm_btn) {
            g_macro_focus_editor = true;
            g_macro_ed_cursor = 0;
            g_macro_request_kbd_focus = -1;
        }
        if (pressed & kBtnX) {
            g_macro_focus_book = true;
            return;
        }
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::Items || g_active_panel == Panel::Magic || g_active_panel == Panel::Abilities) {
        if (g_active_panel == Panel::Abilities && ((pressed & kBtnX) || (pressed & kBtnLeftShoulder) || (pressed & kBtnRightShoulder))) {
            g_abil_tab = 1 - g_abil_tab;
            g_list_cursor = 0;
            g_list_scroll = true;
            return;
        }
        if (g_active_panel == Panel::Magic) {
            auto la = ui_overlay::GetLearnedActionsCopy();
            auto types = GetMagicTypes(la.spells);
            const int num_types = static_cast<int>(types.size());

            if (pressed & kBtnX) {
                g_magic_focus_bar = !g_magic_focus_bar;
                if (g_magic_focus_bar) g_magic_bar_cursor = std::max(0, std::min(num_types - 1, g_magic_type_idx));
                return;
            }
            if ((pressed & kBtnLeftShoulder) || (pressed & kBtnRightShoulder)) {
                const int delta = (pressed & kBtnRightShoulder) ? 1 : -1;
                g_magic_type_idx = WrapIndex(g_magic_type_idx + delta, num_types);
                g_magic_bar_cursor = g_magic_type_idx;
                g_list_cursor = 0;
                g_list_scroll = true;
                return;
            }
            if (g_magic_focus_bar) {
                if (lt) {
                    g_magic_bar_cursor = WrapIndex(g_magic_bar_cursor - 1, num_types + 1);
                    if (g_magic_bar_cursor < num_types) {
                        g_magic_type_idx = g_magic_bar_cursor;
                        g_list_cursor = 0;
                        g_list_scroll = true;
                    }
                }
                if (rt) {
                    g_magic_bar_cursor = WrapIndex(g_magic_bar_cursor + 1, num_types + 1);
                    if (g_magic_bar_cursor < num_types) {
                        g_magic_type_idx = g_magic_bar_cursor;
                        g_list_cursor = 0;
                        g_list_scroll = true;
                    }
                }
                if (dn) {
                    g_magic_focus_bar = false;
                }
                if (pressed & confirm_btn) {
                    if (g_magic_bar_cursor == num_types) {
                        g_magic_sort_mode = (g_magic_sort_mode + 1) % 3;
                        g_list_cursor = 0;
                        g_list_scroll = true;
                    } else {
                        g_magic_type_idx = g_magic_bar_cursor;
                        g_magic_focus_bar = false;
                        g_list_cursor = 0;
                        g_list_scroll = true;
                    }
                }
                if (pressed & cancel_btn) {
                    g_magic_focus_bar = false;
                }
                return;
            }
        }
        auto entries = BuildActiveListEntries();
        const int cnt = static_cast<int>(entries.size());
        if (cnt > 0) {
            g_list_cursor = WrapIndex(g_list_cursor, cnt);
            if (up) { g_list_cursor = std::max(0, g_list_cursor - 1); g_list_scroll = true; }
            if (dn) { g_list_cursor = std::min(cnt - 1, g_list_cursor + 1); g_list_scroll = true; }
            if (rt) { g_list_cursor = std::min(cnt - 1, g_list_cursor + 10); g_list_scroll = true; }
            if (lt) { g_list_cursor = std::max(0, g_list_cursor - 10); g_list_scroll = true; }
            if (pressed & confirm_btn) ui_overlay::PushCommand(BuildImmediateActionCmd(entries[g_list_cursor]));
            if (pressed & kBtnY) {
                const auto& e = entries[g_list_cursor];
                ui_overlay::QueueAssignAction(e.kind, e.name, e.target);
            }
        }
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::Trusts) {
        if (pressed & kBtnX) {
            ui_overlay::PushCommand("input /refa all");
            ui_overlay::ShowToastMsg("Dismissed all Trusts", 1.8);
            return;
        }
        auto trusts = FilteredTrusts();
        const int cnt = static_cast<int>(trusts.size());
        if (cnt > 0) {
            g_trust_cursor = WrapIndex(g_trust_cursor, cnt);
            if (up) { g_trust_cursor = std::max(0, g_trust_cursor - 1); g_trust_scroll = true; }
            if (dn) { g_trust_cursor = std::min(cnt - 1, g_trust_cursor + 1); g_trust_scroll = true; }
            if (rt) { g_trust_cursor = std::min(cnt - 1, g_trust_cursor + 10); g_trust_scroll = true; }
            if (lt) { g_trust_cursor = std::max(0, g_trust_cursor - 10); g_trust_scroll = true; }
            if (pressed & confirm_btn) {
                const auto& t = trusts[g_trust_cursor];
                ui_overlay::PushCommand("input /magic \"" + t.name + "\" <me>");
                ui_overlay::ShowToastMsg("Summoning: " + t.name, 1.8);
            }
            if (pressed & kBtnY) {
                const auto& t = trusts[g_trust_cursor];
                ui_overlay::QueueAssignAction(t.kind, t.name, t.target);
            }
        }
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::GearSwap) {
        if (pressed & kBtnX) {
            ui_overlay::PushCommand("quetz weaponlock");
            return;
        }
        ui_overlay::GsCommandCatalog cat;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            cat = g_gs_commands;
        }
        if (cat.has_stance && (pressed & kBtnLeftShoulder)) {
            static const char* kStances[3] = { "off", "def", "hyb" };
            g_gs_stance_idx = (g_gs_stance_idx + 1) % 3;
            ui_overlay::PushCommand(std::string("gs c ") + kStances[g_gs_stance_idx]);
            return;
        }
        if (cat.has_tier && (pressed & kBtnRightShoulder)) {
            static const char* kTiers[4] = { "high", "med", "low", "meva" };
            g_gs_tier_idx = (g_gs_tier_idx + 1) % 4;
            ui_overlay::PushCommand(std::string("gs c ") + kTiers[g_gs_tier_idx]);
            return;
        }
        const int cnt = static_cast<int>(cat.commands.size());
        if (cnt > 0) {
            g_gs_cmd_cursor = WrapIndex(g_gs_cmd_cursor, cnt);
            if (up) { g_gs_cmd_cursor = std::max(0, g_gs_cmd_cursor - 1); g_gs_cmd_scroll = true; }
            if (dn) { g_gs_cmd_cursor = std::min(cnt - 1, g_gs_cmd_cursor + 1); g_gs_cmd_scroll = true; }
            if (rt) { g_gs_cmd_cursor = std::min(cnt - 1, g_gs_cmd_cursor + 10); g_gs_cmd_scroll = true; }
            if (lt) { g_gs_cmd_cursor = std::max(0, g_gs_cmd_cursor - 10); g_gs_cmd_scroll = true; }
            if (pressed & confirm_btn) {
                const auto& c = cat.commands[g_gs_cmd_cursor];
                ui_overlay::PushCommand(c.command);
                ui_overlay::ShowToastMsg("GS: " + c.label, 1.8);
            }
            if (pressed & kBtnY) {
                const auto& c = cat.commands[g_gs_cmd_cursor];
                ui_overlay::QueueAssignAction("cmd", c.label, c.command);
            }
        }
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::Map) {
        auto ms = ui_overlay::GetMapStateCopy();
        auto floors = ffxi_map::GetAvailableMapIds(ms.zone_id);
        if (floors.size() > 1) {
            if (pressed & kBtnLeftShoulder) {
                if (g_map_floor_idx < 0) g_map_floor_idx = 0;
                g_map_floor_idx = WrapIndex(g_map_floor_idx - 1, static_cast<int>(floors.size()));
            }
            if (pressed & kBtnRightShoulder) {
                if (g_map_floor_idx < 0) g_map_floor_idx = 0;
                g_map_floor_idx = WrapIndex(g_map_floor_idx + 1, static_cast<int>(floors.size()));
            }
        }
        if (g_fullmap_zoom > 1.01f) {
            const float step = 0.04f / g_fullmap_zoom;
            if (up) g_fullmap_pan_v = std::max(-0.5f, g_fullmap_pan_v - step);
            if (dn) g_fullmap_pan_v = std::min(0.5f, g_fullmap_pan_v + step);
            if (lt) g_fullmap_pan_u = std::max(-0.5f, g_fullmap_pan_u - step);
            if (rt) g_fullmap_pan_u = std::min(0.5f, g_fullmap_pan_u + step);
        }
        if (pressed & confirm_btn) {
            g_fullmap_zoom = (g_fullmap_zoom >= 3.5f) ? 1.0f : (g_fullmap_zoom + 1.0f);
        }
        if (pressed & kBtnX) {
            g_fullmap_pan_u = 0.0f;
            g_fullmap_pan_v = 0.0f;
        }
        if (pressed & kBtnY) {
            ui_overlay::ToggleMinimap();
        }
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::Mounts) {
        auto mounts = FilteredMounts();
        const int cnt = static_cast<int>(mounts.size());
        if (cnt > 0) {
            g_mount_cursor = WrapIndex(g_mount_cursor, cnt);
            if (up) { g_mount_cursor = std::max(0, g_mount_cursor - 1); g_mount_scroll = true; }
            if (dn) { g_mount_cursor = std::min(cnt - 1, g_mount_cursor + 1); g_mount_scroll = true; }
            if (rt) { g_mount_cursor = std::min(cnt - 1, g_mount_cursor + 10); g_mount_scroll = true; }
            if (lt) { g_mount_cursor = std::max(0, g_mount_cursor - 10); g_mount_scroll = true; }
            if (pressed & confirm_btn) {
                const auto& m = mounts[g_mount_cursor];
                ui_overlay::PushCommand("input /mount \"" + m.name + "\"");
                ui_overlay::ShowToastMsg("Calling mount: " + m.name, 2.0);
                Close();
            }
            if (pressed & kBtnY) {
                const auto& m = mounts[g_mount_cursor];
                ui_overlay::QueueAssignAction("mount", m.name, "");
            }
        }
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::Status) {
        if (pressed & confirm_btn) ui_overlay::PushCommand("input /heal");
        if (pressed & kBtnX) ui_overlay::PushCommand("quetz unlock");
        if (pressed & cancel_btn) g_active_panel = Panel::None;
        return;
    }

    if (g_active_panel == Panel::QuickBar) {
        if (!ui_quick_bar::HandleEditorGamepad(pressed, hold_dpad, confirm_btn, cancel_btn)) {
            g_active_panel = Panel::None;
        }
        return;
    }

    // Drawer root navigation
    std::vector<ui_overlay::MainMenuItem> items;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        items = g_menu_items;
    }
    if (g_edit_mode) {
        const int cnt = static_cast<int>(items.size());
        if (cnt > 0) {
            g_edit_cursor = WrapIndex(g_edit_cursor, cnt);
            if (pressed & kBtnDpadUp) g_edit_cursor = WrapIndex(g_edit_cursor - 1, cnt);
            else if (hold_dpad & kBtnDpadUp) g_edit_cursor = std::max(0, g_edit_cursor - 1);
            if (pressed & kBtnDpadDown) g_edit_cursor = WrapIndex(g_edit_cursor + 1, cnt);
            else if (hold_dpad & kBtnDpadDown) g_edit_cursor = std::min(cnt - 1, g_edit_cursor + 1);
            if (pressed & confirm_btn) {
                ui_overlay::PushCommand("quetz menuop toggle " + std::to_string(g_edit_cursor + 1));
            }
            if (((pressed & kBtnLeftShoulder) || (pressed & kBtnDpadLeft)) && g_edit_cursor > 0) {
                ui_overlay::PushCommand("quetz menuop move " + std::to_string(g_edit_cursor + 1) + " -1");
                --g_edit_cursor;
            }
            if (((pressed & kBtnRightShoulder) || (pressed & kBtnDpadRight)) && g_edit_cursor + 1 < cnt) {
                ui_overlay::PushCommand("quetz menuop move " + std::to_string(g_edit_cursor + 1) + " 1");
                ++g_edit_cursor;
            }
            if ((pressed & kBtnY) && items[g_edit_cursor].id.rfind("custom_", 0) == 0) {
                ui_overlay::PushCommand("quetz menuop del " + std::to_string(g_edit_cursor + 1));
            }
        }
        if ((pressed & kBtnX) || (pressed & cancel_btn)) g_edit_mode = false;
        return;
    }

    auto vis = VisibleMenuIndices(items);
    const int cnt = static_cast<int>(vis.size());
    if (cnt > 0) {
        g_menu_cursor = WrapIndex(g_menu_cursor, cnt);
        if (pressed & kBtnDpadUp) g_menu_cursor = WrapIndex(g_menu_cursor - 1, cnt);
        else if (hold_dpad & kBtnDpadUp) g_menu_cursor = std::max(0, g_menu_cursor - 1);
        if (pressed & kBtnDpadDown) g_menu_cursor = WrapIndex(g_menu_cursor + 1, cnt);
        else if (hold_dpad & kBtnDpadDown) g_menu_cursor = std::min(cnt - 1, g_menu_cursor + 1);
        if (pressed & confirm_btn) ActivateMenuItem(items[vis[g_menu_cursor]]);
    }
    if (pressed & kBtnX) { g_edit_mode = true; g_edit_cursor = 0; }
    if (pressed & cancel_btn) Close();
}

void Render() {
    if (!IsOpen()) return;
    const ImGuiIO& io = ImGui::GetIO();

    std::vector<ui_overlay::MainMenuItem> items;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        items = g_menu_items;
    }

    // Left drawer anchored bottom-left
    ImGui::SetNextWindowPos(ImVec2(20.0f, io.DisplaySize.y - 24.0f),
                            ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(g_edit_mode ? 300.0f : 250.0f, 0.0f), ImGuiCond_Always);
    const ImGuiWindowFlags drawer_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                          ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                                          ImGuiWindowFlags_NoSavedSettings;

    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.84f, 0.66f, 0.30f, 0.92f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);

    if (ImGui::Begin("##QuetzMainMenuDrawer", nullptr, drawer_flags)) {
        {
            const ImVec2 wp = ImGui::GetWindowPos();
            const ImVec2 ws = ImGui::GetWindowSize();
            ui_assets::DrawPanelBackground(ImGui::GetWindowDrawList(), wp,
                                           ImVec2(wp.x + ws.x, wp.y + ws.y));
        }
        ImGui::TextColored(ImVec4(0.94f, 0.78f, 0.40f, 1.0f), "MAIN MENU");
        ImGui::SameLine(ImGui::GetWindowWidth() - 96.0f);
        if (ImGui::SmallButton(g_edit_mode ? "Done" : "Edit")) g_edit_mode = !g_edit_mode;
        ImGui::SameLine();
        if (ImGui::SmallButton("X")) Close();
        ImGui::Separator();

        if (!g_edit_mode) {
            auto vis = VisibleMenuIndices(items);
            const int cnt = static_cast<int>(vis.size());
            if (cnt > 0) g_menu_cursor = WrapIndex(g_menu_cursor, cnt);

            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int i = 0; i < cnt; ++i) {
                const auto& it = items[vis[i]];
                const bool sel = (i == g_menu_cursor);
                ImTextureID icon = ui_assets::GetMenuIcon(it.id.c_str());
                ImGui::PushID(i);
                const std::string lbl = icon ? ("       " + it.label) : it.label;
                if (ImGui::Selectable(lbl.c_str(), sel, 0, ImVec2(0.0f, 26.0f))) {
                    g_menu_cursor = i;
                    ActivateMenuItem(it);
                }
                if (icon) {
                    const ImVec2 rmin = ImGui::GetItemRectMin();
                    dl->AddImage(icon, ImVec2(rmin.x + 4.0f, rmin.y + 2.0f),
                                 ImVec2(rmin.x + 26.0f, rmin.y + 24.0f));
                }
                ImGui::PopID();
            }
            ImGui::Separator();
            ImGui::TextDisabled("Start/Y: Menu | A: Open | B: Close | X: Edit Order");
        } else {
            for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                auto& it = items[i];
                const bool esel = (i == g_edit_cursor);
                ImGui::PushID(i);
                if (esel) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.92f, 1.0f, 1.0f));
                }
                if (ImGui::Checkbox("##v", &it.visible)) {
                    ui_overlay::PushCommand("quetz menuop toggle " + std::to_string(i + 1));
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("^") && i > 0) {
                    ui_overlay::PushCommand("quetz menuop move " + std::to_string(i + 1) + " -1");
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("v") && i + 1 < static_cast<int>(items.size())) {
                    ui_overlay::PushCommand("quetz menuop move " + std::to_string(i + 1) + " 1");
                }
                ImGui::SameLine();
                ImGui::Text("%s%.16s", esel ? "> " : "", it.label.c_str());
                if (esel) ImGui::PopStyleColor();
                if (it.id.rfind("custom_", 0) == 0) {
                    ImGui::SameLine(ImGui::GetWindowWidth() - 40.0f);
                    if (ImGui::SmallButton("Del")) {
                        ui_overlay::PushCommand("quetz menuop del " + std::to_string(i + 1));
                    }
                }
                ImGui::PopID();
            }
            ImGui::Separator();
            ImGui::TextDisabled("U/D: Select | A: Toggle | L/R: Reorder | X/B: Done");
            ImGui::TextDisabled("Add Custom Entry:");
            ImGui::InputTextWithHint("##CLabel", "Label", g_custom_label, sizeof(g_custom_label));
            ImGui::InputTextWithHint("##CCmd", "Command (e.g. input /wave)", g_custom_cmd, sizeof(g_custom_cmd));
            if (ImGui::SmallButton("Add") && g_custom_label[0] && g_custom_cmd[0]) {
                ui_overlay::PushCommand("quetz menuop add \"" + EscapeQuoted(g_custom_label) +
                                        "\" \"" + EscapeQuoted(g_custom_cmd) + "\"");
                g_custom_label[0] = '\0';
                g_custom_cmd[0] = '\0';
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset Defaults")) {
                ui_overlay::PushCommand("quetz menuop reset");
            }
        }
        const ImVec2 wp = ImGui::GetWindowPos();
        const ImVec2 ws = ImGui::GetWindowSize();
        ui_assets::DrawPanelFrame(ImGui::GetWindowDrawList(), wp,
                                  ImVec2(wp.x + ws.x, wp.y + ws.y),
                                  IM_COL32(255, 245, 224, 248), 22.0f, 5.0f);
    }
    ImGui::End();

    // Right sub-panel when active
    if (g_active_panel != Panel::None) {
        const float drawer_w = g_edit_mode ? 300.0f : 250.0f;
        const float panel_w = (g_active_panel == Panel::Equipment)
                                  ? std::min(1060.0f, std::max(760.0f, io.DisplaySize.x - drawer_w - 44.0f))
                                  : (g_active_panel == Panel::QuickBar)
                                        ? 860.0f
                                        : (g_active_panel == Panel::Macros)
                                              ? 760.0f
                                              : (g_active_panel == Panel::Map)
                                                    ? 544.0f
                                                    : 500.0f;
        ImGui::SetNextWindowPos(ImVec2(20.0f + drawer_w + 12.0f, io.DisplaySize.y - 24.0f),
                                ImGuiCond_Always, ImVec2(0.0f, 1.0f));
        ImGui::SetNextWindowSize(ImVec2(panel_w, 0.0f), ImGuiCond_Always);

        if (ImGui::Begin("##QuetzMainMenuPanel", nullptr, drawer_flags)) {
            {
                const ImVec2 wp = ImGui::GetWindowPos();
                const ImVec2 ws = ImGui::GetWindowSize();
                ui_assets::DrawPanelBackground(ImGui::GetWindowDrawList(), wp,
                                               ImVec2(wp.x + ws.x, wp.y + ws.y));
            }
            const char* title = "Panel";
            switch (g_active_panel) {
                case Panel::Equipment: title = "EQUIPMENT & GEARSWAP"; break;
                case Panel::Macros:    title = "MACROS"; break;
                case Panel::QuickBar:  title = "QUICK CROSS-BAR [RB]"; break;
                case Panel::Items:     title = "ITEMS"; break;
                case Panel::Magic:     title = "MAGIC"; break;
                case Panel::Abilities: title = "ABILITIES & WS"; break;
                case Panel::Status:    title = "STATUS"; break;
                case Panel::Trusts:    title = "TRUSTS"; break;
                case Panel::Mounts:    title = "MOUNTS"; break;
                case Panel::GearSwap:  title = "GEARSWAP MODES"; break;
                case Panel::Map:       title = "MAP"; break;
                default: break;
            }
            ImGui::TextColored(ImVec4(0.94f, 0.78f, 0.40f, 1.0f), "%s", title);
            if (g_active_panel == Panel::Equipment && g_gs_weapons_locked.load(std::memory_order_relaxed)) {
                ImGui::SameLine(0.0f, 14.0f);
                ImGui::TextColored(ImVec4(1.0f, 0.84f, 0.36f, 1.0f), "[Main/Sub LOCKED]");
            }
            ImGui::SameLine(panel_w - 58.0f);
            if (ImGui::SmallButton("Back")) g_active_panel = Panel::None;
            ImGui::Separator();

            switch (g_active_panel) {
                case Panel::Equipment: RenderEquipmentPanel(); break;
                case Panel::Macros:    RenderMacroPanel(); break;
                case Panel::QuickBar:  ui_quick_bar::RenderEditorPanel(); break;
                case Panel::Items:
                case Panel::Magic:
                case Panel::Abilities: RenderActionListPanel(); break;
                case Panel::Status:    RenderStatusPanel(); break;
                case Panel::Trusts:    RenderTrustsPanel(); break;
                case Panel::Mounts:    RenderMountsPanel(); break;
                case Panel::GearSwap:  RenderGearSwapPanel(); break;
                case Panel::Map:       RenderMapPanel(); break;
                default: break;
            }
            const ImVec2 wp = ImGui::GetWindowPos();
            const ImVec2 ws = ImGui::GetWindowSize();
            ui_assets::DrawPanelFrame(ImGui::GetWindowDrawList(), wp,
                                      ImVec2(wp.x + ws.x, wp.y + ws.y),
                                      IM_COL32(255, 245, 224, 248), 22.0f, 5.0f);
        }
        ImGui::End();
    }

    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

} // namespace ui_main_menu
