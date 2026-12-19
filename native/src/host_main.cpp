#include "controller_hook.h"
#include "d3d8_hook.h"
#include "ffxi_hooks.h"
#include "input_hook.h"
#include "logger.h"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <string>

namespace {

std::string JoinPath(const std::string& base, const std::string& rel) {
    if (base.empty()) return rel;
    const char back = base.back();
    if (back == '\\' || back == '/') return base + rel;
    return base + "\\" + rel;
}

int l_init(lua_State* L) {
    const char* addon_path_c = luaL_optstring(L, 1, ".");
    const std::string addon_path = addon_path_c ? addon_path_c : ".";
    const std::string log_path = JoinPath(addon_path, "data\\quetzui.log");

    qlog::Init(log_path);
    qlog::Write("=== QuetzUI Host Init (Hot-Reload Architecture) ===");
    qlog::Write("Addon path: %s", addon_path.c_str());

    ffxi::Init();
    if (!d3d8_hook::Install(addon_path)) {
        const auto hs = d3d8_hook::GetStatus();
        lua_pushboolean(L, 0);
        lua_pushstring(L, hs.last_error.empty() ? "d3d8_hook::Install failed" : hs.last_error.c_str());
        return 2;
    }

    const auto hs = d3d8_hook::GetStatus();
    const auto fd = ffxi::GetDiagnostics();
    char summary[256];
    std::snprintf(summary, sizeof(summary),
                  "Host+UI loaded (vtable=0x%08X XIris=%s XInput=%s)",
                  static_cast<unsigned>(hs.device_source_addr),
                  fd.xiris_loaded ? "yes" : "no",
                  controller_hook::IsHooked() ? "yes" : "no");
    lua_pushboolean(L, 1);
    lua_pushstring(L, summary);
    return 2;
}

int l_shutdown(lua_State* L) {
    (void)L;
    d3d8_hook::Shutdown();
    qlog::Write("=== QuetzUI Host Shutdown ===");
    qlog::Shutdown();
    return 0;
}

int l_hotreload(lua_State* L) {
    (void)L;
    d3d8_hook::RequestHotReload();
    lua_pushboolean(L, 1);
    return 1;
}

int l_consume_resync(lua_State* L) {
    lua_pushboolean(L, d3d8_hook::ConsumePendingResync() ? 1 : 0);
    return 1;
}

int l_want_capture_mouse(lua_State* L) {
    lua_pushboolean(L, input_hook::WantCaptureMouse() ? 1 : 0);
    return 1;
}

int l_want_capture_keyboard(lua_State* L) {
    lua_pushboolean(L, input_hook::WantCaptureKeyboard() ? 1 : 0);
    return 1;
}

int l_get_modifiers(lua_State* L) {
    const bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt   = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    lua_pushboolean(L, ctrl ? 1 : 0);
    lua_pushboolean(L, alt ? 1 : 0);
    lua_pushboolean(L, shift ? 1 : 0);
    return 3;
}

int l_set_native_ui_hidden(lua_State* L) {
    lua_pushboolean(L, ffxi::SetNativeUIHidden(lua_toboolean(L, 1) != 0) ? 1 : 0);
    return 1;
}

int l_is_native_ui_hidden(lua_State* L) {
    lua_pushboolean(L, ffxi::IsNativeUIHidden() ? 1 : 0);
    return 1;
}

int l_get_active_menu(lua_State* L) {
    const std::string menu = ffxi::GetActiveMenuName();
    if (menu.empty()) lua_pushnil(L);
    else lua_pushlstring(L, menu.data(), menu.size());
    return 1;
}

// Generic payload forwarder using upvalue function name
int l_forward(lua_State* L) {
    const char* fn = lua_tostring(L, lua_upvalueindex(1));
    return d3d8_hook::DispatchPayloadLua(L, fn);
}

int l_call(lua_State* L) {
    const char* fn = luaL_checkstring(L, 1);
    lua_remove(L, 1);
    return d3d8_hook::DispatchPayloadLua(L, fn);
}

void RegisterForward(lua_State* L, const char* name) {
    lua_pushstring(L, name);
    lua_pushcclosure(L, l_forward, 1);
    lua_setfield(L, -2, name);
}

const luaL_Reg kHostFuncs[] = {
    { "init",                  l_init },
    { "shutdown",              l_shutdown },
    { "hotreload",             l_hotreload },
    { "consume_resync",        l_consume_resync },
    { "want_capture_mouse",    l_want_capture_mouse },
    { "want_capture_keyboard", l_want_capture_keyboard },
    { "get_modifiers",         l_get_modifiers },
    { "set_native_ui_hidden",  l_set_native_ui_hidden },
    { "is_native_ui_hidden",   l_is_native_ui_hidden },
    { "get_active_menu",       l_get_active_menu },
    { "call",                  l_call },
    { nullptr, nullptr }
};

const char* kForwardedNames[] = {
    "set_visible",
    "is_visible",
    "toggle",
    "set_bar_pinned",
    "toggle_bar",
    "set_quetz_mode",
    "is_quetz_mode",
    "toggle_quetz_mode",
    "set_player_state",
    "set_macro_book",
    "set_active_set",
    "get_active_set",
    "cycle_set",
    "get_selected_slot",
    "fire_macro_slot",
    "set_action_catalog",
    "set_learned_actions",
    "set_entities",
    "cycle_target",
    "clear_target",
    "has_target",
    "toggle_target_list",
    "set_target_filter",
    "open_target_menu",
    "close_target_menu",
    "is_target_menu_open",
    "poll_commands",
};

} // namespace

extern "C" __declspec(dllexport) int luaopen__QuetzUI(lua_State* L) {
    luaL_register(L, "_QuetzUI", kHostFuncs);
    for (const char* name : kForwardedNames) {
        RegisterForward(L, name);
    }
    return 1;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        if (lpReserved == nullptr) {
            qlog::Shutdown();
        }
    }
    return TRUE;
}
