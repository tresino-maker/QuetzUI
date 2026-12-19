#include "ffxi_hooks.h"
#include "d3d8_min.h"
#include "logger.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace ffxi {

namespace {

Diagnostics g_diag;

struct PatternByte {
    uint8_t value;
    bool wildcard;
};

std::vector<PatternByte> ParsePattern(const char* pattern) {
    std::vector<PatternByte> out;
    if (!pattern) return out;
    const char* p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (*p == '?') {
            out.push_back({ 0, true });
            ++p;
            if (*p == '?') ++p;
        } else {
            char hex[3] = { p[0], p[1], 0 };
            char* end = nullptr;
            unsigned long v = std::strtoul(hex, &end, 16);
            out.push_back({ static_cast<uint8_t>(v & 0xFF), false });
            p += (end && end > hex) ? (end - hex) : 1;
        }
    }
    return out;
}

bool GetModuleBounds(const char* module_name, uintptr_t& base, size_t& size) {
    base = 0;
    size = 0;
    HMODULE mod = GetModuleHandleA(module_name);
    if (!mod) return false;
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(mod);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const uint8_t*>(mod) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    base = reinterpret_cast<uintptr_t>(mod);
    size = static_cast<size_t>(nt->OptionalHeader.SizeOfImage);
    return true;
}

bool IsReadableProtect(DWORD protect) {
    if (protect & PAGE_GUARD) return false;
    if (protect & PAGE_NOACCESS) return false;
    const DWORD base_prot = protect & 0xFF;
    return base_prot == PAGE_READONLY ||
           base_prot == PAGE_READWRITE ||
           base_prot == PAGE_WRITECOPY ||
           base_prot == PAGE_EXECUTE_READ ||
           base_prot == PAGE_EXECUTE_READWRITE ||
           base_prot == PAGE_EXECUTE_WRITECOPY;
}

bool IsExecutableProtect(DWORD protect) {
    if (protect & PAGE_GUARD) return false;
    if (protect & PAGE_NOACCESS) return false;
    const DWORD base_prot = protect & 0xFF;
    return base_prot == PAGE_EXECUTE ||
           base_prot == PAGE_EXECUTE_READ ||
           base_prot == PAGE_EXECUTE_READWRITE ||
           base_prot == PAGE_EXECUTE_WRITECOPY;
}

bool IsWritableProtect(DWORD protect) {
    if (protect & PAGE_GUARD) return false;
    if (protect & PAGE_NOACCESS) return false;
    const DWORD base_prot = protect & 0xFF;
    return base_prot == PAGE_READWRITE ||
           base_prot == PAGE_WRITECOPY ||
           base_prot == PAGE_EXECUTE_READWRITE ||
           base_prot == PAGE_EXECUTE_WRITECOPY;
}

bool IsReadOnlyNonWritableProtect(DWORD protect) {
    if (protect & PAGE_GUARD) return false;
    if (protect & PAGE_NOACCESS) return false;
    const DWORD base_prot = protect & 0xFF;
    return base_prot == PAGE_READONLY || base_prot == PAGE_EXECUTE_READ;
}

bool IsReadOnlyPage(uintptr_t addr, size_t len) {
    if (!addr || len == 0) return false;
    uintptr_t cur = addr;
    const uintptr_t end = addr + len;
    if (end < cur) return false;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || !IsReadOnlyNonWritableProtect(mbi.Protect)) return false;
        const uintptr_t region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (region_end <= cur) return false;
        cur = region_end;
    }
    return true;
}

// {7385E5DF-8FE8-41D5-86B6-D7B48547B6CF}
const GUID kIID_IDirect3DDevice8 = {
    0x7385E5DF, 0x8FE8, 0x41D5,
    { 0x86, 0xB6, 0xD7, 0xB4, 0x85, 0x47, 0xB6, 0xCF }
};

