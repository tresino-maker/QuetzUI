#include "d3d8_hook.h"
#include "controller_hook.h"
#include "d3d8_min.h"
#include "ffxi_hooks.h"
#include "input_hook.h"
#include "logger.h"
#include "quetz_abi.h"

#include "MinHook.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace d3d8_hook {

namespace {

using EndSceneFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*);
using ResetFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*, D3DPRESENT_PARAMETERS*);
using SetTransformFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);

EndSceneFn g_orig_endscene = nullptr;
ResetFn g_orig_reset = nullptr;
SetTransformFn g_orig_settransform = nullptr;

IDirect3DDevice8* g_device = nullptr;
HWND g_hwnd = nullptr;

std::mutex g_lifecycle_mutex;
std::mutex g_payload_mutex;
std::atomic<bool> g_hooks_installed{ false };
std::atomic<bool> g_active{ false };
std::atomic<bool> g_pending_unload{ false };
std::atomic<bool> g_pending_reload{ false };
std::atomic<bool> g_pending_resync{ false };
std::atomic<bool> g_in_endscene{ false };
std::atomic<int> g_active_hooks{ 0 };
std::atomic<uint32_t> g_payload_gen{ 0 };
bool g_module_pinned = false;

std::string g_addon_dir;
HMODULE g_payload_mod = nullptr;
const QuetzPayloadAPI* g_payload = nullptr;
bool g_payload_initialized = false;
std::string g_active_payload_path;

std::mutex g_cam_mutex;
CameraMatrices g_cam;
bool g_has_proj = false;

HookStatus g_status;

// ---------- Host ABI bridge callbacks passed to payload ----------
void HostLogWrite(const char* msg) {
    if (msg) qlog::Write("%s", msg);
}

void HostGetRecentLogs(QuetzLogLineCb cb, void* user) {
    if (!cb) return;
    const auto lines = qlog::GetRecentLines();
    for (const auto& l : lines) {
        cb(l.c_str(), user);
    }
}

void HostGetHookStatus(QuetzHookSnapshot* out) {
    if (!out) return;
    out->initialized = g_status.initialized ? 1 : 0;
    out->hooked = g_status.hooked ? 1 : 0;
    out->imgui_ready = g_payload_initialized ? 1 : 0;
    out->device_addr = g_status.device_addr;
    out->device_source_addr = g_status.device_source_addr;
    out->endscene_addr = g_status.endscene_addr;
    out->reset_addr = g_status.reset_addr;
    out->settransform_addr = g_status.settransform_addr;
    out->hwnd = g_status.hwnd;
}

void HostGetCameraMatrices(QuetzCameraSnapshot* out) {
    if (!out) return;
    std::lock_guard<std::mutex> lock(g_cam_mutex);
    out->view = g_cam.view;
    out->proj = g_cam.proj;
    out->valid = g_cam.valid ? 1 : 0;
    out->update_count = g_cam.update_count;
}

void HostGetFFXiDiag(QuetzDiagSnapshot* out) {
    if (!out) return;
    const auto fd = ffxi::GetDiagnostics();
    out->ffxi_main_base = fd.ffxi_main_base;
    out->ffxi_main_size = fd.ffxi_main_size;
    out->p_game_menu = fd.p_game_menu;
    out->p_interface_hidden = fd.p_interface_hidden;
    out->p_cdx_device = fd.p_cdx_device;
    out->xiris_loaded = fd.xiris_loaded ? 1 : 0;
    std::strncpy(out->d3d8_path, fd.d3d8_path.c_str(), sizeof(out->d3d8_path) - 1);
    out->d3d8_path[sizeof(out->d3d8_path) - 1] = '\0';

    std::string gp;
    for (const auto& d : fd.gamepad_dlls) {
        if (!gp.empty()) gp += ", ";
        gp += d;
    }
    std::strncpy(out->gamepad_dlls, gp.c_str(), sizeof(out->gamepad_dlls) - 1);
    out->gamepad_dlls[sizeof(out->gamepad_dlls) - 1] = '\0';
}

