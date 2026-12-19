#pragma once
// Stable pure-C POD ABI between pinned Host (_QuetzUI.dll) and hot-reloadable Payload (_QuetzUI_ui.dll).
// Never pass C++ STL objects across this boundary.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstddef>
#include <cstdint>

#include "d3d8_min.h"

struct lua_State;

constexpr int kQuetzAbiVersion = 1;

struct QuetzHookSnapshot {
    int initialized;
    int hooked;
    int imgui_ready;
    uintptr_t device_addr;
    uintptr_t device_source_addr;
    uintptr_t endscene_addr;
    uintptr_t reset_addr;
    uintptr_t settransform_addr;
    uintptr_t hwnd;
};

struct QuetzDiagSnapshot {
    uintptr_t ffxi_main_base;
    size_t ffxi_main_size;
    uintptr_t p_game_menu;
    uintptr_t p_interface_hidden;
    uintptr_t p_cdx_device;
    int xiris_loaded;
    char d3d8_path[MAX_PATH];
    char gamepad_dlls[256];
};

struct QuetzCameraSnapshot {
    D3DMATRIX view;
    D3DMATRIX proj;
    int valid;
    uint64_t update_count;
};

struct QuetzGamepadSnapshot {
    WORD  buttons;
    BYTE  left_trigger;
    BYTE  right_trigger;
    SHORT thumb_lx;
    SHORT thumb_ly;
    SHORT thumb_rx;
    SHORT thumb_ry;
};

struct QuetzFrameInputSnapshot {
    int hooked;
    int connected;
    int intercept_enabled;
    uint64_t call_count;
    QuetzGamepadSnapshot raw;
    int lt_held;
    int rt_held;
    WORD pressed_buttons;
};

typedef void (*QuetzLogLineCb)(const char* line, void* user);

struct QuetzHostAPI {
    int abi_version;

    // Logging
    void (*log_write)(const char* msg);
    void (*get_recent_logs)(QuetzLogLineCb cb, void* user);

    // D3D8 & camera
    void (*get_hook_status)(QuetzHookSnapshot* out);
    void (*get_camera_matrices)(QuetzCameraSnapshot* out);

    // FFXiMain.dll
    void (*get_ffxi_diag)(QuetzDiagSnapshot* out);
    void (*get_active_menu)(char* buf, size_t cap);
    int  (*is_native_ui_hidden)();
    int  (*set_native_ui_hidden)(int hidden);

    // Controller intercept (xinput1_3.dll)
    void (*controller_consume_frame)(QuetzFrameInputSnapshot* out);
    void (*controller_set_intercept)(int enabled);
    int  (*controller_is_intercept)();
    void (*controller_set_confirm_is_b)(int confirm_is_b);
    int  (*controller_get_confirm_is_b)();
    void (*controller_set_pass_thumbs)(int pass);
    int  (*controller_get_pass_thumbs)();

    // Window / input hook
    int  (*input_is_installed)();
    HWND (*input_get_hwnd)();
    void (*input_update_capture)(int ui_visible, int want_mouse, int want_keyboard);

    // Hot-reload trigger (deferred safely until after EndScene returns)
    void (*request_hotreload)();
};

struct QuetzPayloadAPI {
    int abi_version;

    int  (*init)(const QuetzHostAPI* host, IDirect3DDevice8* device, HWND hwnd);
    void (*shutdown)();
    void (*on_endscene)(IDirect3DDevice8* device);
    void (*on_reset_begin)();
    void (*on_reset_end)();
    int  (*on_wndproc)(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, int* out_swallow);
    int  (*dispatch_lua)(lua_State* L, const char* fn_name);
    int  (*is_quetz_mode)();
    void (*set_quetz_mode)(int enabled);
    int  (*is_in_event)();
};

typedef const QuetzPayloadAPI* (*QuetzGetPayloadAPIFn)(int abi_version);