bool ValidateD3D8DeviceCandidate(uintptr_t candidate,
                                 uintptr_t mod1_base, size_t mod1_size,
                                 uintptr_t mod2_base, size_t mod2_size,
                                 DWORD my_pid) {
    if (!candidate || (candidate & 3) != 0) return false;
    if (!IsReadable(candidate, sizeof(uintptr_t))) return false;

    const uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(candidate);
    if (!vtable || (vtable & 3) != 0) return false;

    const bool vt_in_mod1 = mod1_base && vtable >= mod1_base && vtable < mod1_base + mod1_size;
    const bool vt_in_mod2 = mod2_base && vtable >= mod2_base && vtable < mod2_base + mod2_size;
    if (!vt_in_mod1 && !vt_in_mod2) return false;

    // Require vtable to live in a read-only, non-writable section of Hook.dll or d3d8.dll.
    if (!IsReadOnlyPage(vtable, 97 * sizeof(uintptr_t))) return false;
    const auto* entries = reinterpret_cast<const uintptr_t*>(vtable);

    for (int i = 0; i < 97; ++i) {
        const uintptr_t fn = entries[i];
        const bool in_m1 = mod1_base && fn >= mod1_base && fn < mod1_base + mod1_size;
        const bool in_m2 = mod2_base && fn >= mod2_base && fn < mod2_base + mod2_size;
        if (!in_m1 && !in_m2) return false;
        if (!IsExecutable(fn)) return false;
    }

    // First verify via IUnknown::QueryInterface(IID_IDirect3DDevice8), whose signature
    // is universal across all COM objects (unlike slot 9 which differs on IDirect3D8 vs IDirect3DDevice8).
    auto* unk = reinterpret_cast<IUnknown*>(candidate);
    IDirect3DDevice8* qi_dev = nullptr;
    __try {
        void* out_ptr = nullptr;
        HRESULT hr = unk->QueryInterface(kIID_IDirect3DDevice8, &out_ptr);
        if (FAILED(hr) || !out_ptr) return false;
        qi_dev = reinterpret_cast<IDirect3DDevice8*>(out_ptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }

    D3DDEVICE_CREATION_PARAMETERS cp{};
    HRESULT cp_hr = E_FAIL;
    __try {
        cp_hr = qi_dev->GetCreationParameters(&cp);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        cp_hr = E_FAIL;
    }
    __try {
        qi_dev->Release();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    if (FAILED(cp_hr)) return false;
    if (!cp.hFocusWindow || !IsWindow(cp.hFocusWindow)) return false;
    DWORD wnd_pid = 0;
    GetWindowThreadProcessId(cp.hFocusWindow, &wnd_pid);
    return wnd_pid == my_pid;
}

std::vector<uintptr_t> FindAllPatterns(uintptr_t base, size_t size, const char* pattern, size_t max_hits = 64) {
    std::vector<uintptr_t> hits;
    const auto bytes = ParsePattern(pattern);
    if (bytes.empty() || !base || size < bytes.size()) return hits;

    const uintptr_t end = base + size;
    uintptr_t cur = base;
    while (cur < end && hits.size() < max_hits) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) break;
        const uintptr_t region_start = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t region_end = region_start + mbi.RegionSize;
        if (region_end <= cur) break;

        if (mbi.State == MEM_COMMIT && IsReadableProtect(mbi.Protect)) {
            const uintptr_t scan_start = (region_start > base) ? region_start : base;
            const uintptr_t scan_end = (region_end < end) ? region_end : end;
            if (scan_end > scan_start + bytes.size()) {
                const auto* mem = reinterpret_cast<const uint8_t*>(scan_start);
                const size_t limit = static_cast<size_t>(scan_end - scan_start - bytes.size());
                for (size_t i = 0; i <= limit; ++i) {
                    bool match = true;
                    for (size_t j = 0; j < bytes.size(); ++j) {
                        if (!bytes[j].wildcard && mem[i + j] != bytes[j].value) {
                            match = false;
                            break;
                        }
                    }
                    if (match) {
                        hits.push_back(scan_start + i);
                        if (hits.size() >= max_hits) break;
                    }
                }
            }
        }
        cur = region_end;
    }
    return hits;
}

} // namespace

