#include "imgui_impl_dx8.h"
#include "d3d8_min.h"
#include "imgui.h"

#include <cstring>
#include <vector>

static_assert(sizeof(ImDrawIdx) == 2, "QuetzUI DX8 backend expects 16-bit ImDrawIdx");

namespace {

struct CustomVertex {
    float pos[3];
    D3DCOLOR col;
    float uv[2];
};

constexpr DWORD kCustomFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX1;

struct DX8BackendData {
    IDirect3DDevice8* device = nullptr;
    IDirect3DTexture8* font_texture = nullptr;
    std::vector<CustomVertex> vtx_scratch;
};

DX8BackendData g_bd;

inline D3DCOLOR SwizzleRGBAtoBGRA(ImU32 col) {
    // ImGui color is 0xAABBGGRR (R in low byte); D3D8 DIFFUSE is 0xAARRGGBB (B in low byte).
    return ((col & 0xFF00FF00u) |
            ((col & 0x00FF0000u) >> 16) |
            ((col & 0x000000FFu) << 16));
}

struct SavedRenderState {
    D3DVIEWPORT8 viewport{};
    D3DMATRIX mat_world{};
    D3DMATRIX mat_view{};
    D3DMATRIX mat_proj{};
    DWORD vertex_shader = 0;
    DWORD pixel_shader = 0;
    IDirect3DBaseTexture8* texture0 = nullptr;

    struct RS { D3DRENDERSTATETYPE state; DWORD value; };
    struct TSS { D3DTEXTURESTAGESTATETYPE state; DWORD value; };

    RS rs[15] = {
        { D3DRS_ZENABLE, 0 },
        { D3DRS_ZWRITEENABLE, 0 },
        { D3DRS_ALPHABLENDENABLE, 0 },
        { D3DRS_SRCBLEND, 0 },
        { D3DRS_DESTBLEND, 0 },
        { D3DRS_ALPHATESTENABLE, 0 },
        { D3DRS_CULLMODE, 0 },
        { D3DRS_FILLMODE, 0 },
        { D3DRS_SHADEMODE, 0 },
        { D3DRS_LIGHTING, 0 },
        { D3DRS_FOGENABLE, 0 },
        { D3DRS_SPECULARENABLE, 0 },
        { D3DRS_CLIPPING, 0 },
        { D3DRS_COLORVERTEX, 0 },
        { D3DRS_STENCILENABLE, 0 },
    };

    TSS tss[13] = {
        { D3DTSS_COLOROP, 0 },
        { D3DTSS_COLORARG1, 0 },
        { D3DTSS_COLORARG2, 0 },
        { D3DTSS_ALPHAOP, 0 },
        { D3DTSS_ALPHAARG1, 0 },
        { D3DTSS_ALPHAARG2, 0 },
        { D3DTSS_MINFILTER, 0 },
        { D3DTSS_MAGFILTER, 0 },
        { D3DTSS_MIPFILTER, 0 },
        { D3DTSS_ADDRESSU, 0 },
        { D3DTSS_ADDRESSV, 0 },
        { D3DTSS_TEXCOORDINDEX, 0 },
        { D3DTSS_TEXTURETRANSFORMFLAGS, 0 },
    };

    DWORD tss1_colorop = 0;
    DWORD tss1_alphaop = 0;

    void Save(IDirect3DDevice8* dev) {
        dev->GetViewport(&viewport);
        dev->GetTransform(D3DTS_WORLD, &mat_world);
        dev->GetTransform(D3DTS_VIEW, &mat_view);
        dev->GetTransform(D3DTS_PROJECTION, &mat_proj);
        dev->GetVertexShader(&vertex_shader);
        dev->GetPixelShader(&pixel_shader);
        dev->GetTexture(0, &texture0);
        for (auto& r : rs) dev->GetRenderState(r.state, &r.value);
        for (auto& t : tss) dev->GetTextureStageState(0, t.state, &t.value);
        dev->GetTextureStageState(1, D3DTSS_COLOROP, &tss1_colorop);
        dev->GetTextureStageState(1, D3DTSS_ALPHAOP, &tss1_alphaop);
    }

    void Restore(IDirect3DDevice8* dev) {
        dev->SetViewport(&viewport);
        dev->SetTransform(D3DTS_WORLD, &mat_world);
        dev->SetTransform(D3DTS_VIEW, &mat_view);
        dev->SetTransform(D3DTS_PROJECTION, &mat_proj);
        dev->SetVertexShader(vertex_shader);
        dev->SetPixelShader(pixel_shader);
        dev->SetTexture(0, texture0);
        if (texture0) {
            texture0->Release();
            texture0 = nullptr;
        }
        for (const auto& r : rs) dev->SetRenderState(r.state, r.value);
        for (const auto& t : tss) dev->SetTextureStageState(0, t.state, t.value);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, tss1_colorop);
        dev->SetTextureStageState(1, D3DTSS_ALPHAOP, tss1_alphaop);
    }
};

