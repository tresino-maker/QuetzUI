#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct IDirect3DDevice8;

namespace ffxi_map {

// Initialize indexer using cache_path if present, otherwise scans ROM/ROM2..ROM9 under ffxi_root
// (with XIPivot FFXI-Remaster ROM overlay priority if present).
void Init(IDirect3DDevice8* device, const char* ffxi_root, const char* cache_path, const char* xipivot_root = nullptr);
void Shutdown();

// Returns ImTextureID (void* cast of IDirect3DTexture8*) for the requested (zone_id, map_id),
// decoding from the FFXI .DAT file and caching the active texture. Returns nullptr if unavailable.
void* GetMapTexture(int zone_id, int map_id, int* out_w = nullptr, int* out_h = nullptr);

// Returns sorted list of available map_id floors indexed for the given zone_id.
std::vector<int> GetAvailableMapIds(int zone_id);

// Diagnostics helpers
int GetIndexedCount();
std::string GetStatusText();

} // namespace ffxi_map