bool IsReadable(uintptr_t addr, size_t len) {
    if (!addr || len == 0) return false;
    uintptr_t cur = addr;
    const uintptr_t end = addr + len;
    if (end < cur) return false;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || !IsReadableProtect(mbi.Protect)) return false;
        const uintptr_t region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (region_end <= cur) return false;
        cur = region_end;
    }
    return true;
}

bool IsExecutable(uintptr_t addr) {
    if (!addr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<const void*>(addr), &mbi, sizeof(mbi))) return false;
    return mbi.State == MEM_COMMIT && IsExecutableProtect(mbi.Protect);
}

uintptr_t FindPatternInModule(const char* module_name, const char* pattern, int offset) {
    uintptr_t base = 0;
    size_t size = 0;
    if (!GetModuleBounds(module_name, base, size)) return 0;
    auto hits = FindAllPatterns(base, size, pattern, 1);
    if (hits.empty()) return 0;
    return static_cast<uintptr_t>(static_cast<intptr_t>(hits[0]) + offset);
}

bool Init() {
    g_diag = Diagnostics{};

    GetModuleBounds("FFXiMain.dll", g_diag.ffxi_main_base, g_diag.ffxi_main_size);
    qlog::Write("FFXiMain.dll base=0x%08X size=0x%08X",
                static_cast<unsigned>(g_diag.ffxi_main_base),
                static_cast<unsigned>(g_diag.ffxi_main_size));

    HMODULE d3d8_mod = GetModuleHandleA("d3d8.dll");
    if (d3d8_mod) {
        char path[MAX_PATH] = {};
        GetModuleFileNameA(d3d8_mod, path, MAX_PATH);
        g_diag.d3d8_path = path;
        // Detect XIris (loaded from PlayOnlineViewer\d3d8.dll rather than System32/SysWOW64).
        std::string lower = path;
        for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        g_diag.xiris_loaded = (lower.find("playonlineviewer") != std::string::npos);
        qlog::Write("d3d8.dll loaded from: %s (XIris=%s)", path, g_diag.xiris_loaded ? "YES" : "no");
    } else {
        qlog::Write("WARNING: d3d8.dll not loaded yet");
    }

    const char* gp_candidates[] = {
        "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll",
        "xinputdll.dll", "dinput8.dll", "dinput.dll"
    };
    std::string gp_summary;
    for (const char* name : gp_candidates) {
        if (GetModuleHandleA(name)) {
            g_diag.gamepad_dlls.emplace_back(name);
            if (!gp_summary.empty()) gp_summary += ", ";
            gp_summary += name;
        }
    }
    qlog::Write("Loaded input/gamepad DLLs: %s", gp_summary.empty() ? "(none)" : gp_summary.c_str());

    if (g_diag.ffxi_main_base) {
        // Signature 1: pGameMenu
        g_diag.p_game_menu = FindPatternInModule(
            "FFXiMain.dll",
            "8B 48 0C 85 C9 74 ?? 8B 51 08 85 D2 74 ?? 3B 05",
            16);
        qlog::Write("Scan pGameMenu: 0x%08X", static_cast<unsigned>(g_diag.p_game_menu));

        // Signature 2: pInterfaceHidden
        g_diag.p_interface_hidden = FindPatternInModule(
            "FFXiMain.dll",
            "8B 44 24 04 6A 01 6A 00 50 B9 ?? ?? ?? ?? E8 ?? ?? ?? ?? F6 D8 1B C0 40 C3",
            0);
        qlog::Write("Scan pInterfaceHidden: 0x%08X", static_cast<unsigned>(g_diag.p_interface_hidden));
    }

    return g_diag.ffxi_main_base != 0;
}

Diagnostics GetDiagnostics() {
    return g_diag;
}

