#include "ffxi_map.h"
#include "d3d8_min.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace ffxi_map {

namespace {

using MapKey = uint32_t;
inline MapKey MakeKey(int zone_id, int map_id) {
    return (static_cast<uint32_t>(zone_id & 0xFFFF) << 16) | static_cast<uint32_t>(map_id & 0xFFFF);
}

enum MapSource : uint8_t {
    SRC_CLIENT    = 0,
    SRC_XIPIVOT   = 1,
    SRC_ANNOTATED = 2,
    SRC_REMAPSTER = 3,
    SRC_PNG       = 4,
};

const char* SourceLabel(uint8_t s) {
    switch (s) {
        case SRC_PNG:       return "PNG";
        case SRC_REMAPSTER: return "Remapster HD";
        case SRC_ANNOTATED: return "Annotated";
        case SRC_XIPIVOT:   return "XIPivot";
        case SRC_CLIENT:    return "Client DAT";
        default:            return "None";
    }
}

struct MapAsset {
    std::string path;
    uint8_t source = SRC_CLIENT;
    bool is_image = false;
};

struct MapBox {
    float min_x = 0.0f, max_x = 0.0f;
    float min_y = 0.0f, max_y = 0.0f;
    float min_z = 0.0f, max_z = 0.0f;

    bool Contains(float x, float y, float z, float pad = 0.0f) const {
        return x >= (min_x - pad) && x <= (max_x + pad) &&
               y >= (min_y - pad) && y <= (max_y + pad) &&
               z >= (min_z - pad) && z <= (max_z + pad);
    }
};

struct MapCalEntry {
    int zone_id = 0;
    int map_id = 0;
    float x_scale = 0.0f;
    float x_offset = 0.0f;
    float y_scale = 0.0f;
    float y_offset = 0.0f;
    std::vector<MapBox> boxes;

