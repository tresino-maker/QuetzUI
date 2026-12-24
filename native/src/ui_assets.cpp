#include "ui_assets.h"
#include "d3d8_min.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace ui_assets {

namespace {

struct TexSlot {
    IDirect3DTexture8* tex = nullptr;
    int w = 0;
    int h = 0;
};

constexpr int kNumElements = 8;

enum MenuIconSlot : int {
    MI_Equip = 0,
    MI_Macros,
    MI_Items,
    MI_Magic,
    MI_Abilities,
    MI_Trusts,
    MI_Mount,
    MI_GearSwap,
    MI_Map,
    MI_Status,
    MI_Heal,
    MI_Settings,
    MI_Count,
};

std::array<TexSlot, static_cast<size_t>(AssetId::Count)> g_core{};
std::array<TexSlot, kNumElements> g_elements{};
std::array<TexSlot, MI_Count> g_menu{};

bool DecodePngToBGRA(const std::string& path, std::vector<uint8_t>& out_bgra, int& out_w, int& out_h) {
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
        if (SUCCEEDED(conv->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 2048 && h <= 2048) {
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

bool LoadSlot(IDirect3DDevice8* device, const std::string& path, TexSlot& slot) {
    if (!device) return false;
    std::vector<uint8_t> bgra;
    int w = 0, h = 0;
    if (!DecodePngToBGRA(path, bgra, w, h)) return false;

    IDirect3DTexture8* tex = nullptr;
    HRESULT hr = device->CreateTexture(static_cast<UINT>(w), static_cast<UINT>(h),
                                       1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex);
    if (FAILED(hr) || !tex) return false;

    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)) && lr.pBits) {
        const size_t row_bytes = static_cast<size_t>(w) * 4;
        uint8_t* dst = static_cast<uint8_t*>(lr.pBits);
        for (int y = 0; y < h; ++y) {
            std::memcpy(dst + static_cast<size_t>(y) * static_cast<size_t>(lr.Pitch),
                        bgra.data() + static_cast<size_t>(y) * row_bytes,
                        row_bytes);
        }
        tex->UnlockRect(0);
    } else {
        tex->Release();
        return false;
    }

    slot.tex = tex;
    slot.w = w;
    slot.h = h;
    return true;
}

void ReleaseSlot(TexSlot& slot) {
    if (slot.tex) {
        slot.tex->Release();
        slot.tex = nullptr;
    }
    slot.w = 0;
    slot.h = 0;
}

inline const TexSlot& CoreSlot(AssetId id) {
    return g_core[static_cast<size_t>(id)];
}

} // namespace

void Init(IDirect3DDevice8* device, const char* addon_dir) {
    Shutdown();
    if (!device || !addon_dir || !addon_dir[0]) return;

    std::string base = addon_dir;
    while (!base.empty() && (base.back() == '\\' || base.back() == '/')) base.pop_back();
    base += "\\data\\assets\\";

    LoadSlot(device, base + "frame_panel.png",   g_core[static_cast<size_t>(AssetId::FramePanel)]);
    LoadSlot(device, base + "pill_frame.png",    g_core[static_cast<size_t>(AssetId::PillFrame)]);
    LoadSlot(device, base + "bar_frame.png",     g_core[static_cast<size_t>(AssetId::BarFrame)]);
    LoadSlot(device, base + "bar_fill.png",      g_core[static_cast<size_t>(AssetId::BarFill)]);
    LoadSlot(device, base + "reticle.png",           g_core[static_cast<size_t>(AssetId::Reticle)]);
    LoadSlot(device, base + "minimap_bezel.png",     g_core[static_cast<size_t>(AssetId::MinimapBezel)]);
    LoadSlot(device, base + "panel_bg_sapphire.png", g_core[static_cast<size_t>(AssetId::PanelBgSapphire)]);
    LoadSlot(device, base + "gem_facets.png",        g_core[static_cast<size_t>(AssetId::GemFacets)]);

    for (int i = 0; i < kNumElements; ++i) {
        LoadSlot(device, base + "elem_" + std::to_string(i) + ".png", g_elements[i]);
    }

    static const char* kMenuFiles[MI_Count] = {
        "menu_equip.png",
        "menu_macros.png",
        "menu_items.png",
        "menu_magic.png",
        "menu_abilities.png",
        "menu_trusts.png",
        "menu_mount.png",
        "menu_gearswap.png",
        "menu_map.png",
        "menu_status.png",
        "menu_heal.png",
        "menu_settings.png",
    };
    for (int i = 0; i < MI_Count; ++i) {
        LoadSlot(device, base + kMenuFiles[i], g_menu[i]);
    }
}

