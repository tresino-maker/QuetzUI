#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct IDirect3DDevice8;

namespace ffxi {

struct Diagnostics {
    uintptr_t ffxi_main_base = 0;
    size_t ffxi_main_size = 0;
    uintptr_t p_game_menu = 0;
    uintptr_t p_interface_hidden = 0;
    uintptr_t p_cdx_device = 0;
    bool xiris_loaded = false;
    std::string d3d8_path;
    std::vector<std::string> gamepad_dlls;
};

bool Init();
Diagnostics GetDiagnostics();
std::string GetActiveMenuName();
bool IsNativeUIHidden();
bool SetNativeUIHidden(bool hidden);

// Safely validate whether a pointer looks readable for N bytes.
bool IsReadable(uintptr_t addr, size_t len);
// Safely validate whether a pointer points to executable memory.
bool IsExecutable(uintptr_t addr);

// Scan a module's readable committed memory for an IDA-style byte pattern (e.g. "8B 48 ?? 85 C9").
uintptr_t FindPatternInModule(const char* module_name, const char* pattern, int offset = 0);

// Resolve a C++ class's primary vtable via MSVC 32-bit RTTI (e.g. ".?AVDirect3DDevice8Wrapper@@").
void** FindVtableByRTTI(const char* module_name, const char* mangled_rtti_name);

// Locate FFXI's IDirect3DDevice8 vtable via Hook.dll (or d3d8.dll fallback) RTTI.
void** FindD3D8DeviceVtable(uintptr_t* out_vtable_addr = nullptr);

} // namespace ffxi