    bool Contains(float x, float y, float z, float pad = 0.0f) const {
        if (boxes.empty()) return true;
        for (const auto& b : boxes) {
            if (b.Contains(x, y, z, pad)) return true;
        }
        return false;
    }
};

std::mutex g_mutex;
IDirect3DDevice8* g_device = nullptr;
std::map<MapKey, MapAsset> g_index;
std::map<int, std::vector<int>> g_zone_floors;
std::map<int, std::vector<MapCalEntry>> g_cal_by_zone;
std::string g_status = "uninitialized";
std::string g_png_dir_local;
std::string g_png_dir_ffxidb;
std::string g_current_source = "None";

std::thread g_scan_thread;
std::atomic<bool> g_stop_scan{ false };
std::atomic<bool> g_index_ready{ false };
uint32_t g_index_gen = 0;

// Single active texture cache (+ last failed key so we don't retry disk every frame)
IDirect3DTexture8* g_cached_tex = nullptr;
int g_cached_zone = -1;
int g_cached_map = -1;
uint32_t g_cached_gen = 0;
int g_cached_w = 0;
int g_cached_h = 0;

void ReleaseCachedLocked() {
    if (g_cached_tex) {
        g_cached_tex->Release();
        g_cached_tex = nullptr;
    }
    g_cached_zone = -1;
    g_cached_map = -1;
    g_cached_w = 0;
    g_cached_h = 0;
}

std::string ToLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool EndsWithNoCase(const std::string& s, const char* suffix) {
    const size_t slen = std::strlen(suffix);
    if (s.size() < slen) return false;
    const size_t off = s.size() - slen;
    for (size_t i = 0; i < slen; ++i) {
        if (std::tolower(static_cast<unsigned char>(s[off + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

bool FileExistsA(const std::string& path) {
    if (path.empty()) return false;
    const DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExistsA(const std::string& path) {
    if (path.empty()) return false;
    const DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

void RebuildFloorsInto(const std::map<MapKey, MapAsset>& index,
                       std::map<int, std::vector<int>>& out_floors) {
    out_floors.clear();
    std::map<int, std::set<int>> tmp;
    for (const auto& kv : index) {
        const int z = static_cast<int>((kv.first >> 16) & 0xFFFF);
        const int m = static_cast<int>(kv.first & 0xFFFF);
        tmp[z].insert(m);
    }
    for (const auto& kv : tmp) {
        out_floors[kv.first].assign(kv.second.begin(), kv.second.end());
    }
}

bool ParseHexOrDec(const char* s, int& out, bool is_hex) {
    if (!s || !*s) return false;
    char* end = nullptr;
    const long v = std::strtol(s, &end, is_hex ? 16 : 10);
    if (end == s || *end != '\0' || v < 0 || v > 65535) return false;
    out = static_cast<int>(v);
    return true;
}

void LoadMapIniLocked(const std::string& ini_path) {
    g_cal_by_zone.clear();
    FILE* f = std::fopen(ini_path.c_str(), "r");
    if (!f) return;

    char line[2048];
    while (std::fgets(line, sizeof(line), f)) {
        char* p = line;
        // Skip UTF-8 BOM if present
        if (static_cast<unsigned char>(p[0]) == 0xEF &&
            static_cast<unsigned char>(p[1]) == 0xBB &&
            static_cast<unsigned char>(p[2]) == 0xBF) {
            p += 3;
        }
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '\r' || *p == '\n' || *p == ';' || *p == '#' || *p == '[') continue;

        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char* key = p;
        char* val = eq + 1;

        // Trim trailing whitespace on key
        size_t klen = std::strlen(key);
        while (klen > 0 && (key[klen - 1] == ' ' || key[klen - 1] == '\t')) key[--klen] = '\0';

        // Match <hex_zone>_<dec_map_id> (ignore *_jname, *_ename, *_fname, *_gname)
        char* us = std::strchr(key, '_');
        if (!us) continue;
        *us = '\0';
        const char* map_str = us + 1;
        bool all_digits = (*map_str != '\0');
        for (const char* q = map_str; *q; ++q) {
            if (*q < '0' || *q > '9') { all_digits = false; break; }
        }
        if (!all_digits) continue;

        int zone_id = 0, map_id = 0;
        if (!ParseHexOrDec(key, zone_id, true) || !ParseHexOrDec(map_str, map_id, false)) continue;

        // Parse comma-separated floats
        std::vector<float> nums;
        char* tok = std::strtok(val, ", \t\r\n");
        while (tok) {
            nums.push_back(static_cast<float>(std::atof(tok)));
            tok = std::strtok(nullptr, ", \t\r\n");
        }
        if (nums.size() < 4) continue;
        if (std::fabs(nums[0]) < 1e-5f || std::fabs(nums[2]) < 1e-5f) continue;

        MapCalEntry entry;
        entry.zone_id = zone_id;
        entry.map_id = map_id;
        entry.x_scale = nums[0];
        entry.x_offset = nums[1];
        entry.y_scale = nums[2];
        entry.y_offset = nums[3];

        // map.ini 6-tuple AABB ordering: Left(x1), Floor(z1), Top(y1), Right(x2), Ceiling(z2), Bottom(y2)
        for (size_t i = 4; i + 5 < nums.size(); i += 6) {
            MapBox b;
            b.min_x = std::min(nums[i + 0], nums[i + 3]);
            b.max_x = std::max(nums[i + 0], nums[i + 3]);
            b.min_z = std::min(nums[i + 1], nums[i + 4]);
            b.max_z = std::max(nums[i + 1], nums[i + 4]);
            b.min_y = std::min(nums[i + 2], nums[i + 5]);
            b.max_y = std::max(nums[i + 2], nums[i + 5]);
            entry.boxes.push_back(b);
        }

        auto& vec = g_cal_by_zone[zone_id];
        bool dup = false;
        for (const auto& existing : vec) {
            if (existing.map_id == map_id) { dup = true; break; }
        }
        if (!dup) vec.push_back(std::move(entry));
    }

    std::fclose(f);
}

bool ParseMenumapHeader(const uint8_t* hdr, size_t len, int& out_zone, int& out_map) {
    if (len < 0x45) return false;
    const uint8_t type = hdr[0x30];
    if (type != 0xA1 && type != 0xB1) return false;
    if (std::memcmp(hdr + 0x31, "menumap m_", 10) != 0) return false;
    const char* p = reinterpret_cast<const char*>(hdr + 0x3B);
    if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' || p[2] < '0' || p[2] > '9') return false;
    if (p[3] != '_') return false;
    if (p[4] < '0' || p[4] > '9' || p[5] < '0' || p[5] > '9') return false;
    out_zone = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
    out_map  = (p[4] - '0') * 10 + (p[5] - '0');
    return true;
}

bool ParseImageFilename(const std::string& filename, int& out_zone, int& out_map) {
    const size_t dot = filename.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string ext = ToLowerStr(filename.substr(dot));
    if (ext != ".png" && ext != ".gif" && ext != ".jpg" && ext != ".jpeg" && ext != ".bmp") return false;

    const std::string stem = filename.substr(0, dot);
    const size_t us = stem.find('_');
    if (us == std::string::npos || us == 0 || us + 1 >= stem.size()) return false;
    const std::string z_part = stem.substr(0, us);
    const std::string m_part = stem.substr(us + 1);

    int m = 0;
    if (!ParseHexOrDec(m_part.c_str(), m, false)) return false;

    // Accept decimal (FFXIDB standard: 100_0.png) or hex (Mappy style: e6_0.png).
    bool has_hex_alpha = false;
    for (char c : z_part) {
        const char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lc >= 'a' && lc <= 'f') { has_hex_alpha = true; break; }
    }
    int z = 0;
    if (!ParseHexOrDec(z_part.c_str(), z, has_hex_alpha)) return false;
    if (z <= 0 || z > 512) return false;
    out_zone = z;
    out_map = m;
    return true;
}

int CountFilesRecursive(const std::string& dir, const char* ext_filter, int depth = 0) {
    if (dir.empty() || depth > 5 || !DirExistsA(dir)) return 0;
    int total = 0;
    const std::string pattern = dir + "\\*";
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (std::strcmp(fd.cFileName, ".") == 0 || std::strcmp(fd.cFileName, "..") == 0) continue;
        const std::string full = dir + "\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            total += CountFilesRecursive(full, ext_filter, depth + 1);
        } else if (!ext_filter || EndsWithNoCase(fd.cFileName, ext_filter)) {
            ++total;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return total;
}

bool LoadCacheLocked(const char* cache_path, int cur_remap, int cur_annot, int cur_png) {
    if (!cache_path || !*cache_path) return false;
    FILE* f = std::fopen(cache_path, "r");
    if (!f) return false;

    char line[1024];
    if (!std::fgets(line, sizeof(line), f)) {
        std::fclose(f);
        return false;
    }

    int c_remap = -1, c_annot = -1, c_png = -1;
    if (std::sscanf(line, "#v2 %d %d %d", &c_remap, &c_annot, &c_png) != 3) {
        std::fclose(f);
        return false; // Legacy cache format — force rebuild
    }
    if (c_remap != cur_remap || c_annot != cur_annot || c_png != cur_png) {
        std::fclose(f);
        return false; // Installed packs changed — force rebuild
    }

    int count = 0;
    while (std::fgets(line, sizeof(line), f)) {
        char* sep1 = std::strchr(line, '\t');
        if (!sep1) continue;
        *sep1 = '\0';
        char* sep2 = std::strchr(sep1 + 1, '\t');
        if (!sep2) continue;
        *sep2 = '\0';
        char* sep3 = std::strchr(sep2 + 1, '\t');
        if (!sep3) continue;
        *sep3 = '\0';
        char* sep4 = std::strchr(sep3 + 1, '\t');
        if (!sep4) continue;
        *sep4 = '\0';

        const int z = std::atoi(line);
        const int m = std::atoi(sep1 + 1);
        const uint8_t src = static_cast<uint8_t>(std::atoi(sep2 + 1));
        const bool is_img = (std::atoi(sep3 + 1) != 0);
        std::string path = sep4 + 1;
        while (!path.empty() && (path.back() == '\r' || path.back() == '\n')) path.pop_back();
        if (!path.empty() && FileExistsA(path)) {
            g_index[MakeKey(z, m)] = MapAsset{ std::move(path), src, is_img };
            ++count;
        }
    }
    std::fclose(f);
    if (count > 0) {
        RebuildFloorsInto(g_index, g_zone_floors);
        return true;
    }
    return false;
}

void SaveCache(const std::string& cache_path, const std::map<MapKey, MapAsset>& index,
               int c_remap, int c_annot, int c_png) {
    if (cache_path.empty()) return;
    FILE* f = std::fopen(cache_path.c_str(), "w");
    if (!f) return;
    std::fprintf(f, "#v2 %d %d %d\n", c_remap, c_annot, c_png);
    for (const auto& kv : index) {
        const int z = static_cast<int>((kv.first >> 16) & 0xFFFF);
        const int m = static_cast<int>(kv.first & 0xFFFF);
        std::fprintf(f, "%d\t%d\t%u\t%d\t%s\n",
                     z, m,
                     static_cast<unsigned>(kv.second.source),
                     kv.second.is_image ? 1 : 0,
                     kv.second.path.c_str());
    }
    std::fclose(f);
}

void ScanSingleDirForMaps(const std::string& dir, DWORD min_size, DWORD max_size,
                          uint8_t source, std::map<MapKey, MapAsset>& out_index) {
    const std::string pattern = dir + "\\*";
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    uint8_t hdr[96];
    do {
        if (g_stop_scan.load(std::memory_order_relaxed)) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!EndsWithNoCase(fd.cFileName, ".dat")) continue;
        if (fd.nFileSizeHigh != 0 || fd.nFileSizeLow < min_size || fd.nFileSizeLow > max_size) continue;

        const std::string full = dir + "\\" + fd.cFileName;
        HANDLE hf = CreateFileA(full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf == INVALID_HANDLE_VALUE) continue;
        DWORD read = 0;
        BOOL ok = ReadFile(hf, hdr, sizeof(hdr), &read, nullptr);
        CloseHandle(hf);
        if (!ok || read < 0x45) continue;

        int z = 0, m = 0;
        if (ParseMenumapHeader(hdr, read, z, m)) {
            const MapKey key = MakeKey(z, m);
            auto it = out_index.find(key);
            if (it == out_index.end() || source >= it->second.source) {
                out_index[key] = MapAsset{ full, source, false };
            }
        }
    } while (FindNextFileA(h, &fd));

    FindClose(h);
}

void ScanDirRecursiveForMaps(const std::string& dir, DWORD min_size, DWORD max_size,
                             uint8_t source, std::map<MapKey, MapAsset>& out_index, int depth = 0) {
    if (dir.empty() || depth > 5 || !DirExistsA(dir)) return;
    ScanSingleDirForMaps(dir, min_size, max_size, source, out_index);

    const std::string pattern = dir + "\\*";
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (g_stop_scan.load(std::memory_order_relaxed)) break;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (std::strcmp(fd.cFileName, ".") == 0 || std::strcmp(fd.cFileName, "..") == 0) continue;
        ScanDirRecursiveForMaps(dir + "\\" + fd.cFileName, min_size, max_size, source, out_index, depth + 1);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

void ScanDirForImages(const std::string& dir, std::map<MapKey, MapAsset>& out_index) {
    if (dir.empty() || !DirExistsA(dir)) return;
    const std::string pattern = dir + "\\*";
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (g_stop_scan.load(std::memory_order_relaxed)) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        int z = 0, m = 0;
        if (ParseImageFilename(fd.cFileName, z, m)) {
            const MapKey key = MakeKey(z, m);
            out_index[key] = MapAsset{ dir + "\\" + fd.cFileName, SRC_PNG, true };
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

void ScanRootKnownDirs(const std::string& raw_root, DWORD min_size, DWORD max_size,
                       uint8_t source, std::map<MapKey, MapAsset>& out_index) {
    if (raw_root.empty()) return;
    std::string root = raw_root;
    while (!root.empty() && (root.back() == '\\' || root.back() == '/')) root.pop_back();

    static const char* kKnownMapSubdirs[] = {
        "ROM\\17", "ROM\\18", "ROM\\161", "ROM\\169", "ROM\\195", "ROM\\284", "ROM\\285", "ROM\\292",
        "ROM2\\1", "ROM2\\2", "ROM2\\3", "ROM2\\4", "ROM2\\5", "ROM2\\6", "ROM2\\7",
        "ROM3\\1", "ROM3\\2", "ROM3\\3", "ROM3\\4", "ROM3\\5",
        "ROM4\\1", "ROM4\\2", "ROM4\\3", "ROM4\\4", "ROM4\\5",
        "ROM5\\1", "ROM5\\2", "ROM5\\3", "ROM5\\4",
        "ROM6\\1", "ROM6\\2", "ROM6\\3",
        "ROM7\\1", "ROM7\\2", "ROM7\\3",
        "ROM8\\1", "ROM8\\2", "ROM8\\3",
        "ROM9\\1", "ROM9\\2", "ROM9\\3",
    };

    for (const char* sub : kKnownMapSubdirs) {
        if (g_stop_scan.load(std::memory_order_relaxed)) break;
        const std::string p = root + "\\" + sub;
        if (DirExistsA(p)) {
            ScanSingleDirForMaps(p, min_size, max_size, source, out_index);
        }
    }
}

std::string TryFindOnDemandImage(const std::string& dir, int zone_id, int map_id) {
    if (dir.empty() || !DirExistsA(dir)) return {};
    static const char* kExts[] = { ".png", ".gif", ".jpg", ".bmp" };
    char name[64];
    for (const char* ext : kExts) {
        std::snprintf(name, sizeof(name), "%d_%d%s", zone_id, map_id, ext);
        std::string cand = dir + "\\" + name;
        if (FileExistsA(cand)) return cand;
        std::snprintf(name, sizeof(name), "%02x_%d%s", zone_id, map_id, ext);
        cand = dir + "\\" + name;
        if (FileExistsA(cand)) return cand;
    }
    return {};
}

void FormatReadyStatusLocked(std::string& out) {
    int n_png = 0, n_remap = 0, n_annot = 0, n_client = 0;
    for (const auto& kv : g_index) {
        switch (kv.second.source) {
            case SRC_PNG:       ++n_png; break;
            case SRC_REMAPSTER: ++n_remap; break;
            case SRC_ANNOTATED: ++n_annot; break;
            default:            ++n_client; break;
        }
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "ready (%zu maps: %d HD, %d annot, %d png, %d dat)",
                  g_index.size(), n_remap, n_annot, n_png, n_client);
    out = buf;
}

void BackgroundScanWorker(std::string ffxi_root, std::string addon_dir, std::string xipivot_root,
                          std::string ffxidb_maps_dir, std::string cache_path,
                          int c_remap, int c_annot, int c_png) {
    std::map<MapKey, MapAsset> local_index;
    // Tier 0: Vanilla client DATs (known map subdirs — fast, non-recursive)
    ScanRootKnownDirs(ffxi_root, 50000, 350000, SRC_CLIENT, local_index);
    // Tier 1: XIPivot overlay (known map subdirs only)
    if (!g_stop_scan.load(std::memory_order_relaxed) && !xipivot_root.empty()) {
        ScanRootKnownDirs(xipivot_root, 50000, 4500000, SRC_XIPIVOT, local_index);
    }
    // Tier 2: Wiki-annotated DAT pack (data/maps/annotated)
    if (!g_stop_scan.load(std::memory_order_relaxed) && !addon_dir.empty()) {
        ScanDirRecursiveForMaps(addon_dir + "\\data\\maps\\annotated", 50000, 4500000, SRC_ANNOTATED, local_index);
    }
    // Tier 3: Remapster HD DAT pack (data/maps/remapster)
    if (!g_stop_scan.load(std::memory_order_relaxed) && !addon_dir.empty()) {
        ScanDirRecursiveForMaps(addon_dir + "\\data\\maps\\remapster", 50000, 8000000, SRC_REMAPSTER, local_index);
    }
    // Tier 4: Loose PNG/GIF/JPG overrides (FFXIDB dir + local QuetzUI data/maps/png)
    if (!g_stop_scan.load(std::memory_order_relaxed) && !ffxidb_maps_dir.empty()) {
        ScanDirForImages(ffxidb_maps_dir, local_index);
    }
    if (!g_stop_scan.load(std::memory_order_relaxed) && !addon_dir.empty()) {
        ScanDirForImages(addon_dir + "\\data\\maps\\png", local_index);
    }

    if (g_stop_scan.load(std::memory_order_relaxed)) return;

    std::map<int, std::vector<int>> local_floors;
    RebuildFloorsInto(local_index, local_floors);
    if (!local_index.empty()) {
        SaveCache(cache_path, local_index, c_remap, c_annot, c_png);
    }

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_index = std::move(local_index);
        g_zone_floors = std::move(local_floors);
        ++g_index_gen;
        ReleaseCachedLocked();
        if (!g_index.empty()) {
            FormatReadyStatusLocked(g_status);
        } else {
            g_status = "no map DATs found (radar mode)";
        }
    }
    g_index_ready.store(true, std::memory_order_release);
}

inline void DecodeRGB565(uint16_t c, uint8_t& r, uint8_t& g, uint8_t& b) {
    r = static_cast<uint8_t>(((c >> 11) & 0x1F) * 255 / 31);
    g = static_cast<uint8_t>(((c >> 5) & 0x3F) * 255 / 63);
    b = static_cast<uint8_t>((c & 0x1F) * 255 / 31);
}

void DecodeDXTColorBlock(const uint8_t* blk, uint8_t rgba[16][4], bool is_dxt1) {
    const uint16_t c0 = static_cast<uint16_t>(blk[0] | (blk[1] << 8));
    const uint16_t c1 = static_cast<uint16_t>(blk[2] | (blk[3] << 8));
    uint8_t pal[4][4];
    DecodeRGB565(c0, pal[0][0], pal[0][1], pal[0][2]); pal[0][3] = 255;
    DecodeRGB565(c1, pal[1][0], pal[1][1], pal[1][2]); pal[1][3] = 255;
    if (c0 > c1 || !is_dxt1) {
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = static_cast<uint8_t>((2 * pal[0][k] + pal[1][k]) / 3);
            pal[3][k] = static_cast<uint8_t>((pal[0][k] + 2 * pal[1][k]) / 3);
        }
        pal[2][3] = 255;
        pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = static_cast<uint8_t>((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    const uint32_t bits = static_cast<uint32_t>(blk[4]) |
                          (static_cast<uint32_t>(blk[5]) << 8) |
                          (static_cast<uint32_t>(blk[6]) << 16) |
                          (static_cast<uint32_t>(blk[7]) << 24);
    for (int i = 0; i < 16; ++i) {
        const int idx = (bits >> (i * 2)) & 0x3;
        rgba[i][0] = pal[idx][0];
        rgba[i][1] = pal[idx][1];
        rgba[i][2] = pal[idx][2];
        rgba[i][3] = pal[idx][3];
    }
}

void DecodeDXT5AlphaBlock(const uint8_t* blk, uint8_t rgba[16][4]) {
    const uint8_t a0 = blk[0];
    const uint8_t a1 = blk[1];
    uint8_t pal[8];
    pal[0] = a0;
    pal[1] = a1;
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i) {
            pal[i + 1] = static_cast<uint8_t>(((7 - i) * a0 + i * a1) / 7);
        }
    } else {
        for (int i = 1; i <= 4; ++i) {
            pal[i + 1] = static_cast<uint8_t>(((5 - i) * a0 + i * a1) / 5);
        }
        pal[6] = 0;
        pal[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= (static_cast<uint64_t>(blk[2 + i]) << (i * 8));
    }
    for (int i = 0; i < 16; ++i) {
        rgba[i][3] = pal[(bits >> (i * 3)) & 0x7];
    }
}

bool DecodeMapDatToBGRA(const std::string& path, std::vector<uint8_t>& out_bgra, int& out_w, int& out_h) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long fsize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fsize < 0x80 || fsize > 32 * 1024 * 1024) {
        std::fclose(f);
        return false;
    }
    std::vector<uint8_t> buf(static_cast<size_t>(fsize));
    const size_t got = std::fread(buf.data(), 1, buf.size(), f);
    std::fclose(f);
    if (got != buf.size()) return false;

    const uint8_t type = buf[0x30];
    int32_t w = 0, h = 0;
    std::memcpy(&w, buf.data() + 0x45, 4);
    std::memcpy(&h, buf.data() + 0x49, 4);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;

    out_w = w;
    out_h = h;
    out_bgra.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4, 0);

    if (type == 0xB1) {
        const size_t pal_off = 0x6D;
        const size_t pix_off = 0x46D;
        const size_t pix_count = static_cast<size_t>(w) * static_cast<size_t>(h);
        if (pix_off + pix_count > buf.size()) return false;

        for (int y = 0; y < h; ++y) {
            const int src_y = h - 1 - y;
            const uint8_t* src_row = buf.data() + pix_off + static_cast<size_t>(src_y) * static_cast<size_t>(w);
            uint8_t* dst_row = out_bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
            for (int x = 0; x < w; ++x) {
                const uint8_t idx = src_row[x];
                const uint8_t* p = buf.data() + pal_off + static_cast<size_t>(idx) * 4;
                dst_row[x * 4 + 0] = p[0];
                dst_row[x * 4 + 1] = p[1];
                dst_row[x * 4 + 2] = p[2];
                dst_row[x * 4 + 3] = 255;
            }
        }
        return true;
    }

    if (type == 0xA1) {
        const bool is_dxt5 = (std::memcmp(buf.data() + 0x69, "5TXD", 4) == 0);
        const bool is_dxt3 = (std::memcmp(buf.data() + 0x69, "3TXD", 4) == 0);
        const bool is_dxt1 = (std::memcmp(buf.data() + 0x69, "1TXD", 4) == 0);
        if (!is_dxt5 && !is_dxt3 && !is_dxt1) return false;

        const size_t data_off = 0x75;
        const int bx_count = (w + 3) / 4;
        const int by_count = (h + 3) / 4;
        const size_t blk_size = (is_dxt5 || is_dxt3) ? 16 : 8;
        if (data_off + static_cast<size_t>(bx_count) * static_cast<size_t>(by_count) * blk_size > buf.size()) {
            return false;
        }

        const uint8_t* src = buf.data() + data_off;
        for (int by = 0; by < by_count; ++by) {
            for (int bx = 0; bx < bx_count; ++bx) {
                uint8_t rgba[16][4];
                if (is_dxt5) {
                    DecodeDXTColorBlock(src + 8, rgba, false);
                    DecodeDXT5AlphaBlock(src, rgba);
                    src += 16;
                } else if (is_dxt3) {
                    const uint8_t* alpha_blk = src;
                    DecodeDXTColorBlock(src + 8, rgba, false);
                    for (int i = 0; i < 16; ++i) {
                        const uint8_t nib = (i & 1) ? ((alpha_blk[i >> 1] >> 4) & 0x0F) : (alpha_blk[i >> 1] & 0x0F);
                        rgba[i][3] = static_cast<uint8_t>(nib * 17);
                    }
                    src += 16;
                } else {
                    DecodeDXTColorBlock(src, rgba, true);
                    src += 8;
                }

                for (int py = 0; py < 4; ++py) {
                    const int dy = by * 4 + py;
                    if (dy >= h) continue;
                    for (int px = 0; px < 4; ++px) {
                        const int dx = bx * 4 + px;
                        if (dx >= w) continue;
                        const uint8_t* c = rgba[py * 4 + px];
                        uint8_t* dst = out_bgra.data() + (static_cast<size_t>(dy) * static_cast<size_t>(w) + static_cast<size_t>(dx)) * 4;
                        dst[0] = c[2]; // B
                        dst[1] = c[1]; // G
                        dst[2] = c[0]; // R
                        dst[3] = 255;
                    }
                }
            }
        }
        return true;
    }

    return false;
}

bool DecodeImageFileToBGRA(const std::string& path, std::vector<uint8_t>& out_bgra, int& out_w, int& out_h) {
    const int wlen = MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, nullptr, 0);
    if (wlen <= 1) return false;
    std::wstring wpath(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, &wpath[0], wlen);

    const HRESULT hr_co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool did_init = (hr_co == S_OK || hr_co == S_FALSE);

    bool ok = false;
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr) && factory) {
        hr = factory->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand, &decoder);
    }
    if (SUCCEEDED(hr) && decoder) {
        hr = decoder->GetFrame(0, &frame);
    }
    if (SUCCEEDED(hr) && frame) {
        hr = factory->CreateFormatConverter(&conv);
    }
    if (SUCCEEDED(hr) && conv) {
        hr = conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                              WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr) && conv) {
        UINT w = 0, h = 0;
        if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 4096 && h <= 4096) {
            const UINT stride = w * 4;
            const UINT total = stride * h;
            out_bgra.resize(total);
            if (SUCCEEDED(conv->CopyPixels(nullptr, stride, total, out_bgra.data()))) {
                out_w = static_cast<int>(w);
                out_h = static_cast<int>(h);
                ok = true;
            }
        }
    }

    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (did_init) CoUninitialize();
    return ok;
}