void Shutdown() {
    for (auto& s : g_core) ReleaseSlot(s);
    for (auto& s : g_elements) ReleaseSlot(s);
    for (auto& s : g_menu) ReleaseSlot(s);
}

bool HasAsset(AssetId id) {
    if (static_cast<int>(id) < 0 || id >= AssetId::Count) return false;
    return CoreSlot(id).tex != nullptr;
}

ImTextureID GetTexture(AssetId id) {
    if (static_cast<int>(id) < 0 || id >= AssetId::Count) return reinterpret_cast<ImTextureID>(nullptr);
    return reinterpret_cast<ImTextureID>(CoreSlot(id).tex);
}

ImTextureID GetElementIcon(int element) {
    if (element < 0 || element >= kNumElements) return reinterpret_cast<ImTextureID>(nullptr);
    return reinterpret_cast<ImTextureID>(g_elements[element].tex);
}

ImTextureID GetMenuIcon(const char* menu_id) {
    if (!menu_id || !menu_id[0]) return reinterpret_cast<ImTextureID>(nullptr);
    int idx = -1;
    if (std::strcmp(menu_id, "equip") == 0 || std::strcmp(menu_id, "equipment") == 0) idx = MI_Equip;
    else if (std::strcmp(menu_id, "macros") == 0 || std::strcmp(menu_id, "macro") == 0) idx = MI_Macros;
    else if (std::strcmp(menu_id, "quickbar") == 0 || std::strcmp(menu_id, "qb") == 0) idx = MI_Abilities;
    else if (std::strcmp(menu_id, "items") == 0 || std::strcmp(menu_id, "item") == 0) idx = MI_Items;
    else if (std::strcmp(menu_id, "magic") == 0 || std::strcmp(menu_id, "spells") == 0) idx = MI_Magic;
    else if (std::strcmp(menu_id, "abilities") == 0 || std::strcmp(menu_id, "ja") == 0 || std::strcmp(menu_id, "ws") == 0) idx = MI_Abilities;
    else if (std::strcmp(menu_id, "trusts") == 0 || std::strcmp(menu_id, "trust") == 0) idx = MI_Trusts;
    else if (std::strcmp(menu_id, "mount") == 0 || std::strcmp(menu_id, "mounts") == 0) idx = MI_Mount;
    else if (std::strcmp(menu_id, "gearswap") == 0 || std::strcmp(menu_id, "gs") == 0) idx = MI_GearSwap;
    else if (std::strcmp(menu_id, "map") == 0 || std::strcmp(menu_id, "minimap") == 0) idx = MI_Map;
    else if (std::strcmp(menu_id, "status") == 0) idx = MI_Status;
    else if (std::strcmp(menu_id, "heal") == 0) idx = MI_Heal;
    else if (std::strcmp(menu_id, "settings") == 0 || std::strcmp(menu_id, "native_ui") == 0) idx = MI_Settings;
    if (idx < 0) return reinterpret_cast<ImTextureID>(nullptr);
    return reinterpret_cast<ImTextureID>(g_menu[idx].tex);
}

void DrawNineSliceXY(ImDrawList* dl, AssetId id,
                     ImVec2 p0, ImVec2 p1,
                     float src_bx, float src_by,
                     float dst_bx, float dst_by,
                     ImU32 tint, bool draw_center) {
    if (!dl || static_cast<int>(id) < 0 || id >= AssetId::Count) return;
    const TexSlot& s = CoreSlot(id);
    if (!s.tex || s.w <= 0 || s.h <= 0) return;

    const float w = p1.x - p0.x;
    const float h = p1.y - p0.y;
    if (w <= 1.0f || h <= 1.0f) return;

    const float dbx = std::max(1.0f, std::min(dst_bx, w * 0.48f));
    const float dby = std::max(1.0f, std::min(dst_by, h * 0.48f));
    const float u1 = std::max(0.01f, std::min(0.48f, src_bx / static_cast<float>(s.w)));
    const float v1 = std::max(0.01f, std::min(0.48f, src_by / static_cast<float>(s.h)));
    const float u2 = 1.0f - u1;
    const float v2 = 1.0f - v1;

    const float xs[4] = { p0.x, p0.x + dbx, p1.x - dbx, p1.x };
    const float ys[4] = { p0.y, p0.y + dby, p1.y - dby, p1.y };
    const float us[4] = { 0.0f, u1, u2, 1.0f };
    const float vs[4] = { 0.0f, v1, v2, 1.0f };

    const ImTextureID tid = reinterpret_cast<ImTextureID>(s.tex);
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            if (!draw_center && r == 1 && c == 1) continue;
            if (xs[c + 1] <= xs[c] + 0.01f || ys[r + 1] <= ys[r] + 0.01f) continue;
            dl->AddImage(tid,
                         ImVec2(xs[c], ys[r]),
                         ImVec2(xs[c + 1], ys[r + 1]),
                         ImVec2(us[c], vs[r]),
                         ImVec2(us[c + 1], vs[r + 1]),
                         tint);
        }
    }
}

