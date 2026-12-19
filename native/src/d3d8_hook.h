#pragma once
#include "d3d8_min.h"
#include "quetz_abi.h"
#include <cstdint>
#include <string>

struct lua_State;

namespace d3d8_hook {

struct HookStatus {
    bool initialized = false;
    bool hooked = false;
    bool imgui_ready = false;
    uintptr_t device_addr = 0;
    uintptr_t device_source_addr = 0;
    uintptr_t endscene_addr = 0;
    uintptr_t reset_addr = 0;
    uintptr_t settransform_addr = 0;
    uintptr_t hwnd = 0;
    std::string last_error;
};

struct CameraMatrices {
    D3DMATRIX view{};
    D3DMATRIX proj{};
    bool valid = false;
    uint64_t update_count = 0;
};

bool Install(const std::string& addon_dir);
void Shutdown();
void RequestHotReload();
bool IsPayloadLoaded();
int  DispatchPayloadLua(lua_State* L, const char* fn_name);
void QueueResyncCommand();
bool ConsumePendingResync();

HookStatus GetStatus();
CameraMatrices GetCameraMatrices();

} // namespace d3d8_hook