void JoinScanThread() {
    g_stop_scan.store(true, std::memory_order_release);
    if (g_scan_thread.joinable()) {
        g_scan_thread.join();
    }
}

} // namespace

void Init(IDirect3DDevice8* device,
          const char* ffxi_root,
          const char* addon_dir,
          const char* xipivot_root,
          const char* ffxidb_maps_dir) {
    JoinScanThread();

    std::string adir = addon_dir ? addon_dir : "";
    while (!adir.empty() && (adir.back() == '\\' || adir.back() == '/')) adir.pop_back();
    std::string froot = ffxi_root ? ffxi_root : "";
    std::string xroot = xipivot_root ? xipivot_root : "";
    std::string fdbdir = ffxidb_maps_dir ? ffxidb_maps_dir : "";
    const std::string cache_path = adir.empty() ? std::string() : (adir + "\\data\\map_index.txt");
    const std::string ini_path = adir.empty() ? std::string() : (adir + "\\data\\map.ini");
    const std::string local_png_dir = adir.empty() ? std::string() : (adir + "\\data\\maps\\png");

    const int c_remap = adir.empty() ? 0 : CountFilesRecursive(adir + "\\data\\maps\\remapster", ".dat");
    const int c_annot = adir.empty() ? 0 : CountFilesRecursive(adir + "\\data\\maps\\annotated", ".dat");
    const int c_png = CountFilesRecursive(local_png_dir, nullptr, 0) +
                      CountFilesRecursive(fdbdir, nullptr, 0);

    std::lock_guard<std::mutex> lock(g_mutex);
    ReleaseCachedLocked();
    g_device = device;
    g_index.clear();
    g_zone_floors.clear();
    g_current_source = "None";
    g_png_dir_local = local_png_dir;
    g_png_dir_ffxidb = fdbdir;
    g_stop_scan.store(false, std::memory_order_release);
    g_index_ready.store(false, std::memory_order_release);
    ++g_index_gen;

    LoadMapIniLocked(ini_path);

    if (LoadCacheLocked(cache_path.c_str(), c_remap, c_annot, c_png)) {
        FormatReadyStatusLocked(g_status);
        g_index_ready.store(true, std::memory_order_release);
        return;
    }

    g_status = "indexing maps in background...";
    g_scan_thread = std::thread(BackgroundScanWorker,
                                std::move(froot), std::move(adir), std::move(xroot),
                                std::move(fdbdir), cache_path,
                                c_remap, c_annot, c_png);
}

