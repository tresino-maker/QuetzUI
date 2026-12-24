#pragma once
#include "quetz_abi.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct ImFont;

namespace ui_overlay {

constexpr int kNumBooks = 20;    // Macro books 1..20
constexpr int kNumSets = 10;     // Macro sets 1..10
constexpr int kNumPalettes = 2;  // 0 = CTRL, 1 = ALT
constexpr int kNumSlots = 10;    // Slots 1..9, 0

struct MacroBooksMeta {
    int active_book = 0; // 0..kNumBooks-1
    std::array<std::string, kNumBooks> names;
};

struct PlayerState {
    std::string name;
    std::string main_job;
    int main_job_level = 0;
    std::string sub_job;
    int sub_job_level = 0;
    int hp = 0;
    int max_hp = 0;
    int mp = 0;
    int max_mp = 0;
    int tp = 0;
    int status = 0; // 0=Idle, 1=Engaged, 4=Event/Cutscene, 33=Resting
    bool target_locked = false;
    uint32_t target_index = 0;
    std::string zone;
    uint32_t gil = 0;
    std::string target_name;
    int target_hpp = 0;
};

struct PartyMember {
    uint32_t id = 0;
    std::string name;
    int hp = 0;
    int hpp = 0;
    int mp = 0;
    int mpp = 0;
    int tp = 0;
    bool in_zone = true;
    bool is_self = false;
    bool is_leader = false;
    bool is_trust = false;
};

struct BarSlot {
    std::string label;
    std::string command;
    std::string tooltip;
    std::string recast;
    std::string kind;   // "spell", "ja", "ws", "cmd"
    std::string target; // "<me>", "<stpc>", "<t>", etc.
};

struct MacroSet {
    std::array<std::array<BarSlot, kNumSlots>, kNumPalettes> palettes;
};

struct ActionEntry {
    std::string kind;    // "spell", "ja", "ws", "trust"
    std::string name;
    std::string label;
    std::string command;
    std::string target;
    std::string tooltip;
    int mp_cost = 0;
    int tp_cost = 0;
    int count = 0;
    int element = -1;    // 0..7 FFXI element, -1 = none
};

struct LearnedActions {
    std::vector<ActionEntry> spells;
    std::vector<ActionEntry> trusts;
    std::vector<ActionEntry> job_abilities;
    std::vector<ActionEntry> weapon_skills;
    std::vector<ActionEntry> items;
};

enum class EntityKind : int {
    Self = 0,
    Party = 1,
    Enemy = 2,
    Npc = 3,
    Player = 4,
};

struct EntityInfo {
    uint32_t id = 0;
    uint32_t index = 0;
    std::string name;
    int hpp = 0;
    float distance = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float model_size = 0.0f;
    EntityKind kind = EntityKind::Npc;
    uint32_t claim_id = 0;
    int status = 0;
    bool in_party = false;
};

struct BuffEntry {
    uint32_t id = 0;
    std::string name;
    float remaining = -1.0f; // < 0 means permanent / unknown timer
    float duration = 0.0f;   // observed max for bar fill
    bool is_debuff = false;
    int element = -1;        // 0=Fire, 1=Ice, 2=Wind, 3=Earth, 4=Lightning, 5=Water, 6=Light, 7=Dark, -1=None
};

struct RecastEntry {
    std::string kind; // "spell" or "ja"
    uint32_t id = 0;
    std::string name;
    float remaining = 0.0f;
    float total = 0.0f;
};

struct CastState {
    int state = 0; // 0=idle, 1=casting, 2=complete, 3=interrupted
    std::string name;
    std::string target;
    float duration = 0.0f;
};

struct BattleEvent {
    uint32_t actor_id = 0;
    std::string actor;
    bool is_enemy = false;
    std::string action;
    std::string target;
    std::string effect;
    int phase = 0; // 0=readying, 1=resolved, 2=interrupted
};

struct EquipItem {
    uint32_t id = 0;
    int slot_id = -1;       // 0..15 (for equipped slots)
    int bag_id = 0;         // 0, 8, 10..16
    int bag_index = 0;      // 1..80
    std::string name;
    std::string bag_short;  // "Inv", "W1".."W8"
    std::string augments;   // comma-separated decoded augments
    uint32_t slot_mask = 0; // bitmask of valid equip slots (bit 0..15)
    bool usable = false;    // has max_charges > 0 && cast_time
    int charges = -1;       // remaining charges if decoded
    std::string desc;
    std::string jobs_str;
    int level = 0;
    int item_level = 0;
    int damage = 0;
    int delay = 0;
    int max_charges = 0;
    int cast_delay = 0;
    int recast_delay = 0;
    bool rare = false;
    bool ex = false;
};

struct MountEntry {
    uint32_t id = 0;
    std::string name;
    std::string desc;
};

struct GsSetEntry {
    std::string id;        // pipe-delimited path key
    std::string category;  // "Idle", "Offense", "Defense", "Spells", "Abilities", ...
    std::string label;     // e.g. "WS: Savage Blade"
    int saved_count = 0;   // 0..16
    std::string summary;
};

struct GsSetCatalog {
    std::string source_label;
    bool is_live_gs = false;
    std::vector<GsSetEntry> entries;
};

struct PartyFontOption {
    std::string name;
    ImFont* font = nullptr;
};

struct GsCommandEntry {
    std::string group;
    std::string label;
    std::string command;
    std::string desc;
};

struct GsCommandCatalog {
    std::string source_label;
    std::string active_mode;
    bool has_stance = false;
    bool has_tier = false;
    std::vector<GsCommandEntry> commands;
};

struct MapState {
    int zone_id = 0;
    int map_id = 0;
    std::string zone_name;
    std::string pos_text;
    float player_u = 0.5f;
    float player_v = 0.5f;
    float heading = 0.0f;
    float uv_per_yalm_x = 1.0f / 640.0f;
    float uv_per_yalm_y = -1.0f / 640.0f;
    bool has_map_coords = false;
    float raw_mx = 0.0f;
    float raw_my = 0.0f;
};

struct MainMenuItem {
    std::string id;       // built-in key or "custom_<n>"
    std::string label;
    std::string command;  // non-empty for direct/custom commands
    bool visible = true;
};

enum class TargetFilter : int {
    All = 0,
    Enemies = 1,
    Npcs = 2,
    Party = 3,
};

void SetHostAPI(const QuetzHostAPI* host);
void SetPartyFonts(const std::vector<PartyFontOption>& fonts);
void SetMacroFont(ImFont* font);
ImFont* GetMacroFont();
void SetPartyFontIndex(int idx);
int GetPartyFontIndex();
void SetMarkedTargetId(uint32_t id);
uint32_t GetMarkedTargetId();
void UpdateInputFlags();
void Render();

// Diagnostics window visibility (F9)
void SetVisible(bool visible);
bool IsVisible();
void ToggleVisible();

// Pin/unpin top-of-screen macro bar (F8)
void SetBarPinned(bool pinned);
bool IsBarPinned();
void ToggleBarPinned();

// QuetzUI Mode (F10)
void SetQuetzMode(bool enabled);
bool IsQuetzMode();
void ToggleQuetzMode();
bool IsInEvent();

bool IsAnyVisible();

// Game state, macro book, learned actions & entity sync from Lua
void SetPlayerState(const PlayerState& state);
void SetMacroBook(const std::array<MacroSet, kNumSets>& book);
void SetMacroBooksMeta(const MacroBooksMeta& meta);
MacroBooksMeta GetMacroBooksMetaCopy();
uint32_t GetMacroBookVersion();
void SetActionCatalog(const std::vector<ActionEntry>& catalog);
void SetLearnedActions(const LearnedActions& learned);
void SetUsableItems(const std::vector<ActionEntry>& items);
void SetEntities(const std::vector<EntityInfo>& entities,
                 uint32_t current_target_id,
                 float player_x, float player_y, float player_z);
void SetParty(const std::vector<PartyMember>& party);
void SetPartyListVisible(bool visible);
bool IsPartyListVisible();
void TogglePartyList();

// Combat & status HUD sync
void SetBuffs(const std::vector<BuffEntry>& buffs);
void SetRecasts(const std::vector<RecastEntry>& recasts);
void SetCastState(const CastState& cast);
void PushBattleEvent(const BattleEvent& ev);
void SetBattleLogHoldSeconds(float seconds);
float GetBattleLogHoldSeconds();

// Equipment & Modifiable Main Menu (M5/M6)
void SetEquipment(const std::array<EquipItem, 16>& equipped, const std::vector<EquipItem>& bag_gear);
void SetMounts(const std::vector<MountEntry>& mounts);
void SetGsSetCatalog(const GsSetCatalog& catalog);
void SetGsCommands(const GsCommandCatalog& catalog);
void SetGsActiveMode(const std::string& mode);
void SetGsWeaponsLocked(bool locked);
void SetMapState(const MapState& state);
void SetMinimapVisible(bool visible);
bool IsMinimapVisible();
bool ToggleMinimap();
MapState GetMapStateCopy();
std::vector<EntityInfo> GetEntitiesCopy();
void GetPlayerPosCopy(float& out_x, float& out_y, float& out_z);
uint32_t GetEffectiveTargetIdCopy();
void SetMainMenuItems(const std::vector<MainMenuItem>& items);
void ToggleMainMenu();
void OpenMainMenuPanel(const char* panel_id);
void CloseMainMenu();
bool IsMainMenuOpen();
void OpenActionPickerForSlot(int set_0based, int pal_0based, int slot_0based);

// Shared snapshot & helper accessors for ui_main_menu.cpp
PlayerState GetPlayerStateCopy();
LearnedActions GetLearnedActionsCopy();
std::array<MacroSet, kNumSets> GetMacroBookCopy();
std::vector<PartyMember> GetPartyCopy();
std::vector<BuffEntry> GetBuffsCopy();
void ShowToastMsg(const std::string& msg, double seconds = 2.6);
void QueueAssignAction(const std::string& kind, const std::string& name, const std::string& target);
bool GetCurrentTargetInfo(EntityInfo& out);
void SelectTargetById(uint32_t id);

// Targeting & Context Action Menu
void CycleTarget(int direction);
void CyclePartyTarget(int direction);
void ClearTarget();
void SetTargetFilter(TargetFilter f);
void CycleTargetFilter();
void SetTargetListVisible(bool visible);
bool IsTargetListVisible();
void ToggleTargetList();
bool HasTarget();

void OpenTargetMenu();
void CloseTargetMenu();
bool IsTargetMenuOpen();

// Macro set / slot selection & keyboard triggers
void SetActiveSet(int set_0based);
int GetActiveSet();
void CycleSet(int delta);
void GetSelectedSlot(int& out_set_1based, int& out_palette, int& out_slot_1based);
bool FireMacroSlot(int palette_0based, int slot_0based);

// Outbound command queue drained by Lua on prerender
void PushCommand(const std::string& cmd);
std::vector<std::string> PollCommands();

} // namespace ui_overlay