void HostGetActiveMenu(char* buf, size_t cap) {
    if (!buf || cap == 0) return;
    const std::string menu = ffxi::GetActiveMenuName();
    std::strncpy(buf, menu.c_str(), cap - 1);
    buf[cap - 1] = '\0';
}

int HostIsNativeUIHidden() { return ffxi::IsNativeUIHidden() ? 1 : 0; }
int HostSetNativeUIHidden(int hidden) { return ffxi::SetNativeUIHidden(hidden != 0) ? 1 : 0; }

void HostControllerConsumeFrame(QuetzFrameInputSnapshot* out) {
    if (!out) return;
    controller_hook::FrameInput fi{};
    controller_hook::ConsumeFrameInput(fi);
    out->hooked = fi.hooked ? 1 : 0;
    out->connected = fi.connected ? 1 : 0;
    out->intercept_enabled = fi.intercept_enabled ? 1 : 0;
    out->call_count = fi.call_count;
    out->raw.buttons = fi.raw.buttons;
    out->raw.left_trigger = fi.raw.left_trigger;
    out->raw.right_trigger = fi.raw.right_trigger;
    out->raw.thumb_lx = fi.raw.thumb_lx;
    out->raw.thumb_ly = fi.raw.thumb_ly;
    out->raw.thumb_rx = fi.raw.thumb_rx;
    out->raw.thumb_ry = fi.raw.thumb_ry;
    out->lt_held = fi.lt_held ? 1 : 0;
    out->rt_held = fi.rt_held ? 1 : 0;
    out->pressed_buttons = fi.pressed_buttons;
}

void HostControllerSetIntercept(int enabled) { controller_hook::SetInterceptEnabled(enabled != 0); }
int  HostControllerIsIntercept() { return controller_hook::IsInterceptEnabled() ? 1 : 0; }
void HostControllerSetConfirmIsB(int cb) { controller_hook::SetConfirmIsB(cb != 0); }
int  HostControllerGetConfirmIsB() { return controller_hook::GetConfirmIsB() ? 1 : 0; }
void HostControllerSetPassThumbs(int pt) { controller_hook::SetPassThumbClicks(pt != 0); }
int  HostControllerGetPassThumbs() { return controller_hook::GetPassThumbClicks() ? 1 : 0; }

int  HostInputIsInstalled() { return input_hook::IsInstalled() ? 1 : 0; }
HWND HostInputGetHwnd() { return input_hook::GetHwnd(); }
void HostInputUpdateCapture(int vis, int m, int k) { input_hook::UpdateCaptureFlags(vis != 0, m != 0, k != 0); }
void HostRequestHotReload() { RequestHotReload(); }

const QuetzHostAPI g_host_api = {
    kQuetzAbiVersion,
    HostLogWrite,
    HostGetRecentLogs,
    HostGetHookStatus,
    HostGetCameraMatrices,
    HostGetFFXiDiag,
    HostGetActiveMenu,
    HostIsNativeUIHidden,
    HostSetNativeUIHidden,
    HostControllerConsumeFrame,
    HostControllerSetIntercept,
    HostControllerIsIntercept,
    HostControllerSetConfirmIsB,
    HostControllerGetConfirmIsB,
    HostControllerSetPassThumbs,
    HostControllerGetPassThumbs,
    HostInputIsInstalled,
    HostInputGetHwnd,
    HostInputUpdateCapture,
    HostRequestHotReload,
};

// ---------- Helpers ----------
bool IsPerspectiveProj(const D3DMATRIX& m) {
    return std::fabs(m._34) > 0.5f && std::fabs(m._44) < 0.05f &&
           std::fabs(m._11) > 0.05f && std::fabs(m._22) > 0.05f;
}

