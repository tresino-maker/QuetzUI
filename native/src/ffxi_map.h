#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct IDirect3DDevice8;

namespace ffxi_map {

struct MapProjection {
    int map_id = 0;
    float player_u = 0.5f;
    float player_v = 0.5f;
    float uv_per_yalm_x = 1.0f / 640.0f;
    float uv_per_yalm_y = -1.0f / 640.0f;
    bool valid = false;
};

// Initialize map calibration (data/map.ini) and 4-tier asset indexer:
//   PNG/FFXIDB overrides > Remapster HD DATs > Annotated DATs > XIPivot > Client DATs.
void Init(IDirect3DDevice8* device,
          const char* ffxi_root,
          const char* addon_dir,
          const char* xipivot_root = nullptr,
          const char* ffxidb_maps_dir = nullptr);
void Shutdown();

// Returns ImTextureID (void* cast of IDirect3DTexture8*) for the requested (zone_id, map_id),
// decoding from PNG/GIF/JPG or FFXI .DAT and caching the active texture. Returns nullptr if unavailable.
void* GetMapTexture(int zone_id, int map_id, int* out_w = nullptr, int* out_h = nullptr);

// Projects player world coordinates (Windower X, Y horizontal, Z elevation) to normalized map UV (0..1)
// using data/map.ini calibration tables (with bounding-box floor detection).
bool ProjectPlayer(int zone_id, int preferred_map_id, float wx, float wy, float wz, MapProjection& out);

// Returns true if an entity at (ex, ey, ez) belongs on (zone_id, map_id) according to map.ini AABBs.
bool IsEntityOnMap(int zone_id, int map_id, float ex, float ey, float ez, float player_z);

// Returns sorted list of available map_id floors indexed for the given zone_id.
std::vector<int> GetAvailableMapIds(int zone_id);

// Diagnostics helpers
int GetIndexedCount();
std::string GetStatusText();
const char* GetCurrentMapSource();

} // namespace ffxi_map