static D3DMATRIX MakeIdentityMatrix() {
    D3DMATRIX m{};
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    return m;
}

static D3DMATRIX MakeOrthoMatrix(float l, float r, float t, float b) {
    D3DMATRIX m{};
    m._11 = 2.0f / (r - l);
    m._22 = 2.0f / (t - b);
    m._33 = 0.5f;
    m._41 = (l + r) / (l - r);
    m._42 = (t + b) / (b - t);
    m._43 = 0.5f;
    m._44 = 1.0f;
    return m;
}

static void SetupRenderState(IDirect3DDevice8* dev) {
    const D3DMATRIX identity = MakeIdentityMatrix();
    dev->SetTransform(D3DTS_WORLD, &identity);
    dev->SetTransform(D3DTS_VIEW, &identity);

    dev->SetPixelShader(0);
    dev->SetVertexShader(kCustomFVF);

    dev->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    dev->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    dev->SetRenderState(D3DRS_ZENABLE, FALSE);
    dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetRenderState(D3DRS_LIGHTING, FALSE);
    dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
    dev->SetRenderState(D3DRS_SPECULARENABLE, FALSE);
    dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    dev->SetRenderState(D3DRS_CLIPPING, TRUE);
    dev->SetRenderState(D3DRS_COLORVERTEX, TRUE);

    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    dev->SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    dev->SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);

    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
}

} // namespace

bool ImGui_ImplDX8_Init(IDirect3DDevice8* device) {
    if (!device) return false;
    g_bd.device = device;
    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "imgui_impl_dx8_quetz";
    return true;
}

void ImGui_ImplDX8_Shutdown() {
    ImGui_ImplDX8_InvalidateDeviceObjects();
    g_bd.vtx_scratch.clear();
    g_bd.vtx_scratch.shrink_to_fit();
    g_bd.device = nullptr;
}

void ImGui_ImplDX8_InvalidateDeviceObjects() {
    if (g_bd.font_texture) {
        g_bd.font_texture->Release();
        g_bd.font_texture = nullptr;
        if (ImGui::GetCurrentContext()) {
            ImGui::GetIO().Fonts->SetTexID(0);
        }
    }
}

bool ImGui_ImplDX8_CreateDeviceObjects() {
    if (!g_bd.device) return false;
    ImGui_ImplDX8_InvalidateDeviceObjects();

    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0, bytes_per_pixel = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height, &bytes_per_pixel);
    if (!pixels || width <= 0 || height <= 0) return false;

    IDirect3DTexture8* tex = nullptr;
    HRESULT hr = g_bd.device->CreateTexture(
        static_cast<UINT>(width),
        static_cast<UINT>(height),
        1,
        0,
        D3DFMT_A8R8G8B8,
        D3DPOOL_MANAGED,
        &tex);
    if (FAILED(hr) || !tex) return false;

    D3DLOCKED_RECT locked{};
    if (FAILED(tex->LockRect(0, &locked, nullptr, 0))) {
        tex->Release();
        return false;
    }

    for (int y = 0; y < height; ++y) {
        const unsigned char* src = pixels + static_cast<size_t>(y) * width * 4;
        auto* dst = reinterpret_cast<DWORD*>(reinterpret_cast<unsigned char*>(locked.pBits) + y * locked.Pitch);
        for (int x = 0; x < width; ++x) {
            const unsigned char r = src[x * 4 + 0];
            const unsigned char g = src[x * 4 + 1];
            const unsigned char b = src[x * 4 + 2];
            const unsigned char a = src[x * 4 + 3];
            dst[x] = (static_cast<DWORD>(a) << 24) |
                     (static_cast<DWORD>(r) << 16) |
                     (static_cast<DWORD>(g) << 8) |
                     static_cast<DWORD>(b);
        }
    }

    tex->UnlockRect(0);
    g_bd.font_texture = tex;
    io.Fonts->SetTexID(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(tex)));
    return true;
}

void ImGui_ImplDX8_NewFrame() {
    if (!g_bd.font_texture) {
        ImGui_ImplDX8_CreateDeviceObjects();
    }
}

