#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ui_quick_bar {

constexpr int kNumSets  = 4;
constexpr int kNumSlots = 8; // 0..3 D-Pad (Up, Right, Down, Left), 4..7 Face (Y, B, A, X)

struct QuickActionConfig {
    std::string label;
    std::string command;
    std::string kind = "cmd";
    std::string action_name;
    std::string resolver = "none";          // "none"|"smart_heal"|"smart_dispel"|"smart_stun"|"mark_target"
    std::string resolver_target = "lowest_party"; // "lowest_party"|"marked"|"target"|"self"
    int threshold = 90;
    int element = -1;
};

struct QuickStepConfig : QuickActionConfig {
    std::string advance_on = "action_success"; // "action_success"|"on_press"|"buff_gained"|"recast_down"
    std::string advance_param;
};

struct QuickResetConfig {
    int timeout_sec = 12;
    std::string on_recast_ready;
    std::string on_buff_lost;
    bool on_target_change = false;
    bool on_complete = true;
};

struct QuickRuleConfig : QuickActionConfig {
    std::string condition = "always";
    std::string cond_param;
    bool require_ready = true;
};

struct QuickSlotResolved {
    std::string label;
    std::string sublabel;
    std::string command;
    bool ready = false;
    float recast = 0.0f;
    int element = -1;
    std::string badge;
    int active_step = 1;
    int active_rule = 0;
    bool reactive = false;
};

struct QuickSlotState {
    std::string mode = "static"; // "static"|"sequence"|"adaptive"
    QuickActionConfig static_cfg;
    QuickResetConfig reset_cfg;
    std::vector<QuickStepConfig> steps;
    std::vector<QuickRuleConfig> rules;
    int active_step = 1;
    int active_rule = 0;
    QuickSlotResolved resolved;
};

struct QuickBarState {
    uint32_t version = 0;
    int active_set = 0; // 0..kNumSets-1
    bool hold_mode = false;
    bool auto_close_on_fire = false;
    std::array<std::string, kNumSets> set_names;
    uint32_t marked_id = 0;
    std::string marked_name;
    std::array<std::array<QuickSlotState, kNumSlots>, kNumSets> sets;
};

void SetState(const QuickBarState& state);
bool IsOpen();
void SetOpen(bool open);
void ToggleOpen();
bool IsHoldMode();

void SelectEditorSlot(int set_0based, int slot_0based);
void HandleCrossBarGamepad(WORD pressed, WORD raw_buttons, bool rb_held);
void RenderCrossBar();

void RenderEditorPanel();
bool HandleEditorGamepad(WORD pressed, WORD hold_dpad, WORD confirm_btn, WORD cancel_btn);
bool IsEditorTextInputActive();
void CancelEditorTextInput();

} // namespace ui_quick_bar