void Shutdown() {
    JoinScanThread();
    std::lock_guard<std::mutex> lock(g_mutex);
    ReleaseCachedLocked();
    g_cal_by_zone.clear();
    g_device = nullptr;
    g_current_source = "None";
    g_index_ready.store(false, std::memory_order_release);
}

void* GetMapTexture(int zone_id, int map_id, int* out_w, int* out_h) {
    if (!g_index_ready.load(std::memory_order_acquire)) return nullptr;

    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_device || zone_id <= 0) return nullptr;

    if (g_cached_gen == g_index_gen && g_cached_zone == zone_id && g_cached_map == map_id) {
        if (out_w) *out_w = g_cached_w;
        if (out_h) *out_h = g_cached_h;
        return g_cached_tex;
    }

    ReleaseCachedLocked();
    g_cached_gen = g_index_gen;
    g_cached_zone = zone_id;
    g_cached_map = map_id;
    g_current_source = "None";

    // Check on-demand PNG overrides first so newly dropped files work immediately.
    MapAsset chosen;
    bool found = false;
    std::string img_path = TryFindOnDemandImage(g_png_dir_local, zone_id, map_id);
    if (img_path.empty()) img_path = TryFindOnDemandImage(g_png_dir_ffxidb, zone_id, map_id);
    if (!img_path.empty()) {
        chosen = MapAsset{ std::move(img_path), SRC_PNG, true };
        found = true;
    } else {
        auto it = g_index.find(MakeKey(zone_id, map_id));
        if (it == g_index.end()) {
            it = g_index.find(MakeKey(zone_id, 0));
        }
        if (it != g_index.end()) {
            chosen = it->second;
            found = true;
        }
    }
    if (!found) return nullptr;

    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    const bool decoded = chosen.is_image
                             ? DecodeImageFileToBGRA(chosen.path, bgra, w, h)
                             : DecodeMapDatToBGRA(chosen.path, bgra, w, h);
    if (!decoded) return nullptr;

    IDirect3DTexture8* tex = nullptr;
    HRESULT hr = g_device->CreateTexture(
        static_cast<UINT>(w), static_cast<UINT>(h), 1, 0,
        D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex);
    if (FAILED(hr) || !tex) return nullptr;

    D3DLOCKED_RECT lr{};
    if (FAILED(tex->LockRect(0, &lr, nullptr, 0)) || !lr.pBits) {
        tex->Release();
        return nullptr;
    }
    const uint8_t* src = bgra.data();
    uint8_t* dst = static_cast<uint8_t*>(lr.pBits);
    const size_t row_bytes = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * static_cast<size_t>(lr.Pitch),
                    src + static_cast<size_t>(y) * row_bytes,
                    row_bytes);
    }
    tex->UnlockRect(0);

    g_cached_tex = tex;
    g_cached_w = w;
    g_cached_h = h;
    g_current_source = SourceLabel(chosen.source);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return g_cached_tex;
}