bool IsIdentityMatrix(const D3DMATRIX& m) {
    constexpr float eps = 1e-4f;
    return std::fabs(m._11 - 1.0f) < eps && std::fabs(m._22 - 1.0f) < eps &&
           std::fabs(m._33 - 1.0f) < eps && std::fabs(m._44 - 1.0f) < eps &&
           std::fabs(m._41) < eps && std::fabs(m._42) < eps && std::fabs(m._43) < eps &&
           std::fabs(m._12) < eps && std::fabs(m._13) < eps && std::fabs(m._21) < eps &&
           std::fabs(m._23) < eps && std::fabs(m._31) < eps && std::fabs(m._32) < eps;
}

void PinSelfModule() {
    if (g_module_pinned) return;
    HMODULE pinned = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&Install),
            &pinned)) {
        g_module_pinned = true;
        qlog::Write("Pinned Host _QuetzUI.dll in pol.exe (0x%p)", pinned);
    } else {
        qlog::Write("WARNING: Failed to pin _QuetzUI.dll (err=%lu)", GetLastError());
    }
}

std::string NormalizeLibsDir() {
    std::string dir = g_addon_dir;
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') {
        dir += '\\';
    }
    for (char& c : dir) if (c == '/') c = '\\';
    return dir + "libs\\";
}

void CleanupOldShadowDlls(const std::string& libs_dir) {
    std::string pattern = libs_dir + "_QuetzUI_ui_active_*.dll";
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::string full = libs_dir + fd.cFileName;
        DeleteFileA(full.c_str()); // Silently ignores any file still mapped.
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

void UnloadPayloadLocked() {
    input_hook::SetCallback(nullptr);
    input_hook::UpdateCaptureFlags(false, false, false);

    if (g_payload && g_payload_initialized) {
        g_payload->shutdown();
        qlog::Write("UI Payload shut down cleanly");
    }
    g_payload_initialized = false;
    g_status.imgui_ready = false;
    g_payload = nullptr;

    if (g_payload_mod) {
        FreeLibrary(g_payload_mod);
        g_payload_mod = nullptr;
        qlog::Write("UI Payload unloaded via FreeLibrary");
    }

    if (!g_active_payload_path.empty()) {
        DeleteFileA(g_active_payload_path.c_str());
        g_active_payload_path.clear();
    }
}

bool LoadPayloadLocked() {
    UnloadPayloadLocked();

    const std::string libs_dir = NormalizeLibsDir();
    CleanupOldShadowDlls(libs_dir);

    const std::string src = libs_dir + "_QuetzUI_ui.dll";
    const uint32_t gen = g_payload_gen.fetch_add(1, std::memory_order_relaxed) + 1;
    char shadow_name[64];
    std::snprintf(shadow_name, sizeof(shadow_name), "_QuetzUI_ui_active_%u.dll", gen);
    const std::string dst = libs_dir + shadow_name;

    if (!CopyFileA(src.c_str(), dst.c_str(), FALSE)) {
        const DWORD err = GetLastError();
        g_status.last_error = "Failed to copy _QuetzUI_ui.dll -> " + std::string(shadow_name) +
                              " (err=" + std::to_string(err) + ")";
        qlog::Write("ERROR: %s", g_status.last_error.c_str());
        return false;
    }

    // Windower's Hook.dll blocks LoadLibrary* calls containing its backslash root path
    // (e.g. C:\windower\) with ERROR_MOD_NOT_FOUND (126). Forward slashes remain valid
    // Win32 paths and bypass that substring check, matching LuaCore's package.loadlib.
    std::string load_path = dst;
    for (char& c : load_path) {
        if (c == '\\') c = '/';
    }

    HMODULE mod = LoadLibraryA(load_path.c_str());
    if (!mod) {
        const DWORD err = GetLastError();
        g_status.last_error = "LoadLibrary failed for " + std::string(shadow_name) +
                              " (err=" + std::to_string(err) + ")";
        qlog::Write("ERROR: %s (path=%s)", g_status.last_error.c_str(), load_path.c_str());
        DeleteFileA(dst.c_str());
        return false;
    }

    auto get_api = reinterpret_cast<QuetzGetPayloadAPIFn>(GetProcAddress(mod, "Quetz_GetPayloadAPI"));
    if (!get_api) {
        g_status.last_error = "Quetz_GetPayloadAPI export missing in _QuetzUI_ui.dll";
        qlog::Write("ERROR: %s", g_status.last_error.c_str());
        FreeLibrary(mod);
        DeleteFileA(dst.c_str());
        return false;
    }

    const QuetzPayloadAPI* api = get_api(kQuetzAbiVersion);
    if (!api || api->abi_version != kQuetzAbiVersion) {
        g_status.last_error = "UI Payload ABI version mismatch";
        qlog::Write("ERROR: %s", g_status.last_error.c_str());
        FreeLibrary(mod);
        DeleteFileA(dst.c_str());
        return false;
    }

    g_payload_mod = mod;
    g_payload = api;
    g_payload_initialized = false;
    g_active_payload_path = dst;
    qlog::Write("Loaded UI Payload shadow copy: %s (gen=%u, mod=0x%p)", shadow_name, gen, mod);
    return true;
}

bool EnsurePayloadInitLocked(IDirect3DDevice8* device) {
    if (!g_payload) return false;
    if (g_payload_initialized) return true;

    if (!g_hwnd) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        if (FAILED(device->GetCreationParameters(&cp)) || !cp.hFocusWindow) {
            qlog::Write("ERROR: GetCreationParameters failed during payload init");
            return false;
        }
        g_hwnd = cp.hFocusWindow;
        g_status.hwnd = reinterpret_cast<uintptr_t>(g_hwnd);
    }

    if (!g_payload->init(&g_host_api, device, g_hwnd)) {
        qlog::Write("ERROR: Payload->init failed");
        return false;
    }

    input_hook::Install(g_hwnd);
    input_hook::SetCallback(g_payload->on_wndproc);
    g_payload_initialized = true;
    g_status.imgui_ready = true;
    qlog::Write("UI Payload initialized on device=0x%p hwnd=0x%p", device, g_hwnd);
    return true;
}

