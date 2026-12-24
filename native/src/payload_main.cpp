#include "quetz_abi.h"
#include "imgui_impl_dx8.h"
#include "ffxi_map.h"
#include "ui_assets.h"
#include "ui_overlay.h"
#include "ui_quick_bar.h"
#include "ui_main_menu.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_win32.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

// Dynamic Lua 5.1 C API bindings (resolved from already-loaded LuaCore.dll so
// _QuetzUI_ui.dll has ZERO static dependency on LuaCore.dll).
constexpr int kLuaTTable = 5;

struct LuaAPI {
    bool resolved = false;
    int         (__cdecl *gettop)(lua_State* L) = nullptr;
    void        (__cdecl *settop)(lua_State* L, int idx) = nullptr;
    int         (__cdecl *type)(lua_State* L, int idx) = nullptr;
    int         (__cdecl *isnumber)(lua_State* L, int idx) = nullptr;
    int         (__cdecl *isstring)(lua_State* L, int idx) = nullptr;
    int         (__cdecl *toboolean)(lua_State* L, int idx) = nullptr;
    ptrdiff_t   (__cdecl *tointeger)(lua_State* L, int idx) = nullptr;
    double      (__cdecl *tonumber)(lua_State* L, int idx) = nullptr;
    const char* (__cdecl *tolstring)(lua_State* L, int idx, size_t* len) = nullptr;
    size_t      (__cdecl *objlen)(lua_State* L, int idx) = nullptr;
    void        (__cdecl *getfield)(lua_State* L, int idx, const char* k) = nullptr;
    void        (__cdecl *rawgeti)(lua_State* L, int idx, int n) = nullptr;
    void        (__cdecl *rawseti)(lua_State* L, int idx, int n) = nullptr;
    void        (__cdecl *createtable)(lua_State* L, int narr, int nrec) = nullptr;
    void        (__cdecl *pushboolean)(lua_State* L, int b) = nullptr;
    void        (__cdecl *pushinteger)(lua_State* L, ptrdiff_t n) = nullptr;
    void        (__cdecl *pushstring)(lua_State* L, const char* s) = nullptr;
    void        (__cdecl *pushlstring)(lua_State* L, const char* s, size_t l) = nullptr;
    ptrdiff_t   (__cdecl *checkinteger)(lua_State* L, int numArg) = nullptr;
    const char* (__cdecl *checklstring)(lua_State* L, int numArg, size_t* l) = nullptr;
    ptrdiff_t   (__cdecl *optinteger)(lua_State* L, int numArg, ptrdiff_t def) = nullptr;
    double      (__cdecl *optnumber)(lua_State* L, int numArg, double def) = nullptr;
    const char* (__cdecl *optlstring)(lua_State* L, int numArg, const char* def, size_t* l) = nullptr;
};

LuaAPI g_lua;
const QuetzHostAPI* g_host = nullptr;
bool g_imgui_ready = false;
HWND g_hwnd = nullptr;
std::atomic<bool> g_text_input_active{ false };
std::atomic<bool> g_cancel_active_text{ false };

double SteadyNowSec() {
    using clock = std::chrono::steady_clock;
    static const auto kStart = clock::now();
    return std::chrono::duration<double>(clock::now() - kStart).count();
}

bool IsPrintableTypingVk(int vk) {
    if (vk == VK_SPACE) return true;
    if (vk >= '0' && vk <= '9') return true;
    if (vk >= 'A' && vk <= 'Z') return true;
    if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) return true;
    if (vk >= VK_OEM_1 && vk <= VK_OEM_3) return true;
    if (vk >= VK_OEM_4 && vk <= VK_OEM_8) return true;
    if (vk == VK_OEM_PLUS || vk == VK_OEM_COMMA || vk == VK_OEM_MINUS ||
        vk == VK_OEM_PERIOD || vk == VK_OEM_102) {
        return true;
    }
    return false;
}