void DrawNineSlice(ImDrawList* dl, AssetId id,
                   ImVec2 p0, ImVec2 p1,
                   float src_border_px, float dst_border_px,
                   ImU32 tint, bool draw_center) {
    DrawNineSliceXY(dl, id, p0, p1, src_border_px, src_border_px,
                    dst_border_px, dst_border_px, tint, draw_center);
}

void DrawPanelFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1,
                    ImU32 tint, float dst_border, float outset) {
    if (!dl || !HasAsset(AssetId::FramePanel)) return;
    dl->PushClipRectFullScreen();
    DrawNineSlice(dl, AssetId::FramePanel,
                  ImVec2(p0.x - outset, p0.y - outset),
                  ImVec2(p1.x + outset, p1.y + outset),
                  42.0f, dst_border, tint, false);
    dl->PopClipRect();
}

void DrawPillFrame(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint) {
    if (!dl || !HasAsset(AssetId::PillFrame)) return;
    const float h = p1.y - p0.y;
    const float dby = std::max(8.0f, std::min(16.0f, h * 0.34f));
    DrawNineSliceXY(dl, AssetId::PillFrame,
                    ImVec2(p0.x - 1.0f, p0.y - 1.0f),
                    ImVec2(p1.x + 1.0f, p1.y + 1.0f),
                    28.0f, 22.0f, dby * 1.15f, dby, tint, false);
}

void DrawBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float frac,
             ImU32 fill_col, ImU32 track_col, ImU32 frame_tint) {
    if (!dl) return;
    const float h = p1.y - p0.y;
    const float w = p1.x - p0.x;
    if (w <= 2.0f || h <= 2.0f) return;

    const float clamped = std::max(0.0f, std::min(1.0f, frac));
    const float pad_x = std::min(2.0f, w * 0.08f);
    const float pad_y = std::min(2.0f, h * 0.16f);

    dl->AddRectFilled(p0, p1, track_col, 2.0f);

    const float ix0 = p0.x + pad_x;
    const float iy0 = p0.y + pad_y;
    const float ix1 = p1.x - pad_x;
    const float iy1 = p1.y - pad_y;
    const float iw = ix1 - ix0;

    if (clamped > 0.0f && iw > 0.5f) {
        const float fx1 = ix0 + iw * clamped;
        if (ImTextureID ftex = GetTexture(AssetId::BarFill)) {
            dl->AddImage(ftex, ImVec2(ix0, iy0), ImVec2(fx1, iy1),
                         ImVec2(0.0f, 0.0f), ImVec2(clamped, 1.0f), fill_col);
        } else {
            dl->AddRectFilled(ImVec2(ix0, iy0), ImVec2(fx1, iy1), fill_col, 2.0f);
        }
    }

    if (HasAsset(AssetId::BarFrame)) {
        // bar_frame.png is 256x32 with pointed finial caps occupying [0..20] and [236..255].
        // Outset horizontally so the finials frame the slot cleanly without overlapping the fill!
        const float cap_out = std::max(4.0f, std::min(14.0f, h * 0.72f));
        const float dbx = cap_out * 1.15f;
        const float dby = std::max(2.0f, std::min(6.0f, h * 0.28f));
        DrawNineSliceXY(dl, AssetId::BarFrame,
                        ImVec2(p0.x - cap_out, p0.y - 1.5f),
                        ImVec2(p1.x + cap_out, p1.y + 1.5f),
                        24.0f, 8.0f, dbx, dby, frame_tint, false);
    } else {
        dl->AddRect(p0, p1, IM_COL32(205, 166, 86, 210), 2.5f, 0, 1.0f);
    }
}