// ---------- Hooks ----------
HRESULT STDMETHODCALLTYPE hkSetTransform(IDirect3DDevice8* device,
                                         D3DTRANSFORMSTATETYPE state,
                                         const D3DMATRIX* mat) {
    struct ScopeCounter {
        ScopeCounter() { g_active_hooks.fetch_add(1, std::memory_order_acq_rel); }
        ~ScopeCounter() { g_active_hooks.fetch_sub(1, std::memory_order_acq_rel); }
    } scope;

    if (g_active.load(std::memory_order_relaxed) &&
        !g_in_endscene.load(std::memory_order_relaxed) &&
        mat != nullptr &&
        (g_device == nullptr || device == g_device)) {
        if (state == D3DTS_PROJECTION) {
            if (IsPerspectiveProj(*mat)) {
                std::lock_guard<std::mutex> lock(g_cam_mutex);
                g_cam.proj = *mat;
                g_has_proj = true;
            }
        } else if (state == D3DTS_VIEW) {
            if (!IsIdentityMatrix(*mat)) {
                std::lock_guard<std::mutex> lock(g_cam_mutex);
                if (g_has_proj) {
                    g_cam.view = *mat;
                    g_cam.valid = true;
                    g_cam.update_count++;
                }
            }
        }
    }

    return g_orig_settransform(device, state, mat);
}