void PollTypingKeyboard() {
    if (!g_imgui_ready || !ImGui::GetCurrentContext()) return;
    ImGuiIO& io = ImGui::GetIO();

    struct SpecialVkMap { int vk; ImGuiKey key; };
    static const SpecialVkMap kSpecialKeys[] = {
        { VK_BACK,   ImGuiKey_Backspace },
        { VK_DELETE, ImGuiKey_Delete },
        { VK_RETURN, ImGuiKey_Enter },
        { VK_TAB,    ImGuiKey_Tab },
        { VK_LEFT,   ImGuiKey_LeftArrow },
        { VK_RIGHT,  ImGuiKey_RightArrow },
        { VK_UP,     ImGuiKey_UpArrow },
        { VK_DOWN,   ImGuiKey_DownArrow },
        { VK_HOME,   ImGuiKey_Home },
        { VK_END,    ImGuiKey_End },
    };
    static const SpecialVkMap kCtrlShortcutKeys[] = {
        { 'A', ImGuiKey_A },
        { 'C', ImGuiKey_C },
        { 'V', ImGuiKey_V },
        { 'X', ImGuiKey_X },
        { 'Z', ImGuiKey_Z },
    };

    static bool s_was_active = false;
    static bool s_prev_down[256] = {};
    static double s_hold_start[256] = {};
    static double s_last_repeat[256] = {};
    static bool s_special_held[sizeof(kSpecialKeys) / sizeof(kSpecialKeys[0])] = {};
    static bool s_ctrl_held[sizeof(kCtrlShortcutKeys) / sizeof(kCtrlShortcutKeys[0])] = {};

    const bool active = g_text_input_active.load(std::memory_order_acquire) &&
                        g_hwnd != nullptr &&
                        (::GetForegroundWindow() == g_hwnd);

    if (!active) {
        if (s_was_active) {
            io.AddKeyEvent(ImGuiMod_Shift, false);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            io.AddKeyEvent(ImGuiMod_Alt, false);
            for (size_t i = 0; i < sizeof(kSpecialKeys) / sizeof(kSpecialKeys[0]); ++i) {
                if (s_special_held[i]) {
                    io.AddKeyEvent(kSpecialKeys[i].key, false);
                    s_special_held[i] = false;
                }
            }
            for (size_t i = 0; i < sizeof(kCtrlShortcutKeys) / sizeof(kCtrlShortcutKeys[0]); ++i) {
                if (s_ctrl_held[i]) {
                    io.AddKeyEvent(kCtrlShortcutKeys[i].key, false);
                    s_ctrl_held[i] = false;
                }
            }
            std::memset(s_prev_down, 0, sizeof(s_prev_down));
            s_was_active = false;
        }
        return;
    }

    if (!s_was_active) {
        for (int vk = 1; vk < 255; ++vk) {
            s_prev_down[vk] = (::GetAsyncKeyState(vk) & 0x8000) != 0;
            s_hold_start[vk] = 0.0;
            s_last_repeat[vk] = 0.0;
        }
        s_was_active = true;
        return;
    }

    const bool shift = (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl  = (::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt   = (::GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    io.AddKeyEvent(ImGuiMod_Shift, shift);
    io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
    io.AddKeyEvent(ImGuiMod_Alt, alt);

    // Escape exits text input while keeping edited text (instead of ImGui reverting).
    const bool esc_down = (::GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    if (esc_down && !s_prev_down[VK_ESCAPE]) {
        ui_main_menu::CancelTextInput();
        g_cancel_active_text.store(true, std::memory_order_release);
    }

    for (size_t i = 0; i < sizeof(kSpecialKeys) / sizeof(kSpecialKeys[0]); ++i) {
        const int vk = kSpecialKeys[i].vk;
        const bool down = (::GetAsyncKeyState(vk) & 0x8000) != 0;
        if (down && !s_prev_down[vk]) {
            io.AddKeyEvent(kSpecialKeys[i].key, true);
            s_special_held[i] = true;
        } else if (!down && s_special_held[i]) {
            io.AddKeyEvent(kSpecialKeys[i].key, false);
            s_special_held[i] = false;
        }
    }

    for (size_t i = 0; i < sizeof(kCtrlShortcutKeys) / sizeof(kCtrlShortcutKeys[0]); ++i) {
        const int vk = kCtrlShortcutKeys[i].vk;
        const bool down = ctrl && !alt && ((::GetAsyncKeyState(vk) & 0x8000) != 0);
        if (down && !s_ctrl_held[i]) {
            io.AddKeyEvent(kCtrlShortcutKeys[i].key, true);
            s_ctrl_held[i] = true;
        } else if (!down && s_ctrl_held[i]) {
            io.AddKeyEvent(kCtrlShortcutKeys[i].key, false);
            s_ctrl_held[i] = false;
        }
    }

    const double now = SteadyNowSec();
    const bool caps = (::GetKeyState(VK_CAPITAL) & 1) != 0;
    for (int vk = 1; vk < 255; ++vk) {
        const bool down = (::GetAsyncKeyState(vk) & 0x8000) != 0;
        const bool prev = s_prev_down[vk];

        if (!ctrl && !alt && IsPrintableTypingVk(vk)) {
            bool emit = false;
            if (down && !prev) {
                emit = true;
                s_hold_start[vk] = now;
                s_last_repeat[vk] = now;
            } else if (down && prev && (now - s_hold_start[vk] >= 0.40) && (now - s_last_repeat[vk] >= 0.045)) {
                emit = true;
                s_last_repeat[vk] = now;
            }
            if (emit) {
                BYTE kb[256] = {};
                if (shift) kb[VK_SHIFT] = 0x80;
                if (caps)  kb[VK_CAPITAL] = 0x01;
                kb[vk] = 0x80;
                WCHAR wbuf[4] = {};
                const UINT scan = ::MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
                const int n = ::ToUnicode(static_cast<UINT>(vk), scan, kb, wbuf, 4, 0);
                for (int i = 0; i < n; ++i) {
                    if (wbuf[i] >= 0x20 && wbuf[i] != 0x7F) {
                        io.AddInputCharacterUTF16(static_cast<unsigned short>(wbuf[i]));
                    }
                }
            }
        }

        s_prev_down[vk] = down;
    }
}

template <typename T>
bool LoadSym(HMODULE mod, const char* name, T& out) {
    out = reinterpret_cast<T>(GetProcAddress(mod, name));
    return out != nullptr;
}

bool EnsureLuaBindings() {
    if (g_lua.resolved) return true;
    HMODULE mod = GetModuleHandleA("LuaCore.dll");
    if (!mod) {
        if (g_host && g_host->log_write) g_host->log_write("ERROR: Payload could not find loaded LuaCore.dll");
        return false;
    }

    bool ok = true;
    ok &= LoadSym(mod, "lua_gettop",        g_lua.gettop);
    ok &= LoadSym(mod, "lua_settop",        g_lua.settop);
    ok &= LoadSym(mod, "lua_type",          g_lua.type);
    ok &= LoadSym(mod, "lua_isnumber",      g_lua.isnumber);
    ok &= LoadSym(mod, "lua_isstring",      g_lua.isstring);
    ok &= LoadSym(mod, "lua_toboolean",     g_lua.toboolean);
    ok &= LoadSym(mod, "lua_tointeger",     g_lua.tointeger);
    ok &= LoadSym(mod, "lua_tonumber",      g_lua.tonumber);
    ok &= LoadSym(mod, "lua_tolstring",     g_lua.tolstring);
    ok &= LoadSym(mod, "lua_objlen",        g_lua.objlen);
    ok &= LoadSym(mod, "lua_getfield",      g_lua.getfield);
    ok &= LoadSym(mod, "lua_rawgeti",       g_lua.rawgeti);
    ok &= LoadSym(mod, "lua_rawseti",       g_lua.rawseti);
    ok &= LoadSym(mod, "lua_createtable",   g_lua.createtable);
    ok &= LoadSym(mod, "lua_pushboolean",   g_lua.pushboolean);
    ok &= LoadSym(mod, "lua_pushinteger",   g_lua.pushinteger);
    ok &= LoadSym(mod, "lua_pushstring",    g_lua.pushstring);
    ok &= LoadSym(mod, "lua_pushlstring",   g_lua.pushlstring);
    ok &= LoadSym(mod, "luaL_checkinteger", g_lua.checkinteger);
    ok &= LoadSym(mod, "luaL_checklstring", g_lua.checklstring);
    ok &= LoadSym(mod, "luaL_optinteger",   g_lua.optinteger);
    ok &= LoadSym(mod, "luaL_optnumber",    g_lua.optnumber);
    ok &= LoadSym(mod, "luaL_optlstring",   g_lua.optlstring);

    if (!ok) {
        if (g_host && g_host->log_write) g_host->log_write("ERROR: Payload missing one or more LuaCore.dll exports");
        return false;
    }

    g_lua.resolved = true;
    return true;
}

inline bool IsTable(lua_State* L, int idx) { return g_lua.type(L, idx) == kLuaTTable; }
inline void Pop(lua_State* L, int n) { g_lua.settop(L, -(n) - 1); }

bool IsMouseMsg(UINT msg) {
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
           msg == WM_MOUSEHOVER || msg == WM_MOUSELEAVE;
}

bool IsKeyMsg(UINT msg) {
    return msg == WM_KEYDOWN || msg == WM_KEYUP ||
           msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP ||
           msg == WM_CHAR || msg == WM_SYSCHAR;
}

void ApplyTheme() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 6.0f;
    s.FrameRounding = 4.0f;
    s.GrabRounding = 4.0f;
    s.PopupRounding = 4.0f;
    s.ScrollbarRounding = 4.0f;
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.WindowPadding = ImVec2(10.0f, 8.0f);
    s.ItemSpacing = ImVec2(6.0f, 5.0f);

    // Aht Urhgan Imperial Palette: deep lapis-sapphire, burnished antique gold,
    // warm ivory text, and Astral Candescence turquoise accents.
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text]             = ImVec4(0.96f, 0.94f, 0.88f, 1.00f);
    c[ImGuiCol_TextDisabled]     = ImVec4(0.64f, 0.68f, 0.76f, 0.88f);
    c[ImGuiCol_WindowBg]         = ImVec4(0.03f, 0.06f, 0.14f, 0.90f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.02f, 0.05f, 0.12f, 0.40f);
    c[ImGuiCol_PopupBg]          = ImVec4(0.04f, 0.08f, 0.17f, 0.95f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.06f, 0.10f, 0.20f, 0.96f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.09f, 0.16f, 0.30f, 0.98f);
    c[ImGuiCol_Border]           = ImVec4(0.76f, 0.60f, 0.28f, 0.75f);
    c[ImGuiCol_Separator]        = ImVec4(0.72f, 0.56f, 0.26f, 0.48f);
    c[ImGuiCol_Button]           = ImVec4(0.08f, 0.17f, 0.34f, 0.80f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.16f, 0.32f, 0.54f, 0.92f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.16f, 0.48f, 0.54f, 1.00f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.05f, 0.10f, 0.22f, 0.78f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.11f, 0.21f, 0.36f, 0.90f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.15f, 0.29f, 0.48f, 0.96f);
    c[ImGuiCol_Header]           = ImVec4(0.12f, 0.25f, 0.46f, 0.78f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.22f, 0.38f, 0.54f, 0.92f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.18f, 0.48f, 0.56f, 0.96f);
    c[ImGuiCol_CheckMark]        = ImVec4(0.26f, 0.88f, 0.86f, 1.00f);
    c[ImGuiCol_NavHighlight]     = ImVec4(0.88f, 0.72f, 0.34f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.78f, 0.62f, 0.28f, 0.92f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.30f, 0.90f, 0.88f, 1.00f);
}

std::string GetStr(lua_State* L, int idx, const char* key) {
    std::string out;
    g_lua.getfield(L, idx, key);
    if (g_lua.isstring(L, -1)) {
        size_t len = 0;
        const char* s = g_lua.tolstring(L, -1, &len);
        if (s) out.assign(s, len);
    }
    Pop(L, 1);
    return out;
}

int GetInt(lua_State* L, int idx, const char* key) {
    int out = 0;
    g_lua.getfield(L, idx, key);
    if (g_lua.isnumber(L, -1)) out = static_cast<int>(g_lua.tointeger(L, -1));
    Pop(L, 1);
    return out;
}

float GetFlt(lua_State* L, int idx, const char* key) {
    float out = 0.0f;
    g_lua.getfield(L, idx, key);
    if (g_lua.isnumber(L, -1)) out = static_cast<float>(g_lua.tonumber(L, -1));
    Pop(L, 1);
    return out;
}

uint32_t GetU32(lua_State* L, int idx, const char* key) {
    uint32_t out = 0;
    g_lua.getfield(L, idx, key);
    if (g_lua.isnumber(L, -1)) {
        double v = g_lua.tonumber(L, -1);
        if (v > 0.0) out = static_cast<uint32_t>(v);
    }
    Pop(L, 1);
    return out;
}

std::vector<ui_overlay::ActionEntry> ReadActionArray(lua_State* L, int tbl_idx) {
    std::vector<ui_overlay::ActionEntry> out;
    if (!IsTable(L, tbl_idx)) return out;
    const int n = static_cast<int>(g_lua.objlen(L, tbl_idx));
    out.reserve(static_cast<size_t>(n));
    for (int i = 1; i <= n; ++i) {
        g_lua.rawgeti(L, tbl_idx, i);
        if (IsTable(L, -1)) {
            const int idx = g_lua.gettop(L);
            ui_overlay::ActionEntry e;
            e.kind = GetStr(L, idx, "kind");
            e.name = GetStr(L, idx, "name");
            e.label = GetStr(L, idx, "label");
            e.command = GetStr(L, idx, "command");
            e.target = GetStr(L, idx, "target");
            e.tooltip = GetStr(L, idx, "tooltip");
            e.mp_cost = GetInt(L, idx, "mp_cost");
            e.tp_cost = GetInt(L, idx, "tp_cost");
            e.count = GetInt(L, idx, "count");
            g_lua.getfield(L, idx, "element");
            if (g_lua.isnumber(L, -1)) e.element = static_cast<int>(g_lua.tointeger(L, -1));
            else e.element = -1;
            Pop(L, 1);
            out.push_back(std::move(e));
        }
        Pop(L, 1);
    }
    return out;
}

int PayloadInit(const QuetzHostAPI* host, IDirect3DDevice8* device, HWND hwnd) {
    g_host = host;
    g_hwnd = hwnd;
    g_text_input_active.store(false, std::memory_order_release);
    g_cancel_active_text.store(false, std::memory_order_release);
    ui_overlay::SetHostAPI(host);
    if (host && host->controller_set_confirm_is_b) {
        host->controller_set_confirm_is_b(0); // Default A=Confirm, B=Cancel on payload load
    }
    if (ui_overlay::IsQuetzMode() && host) {
        if (host->controller_set_intercept) host->controller_set_intercept(1);
        if (host->set_native_ui_hidden) host->set_native_ui_hidden(1);
    }
    EnsureLuaBindings();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
    ApplyTheme();

    // Load bold fantasy serif TrueType fonts for the bottom-right Party HUD.
    io.Fonts->AddFontDefault();
    struct FontSpec { const char* name; const char* path; float size; };
    static const FontSpec kPartyFontSpecs[] = {
        { "Palatino Bold",        "C:\\Windows\\Fonts\\palab.ttf",    22.0f },
        { "Book Antiqua Bold",    "C:\\Windows\\Fonts\\ANTQUAB.TTF",  22.0f },
        { "Constantia Bold",      "C:\\Windows\\Fonts\\constanb.ttf", 22.0f },
        { "Garamond Bold",        "C:\\Windows\\Fonts\\GARABD.TTF",   24.0f },
        { "Goudy Old Style Bold", "C:\\Windows\\Fonts\\GOUDOSB.TTF",  23.0f },
    };
    std::vector<ui_overlay::PartyFontOption> party_fonts;
    for (const auto& fs : kPartyFontSpecs) {
        ImFontConfig cfg;
        cfg.OversampleH = 3;
        cfg.OversampleV = 2;
        if (ImFont* f = io.Fonts->AddFontFromFileTTF(fs.path, fs.size, &cfg)) {
            party_fonts.push_back({ fs.name, f });
        }
    }
    ui_overlay::SetPartyFonts(party_fonts);

    ImFont* macro_font = nullptr;
    static const char* kMacroFontPaths[] = {
        "C:\\Windows\\Fonts\\palab.ttf",
        "C:\\Windows\\Fonts\\ANTQUAB.TTF",
        "C:\\Windows\\Fonts\\segoeuib.ttf",
    };
    for (const char* path : kMacroFontPaths) {
        ImFontConfig mcfg;
        mcfg.OversampleH = 3;
        mcfg.OversampleV = 2;
        if (ImFont* f = io.Fonts->AddFontFromFileTTF(path, 17.0f, &mcfg)) {
            macro_font = f;
            break;
        }
    }
    ui_overlay::SetMacroFont(macro_font);

    if (!ImGui_ImplWin32_Init(hwnd)) {
        ImGui::DestroyContext();
        return 0;
    }
    if (!ImGui_ImplDX8_Init(device)) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return 0;
    }
    g_imgui_ready = true;
    {
        auto dirname_of = [](const std::string& p) -> std::string {
            const size_t sep = p.find_last_of("\\/");
            return (sep == std::string::npos) ? std::string() : p.substr(0, sep);
        };

        std::string ffxi_root;
        if (HMODULE ffxi_mod = GetModuleHandleA("FFXiMain.dll")) {
            char buf[MAX_PATH] = {};
            if (GetModuleFileNameA(ffxi_mod, buf, MAX_PATH) > 0) {
                ffxi_root = dirname_of(buf);
            }
        }

        std::string addon_dir;
        HMODULE self_mod = nullptr;
        if (GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(&PayloadInit), &self_mod) && self_mod) {
            char buf[MAX_PATH] = {};
            if (GetModuleFileNameA(self_mod, buf, MAX_PATH) > 0) {
                // <addon_dir>\libs\_QuetzUI_ui*.dll -> <addon_dir>
                addon_dir = dirname_of(dirname_of(buf));
            }
        }

        std::string xipivot_root;
        std::string ffxidb_maps_dir;
        if (!addon_dir.empty()) {
            const std::string addons_dir = dirname_of(addon_dir);
            if (!addons_dir.empty()) {
                xipivot_root = addons_dir + "\\XIPivot\\data\\DATs\\FFXI-Remaster";
                const std::string windower_root = dirname_of(addons_dir);
                if (!windower_root.empty()) {
                    ffxidb_maps_dir = windower_root + "\\plugins\\FFXIDB\\map\\maps";
                }
            }
        }

        ffxi_map::Init(
            device,
            ffxi_root.empty() ? nullptr : ffxi_root.c_str(),
            addon_dir.empty() ? nullptr : addon_dir.c_str(),
            xipivot_root.empty() ? nullptr : xipivot_root.c_str(),
            ffxidb_maps_dir.empty() ? nullptr : ffxidb_maps_dir.c_str());

        ui_assets::Init(device, addon_dir.empty() ? nullptr : addon_dir.c_str());
    }
    return 1;
}