std::string GetActiveMenuName() {
    if (!g_diag.p_game_menu || !IsReadable(g_diag.p_game_menu, sizeof(uintptr_t))) return "";
    const uintptr_t menu_ptr = *reinterpret_cast<const uintptr_t*>(g_diag.p_game_menu);
    if (!menu_ptr || !IsReadable(menu_ptr, sizeof(uintptr_t))) return "";
    const uintptr_t menu_val = *reinterpret_cast<const uintptr_t*>(menu_ptr);
    if (!menu_val || !IsReadable(menu_val + 4, sizeof(uintptr_t))) return "";
    const uintptr_t menu_header = *reinterpret_cast<const uintptr_t*>(menu_val + 4);
    if (!menu_header || !IsReadable(menu_header + 0x46, 16)) return "";
    char buf[17] = {};
    std::memcpy(buf, reinterpret_cast<const void*>(menu_header + 0x46), 16);
    buf[16] = '\0';
    // Trim trailing spaces / non-printable chars.
    std::string out;
    for (int i = 0; i < 16 && buf[i] != '\0'; ++i) {
        if (buf[i] >= 0x20 && buf[i] <= 0x7E) {
            out.push_back(buf[i]);
        } else {
            break;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool IsNativeUIHidden() {
    if (!g_diag.p_interface_hidden || !IsReadable(g_diag.p_interface_hidden + 10, sizeof(uintptr_t))) {
        return false;
    }
    const uintptr_t ptr = *reinterpret_cast<const uintptr_t*>(g_diag.p_interface_hidden + 10);
    if (!ptr || !IsReadable(ptr + 0xB4, 1)) return false;
    return (*reinterpret_cast<const uint8_t*>(ptr + 0xB4)) == 1;
}

bool SetNativeUIHidden(bool hidden) {
    if (!g_diag.p_interface_hidden || !IsReadable(g_diag.p_interface_hidden + 10, sizeof(uintptr_t))) {
        return false;
    }
    const uintptr_t ptr = *reinterpret_cast<const uintptr_t*>(g_diag.p_interface_hidden + 10);
    if (!ptr || !IsReadable(ptr + 0xB4, 1)) return false;
    auto* flag = reinterpret_cast<uint8_t*>(ptr + 0xB4);
    *flag = hidden ? 1 : 0;
    return true;
}

void** FindVtableByRTTI(const char* module_name, const char* mangled_rtti_name) {
    if (!module_name || !mangled_rtti_name) return nullptr;
    uintptr_t base = 0;
    size_t size = 0;
    if (!GetModuleBounds(module_name, base, size)) {
        qlog::Write("RTTI: module %s not loaded", module_name);
        return nullptr;
    }

    const size_t name_len = std::strlen(mangled_rtti_name) + 1; // include trailing NUL
    const uintptr_t end = base + size;

    // Step 1: Find exact mangled RTTI name string inside committed readable pages of the module.
    uintptr_t str_addr = 0;
    for (uintptr_t cur = base; cur < end && !str_addr;) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) break;
        const uintptr_t rstart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t rend = rstart + mbi.RegionSize;
        if (rend <= cur) break;
        if (mbi.State == MEM_COMMIT && IsReadableProtect(mbi.Protect)) {
            const uintptr_t s = (rstart > base) ? rstart : base;
            const uintptr_t e = (rend < end) ? rend : end;
            if (e > s + name_len) {
                const auto* mem = reinterpret_cast<const char*>(s);
                const size_t limit = static_cast<size_t>(e - s - name_len);
                for (size_t i = 0; i <= limit; ++i) {
                    if (mem[i] == mangled_rtti_name[0] &&
                        std::memcmp(mem + i, mangled_rtti_name, name_len) == 0) {
                        str_addr = s + i;
                        break;
                    }
                }
            }
        }
        cur = rend;
    }
    if (!str_addr) {
        qlog::Write("RTTI: %s not found in %s", mangled_rtti_name, module_name);
        return nullptr;
    }

    // MSVC x86 TypeDescriptor: +0x00 pVFTable, +0x04 spare, +0x08 name[]
    const uintptr_t td_addr = str_addr - 8;
    qlog::Write("RTTI: %s TypeDescriptor=0x%08X in %s (base=0x%08X)",
                mangled_rtti_name, static_cast<unsigned>(td_addr),
                module_name, static_cast<unsigned>(base));

    // Step 2: Find RTTICompleteObjectLocator entries referencing td_addr with signature==0, offset==0.
    std::vector<uintptr_t> cols;
    for (uintptr_t cur = base; cur < end;) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) break;
        const uintptr_t rstart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t rend = rstart + mbi.RegionSize;
        if (rend <= cur) break;
        if (mbi.State == MEM_COMMIT && IsReadableProtect(mbi.Protect)) {
            const uintptr_t s = ((rstart > base ? rstart : base) + 3) & ~uintptr_t(3);
            const uintptr_t e = (rend < end) ? rend : end;
            for (uintptr_t p = s; p + 16 <= e; p += 4) {
                const uint32_t sig = *reinterpret_cast<const uint32_t*>(p);
                const uint32_t off = *reinterpret_cast<const uint32_t*>(p + 4);
                const uintptr_t ptd = *reinterpret_cast<const uintptr_t*>(p + 12);
                if (sig == 0 && off == 0 && ptd == td_addr) {
                    cols.push_back(p);
                }
            }
        }
        cur = rend;
    }
    if (cols.empty()) {
        qlog::Write("RTTI: no CompleteObjectLocator found for %s", mangled_rtti_name);
        return nullptr;
    }

    // Step 3: Find pointer to COL directly preceding the primary vtable (vtable = col_ref + 4).
    for (uintptr_t col_addr : cols) {
        for (uintptr_t cur = base; cur < end;) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) break;
            const uintptr_t rstart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            const uintptr_t rend = rstart + mbi.RegionSize;
            if (rend <= cur) break;
            if (mbi.State == MEM_COMMIT && IsReadableProtect(mbi.Protect)) {
                const uintptr_t s = ((rstart > base ? rstart : base) + 3) & ~uintptr_t(3);
                const uintptr_t e = (rend < end) ? rend : end;
                for (uintptr_t q = s; q + 4 <= e; q += 4) {
                    if (*reinterpret_cast<const uintptr_t*>(q) != col_addr) continue;
                    const uintptr_t vt_addr = q + 4;
                    if (!IsReadable(vt_addr, 97 * sizeof(uintptr_t))) continue;
                    auto** vt = reinterpret_cast<void**>(vt_addr);
                    if (IsExecutable(reinterpret_cast<uintptr_t>(vt[14])) &&
                        IsExecutable(reinterpret_cast<uintptr_t>(vt[35]))) {
                        qlog::Write("RTTI: resolved vtable=0x%08X (COL=0x%08X) Reset[14]=0x%p EndScene[35]=0x%p",
                                    static_cast<unsigned>(vt_addr),
                                    static_cast<unsigned>(col_addr),
                                    vt[14], vt[35]);
                        return vt;
                    }
                }
            }
            cur = rend;
        }
    }

    qlog::Write("RTTI: no valid vtable referencing COL found for %s", mangled_rtti_name);
    return nullptr;
}

void** FindD3D8DeviceVtable(uintptr_t* out_vtable_addr) {
    if (out_vtable_addr) *out_vtable_addr = 0;

    void** vt = FindVtableByRTTI("Hook.dll", ".?AVDirect3DDevice8Wrapper@@");
    if (!vt) {
        vt = FindVtableByRTTI("d3d8.dll", ".?AVDirect3DDevice8@@");
    }
    if (vt) {
        const uintptr_t vt_addr = reinterpret_cast<uintptr_t>(vt);
        g_diag.p_cdx_device = vt_addr;
        if (out_vtable_addr) *out_vtable_addr = vt_addr;
    }
    return vt;
}

} // namespace ffxi