void DrawRotatedQuad(ImDrawList* dl, AssetId id, ImVec2 center,
                     float half_size, float angle_rad, ImU32 tint) {
    if (!dl) return;
    ImTextureID tid = GetTexture(id);
    if (!tid) return;

    const float ca = std::cos(angle_rad);
    const float sa = std::sin(angle_rad);
    auto rot = [&](float x, float y) -> ImVec2 {
        return ImVec2(center.x + (x * ca - y * sa),
                      center.y + (x * sa + y * ca));
    };

    const ImVec2 c0 = rot(-half_size, -half_size);
    const ImVec2 c1 = rot( half_size, -half_size);
    const ImVec2 c2 = rot( half_size,  half_size);
    const ImVec2 c3 = rot(-half_size,  half_size);

    dl->AddImageQuad(tid, c0, c1, c2, c3,
                     ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f),
                     ImVec2(1.0f, 1.0f), ImVec2(0.0f, 1.0f),
                     tint);
}

void DrawMinimapBezel(ImDrawList* dl, ImVec2 center, float map_radius, ImU32 tint) {
    if (!dl) return;
    ImTextureID tid = GetTexture(AssetId::MinimapBezel);
    if (!tid) return;
    // Measured exact hole metrics of minimap_bezel.png (512x512):
    // inner hole center = (256.0, 281.5), inner hole radius = 174.0 px.
    const float scale = (map_radius + 1.5f) / 174.0f;
    const float x0 = center.x - 256.0f * scale;
    const float y0 = center.y - 281.5f * scale;
    const float x1 = x0 + 512.0f * scale;
    const float y1 = y0 + 512.0f * scale;
    dl->PushClipRectFullScreen();
    dl->AddImage(tid, ImVec2(x0, y0), ImVec2(x1, y1),
                 ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint);
    dl->PopClipRect();
}

namespace {

void ComputeCoverUVs(float rect_w, float rect_h, ImVec2& uv0, ImVec2& uv1) {
    if (rect_w <= 1.0f || rect_h <= 1.0f) {
        uv0 = ImVec2(0.0f, 0.0f);
        uv1 = ImVec2(1.0f, 1.0f);
        return;
    }
    if (rect_w >= rect_h) {
        const float span_v = std::max(0.28f, std::min(1.0f, rect_h / rect_w));
        uv0 = ImVec2(0.0f, 0.5f - span_v * 0.5f);
        uv1 = ImVec2(1.0f, 0.5f + span_v * 0.5f);
    } else {
        const float span_u = std::max(0.28f, std::min(1.0f, rect_w / rect_h));
        uv0 = ImVec2(0.5f - span_u * 0.5f, 0.0f);
        uv1 = ImVec2(0.5f + span_u * 0.5f, 1.0f);
    }
}

} // namespace

void DrawPanelBackground(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint) {
    if (!dl) return;
    ImTextureID tid = GetTexture(AssetId::PanelBgSapphire);
    if (!tid) return;

    const ImVec2 ip0(p0.x + 2.0f, p0.y + 2.0f);
    const ImVec2 ip1(p1.x - 2.0f, p1.y - 2.0f);
    const float rw = ip1.x - ip0.x;
    const float rh = ip1.y - ip0.y;
    if (rw <= 2.0f || rh <= 2.0f) return;

    ImVec2 uv0, uv1;
    ComputeCoverUVs(rw, rh, uv0, uv1);
    dl->AddImage(tid, ip0, ip1, uv0, uv1, tint);

    // Subtle crystalline top specular rim and inner recessed lapis bevel.
    dl->AddLine(ImVec2(ip0.x + 6.0f, ip0.y + 1.5f),
                ImVec2(ip1.x - 6.0f, ip0.y + 1.5f),
                IM_COL32(145, 228, 255, 48), 1.0f);
    dl->AddRect(ip0, ip1, IM_COL32(8, 14, 30, 120), 2.0f, 0, 1.0f);
}

void DrawGemSheen(ImDrawList* dl, ImVec2 p0, ImVec2 p1, ImU32 tint) {
    if (!dl) return;
    ImTextureID tid = GetTexture(AssetId::GemFacets);
    if (!tid) return;

    const float rw = p1.x - p0.x;
    const float rh = p1.y - p0.y;
    if (rw <= 2.0f || rh <= 2.0f) return;

    // Sample a wider band of the brilliant-cut prism so diagonal facets remain crisp on wide pills.
    ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
    if (rw >= rh) {
        const float span_v = std::max(0.55f, std::min(1.0f, rh / rw));
        uv0 = ImVec2(0.0f, 0.5f - span_v * 0.5f);
        uv1 = ImVec2(1.0f, 0.5f + span_v * 0.5f);
    } else {
        const float span_u = std::max(0.55f, std::min(1.0f, rw / rh));
        uv0 = ImVec2(0.5f - span_u * 0.5f, 0.0f);
        uv1 = ImVec2(0.5f + span_u * 0.5f, 1.0f);
    }
    dl->AddImage(tid, p0, p1, uv0, uv1, tint);
}

} // namespace ui_assets