void PayloadShutdown() {
    g_text_input_active.store(false, std::memory_order_release);
    g_cancel_active_text.store(false, std::memory_order_release);
    g_hwnd = nullptr;
    ui_assets::Shutdown();
    ffxi_map::Shutdown();
    ui_overlay::SetMacroFont(nullptr);
    ui_overlay::SetPartyFonts({});
    if (g_imgui_ready) {
        ImGui_ImplDX8_Shutdown();
        ImGui_ImplWin32_Shutdown();
        if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
        g_imgui_ready = false;
    }
    ui_overlay::SetHostAPI(nullptr);
    g_host = nullptr;
}

void PayloadOnEndScene(IDirect3DDevice8* device) {
    (void)device;
    if (!g_imgui_ready) return;

    ImGui_ImplDX8_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ui_overlay::UpdateInputFlags();
    PollTypingKeyboard();
    ImGui::NewFrame();
    if (g_cancel_active_text.exchange(false, std::memory_order_acq_rel)) {
        ImGui::ClearActiveID();
    }
    ui_overlay::Render();
    ImGui::Render();
    ImGui_ImplDX8_RenderDrawData(ImGui::GetDrawData());

    const ImGuiIO& io = ImGui::GetIO();
    const bool vis = ui_overlay::IsAnyVisible();
    const bool fg = (g_hwnd && ::GetForegroundWindow() == g_hwnd);
    const bool text_active = vis && fg && (io.WantTextInput || ui_main_menu::IsTextInputActive());
    g_text_input_active.store(text_active, std::memory_order_release);

    if (g_host && g_host->input_update_capture) {
        g_host->input_update_capture(vis ? 1 : 0,
                                     (vis && io.WantCaptureMouse) ? 1 : 0,
                                     (vis && (io.WantCaptureKeyboard || text_active)) ? 1 : 0);
    }
}

