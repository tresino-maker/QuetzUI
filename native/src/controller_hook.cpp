#include "controller_hook.h"
#include "logger.h"
#include "MinHook.h"

#include <atomic>
#include <mutex>

namespace controller_hook {

namespace {

// Exact ABI layout matching Microsoft XInput 1.3
struct XINPUT_GAMEPAD_MIN {
    WORD  wButtons;
    BYTE  bLeftTrigger;
    BYTE  bRightTrigger;
    SHORT sThumbLX;
    SHORT sThumbLY;
    SHORT sThumbRX;
    SHORT sThumbRY;
};

struct XINPUT_STATE_MIN {
    DWORD              dwPacketNumber;
    XINPUT_GAMEPAD_MIN Gamepad;
};

static_assert(sizeof(XINPUT_GAMEPAD_MIN) == 12, "XINPUT_GAMEPAD size mismatch");
static_assert(sizeof(XINPUT_STATE_MIN) == 16, "XINPUT_STATE size mismatch");

using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE_MIN*);
XInputGetStateFn g_orig_get_state = nullptr;

std::atomic<bool> g_hooked{ false };
std::atomic<bool> g_intercept_enabled{ false };
std::atomic<bool> g_pass_l3_r3{ false };
std::atomic<bool> g_confirm_is_b{ false }; // Standard Xbox/FFXI config: A=Confirm, B=Cancel
std::atomic<uint64_t> g_call_count{ 0 };
std::atomic<bool> g_connected{ false };

std::mutex g_state_mutex;
GamepadState g_raw_state;
WORD g_prev_buttons = 0;
WORD g_pending_presses = 0;
DWORD g_active_user = 0;
bool g_has_active_user = false;

constexpr BYTE kTriggerThreshold = 60;

DWORD WINAPI hkXInputGetState(DWORD dwUserIndex, XINPUT_STATE_MIN* pState) {
    DWORD res = g_orig_get_state(dwUserIndex, pState);
    if (res == ERROR_SUCCESS && pState != nullptr) {
        g_call_count.fetch_add(1, std::memory_order_relaxed);
        g_connected.store(true, std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lock(g_state_mutex);
            if (!g_has_active_user || dwUserIndex == g_active_user) {
                g_has_active_user = true;
                g_active_user = dwUserIndex;

                const auto& gp = pState->Gamepad;
                g_raw_state.buttons       = gp.wButtons;
                g_raw_state.left_trigger  = gp.bLeftTrigger;
                g_raw_state.right_trigger = gp.bRightTrigger;
                g_raw_state.thumb_lx      = gp.sThumbLX;
                g_raw_state.thumb_ly      = gp.sThumbLY;
                g_raw_state.thumb_rx      = gp.sThumbRX;
                g_raw_state.thumb_ry      = gp.sThumbRY;

                const WORD newly_pressed = static_cast<WORD>(gp.wButtons & ~g_prev_buttons);
                g_pending_presses = static_cast<WORD>(g_pending_presses | newly_pressed);
                g_prev_buttons = gp.wButtons;
            }
        }

        if (g_intercept_enabled.load(std::memory_order_relaxed)) {
            // Preserve movement (left stick) and camera (right stick); block buttons + triggers.
            WORD pass_mask = 0;
            if (g_pass_l3_r3.load(std::memory_order_relaxed)) {
                pass_mask |= (kBtnLeftThumb | kBtnRightThumb);
            }
            pState->Gamepad.wButtons &= pass_mask;
            pState->Gamepad.bLeftTrigger = 0;
            pState->Gamepad.bRightTrigger = 0;
        }
    }
    return res;
}

} // namespace

bool Install() {
    if (g_hooked.load(std::memory_order_acquire)) {
        qlog::Write("Controller hook already installed on xinput1_3.dll!XInputGetState");
        return true;
    }

    HMODULE xinput_mod = GetModuleHandleA("xinput1_3.dll");
    if (!xinput_mod) {
        xinput_mod = LoadLibraryA("xinput1_3.dll");
    }
    if (!xinput_mod) {
        qlog::Write("WARNING: xinput1_3.dll not found; controller intercept unavailable");
        return false;
    }

    void* target = reinterpret_cast<void*>(GetProcAddress(xinput_mod, "XInputGetState"));
    if (!target) {
        qlog::Write("WARNING: XInputGetState export not found in xinput1_3.dll");
        return false;
    }

    MH_STATUS mh = MH_Initialize();
    if (mh != MH_OK && mh != MH_ERROR_ALREADY_INITIALIZED) {
        qlog::Write("ERROR: MH_Initialize failed for controller hook: %s", MH_StatusToString(mh));
        return false;
    }

    mh = MH_CreateHook(target, reinterpret_cast<void*>(&hkXInputGetState),
                       reinterpret_cast<void**>(&g_orig_get_state));
    if (mh != MH_OK) {
        qlog::Write("ERROR: MH_CreateHook(XInputGetState) failed: %s", MH_StatusToString(mh));
        return false;
    }

    mh = MH_EnableHook(target);
    if (mh != MH_OK) {
        qlog::Write("ERROR: MH_EnableHook(XInputGetState) failed: %s", MH_StatusToString(mh));
        return false;
    }

    g_hooked.store(true, std::memory_order_release);
    qlog::Write("Controller hook installed on xinput1_3.dll!XInputGetState (0x%p)", target);
    return true;
}

bool IsHooked() {
    return g_hooked.load(std::memory_order_acquire);
}

void SetInterceptEnabled(bool enabled) {
    g_intercept_enabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_pending_presses = 0;
    }
}

bool IsInterceptEnabled() {
    return g_intercept_enabled.load(std::memory_order_relaxed);
}

void SetPassThumbClicks(bool pass) {
    g_pass_l3_r3.store(pass, std::memory_order_relaxed);
}

bool GetPassThumbClicks() {
    return g_pass_l3_r3.load(std::memory_order_relaxed);
}

void SetConfirmIsB(bool confirm_is_b) {
    g_confirm_is_b.store(confirm_is_b, std::memory_order_relaxed);
}

bool GetConfirmIsB() {
    return g_confirm_is_b.load(std::memory_order_relaxed);
}

void ConsumeFrameInput(FrameInput& out) {
    out.hooked = g_hooked.load(std::memory_order_relaxed);
    out.connected = g_connected.load(std::memory_order_relaxed);
    out.intercept_enabled = g_intercept_enabled.load(std::memory_order_relaxed);
    out.call_count = g_call_count.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(g_state_mutex);
    out.raw = g_raw_state;
    out.lt_held = (g_raw_state.left_trigger >= kTriggerThreshold);
    out.rt_held = (g_raw_state.right_trigger >= kTriggerThreshold);
    out.pressed_buttons = g_pending_presses;
    g_pending_presses = 0;
}

} // namespace controller_hook
