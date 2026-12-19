#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>

namespace controller_hook {

// Standard XInput constants (no xinput.h dependency needed)
constexpr WORD kBtnDpadUp        = 0x0001;
constexpr WORD kBtnDpadDown      = 0x0002;
constexpr WORD kBtnDpadLeft      = 0x0004;
constexpr WORD kBtnDpadRight     = 0x0008;
constexpr WORD kBtnStart         = 0x0010;
constexpr WORD kBtnBack          = 0x0020;
constexpr WORD kBtnLeftThumb     = 0x0040;
constexpr WORD kBtnRightThumb    = 0x0080;
constexpr WORD kBtnLeftShoulder  = 0x0100;
constexpr WORD kBtnRightShoulder = 0x0200;
constexpr WORD kBtnA             = 0x1000;
constexpr WORD kBtnB             = 0x2000;
constexpr WORD kBtnX             = 0x4000;
constexpr WORD kBtnY             = 0x8000;

struct GamepadState {
    WORD  buttons = 0;
    BYTE  left_trigger = 0;
    BYTE  right_trigger = 0;
    SHORT thumb_lx = 0;
    SHORT thumb_ly = 0;
    SHORT thumb_rx = 0;
    SHORT thumb_ry = 0;
};

struct FrameInput {
    bool hooked = false;
    bool connected = false;
    bool intercept_enabled = false;
    uint64_t call_count = 0;
    GamepadState raw;
    bool lt_held = false;
    bool rt_held = false;
    WORD pressed_buttons = 0; // edge-triggered presses accumulated since last ConsumeFrameInput
};

// Hooks xinput1_3.dll!XInputGetState (idempotent; safe to call on addon reload).
bool Install();
bool IsHooked();

void SetInterceptEnabled(bool enabled);
bool IsInterceptEnabled();

void SetPassThumbClicks(bool pass);
bool GetPassThumbClicks();

void SetConfirmIsB(bool confirm_is_b);
bool GetConfirmIsB();

void ConsumeFrameInput(FrameInput& out);

} // namespace controller_hook