HRESULT STDMETHODCALLTYPE hkEndScene(IDirect3DDevice8* device) {
    struct ScopeCounter {
        ScopeCounter() { g_active_hooks.fetch_add(1, std::memory_order_acq_rel); }
        ~ScopeCounter() { g_active_hooks.fetch_sub(1, std::memory_order_acq_rel); }
    } scope;

    if (g_active.load(std::memory_order_acquire) && device != nullptr) {
        if (g_device == nullptr) {
            g_device = device;
            g_status.device_addr = reinterpret_cast<uintptr_t>(device);
            qlog::Write("Captured live IDirect3DDevice8*=0x%p in hkEndScene", device);
        }
        if (device == g_device) {
            bool expected = false;
            if (g_in_endscene.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
                if (g_payload_mutex.try_lock()) {
                    if (g_active.load(std::memory_order_relaxed) && g_payload) {
                        if (EnsurePayloadInitLocked(device)) {
                            const bool qmode = (g_payload->is_quetz_mode() != 0);
                            const bool in_event = (g_payload->is_in_event() != 0);
                            if (qmode && !in_event && !ffxi::IsNativeUIHidden()) {
                                ffxi::SetNativeUIHidden(true);
                            }
                            g_payload->on_endscene(device);
                        }
                    }
                    g_payload_mutex.unlock();
                }
                g_in_endscene.store(false, std::memory_order_release);
            }
        }
    }

    HRESULT hr = g_orig_endscene(device);

    // Safe point: ZERO payload code is on the stack after g_orig_endscene returns.
    if (g_pending_reload.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lock(g_payload_mutex);
        const bool was_qmode = (g_payload && g_payload_initialized && g_payload->is_quetz_mode() != 0);
        if (LoadPayloadLocked()) {
            if (g_device && EnsurePayloadInitLocked(g_device) && was_qmode) {
                g_payload->set_quetz_mode(1);
            }
            g_pending_resync.store(true, std::memory_order_release);
            qlog::Write("Hot-reload complete! Requesting Lua state resync.");
        }
    } else if (g_pending_unload.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard<std::mutex> lock(g_payload_mutex);
        UnloadPayloadLocked();
        input_hook::Uninstall();
    }

    return hr;
}

HRESULT STDMETHODCALLTYPE hkReset(IDirect3DDevice8* device, D3DPRESENT_PARAMETERS* params) {
    struct ScopeCounter {
        ScopeCounter() { g_active_hooks.fetch_add(1, std::memory_order_acq_rel); }
        ~ScopeCounter() { g_active_hooks.fetch_sub(1, std::memory_order_acq_rel); }
    } scope;

    std::lock_guard<std::mutex> lock(g_payload_mutex);
    const bool ready = g_payload && g_payload_initialized && device == g_device;
    if (ready) g_payload->on_reset_begin();

    HRESULT hr = g_orig_reset(device, params);

    if (ready && SUCCEEDED(hr) && g_active.load(std::memory_order_relaxed)) {
        g_payload->on_reset_end();
    }
    return hr;
}

} // namespace