void PayloadOnResetBegin() {
    if (g_imgui_ready) ImGui_ImplDX8_InvalidateDeviceObjects();
}

void PayloadOnResetEnd() {
    if (g_imgui_ready) ImGui_ImplDX8_CreateDeviceObjects();
}

int PayloadOnWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, int* out_swallow) {
    if (out_swallow) *out_swallow = 0;
    if (!g_imgui_ready || !ImGui::GetCurrentContext()) return 0;
    if (g_text_input_active.load(std::memory_order_acquire) && IsKeyMsg(msg)) {
        if (out_swallow) *out_swallow = 1;
        return 1;
    }
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
        if ((IsMouseMsg(msg) || IsKeyMsg(msg)) && out_swallow) *out_swallow = 1;
        return 1;
    }
    return 0;
}

int PayloadDispatchLua(lua_State* L, const char* fn) {
    if (!fn || !EnsureLuaBindings()) return 0;

    if (std::strcmp(fn, "set_visible") == 0) {
        ui_overlay::SetVisible(g_lua.toboolean(L, 1) != 0);
        return 0;
    }
    if (std::strcmp(fn, "is_visible") == 0) {
        g_lua.pushboolean(L, ui_overlay::IsVisible() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "toggle") == 0) {
        ui_overlay::ToggleVisible();
        g_lua.pushboolean(L, ui_overlay::IsVisible() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_bar_pinned") == 0) {
        ui_overlay::SetBarPinned(g_lua.toboolean(L, 1) != 0);
        return 0;
    }
    if (std::strcmp(fn, "toggle_bar") == 0) {
        ui_overlay::ToggleBarPinned();
        g_lua.pushboolean(L, ui_overlay::IsBarPinned() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_quetz_mode") == 0) {
        ui_overlay::SetQuetzMode(g_lua.toboolean(L, 1) != 0);
        return 0;
    }
    if (std::strcmp(fn, "is_quetz_mode") == 0) {
        g_lua.pushboolean(L, ui_overlay::IsQuetzMode() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "toggle_quetz_mode") == 0) {
        ui_overlay::ToggleQuetzMode();
        g_lua.pushboolean(L, ui_overlay::IsQuetzMode() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_player_state") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::PlayerState ps;
        ps.name = GetStr(L, 1, "name");
        ps.main_job = GetStr(L, 1, "main_job");
        ps.main_job_level = GetInt(L, 1, "main_job_level");
        ps.sub_job = GetStr(L, 1, "sub_job");
        ps.sub_job_level = GetInt(L, 1, "sub_job_level");
        ps.hp = GetInt(L, 1, "hp");
        ps.max_hp = GetInt(L, 1, "max_hp");
        ps.mp = GetInt(L, 1, "mp");
        ps.max_mp = GetInt(L, 1, "max_mp");
        ps.tp = GetInt(L, 1, "tp");
        ps.status = GetInt(L, 1, "status");
        ps.target_index = GetU32(L, 1, "target_index");
        g_lua.getfield(L, 1, "target_locked");
        ps.target_locked = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);
        ps.target_name = GetStr(L, 1, "target_name");
        ps.target_hpp = GetInt(L, 1, "target_hpp");
        ps.zone = GetStr(L, 1, "zone");
        ps.gil = GetU32(L, 1, "gil");
        ui_overlay::SetPlayerState(ps);
        return 0;
    }
    if (std::strcmp(fn, "set_macro_book") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::array<ui_overlay::MacroSet, ui_overlay::kNumSets> book{};
        g_lua.getfield(L, 1, "sets");
        if (IsTable(L, -1)) {
            const int sets_idx = g_lua.gettop(L);
            for (int s = 0; s < ui_overlay::kNumSets; ++s) {
                g_lua.rawgeti(L, sets_idx, s + 1);
                if (IsTable(L, -1)) {
                    const int set_idx = g_lua.gettop(L);
                    const char* pal_keys[2] = { "ctrl", "alt" };
                    for (int p = 0; p < 2; ++p) {
                        g_lua.getfield(L, set_idx, pal_keys[p]);
                        if (IsTable(L, -1)) {
                            const int pal_idx = g_lua.gettop(L);
                            for (int k = 0; k < ui_overlay::kNumSlots; ++k) {
                                g_lua.rawgeti(L, pal_idx, k + 1);
                                if (IsTable(L, -1)) {
                                    const int si = g_lua.gettop(L);
                                    auto& sl = book[s].palettes[p][k];
                                    sl.label = GetStr(L, si, "label");
                                    sl.command = GetStr(L, si, "command");
                                    sl.tooltip = GetStr(L, si, "tooltip");
                                    sl.recast = GetStr(L, si, "recast");
                                    sl.kind = GetStr(L, si, "kind");
                                    sl.target = GetStr(L, si, "target");
                                }
                                Pop(L, 1);
                            }
                        }
                        Pop(L, 1);
                    }
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);
        ui_overlay::SetMacroBook(book);
        return 0;
    }
    if (std::strcmp(fn, "set_active_set") == 0) {
        ui_overlay::SetActiveSet(static_cast<int>(g_lua.checkinteger(L, 1)) - 1);
        return 0;
    }
    if (std::strcmp(fn, "set_macro_books_meta") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::MacroBooksMeta meta;
        const int ab = GetInt(L, 1, "active_book");
        meta.active_book = (ab >= 1 && ab <= ui_overlay::kNumBooks) ? (ab - 1) : 0;
        g_lua.getfield(L, 1, "names");
        if (IsTable(L, -1)) {
            const int ni = g_lua.gettop(L);
            for (int i = 0; i < ui_overlay::kNumBooks; ++i) {
                g_lua.rawgeti(L, ni, i + 1);
                if (g_lua.isstring(L, -1)) {
                    size_t len = 0;
                    const char* s = g_lua.tolstring(L, -1, &len);
                    if (s && len > 0) meta.names[i].assign(s, len);
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);
        ui_overlay::SetMacroBooksMeta(meta);
        return 0;
    }
    if (std::strcmp(fn, "get_active_set") == 0) {
        g_lua.pushinteger(L, ui_overlay::GetActiveSet() + 1);
        return 1;
    }
    if (std::strcmp(fn, "cycle_set") == 0) {
        ui_overlay::CycleSet(static_cast<int>(g_lua.checkinteger(L, 1)));
        g_lua.pushinteger(L, ui_overlay::GetActiveSet() + 1);
        return 1;
    }
    if (std::strcmp(fn, "get_selected_slot") == 0) {
        int s1 = 1, pal = 0, k1 = 1;
        ui_overlay::GetSelectedSlot(s1, pal, k1);
        g_lua.pushinteger(L, s1);
        g_lua.pushstring(L, pal == 1 ? "alt" : "ctrl");
        g_lua.pushinteger(L, k1);
        return 3;
    }
    if (std::strcmp(fn, "fire_macro_slot") == 0) {
        const char* ps = g_lua.checklstring(L, 1, nullptr);
        const int pal = (ps && (ps[0] == 'a' || ps[0] == 'A')) ? 1 : 0;
        const int slot_1 = static_cast<int>(g_lua.checkinteger(L, 2));
        g_lua.pushboolean(L, ui_overlay::FireMacroSlot(pal, slot_1 - 1) ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_action_catalog") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::SetActionCatalog(ReadActionArray(L, 1));
        return 0;
    }
    if (std::strcmp(fn, "set_learned_actions") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::LearnedActions la;
        g_lua.getfield(L, 1, "spells");
        la.spells = ReadActionArray(L, g_lua.gettop(L));
        Pop(L, 1);
        g_lua.getfield(L, 1, "trusts");
        la.trusts = ReadActionArray(L, g_lua.gettop(L));
        Pop(L, 1);
        g_lua.getfield(L, 1, "job_abilities");
        la.job_abilities = ReadActionArray(L, g_lua.gettop(L));
        Pop(L, 1);
        g_lua.getfield(L, 1, "weapon_skills");
        la.weapon_skills = ReadActionArray(L, g_lua.gettop(L));
        Pop(L, 1);
        ui_overlay::SetLearnedActions(la);
        return 0;
    }
    if (std::strcmp(fn, "set_usable_items") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::SetUsableItems(ReadActionArray(L, 1));
        return 0;
    }
    if (std::strcmp(fn, "set_entities") == 0) {
        if (!IsTable(L, 1)) return 0;
        const uint32_t tid = static_cast<uint32_t>(g_lua.optnumber(L, 2, 0));
        const float px = static_cast<float>(g_lua.optnumber(L, 3, 0.0));
        const float py = static_cast<float>(g_lua.optnumber(L, 4, 0.0));
        const float pz = static_cast<float>(g_lua.optnumber(L, 5, 0.0));

        std::vector<ui_overlay::EntityInfo> ents;
        const int n = static_cast<int>(g_lua.objlen(L, 1));
        ents.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            g_lua.rawgeti(L, 1, i);
            if (IsTable(L, -1)) {
                const int idx = g_lua.gettop(L);
                ui_overlay::EntityInfo e;
                e.id = GetU32(L, idx, "id");
                e.index = GetU32(L, idx, "index");
                e.name = GetStr(L, idx, "name");
                e.hpp = GetInt(L, idx, "hpp");
                e.distance = GetFlt(L, idx, "distance");
                e.x = GetFlt(L, idx, "x");
                e.y = GetFlt(L, idx, "y");
                e.z = GetFlt(L, idx, "z");
                e.model_size = GetFlt(L, idx, "model_size");
                e.kind = static_cast<ui_overlay::EntityKind>(GetInt(L, idx, "kind"));
                e.claim_id = GetU32(L, idx, "claim_id");
                e.status = GetInt(L, idx, "status");
                g_lua.getfield(L, idx, "in_party");
                e.in_party = (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                ents.push_back(std::move(e));
            }
            Pop(L, 1);
        }
        ui_overlay::SetEntities(ents, tid, px, py, pz);
        return 0;
    }
    if (std::strcmp(fn, "set_party") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::vector<ui_overlay::PartyMember> members;
        const int n = static_cast<int>(g_lua.objlen(L, 1));
        members.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            g_lua.rawgeti(L, 1, i);
            if (IsTable(L, -1)) {
                const int idx = g_lua.gettop(L);
                ui_overlay::PartyMember m;
                m.id = GetU32(L, idx, "id");
                m.name = GetStr(L, idx, "name");
                m.hp = GetInt(L, idx, "hp");
                m.hpp = GetInt(L, idx, "hpp");
                m.mp = GetInt(L, idx, "mp");
                m.mpp = GetInt(L, idx, "mpp");
                m.tp = GetInt(L, idx, "tp");
                g_lua.getfield(L, idx, "in_zone");
                m.in_zone = (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                g_lua.getfield(L, idx, "is_self");
                m.is_self = (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                g_lua.getfield(L, idx, "is_leader");
                m.is_leader = (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                g_lua.getfield(L, idx, "is_trust");
                m.is_trust = (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                members.push_back(std::move(m));
            }
            Pop(L, 1);
        }
        ui_overlay::SetParty(members);
        return 0;
    }
    if (std::strcmp(fn, "set_party_list_visible") == 0) {
        ui_overlay::SetPartyListVisible(g_lua.toboolean(L, 1) != 0);
        return 0;
    }
    if (std::strcmp(fn, "toggle_party_list") == 0) {
        ui_overlay::TogglePartyList();
        g_lua.pushboolean(L, ui_overlay::IsPartyListVisible() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_buffs") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::vector<ui_overlay::BuffEntry> list;
        const int n = static_cast<int>(g_lua.objlen(L, 1));
        list.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            g_lua.rawgeti(L, 1, i);
            if (IsTable(L, -1)) {
                const int idx = g_lua.gettop(L);
                ui_overlay::BuffEntry b;
                b.id = GetU32(L, idx, "id");
                b.name = GetStr(L, idx, "name");
                b.remaining = GetFlt(L, idx, "remaining");
                b.duration = GetFlt(L, idx, "duration");
                g_lua.getfield(L, idx, "is_debuff");
                b.is_debuff = (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                b.element = -1;
                g_lua.getfield(L, idx, "element");
                if (g_lua.isnumber(L, -1)) {
                    b.element = static_cast<int>(g_lua.tointeger(L, -1));
                }
                Pop(L, 1);
                list.push_back(std::move(b));
            }
            Pop(L, 1);
        }
        ui_overlay::SetBuffs(list);
        return 0;
    }
    if (std::strcmp(fn, "set_recasts") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::vector<ui_overlay::RecastEntry> list;
        const int n = static_cast<int>(g_lua.objlen(L, 1));
        list.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            g_lua.rawgeti(L, 1, i);
            if (IsTable(L, -1)) {
                const int idx = g_lua.gettop(L);
                ui_overlay::RecastEntry r;
                r.kind = GetStr(L, idx, "kind");
                r.id = GetU32(L, idx, "id");
                r.name = GetStr(L, idx, "name");
                r.remaining = GetFlt(L, idx, "remaining");
                r.total = GetFlt(L, idx, "total");
                list.push_back(std::move(r));
            }
            Pop(L, 1);
        }
        ui_overlay::SetRecasts(list);
        return 0;
    }
    if (std::strcmp(fn, "set_cast_state") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::CastState cs;
        cs.state = GetInt(L, 1, "state");
        cs.name = GetStr(L, 1, "name");
        cs.target = GetStr(L, 1, "target");
        cs.duration = GetFlt(L, 1, "duration");
        ui_overlay::SetCastState(cs);
        return 0;
    }
    if (std::strcmp(fn, "push_battle_event") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::BattleEvent ev;
        ev.actor_id = GetU32(L, 1, "actor_id");
        ev.actor = GetStr(L, 1, "actor");
        g_lua.getfield(L, 1, "is_enemy");
        ev.is_enemy = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);
        ev.action = GetStr(L, 1, "action");
        ev.target = GetStr(L, 1, "target");
        ev.effect = GetStr(L, 1, "effect");
        ev.phase = GetInt(L, 1, "phase");
        ui_overlay::PushBattleEvent(ev);
        return 0;
    }
    if (std::strcmp(fn, "set_log_hold") == 0) {
        const float sec = static_cast<float>(g_lua.optnumber(L, 1, 2.0));
        ui_overlay::SetBattleLogHoldSeconds(sec);
        return 0;
    }
    if (std::strcmp(fn, "set_equipment") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::array<ui_overlay::EquipItem, 16> equipped{};
        std::vector<ui_overlay::EquipItem> bag_gear;

        auto read_item = [&](int idx) -> ui_overlay::EquipItem {
            ui_overlay::EquipItem it;
            it.id = GetU32(L, idx, "id");
            it.slot_id = GetInt(L, idx, "slot_id");
            it.bag_id = GetInt(L, idx, "bag_id");
            it.bag_index = GetInt(L, idx, "bag_index");
            it.name = GetStr(L, idx, "name");
            it.bag_short = GetStr(L, idx, "bag_short");
            it.augments = GetStr(L, idx, "augments");
            it.slot_mask = GetU32(L, idx, "slot_mask");
            g_lua.getfield(L, idx, "usable");
            it.usable = (g_lua.toboolean(L, -1) != 0);
            Pop(L, 1);
            it.charges = GetInt(L, idx, "charges");
            it.desc = GetStr(L, idx, "desc");
            it.jobs_str = GetStr(L, idx, "jobs_str");
            it.level = GetInt(L, idx, "level");
            it.item_level = GetInt(L, idx, "item_level");
            it.damage = GetInt(L, idx, "damage");
            it.delay = GetInt(L, idx, "delay");
            it.max_charges = GetInt(L, idx, "max_charges");
            it.cast_delay = GetInt(L, idx, "cast_delay");
            it.recast_delay = GetInt(L, idx, "recast_delay");
            g_lua.getfield(L, idx, "rare");
            it.rare = (g_lua.toboolean(L, -1) != 0);
            Pop(L, 1);
            g_lua.getfield(L, idx, "ex");
            it.ex = (g_lua.toboolean(L, -1) != 0);
            Pop(L, 1);
            return it;
        };

        g_lua.getfield(L, 1, "equipped");
        if (IsTable(L, -1)) {
            const int eq_idx = g_lua.gettop(L);
            const int n = static_cast<int>(g_lua.objlen(L, eq_idx));
            for (int i = 1; i <= n; ++i) {
                g_lua.rawgeti(L, eq_idx, i);
                if (IsTable(L, -1)) {
                    auto it = read_item(g_lua.gettop(L));
                    if (it.slot_id >= 0 && it.slot_id < 16) {
                        equipped[it.slot_id] = std::move(it);
                    }
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);

        g_lua.getfield(L, 1, "bags");
        if (IsTable(L, -1)) {
            const int bg_idx = g_lua.gettop(L);
            const int n = static_cast<int>(g_lua.objlen(L, bg_idx));
            bag_gear.reserve(static_cast<size_t>(n));
            for (int i = 1; i <= n; ++i) {
                g_lua.rawgeti(L, bg_idx, i);
                if (IsTable(L, -1)) {
                    bag_gear.push_back(read_item(g_lua.gettop(L)));
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);

        ui_overlay::SetEquipment(equipped, bag_gear);
        return 0;
    }
    if (std::strcmp(fn, "set_mounts") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::vector<ui_overlay::MountEntry> mounts;
        const int n = static_cast<int>(g_lua.objlen(L, 1));
        mounts.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            g_lua.rawgeti(L, 1, i);
            if (IsTable(L, -1)) {
                const int idx = g_lua.gettop(L);
                ui_overlay::MountEntry me;
                me.id = GetU32(L, idx, "id");
                me.name = GetStr(L, idx, "name");
                me.desc = GetStr(L, idx, "desc");
                if (!me.name.empty()) mounts.push_back(std::move(me));
            }
            Pop(L, 1);
        }
        ui_overlay::SetMounts(mounts);
        return 0;
    }
    if (std::strcmp(fn, "set_gs_sets") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::GsSetCatalog cat;
        cat.source_label = GetStr(L, 1, "source_label");
        g_lua.getfield(L, 1, "is_live_gs");
        cat.is_live_gs = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);

        g_lua.getfield(L, 1, "entries");
        if (IsTable(L, -1)) {
            const int e_idx = g_lua.gettop(L);
            const int n = static_cast<int>(g_lua.objlen(L, e_idx));
            cat.entries.reserve(static_cast<size_t>(n));
            for (int i = 1; i <= n; ++i) {
                g_lua.rawgeti(L, e_idx, i);
                if (IsTable(L, -1)) {
                    const int idx = g_lua.gettop(L);
                    ui_overlay::GsSetEntry se;
                    se.id = GetStr(L, idx, "id");
                    se.category = GetStr(L, idx, "category");
                    se.label = GetStr(L, idx, "label");
                    se.saved_count = GetInt(L, idx, "saved_count");
                    se.summary = GetStr(L, idx, "summary");
                    if (!se.id.empty()) cat.entries.push_back(std::move(se));
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);
        ui_overlay::SetGsSetCatalog(cat);
        return 0;
    }
    if (std::strcmp(fn, "set_party_font") == 0) {
        const int idx_1based = static_cast<int>(g_lua.optinteger(L, 1, 1));
        ui_overlay::SetPartyFontIndex(idx_1based - 1);
        return 0;
    }
    if (std::strcmp(fn, "set_gs_commands") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::GsCommandCatalog cat;
        cat.source_label = GetStr(L, 1, "source_label");
        cat.active_mode = GetStr(L, 1, "active_mode");
        g_lua.getfield(L, 1, "has_stance");
        cat.has_stance = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);
        g_lua.getfield(L, 1, "has_tier");
        cat.has_tier = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);

        g_lua.getfield(L, 1, "commands");
        if (IsTable(L, -1)) {
            const int c_idx = g_lua.gettop(L);
            const int n = static_cast<int>(g_lua.objlen(L, c_idx));
            cat.commands.reserve(static_cast<size_t>(n));
            for (int i = 1; i <= n; ++i) {
                g_lua.rawgeti(L, c_idx, i);
                if (IsTable(L, -1)) {
                    const int idx = g_lua.gettop(L);
                    ui_overlay::GsCommandEntry ce;
                    ce.group = GetStr(L, idx, "group");
                    ce.label = GetStr(L, idx, "label");
                    ce.command = GetStr(L, idx, "command");
                    ce.desc = GetStr(L, idx, "desc");
                    if (!ce.command.empty()) cat.commands.push_back(std::move(ce));
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);
        ui_overlay::SetGsCommands(cat);
        return 0;
    }
    if (std::strcmp(fn, "set_gs_active_mode") == 0) {
        const char* m = g_lua.optlstring(L, 1, "", nullptr);
        ui_overlay::SetGsActiveMode(m ? m : "");
        return 0;
    }
    if (std::strcmp(fn, "set_marked_target") == 0) {
        ui_overlay::SetMarkedTargetId(static_cast<uint32_t>(g_lua.optinteger(L, 1, 0)));
        return 0;
    }
    if (std::strcmp(fn, "set_quickbar_state") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_quick_bar::QuickBarState st;
        st.version = static_cast<uint32_t>(GetU32(L, 1, "version"));
        st.active_set = std::max(0, std::min(ui_quick_bar::kNumSets - 1, GetInt(L, 1, "active_set") - 1));
        g_lua.getfield(L, 1, "hold_mode");
        st.hold_mode = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);
        g_lua.getfield(L, 1, "auto_close_on_fire");
        st.auto_close_on_fire = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);
        st.marked_id = GetU32(L, 1, "marked_id");
        st.marked_name = GetStr(L, 1, "marked_name");

        g_lua.getfield(L, 1, "set_names");
        if (IsTable(L, -1)) {
            const int sn_idx = g_lua.gettop(L);
            for (int i = 0; i < ui_quick_bar::kNumSets; ++i) {
                g_lua.rawgeti(L, sn_idx, i + 1);
                if (g_lua.isstring(L, -1)) {
                    size_t len = 0;
                    const char* s = g_lua.tolstring(L, -1, &len);
                    if (s) st.set_names[i].assign(s, len);
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);

        auto read_action = [&](int tbl, ui_quick_bar::QuickActionConfig& a) {
            a.label           = GetStr(L, tbl, "label");
            a.command         = GetStr(L, tbl, "command");
            a.kind            = GetStr(L, tbl, "kind");
            a.action_name     = GetStr(L, tbl, "action_name");
            a.resolver        = GetStr(L, tbl, "resolver");
            a.resolver_target = GetStr(L, tbl, "resolver_target");
            a.threshold       = GetInt(L, tbl, "threshold");
            g_lua.getfield(L, tbl, "element");
            if (g_lua.isnumber(L, -1)) a.element = static_cast<int>(g_lua.tointeger(L, -1));
            else a.element = -1;
            Pop(L, 1);
        };

        g_lua.getfield(L, 1, "sets");
        if (IsTable(L, -1)) {
            const int sets_idx = g_lua.gettop(L);
            for (int s = 0; s < ui_quick_bar::kNumSets; ++s) {
                g_lua.rawgeti(L, sets_idx, s + 1);
                if (IsTable(L, -1)) {
                    const int set_idx = g_lua.gettop(L);
                    for (int k = 0; k < ui_quick_bar::kNumSlots; ++k) {
                        g_lua.rawgeti(L, set_idx, k + 1);
                        if (IsTable(L, -1)) {
                            const int sl_idx = g_lua.gettop(L);
                            auto& sl = st.sets[s][k];
                            sl.mode = GetStr(L, sl_idx, "mode");
                            if (sl.mode.empty()) sl.mode = "static";
                            sl.active_step = GetInt(L, sl_idx, "active_step");
                            sl.active_rule = GetInt(L, sl_idx, "active_rule");

                            g_lua.getfield(L, sl_idx, "static");
                            if (IsTable(L, -1)) read_action(g_lua.gettop(L), sl.static_cfg);
                            Pop(L, 1);

                            g_lua.getfield(L, sl_idx, "reset");
                            if (IsTable(L, -1)) {
                                const int ri = g_lua.gettop(L);
                                sl.reset_cfg.timeout_sec     = GetInt(L, ri, "timeout_sec");
                                sl.reset_cfg.on_recast_ready = GetStr(L, ri, "on_recast_ready");
                                sl.reset_cfg.on_buff_lost    = GetStr(L, ri, "on_buff_lost");
                                g_lua.getfield(L, ri, "on_target_change");
                                sl.reset_cfg.on_target_change = (g_lua.toboolean(L, -1) != 0);
                                Pop(L, 1);
                                g_lua.getfield(L, ri, "on_complete");
                                sl.reset_cfg.on_complete = (g_lua.type(L, -1) == 0) ? true : (g_lua.toboolean(L, -1) != 0);
                                Pop(L, 1);
                            }
                            Pop(L, 1);

                            g_lua.getfield(L, sl_idx, "steps");
                            if (IsTable(L, -1)) {
                                const int stp_tbl = g_lua.gettop(L);
                                const int ns = static_cast<int>(g_lua.objlen(L, stp_tbl));
                                sl.steps.reserve(static_cast<size_t>(ns));
                                for (int i = 1; i <= ns; ++i) {
                                    g_lua.rawgeti(L, stp_tbl, i);
                                    if (IsTable(L, -1)) {
                                        const int si = g_lua.gettop(L);
                                        ui_quick_bar::QuickStepConfig sc;
                                        read_action(si, sc);
                                        sc.advance_on    = GetStr(L, si, "advance_on");
                                        sc.advance_param = GetStr(L, si, "advance_param");
                                        sl.steps.push_back(std::move(sc));
                                    }
                                    Pop(L, 1);
                                }
                            }
                            Pop(L, 1);

                            g_lua.getfield(L, sl_idx, "rules");
                            if (IsTable(L, -1)) {
                                const int ru_tbl = g_lua.gettop(L);
                                const int nr = static_cast<int>(g_lua.objlen(L, ru_tbl));
                                sl.rules.reserve(static_cast<size_t>(nr));
                                for (int i = 1; i <= nr; ++i) {
                                    g_lua.rawgeti(L, ru_tbl, i);
                                    if (IsTable(L, -1)) {
                                        const int ri = g_lua.gettop(L);
                                        ui_quick_bar::QuickRuleConfig rc;
                                        read_action(ri, rc);
                                        rc.condition  = GetStr(L, ri, "condition");
                                        rc.cond_param = GetStr(L, ri, "cond_param");
                                        g_lua.getfield(L, ri, "require_ready");
                                        rc.require_ready = (g_lua.type(L, -1) == 0) ? true : (g_lua.toboolean(L, -1) != 0);
                                        Pop(L, 1);
                                        sl.rules.push_back(std::move(rc));
                                    }
                                    Pop(L, 1);
                                }
                            }
                            Pop(L, 1);

                            g_lua.getfield(L, sl_idx, "resolved");
                            if (IsTable(L, -1)) {
                                const int rsi = g_lua.gettop(L);
                                sl.resolved.label       = GetStr(L, rsi, "label");
                                sl.resolved.sublabel    = GetStr(L, rsi, "sublabel");
                                sl.resolved.command     = GetStr(L, rsi, "command");
                                sl.resolved.recast      = GetFlt(L, rsi, "recast");
                                sl.resolved.badge       = GetStr(L, rsi, "badge");
                                sl.resolved.active_step = GetInt(L, rsi, "active_step");
                                sl.resolved.active_rule = GetInt(L, rsi, "active_rule");
                                g_lua.getfield(L, rsi, "ready");
                                sl.resolved.ready = (g_lua.toboolean(L, -1) != 0);
                                Pop(L, 1);
                                g_lua.getfield(L, rsi, "reactive");
                                sl.resolved.reactive = (g_lua.toboolean(L, -1) != 0);
                                Pop(L, 1);
                                g_lua.getfield(L, rsi, "element");
                                if (g_lua.isnumber(L, -1)) sl.resolved.element = static_cast<int>(g_lua.tointeger(L, -1));
                                else sl.resolved.element = -1;
                                Pop(L, 1);
                            }
                            Pop(L, 1);
                        }
                        Pop(L, 1);
                    }
                }
                Pop(L, 1);
            }
        }
        Pop(L, 1);
        ui_quick_bar::SetState(st);
        ui_overlay::SetMarkedTargetId(st.marked_id);
        return 0;
    }
    if (std::strcmp(fn, "set_gs_weapons_locked") == 0) {
        ui_overlay::SetGsWeaponsLocked(g_lua.toboolean(L, 1) != 0);
        return 0;
    }
    if (std::strcmp(fn, "set_map_state") == 0) {
        if (!IsTable(L, 1)) return 0;
        ui_overlay::MapState ms;
        ms.zone_id = GetInt(L, 1, "zone_id");
        ms.map_id = GetInt(L, 1, "map_id");
        ms.zone_name = GetStr(L, 1, "zone_name");
        ms.pos_text = GetStr(L, 1, "pos_text");
        ms.player_u = GetFlt(L, 1, "player_u");
        ms.player_v = GetFlt(L, 1, "player_v");
        ms.heading = GetFlt(L, 1, "heading");
        ms.uv_per_yalm_x = GetFlt(L, 1, "uv_per_yalm_x");
        ms.uv_per_yalm_y = GetFlt(L, 1, "uv_per_yalm_y");
        g_lua.getfield(L, 1, "has_map_coords");
        ms.has_map_coords = (g_lua.toboolean(L, -1) != 0);
        Pop(L, 1);
        ms.raw_mx = GetFlt(L, 1, "raw_mx");
        ms.raw_my = GetFlt(L, 1, "raw_my");
        ui_overlay::SetMapState(ms);
        return 0;
    }
    if (std::strcmp(fn, "toggle_minimap") == 0) {
        const bool vis = ui_overlay::ToggleMinimap();
        g_lua.pushboolean(L, vis ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_main_menu") == 0) {
        if (!IsTable(L, 1)) return 0;
        std::vector<ui_overlay::MainMenuItem> items;
        const int n = static_cast<int>(g_lua.objlen(L, 1));
        items.reserve(static_cast<size_t>(n));
        for (int i = 1; i <= n; ++i) {
            g_lua.rawgeti(L, 1, i);
            if (IsTable(L, -1)) {
                const int idx = g_lua.gettop(L);
                ui_overlay::MainMenuItem mi;
                mi.id = GetStr(L, idx, "id");
                mi.label = GetStr(L, idx, "label");
                mi.command = GetStr(L, idx, "command");
                g_lua.getfield(L, idx, "visible");
                mi.visible = (g_lua.type(L, -1) == 0) ? true : (g_lua.toboolean(L, -1) != 0);
                Pop(L, 1);
                items.push_back(std::move(mi));
            }
            Pop(L, 1);
        }
        ui_overlay::SetMainMenuItems(items);
        return 0;
    }
    if (std::strcmp(fn, "toggle_main_menu") == 0) {
        ui_overlay::ToggleMainMenu();
        g_lua.pushboolean(L, ui_overlay::IsMainMenuOpen() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "open_main_panel") == 0) {
        const char* p = g_lua.optlstring(L, 1, "", nullptr);
        ui_overlay::OpenMainMenuPanel(p);
        return 0;
    }
    if (std::strcmp(fn, "close_main_menu") == 0) {
        ui_overlay::CloseMainMenu();
        return 0;
    }
    if (std::strcmp(fn, "is_main_menu_open") == 0) {
        g_lua.pushboolean(L, ui_overlay::IsMainMenuOpen() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "cycle_target") == 0) {
        ui_overlay::CycleTarget(static_cast<int>(g_lua.optinteger(L, 1, 1)));
        return 0;
    }
    if (std::strcmp(fn, "clear_target") == 0) {
        ui_overlay::ClearTarget();
        return 0;
    }
    if (std::strcmp(fn, "has_target") == 0) {
        g_lua.pushboolean(L, ui_overlay::HasTarget() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "toggle_target_list") == 0) {
        ui_overlay::ToggleTargetList();
        g_lua.pushboolean(L, ui_overlay::IsTargetListVisible() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "set_target_filter") == 0) {
        const char* s = g_lua.optlstring(L, 1, "all", nullptr);
        ui_overlay::TargetFilter f = ui_overlay::TargetFilter::All;
        if (s) {
            if (s[0] == 'e' || s[0] == 'E') f = ui_overlay::TargetFilter::Enemies;
            else if (s[0] == 'n' || s[0] == 'N') f = ui_overlay::TargetFilter::Npcs;
            else if (s[0] == 'p' || s[0] == 'P') f = ui_overlay::TargetFilter::Party;
        }
        ui_overlay::SetTargetFilter(f);
        return 0;
    }
    if (std::strcmp(fn, "open_target_menu") == 0) {
        ui_overlay::OpenTargetMenu();
        return 0;
    }
    if (std::strcmp(fn, "close_target_menu") == 0) {
        ui_overlay::CloseTargetMenu();
        return 0;
    }
    if (std::strcmp(fn, "is_target_menu_open") == 0) {
        g_lua.pushboolean(L, ui_overlay::IsTargetMenuOpen() ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "is_text_input_active") == 0) {
        g_lua.pushboolean(L, g_text_input_active.load(std::memory_order_acquire) ? 1 : 0);
        return 1;
    }
    if (std::strcmp(fn, "poll_commands") == 0) {
        const auto cmds = ui_overlay::PollCommands();
        g_lua.createtable(L, static_cast<int>(cmds.size()), 0);
        for (size_t i = 0; i < cmds.size(); ++i) {
            g_lua.pushlstring(L, cmds[i].data(), cmds[i].size());
            g_lua.rawseti(L, -2, static_cast<int>(i + 1));
        }
        return 1;
    }
    return 0;
}

int PayloadIsQuetzMode() { return ui_overlay::IsQuetzMode() ? 1 : 0; }
void PayloadSetQuetzMode(int enabled) { ui_overlay::SetQuetzMode(enabled != 0); }
int PayloadIsInEvent() { return ui_overlay::IsInEvent() ? 1 : 0; }

const QuetzPayloadAPI g_payload_api = {
    kQuetzAbiVersion,
    PayloadInit,
    PayloadShutdown,
    PayloadOnEndScene,
    PayloadOnResetBegin,
    PayloadOnResetEnd,
    PayloadOnWndProc,
    PayloadDispatchLua,
    PayloadIsQuetzMode,
    PayloadSetQuetzMode,
    PayloadIsInEvent,
};

} // namespace

extern "C" __declspec(dllexport) const QuetzPayloadAPI* Quetz_GetPayloadAPI(int abi_version) {
    if (abi_version != kQuetzAbiVersion) return nullptr;
    return &g_payload_api;
}