void ImGui_ImplDX8_RenderDrawData(ImDrawData* draw_data) {
    if (!g_bd.device || !draw_data) return;
    if (draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f) return;
    if (draw_data->CmdListsCount == 0) return;

    const float fb_w = draw_data->DisplaySize.x * draw_data->FramebufferScale.x;
    const float fb_h = draw_data->DisplaySize.y * draw_data->FramebufferScale.y;
    if (fb_w <= 0.0f || fb_h <= 0.0f) return;

    SavedRenderState saved{};
    saved.Save(g_bd.device);
    SetupRenderState(g_bd.device);

    const ImVec2 clip_off = draw_data->DisplayPos;
    const ImVec2 clip_scale = draw_data->FramebufferScale;

    for (int n = 0; n < draw_data->CmdListsCount; ++n) {
        const ImDrawList* cmd_list = draw_data->CmdLists[n];
        const int vtx_count = cmd_list->VtxBuffer.Size;
        if (vtx_count == 0 || cmd_list->IdxBuffer.Size == 0) continue;

        if (static_cast<int>(g_bd.vtx_scratch.size()) < vtx_count) {
            g_bd.vtx_scratch.resize(static_cast<size_t>(vtx_count));
        }

        const ImDrawVert* src_vtx = cmd_list->VtxBuffer.Data;
        CustomVertex* dst_vtx = g_bd.vtx_scratch.data();
        for (int i = 0; i < vtx_count; ++i) {
            dst_vtx[i].pos[0] = src_vtx[i].pos.x;
            dst_vtx[i].pos[1] = src_vtx[i].pos.y;
            dst_vtx[i].pos[2] = 0.0f;
            dst_vtx[i].col = SwizzleRGBAtoBGRA(src_vtx[i].col);
            dst_vtx[i].uv[0] = src_vtx[i].uv.x;
            dst_vtx[i].uv[1] = src_vtx[i].uv.y;
        }

        const ImDrawIdx* idx_buf = cmd_list->IdxBuffer.Data;

        for (int cmd_i = 0; cmd_i < cmd_list->CmdBuffer.Size; ++cmd_i) {
            const ImDrawCmd* pcmd = &cmd_list->CmdBuffer[cmd_i];
            if (pcmd->UserCallback) {
                if (pcmd->UserCallback == ImDrawCallback_ResetRenderState) {
                    SetupRenderState(g_bd.device);
                } else {
                    pcmd->UserCallback(cmd_list, pcmd);
                }
                continue;
            }

            ImVec2 clip_min(
                (pcmd->ClipRect.x - clip_off.x) * clip_scale.x,
                (pcmd->ClipRect.y - clip_off.y) * clip_scale.y);
            ImVec2 clip_max(
                (pcmd->ClipRect.z - clip_off.x) * clip_scale.x,
                (pcmd->ClipRect.w - clip_off.y) * clip_scale.y);

            if (clip_min.x < 0.0f) clip_min.x = 0.0f;
            if (clip_min.y < 0.0f) clip_min.y = 0.0f;
            if (clip_max.x > fb_w) clip_max.x = fb_w;
            if (clip_max.y > fb_h) clip_max.y = fb_h;
            if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y) continue;

            // D3D8 has no SetScissorRect: emulate clipping by matching viewport + ortho projection.
            D3DVIEWPORT8 vp{};
            vp.X = static_cast<DWORD>(clip_min.x);
            vp.Y = static_cast<DWORD>(clip_min.y);
            vp.Width = static_cast<DWORD>(clip_max.x - clip_min.x);
            vp.Height = static_cast<DWORD>(clip_max.y - clip_min.y);
            vp.MinZ = 0.0f;
            vp.MaxZ = 1.0f;
            if (vp.Width == 0 || vp.Height == 0) continue;

            const float l = static_cast<float>(vp.X) + 0.5f;
            const float r = static_cast<float>(vp.X + vp.Width) + 0.5f;
            const float t = static_cast<float>(vp.Y) + 0.5f;
            const float b = static_cast<float>(vp.Y + vp.Height) + 0.5f;
            const D3DMATRIX mat_proj = MakeOrthoMatrix(l, r, t, b);

            g_bd.device->SetViewport(&vp);
            g_bd.device->SetTransform(D3DTS_PROJECTION, &mat_proj);

            auto* tex = reinterpret_cast<IDirect3DTexture8*>(static_cast<uintptr_t>(pcmd->GetTexID()));
            g_bd.device->SetTexture(0, tex);

            g_bd.device->DrawIndexedPrimitiveUP(
                D3DPT_TRIANGLELIST,
                0,
                static_cast<UINT>(vtx_count - static_cast<int>(pcmd->VtxOffset)),
                pcmd->ElemCount / 3,
                idx_buf + pcmd->IdxOffset,
                D3DFMT_INDEX16,
                dst_vtx + pcmd->VtxOffset,
                sizeof(CustomVertex));
        }
    }

    saved.Restore(g_bd.device);
}