bool Install(const std::string& addon_dir) {
    std::lock_guard<std::mutex> lock(g_lifecycle_mutex);
    g_addon_dir = addon_dir;

    PinSelfModule();
    controller_hook::Install();

    {
        std::lock_guard<std::mutex> plock(g_payload_mutex);
        if (!LoadPayloadLocked()) {
            return false;
        }
    }

    if (g_hooks_installed.load(std::memory_order_acquire)) {
        g_pending_unload.store(false, std::memory_order_release);
        g_pending_reload.store(false, std::memory_order_release);
        g_active.store(true, std::memory_order_release);
        if (g_hwnd) {
            input_hook::Install(g_hwnd);
        }
        qlog::Write("Host hooks re-activated with fresh UI payload");
        return true;
    }

    g_pending_unload.store(false, std::memory_order_release);
    g_pending_reload.store(false, std::memory_order_release);

    uintptr_t vtable_addr = 0;
    void** vtable = ffxi::FindD3D8DeviceVtable(&vtable_addr);
    if (!vtable) {
        g_status.last_error = "Could not locate IDirect3DDevice8 vtable via Hook.dll/d3d8.dll RTTI";
        qlog::Write("ERROR: %s", g_status.last_error.c_str());
        return false;
    }

    g_device = nullptr;
    g_status.device_addr = 0;
    g_status.device_source_addr = vtable_addr;

    void* endscene_target = vtable[35];
    void* reset_target = vtable[14];
    void* settransform_target = vtable[37];
    g_status.endscene_addr = reinterpret_cast<uintptr_t>(endscene_target);
    g_status.reset_addr = reinterpret_cast<uintptr_t>(reset_target);
    g_status.settransform_addr = reinterpret_cast<uintptr_t>(settransform_target);

    qlog::Write("Hooking IDirect3DDevice8 vtable=0x%08X: EndScene[35]=0x%p Reset[14]=0x%p SetTransform[37]=0x%p",
                static_cast<unsigned>(vtable_addr), endscene_target, reset_target, settransform_target);

    MH_STATUS mh = MH_Initialize();
    if (mh != MH_OK && mh != MH_ERROR_ALREADY_INITIALIZED) {
        g_status.last_error = std::string("MH_Initialize failed: ") + MH_StatusToString(mh);
        qlog::Write("ERROR: %s", g_status.last_error.c_str());
        return false;
    }

    mh = MH_CreateHook(endscene_target, reinterpret_cast<void*>(&hkEndScene),
                       reinterpret_cast<void**>(&g_orig_endscene));
    if (mh == MH_OK) {
        mh = MH_CreateHook(reset_target, reinterpret_cast<void*>(&hkReset),
                           reinterpret_cast<void**>(&g_orig_reset));
    }
    if (mh == MH_OK) {
        mh = MH_CreateHook(settransform_target, reinterpret_cast<void*>(&hkSetTransform),
                           reinterpret_cast<void**>(&g_orig_settransform));
    }
    if (mh == MH_OK) {
        mh = MH_EnableHook(endscene_target);
        if (mh == MH_OK) mh = MH_EnableHook(reset_target);
        if (mh == MH_OK) mh = MH_EnableHook(settransform_target);
    }
    if (mh != MH_OK) {
        g_status.last_error = std::string("D3D8 MinHook failed: ") + MH_StatusToString(mh);
        qlog::Write("ERROR: %s", g_status.last_error.c_str());
        return false;
    }

    g_hooks_installed.store(true, std::memory_order_release);
    g_active.store(true, std::memory_order_release);
    g_status.initialized = true;
    g_status.hooked = true;
    qlog::Write("Host D3D8 hooks installed (hot-reload ready)");
    return true;
}

void Shutdown() {
    g_active.store(false, std::memory_order_release);
    g_pending_reload.store(false, std::memory_order_release);
    controller_hook::SetInterceptEnabled(false);
    ffxi::SetNativeUIHidden(false);
    input_hook::SetCallback(nullptr);

    if (g_active_hooks.load(std::memory_order_acquire) == 0) {
        std::lock_guard<std::mutex> lock(g_payload_mutex);
        UnloadPayloadLocked();
        input_hook::Uninstall();
    } else {
        g_pending_unload.store(true, std::memory_order_release);
        qlog::Write("Deferred payload teardown until hkEndScene returns");
    }
    qlog::Write("Host deactivated cleanly (safe pass-through active)");
}

void RequestHotReload() {
    qlog::Write("Hot-reload requested...");
    g_pending_reload.store(true, std::memory_order_release);
}

bool IsPayloadLoaded() {
    std::lock_guard<std::mutex> lock(g_payload_mutex);
    return g_payload != nullptr;
}

int DispatchPayloadLua(lua_State* L, const char* fn_name) {
    std::lock_guard<std::mutex> lock(g_payload_mutex);
    if (!g_payload || !g_payload->dispatch_lua) {
        return 0;
    }
    return g_payload->dispatch_lua(L, fn_name);
}

void QueueResyncCommand() {
    g_pending_resync.store(true, std::memory_order_release);
}

bool ConsumePendingResync() {
    return g_pending_resync.exchange(false, std::memory_order_acq_rel);
}

HookStatus GetStatus() {
    return g_status;
}

CameraMatrices GetCameraMatrices() {
    std::lock_guard<std::mutex> lock(g_cam_mutex);
    return g_cam;
}

} // namespace d3d8_hook
