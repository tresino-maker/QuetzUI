#pragma once

#include "imgui.h"
#include <cstdint>

struct IDirect3DDevice8;

namespace ui_assets {

enum class AssetId : int {
    FramePanel = 0,
    PillFrame,
    BarFrame,
    BarFill,
    Reticle,
    MinimapBezel,
    PanelBgSapphire,
    GemFacets,
    Count,
};

void Init(IDirect3DDevice8* device, const char* addon_dir);
void Shutdown();

bool HasAsset(AssetId id);
ImTextureID GetTexture(AssetId id);
ImTextureID GetElementIcon(int element);
ImTextureID GetMenuIcon(const char* menu_id);

void DrawNineSlice(ImDrawList* dl, AssetId id,
                   ImVec2 p0, ImVec2 p1,
                   float src_border_px, float dst_border_px,
                   ImU32 tint = 0xFFFFFFFF, bool draw_center = false);

void DrawPanelFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1,
                    ImU32 tint = IM_COL32(255, 245, 224, 248),
                    float dst_border = 20.0f, float outset = 4.0f);

void DrawPillFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint);

void DrawBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float frac,
             ImU32 fill_col,
             ImU32 track_col = IM_COL32(10, 16, 28, 232),
             ImU32 frame_tint = IM_COL32(255, 244, 220, 245));

void DrawRotatedQuad(ImDrawList* dl, AssetId id, ImVec2 center,
                     float half_size, float angle_rad, ImU32 tint);

void DrawMinimapBezel(ImDrawList* dl, ImVec2 center, float map_radius,
                      ImU32 tint = IM_COL32(255, 248, 232, 252));

void DrawPanelBackground(ImDrawList* dl, ImVec2 p0, ImVec2 p1,
                         ImU32 tint = IM_COL32(255, 255, 255, 236));

void DrawGemSheen(ImDrawList* dl, ImVec2 p0, ImVec2 p1,
                  ImU32 tint = IM_COL32(255, 255, 255, 95));

} // namespace ui_assets