bool ProjectPlayer(int zone_id, int preferred_map_id, float wx, float wy, float wz, MapProjection& out) {
    out = MapProjection{};
    if (zone_id <= 0) return false;

    std::lock_guard<std::mutex> lock(g_mutex);
    auto zit = g_cal_by_zone.find(zone_id);
    if (zit == g_cal_by_zone.end() || zit->second.empty()) return false;

    const auto& entries = zit->second;
    const MapCalEntry* chosen = nullptr;

    // 1. Prefer authoritative map_id if it exists and contains player
    if (preferred_map_id >= 0) {
        for (const auto& e : entries) {
            if (e.map_id == preferred_map_id && e.Contains(wx, wy, wz, 2.0f)) {
                chosen = &e;
                break;
            }
        }
    }
    // 2. Otherwise pick the first AABB entry containing player
    if (!chosen) {
        for (const auto& e : entries) {
            if (e.Contains(wx, wy, wz, 0.0f)) {
                chosen = &e;
                break;
            }
        }
    }
    // 3. Fallback to preferred_map_id even if slightly outside AABB
    if (!chosen && preferred_map_id >= 0) {
        for (const auto& e : entries) {
            if (e.map_id == preferred_map_id) {
                chosen = &e;
                break;
            }
        }
    }
    // 4. Final fallback: map 0 or first entry
    if (!chosen) {
        for (const auto& e : entries) {
            if (e.map_id == 0) { chosen = &e; break; }
        }
    }
    if (!chosen) chosen = &entries.front();

    out.map_id = chosen->map_id;
    out.player_u = (chosen->x_offset + chosen->x_scale * wx) / 256.0f;
    out.player_v = (chosen->y_offset + chosen->y_scale * wy) / 256.0f;
    out.uv_per_yalm_x = chosen->x_scale / 256.0f;
    out.uv_per_yalm_y = chosen->y_scale / 256.0f;
    out.valid = true;
    return true;
}

bool IsEntityOnMap(int zone_id, int map_id, float ex, float ey, float ez, float player_z) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto zit = g_cal_by_zone.find(zone_id);
    if (zit == g_cal_by_zone.end() || zit->second.size() <= 1) return true;

    for (const auto& e : zit->second) {
        if (e.map_id == map_id) {
            if (e.boxes.empty()) return true;
            return e.Contains(ex, ey, ez, 1.5f);
        }
    }
    return std::fabs(ez - player_z) <= 20.0f;
}

std::vector<int> GetAvailableMapIds(int zone_id) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_zone_floors.find(zone_id);
    if (it == g_zone_floors.end()) return {};
    return it->second;
}

int GetIndexedCount() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return static_cast<int>(g_index.size());
}

std::string GetStatusText() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_status;
}

const char* GetCurrentMapSource() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_current_source.c_str();
}

} // namespace ffxi_map
