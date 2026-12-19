#include "ffxi_map.h"
#include "d3d8_min.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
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

std::mutex g_mutex;
IDirect3DDevice8* g_device = nullptr;
std::map<MapKey, std::string> g_index;
std::map<int, std::vector<int>> g_zone_floors;
std::string g_status = "uninitialized";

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

void RebuildFloorsInto(const std::map<MapKey, std::string>& index,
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

bool LoadCacheLocked(const char* cache_path) {
    if (!cache_path || !*cache_path) return false;
    FILE* f = std::fopen(cache_path, "r");
    if (!f) return false;
    char line[1024];
    int count = 0;
    while (std::fgets(line, sizeof(line), f)) {
        char* sep1 = std::strchr(line, '\t');
        if (!sep1) continue;
        *sep1 = '\0';
        char* sep2 = std::strchr(sep1 + 1, '\t');
        if (!sep2) continue;
        *sep2 = '\0';
        const int z = std::atoi(line);
        const int m = std::atoi(sep1 + 1);
        std::string path = sep2 + 1;
        while (!path.empty() && (path.back() == '\r' || path.back() == '\n')) path.pop_back();
        if (!path.empty() && GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
            g_index[MakeKey(z, m)] = std::move(path);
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

void SaveCache(const std::string& cache_path, const std::map<MapKey, std::string>& index) {
    if (cache_path.empty()) return;
    FILE* f = std::fopen(cache_path.c_str(), "w");
    if (!f) return;
    for (const auto& kv : index) {
        const int z = static_cast<int>((kv.first >> 16) & 0xFFFF);
        const int m = static_cast<int>(kv.first & 0xFFFF);
        std::fprintf(f, "%d\t%d\t%s\n", z, m, kv.second.c_str());
    }
    std::fclose(f);
}

// Non-recursive scan of a single known map directory (safe & fast).
void ScanSingleDirForMaps(const std::string& dir, DWORD min_size, DWORD max_size,
                          bool overwrite, std::map<MapKey, std::string>& out_index) {
    const std::string pattern = dir + "\\*.DAT";
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;

    uint8_t hdr[96];
    do {
        if (g_stop_scan.load(std::memory_order_relaxed)) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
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
            if (overwrite || out_index.find(key) == out_index.end()) {
                out_index[key] = full;
            }
        }
    } while (FindNextFileA(h, &fd));

    FindClose(h);
}

void ScanRootKnownDirs(const std::string& raw_root, DWORD min_size, DWORD max_size,
                       bool overwrite, std::map<MapKey, std::string>& out_index) {
    if (raw_root.empty()) return;
    std::string root = raw_root;
    while (!root.empty() && (root.back() == '\\' || root.back() == '/')) root.pop_back();

    static const char* kKnownMapSubdirs[] = {
        "ROM\\17", "ROM\\18", "ROM\\161", "ROM\\169", "ROM\\195", "ROM\\284", "ROM\\285", "ROM\\292",
        "ROM2\\1", "ROM2\\2", "ROM2\\3", "ROM2\\4", "ROM2\\5",
        "ROM3\\1", "ROM3\\2", "ROM3\\3", "ROM3\\4",
        "ROM4\\1", "ROM4\\2", "ROM4\\3", "ROM4\\4",
        "ROM5\\1", "ROM5\\2", "ROM5\\3",
        "ROM6\\1", "ROM6\\2",
        "ROM7\\1", "ROM7\\2",
        "ROM8\\1", "ROM8\\2",
        "ROM9\\1", "ROM9\\2",
    };

    for (const char* sub : kKnownMapSubdirs) {
        if (g_stop_scan.load(std::memory_order_relaxed)) break;
        const std::string p = root + "\\" + sub;
        if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ScanSingleDirForMaps(p, min_size, max_size, overwrite, out_index);
        }
    }
}

void BackgroundScanWorker(std::string ffxi_root, std::string cache_path, std::string xipivot_root) {
    std::map<MapKey, std::string> local_index;
    ScanRootKnownDirs(ffxi_root, 60000, 320000, false, local_index);
    if (!g_stop_scan.load(std::memory_order_relaxed) && !xipivot_root.empty()) {
        // Scan only matching known ROM map subdirs inside XIPivot overlay (never recursive walk!)
        ScanRootKnownDirs(xipivot_root, 60000, 2200000, true, local_index);
    }

    if (g_stop_scan.load(std::memory_order_relaxed)) return;

    std::map<int, std::vector<int>> local_floors;
    RebuildFloorsInto(local_index, local_floors);
    if (!local_index.empty()) {
        SaveCache(cache_path, local_index);
    }

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_index = std::move(local_index);
        g_zone_floors = std::move(local_floors);
        ++g_index_gen;
        ReleaseCachedLocked();
        if (!g_index.empty()) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "ready (%zu maps indexed)", g_index.size());
            g_status = buf;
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

bool DecodeMapDatToBGRA(const std::string& path, std::vector<uint8_t>& out_bgra, int& out_w, int& out_h) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long fsize = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (fsize < 0x80 || fsize > 16 * 1024 * 1024) {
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
        const bool is_dxt3 = (std::memcmp(buf.data() + 0x69, "3TXD", 4) == 0);
        const bool is_dxt1 = (std::memcmp(buf.data() + 0x69, "1TXD", 4) == 0);
        if (!is_dxt3 && !is_dxt1) return false;

        const size_t data_off = 0x75;
        const int bx_count = (w + 3) / 4;
        const int by_count = (h + 3) / 4;
        const size_t blk_size = is_dxt3 ? 16 : 8;
        if (data_off + static_cast<size_t>(bx_count) * static_cast<size_t>(by_count) * blk_size > buf.size()) {
            return false;
        }

        const uint8_t* src = buf.data() + data_off;
        for (int by = 0; by < by_count; ++by) {
            for (int bx = 0; bx < bx_count; ++bx) {
                uint8_t rgba[16][4];
                if (is_dxt3) {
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

void JoinScanThread() {
    g_stop_scan.store(true, std::memory_order_release);
    if (g_scan_thread.joinable()) {
        g_scan_thread.join();
    }
}

} // namespace

void Init(IDirect3DDevice8* device, const char* ffxi_root, const char* cache_path, const char* xipivot_root) {
    JoinScanThread();

    std::lock_guard<std::mutex> lock(g_mutex);
    ReleaseCachedLocked();
    g_device = device;
    g_index.clear();
    g_zone_floors.clear();
    g_stop_scan.store(false, std::memory_order_release);
    g_index_ready.store(false, std::memory_order_release);
    ++g_index_gen;

    if (LoadCacheLocked(cache_path)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "ready (%zu maps cached)", g_index.size());
        g_status = buf;
        g_index_ready.store(true, std::memory_order_release);
        return;
    }

    g_status = "indexing maps in background...";
    std::string froot = ffxi_root ? ffxi_root : "";
    std::string cpath = cache_path ? cache_path : "";
    std::string xroot = xipivot_root ? xipivot_root : "";
    g_scan_thread = std::thread(BackgroundScanWorker, std::move(froot), std::move(cpath), std::move(xroot));
}

void Shutdown() {
    JoinScanThread();
    std::lock_guard<std::mutex> lock(g_mutex);
    ReleaseCachedLocked();
    g_device = nullptr;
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

    auto it = g_index.find(MakeKey(zone_id, map_id));
    if (it == g_index.end()) {
        it = g_index.find(MakeKey(zone_id, 0));
        if (it == g_index.end()) return nullptr;
    }

    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    if (!DecodeMapDatToBGRA(it->second, bgra, w, h)) return nullptr;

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
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return g_cached_tex;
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

} // namespace ffxi_map
