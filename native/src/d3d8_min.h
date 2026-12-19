#pragma once
// Minimal Direct3D 8.1 x86 COM definitions for QuetzUI (Windows 11 SDK omits d3d8.h).
// Exact 97-slot IDirect3DDevice8 vtable layout and 19-slot IDirect3DTexture8 layout.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <unknwn.h>
#include <cstdint>

typedef DWORD D3DCOLOR;

#define D3D_OK S_OK

#define D3DFVF_XYZ     0x002
#define D3DFVF_DIFFUSE 0x040
#define D3DFVF_TEX1    0x100

struct D3DMATRIX {
    union {
        struct {
            float _11, _12, _13, _14;
            float _21, _22, _23, _24;
            float _31, _32, _33, _34;
            float _41, _42, _43, _44;
        };
        float m[4][4];
    };
};

struct D3DVIEWPORT8 {
    DWORD X;
    DWORD Y;
    DWORD Width;
    DWORD Height;
    float MinZ;
    float MaxZ;
};

struct D3DDEVICE_CREATION_PARAMETERS {
    UINT       AdapterOrdinal;
    DWORD      DeviceType;
    HWND       hFocusWindow;
    DWORD      BehaviorFlags;
};

struct D3DLOCKED_RECT {
    INT   Pitch;
    void* pBits;
};

struct D3DPRESENT_PARAMETERS;
struct D3DSURFACE_DESC;
struct D3DCAPS8;
struct D3DDISPLAYMODE;
struct D3DRASTER_STATUS;
struct D3DGAMMARAMP;
struct D3DMATERIAL8;
struct D3DLIGHT8;
struct D3DCLIPSTATUS8;
struct D3DRECTPATCH_INFO;
struct D3DTRIPATCH_INFO;
struct IDirect3D8;
struct IDirect3DSwapChain8;
struct IDirect3DSurface8;
struct IDirect3DVolumeTexture8;
struct IDirect3DCubeTexture8;
struct IDirect3DVertexBuffer8;
struct IDirect3DIndexBuffer8;

enum D3DFORMAT : DWORD {
    D3DFMT_UNKNOWN  = 0,
    D3DFMT_A8R8G8B8 = 21,
    D3DFMT_X8R8G8B8 = 22,
    D3DFMT_INDEX16  = 101,
    D3DFMT_INDEX32  = 102,
};

enum D3DPOOL : DWORD {
    D3DPOOL_DEFAULT   = 0,
    D3DPOOL_MANAGED   = 1,
    D3DPOOL_SYSTEMMEM = 2,
    D3DPOOL_SCRATCH   = 3,
};

enum D3DPRIMITIVETYPE : DWORD {
    D3DPT_POINTLIST     = 1,
    D3DPT_LINELIST      = 2,
    D3DPT_LINESTRIP     = 3,
    D3DPT_TRIANGLELIST  = 4,
    D3DPT_TRIANGLESTRIP = 5,
    D3DPT_TRIANGLEFAN   = 6,
};

enum D3DTRANSFORMSTATETYPE : DWORD {
    D3DTS_VIEW       = 2,
    D3DTS_PROJECTION = 3,
    D3DTS_WORLD      = 256,
};

enum D3DRENDERSTATETYPE : DWORD {
    D3DRS_ZENABLE          = 7,
    D3DRS_FILLMODE         = 8,
    D3DRS_SHADEMODE        = 9,
    D3DRS_ZWRITEENABLE     = 14,
    D3DRS_ALPHATESTENABLE  = 15,
    D3DRS_SRCBLEND         = 19,
    D3DRS_DESTBLEND        = 20,
    D3DRS_CULLMODE         = 22,
    D3DRS_ALPHABLENDENABLE = 27,
    D3DRS_FOGENABLE        = 28,
    D3DRS_SPECULARENABLE   = 29,
    D3DRS_STENCILENABLE    = 52,
    D3DRS_CLIPPING         = 136,
    D3DRS_LIGHTING         = 137,
    D3DRS_COLORVERTEX      = 141,
};

enum D3DTEXTURESTAGESTATETYPE : DWORD {
    D3DTSS_COLOROP               = 1,
    D3DTSS_COLORARG1             = 2,
    D3DTSS_COLORARG2             = 3,
    D3DTSS_ALPHAOP               = 4,
    D3DTSS_ALPHAARG1             = 5,
    D3DTSS_ALPHAARG2             = 6,
    D3DTSS_TEXCOORDINDEX         = 11,
    D3DTSS_ADDRESSU              = 13,
    D3DTSS_ADDRESSV              = 14,
    D3DTSS_MAGFILTER             = 16,
    D3DTSS_MINFILTER             = 17,
    D3DTSS_MIPFILTER             = 18,
    D3DTSS_TEXTURETRANSFORMFLAGS = 24,
};

enum D3DFILLMODE : DWORD {
    D3DFILL_SOLID = 3,
};

enum D3DSHADEMODE : DWORD {
    D3DSHADE_GOURAUD = 2,
};

enum D3DCULL : DWORD {
    D3DCULL_NONE = 1,
};

enum D3DBLEND : DWORD {
    D3DBLEND_SRCALPHA    = 5,
    D3DBLEND_INVSRCALPHA = 6,
};

enum D3DTEXTUREOP : DWORD {
    D3DTOP_DISABLE  = 1,
    D3DTOP_MODULATE = 4,
};

enum D3DTEXTUREFILTERTYPE : DWORD {
    D3DTEXF_NONE   = 0,
    D3DTEXF_POINT  = 1,
    D3DTEXF_LINEAR = 2,
};

enum D3DTEXTUREADDRESS : DWORD {
    D3DTADDRESS_CLAMP = 3,
};

enum D3DTEXTURETRANSFORMFLAGS : DWORD {
    D3DTTFF_DISABLE = 0,
};

#define D3DTA_DIFFUSE 0x00000000
#define D3DTA_TEXTURE 0x00000002

// IDirect3DResource8 (slots 0..10), IDirect3DBaseTexture8 (slots 0..13), IDirect3DTexture8 (slots 0..18)
struct IDirect3DBaseTexture8 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetDevice(struct IDirect3DDevice8** ppDevice) = 0;       // 3
    virtual HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID refguid, const void* pData, DWORD SizeOfData, DWORD Flags) = 0; // 4
    virtual HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) = 0; // 5
    virtual HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID refguid) = 0;                    // 6
    virtual DWORD   STDMETHODCALLTYPE SetPriority(DWORD PriorityNew) = 0;                      // 7
    virtual DWORD   STDMETHODCALLTYPE GetPriority() = 0;                                       // 8
    virtual void    STDMETHODCALLTYPE PreLoad() = 0;                                           // 9
    virtual DWORD   STDMETHODCALLTYPE GetType() = 0;                                           // 10
    virtual DWORD   STDMETHODCALLTYPE SetLOD(DWORD LODNew) = 0;                                // 11
    virtual DWORD   STDMETHODCALLTYPE GetLOD() = 0;                                            // 12
    virtual DWORD   STDMETHODCALLTYPE GetLevelCount() = 0;                                     // 13
};

struct IDirect3DTexture8 : public IDirect3DBaseTexture8 {
    virtual HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT Level, D3DSURFACE_DESC* pDesc) = 0;    // 14
    virtual HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT Level, IDirect3DSurface8** ppSurfaceLevel) = 0; // 15
    virtual HRESULT STDMETHODCALLTYPE LockRect(UINT Level, D3DLOCKED_RECT* pLockedRect, const RECT* pRect, DWORD Flags) = 0; // 16
    virtual HRESULT STDMETHODCALLTYPE UnlockRect(UINT Level) = 0;                              // 17
    virtual HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT* pDirtyRect) = 0;                // 18
};

// Exact 97-slot IDirect3DDevice8 vtable (indices 0..96)
struct IDirect3DDevice8 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE TestCooperativeLevel() = 0;                              // 3
    virtual UINT    STDMETHODCALLTYPE GetAvailableTextureMem() = 0;                            // 4
    virtual HRESULT STDMETHODCALLTYPE ResourceManagerDiscardBytes(DWORD Bytes) = 0;            // 5
    virtual HRESULT STDMETHODCALLTYPE GetDirect3D(IDirect3D8** ppD3D8) = 0;                    // 6
    virtual HRESULT STDMETHODCALLTYPE GetDeviceCaps(D3DCAPS8* pCaps) = 0;                      // 7
    virtual HRESULT STDMETHODCALLTYPE GetDisplayMode(D3DDISPLAYMODE* pMode) = 0;               // 8
    virtual HRESULT STDMETHODCALLTYPE GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* pParameters) = 0; // 9
    virtual HRESULT STDMETHODCALLTYPE SetCursorProperties(UINT XHotSpot, UINT YHotSpot, IDirect3DSurface8* pCursorBitmap) = 0; // 10
    virtual void    STDMETHODCALLTYPE SetCursorPosition(int X, int Y, DWORD Flags) = 0;        // 11
    virtual BOOL    STDMETHODCALLTYPE ShowCursor(BOOL bShow) = 0;                              // 12
    virtual HRESULT STDMETHODCALLTYPE CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS* pPresentationParameters, IDirect3DSwapChain8** pSwapChain) = 0; // 13
    virtual HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS* pPresentationParameters) = 0; // 14
    virtual HRESULT STDMETHODCALLTYPE Present(const RECT* pSourceRect, const RECT* pDestRect, HWND hDestWindowOverride, const RGNDATA* pDirtyRegion) = 0; // 15
    virtual HRESULT STDMETHODCALLTYPE GetBackBuffer(UINT BackBuffer, DWORD Type, IDirect3DSurface8** ppBackBuffer) = 0; // 16
    virtual HRESULT STDMETHODCALLTYPE GetRasterStatus(D3DRASTER_STATUS* pRasterStatus) = 0;    // 17
    virtual void    STDMETHODCALLTYPE SetGammaRamp(DWORD Flags, const D3DGAMMARAMP* pRamp) = 0;// 18
    virtual void    STDMETHODCALLTYPE GetGammaRamp(D3DGAMMARAMP* pRamp) = 0;                   // 19
    virtual HRESULT STDMETHODCALLTYPE CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture8** ppTexture) = 0; // 20
    virtual HRESULT STDMETHODCALLTYPE CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DVolumeTexture8** ppVolumeTexture) = 0; // 21
    virtual HRESULT STDMETHODCALLTYPE CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DCubeTexture8** ppCubeTexture) = 0; // 22
    virtual HRESULT STDMETHODCALLTYPE CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer8** ppVertexBuffer) = 0; // 23
    virtual HRESULT STDMETHODCALLTYPE CreateIndexBuffer(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer8** ppIndexBuffer) = 0; // 24
    virtual HRESULT STDMETHODCALLTYPE CreateRenderTarget(UINT Width, UINT Height, D3DFORMAT Format, DWORD MultiSample, BOOL Lockable, IDirect3DSurface8** ppSurface) = 0; // 25
    virtual HRESULT STDMETHODCALLTYPE CreateDepthStencilSurface(UINT Width, UINT Height, D3DFORMAT Format, DWORD MultiSample, IDirect3DSurface8** ppSurface) = 0; // 26
    virtual HRESULT STDMETHODCALLTYPE CreateImageSurface(UINT Width, UINT Height, D3DFORMAT Format, IDirect3DSurface8** ppSurface) = 0; // 27
    virtual HRESULT STDMETHODCALLTYPE CopyRects(IDirect3DSurface8* pSourceSurface, const RECT* pSourceRectsArray, UINT cRects, IDirect3DSurface8* pDestinationSurface, const POINT* pDestPointsArray) = 0; // 28
    virtual HRESULT STDMETHODCALLTYPE UpdateTexture(IDirect3DBaseTexture8* pSourceTexture, IDirect3DBaseTexture8* pDestinationTexture) = 0; // 29
    virtual HRESULT STDMETHODCALLTYPE GetFrontBuffer(IDirect3DSurface8* pDestSurface) = 0;     // 30
    virtual HRESULT STDMETHODCALLTYPE SetRenderTarget(IDirect3DSurface8* pRenderTarget, IDirect3DSurface8* pNewZStencil) = 0; // 31
    virtual HRESULT STDMETHODCALLTYPE GetRenderTarget(IDirect3DSurface8** ppRenderTarget) = 0; // 32
    virtual HRESULT STDMETHODCALLTYPE GetDepthStencilSurface(IDirect3DSurface8** ppZStencilSurface) = 0; // 33
    virtual HRESULT STDMETHODCALLTYPE BeginScene() = 0;                                        // 34
    virtual HRESULT STDMETHODCALLTYPE EndScene() = 0;                                          // 35
    virtual HRESULT STDMETHODCALLTYPE Clear(DWORD Count, const void* pRects, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil) = 0; // 36
    virtual HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix) = 0; // 37
    virtual HRESULT STDMETHODCALLTYPE GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix) = 0; // 38
    virtual HRESULT STDMETHODCALLTYPE MultiplyTransform(D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix) = 0; // 39
    virtual HRESULT STDMETHODCALLTYPE SetViewport(const D3DVIEWPORT8* pViewport) = 0;          // 40
    virtual HRESULT STDMETHODCALLTYPE GetViewport(D3DVIEWPORT8* pViewport) = 0;                // 41
    virtual HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL8* pMaterial) = 0;          // 42
    virtual HRESULT STDMETHODCALLTYPE GetMaterial(D3DMATERIAL8* pMaterial) = 0;                // 43
    virtual HRESULT STDMETHODCALLTYPE SetLight(DWORD Index, const D3DLIGHT8* pLight) = 0;      // 44
    virtual HRESULT STDMETHODCALLTYPE GetLight(DWORD Index, D3DLIGHT8* pLight) = 0;            // 45
    virtual HRESULT STDMETHODCALLTYPE LightEnable(DWORD Index, BOOL Enable) = 0;               // 46
    virtual HRESULT STDMETHODCALLTYPE GetLightEnable(DWORD Index, BOOL* pEnable) = 0;          // 47
    virtual HRESULT STDMETHODCALLTYPE SetClipPlane(DWORD Index, const float* pPlane) = 0;      // 48
    virtual HRESULT STDMETHODCALLTYPE GetClipPlane(DWORD Index, float* pPlane) = 0;            // 49
    virtual HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE State, DWORD Value) = 0; // 50
    virtual HRESULT STDMETHODCALLTYPE GetRenderState(D3DRENDERSTATETYPE State, DWORD* pValue) = 0; // 51
    virtual HRESULT STDMETHODCALLTYPE BeginStateBlock() = 0;                                   // 52
    virtual HRESULT STDMETHODCALLTYPE EndStateBlock(DWORD* pToken) = 0;                        // 53
    virtual HRESULT STDMETHODCALLTYPE ApplyStateBlock(DWORD Token) = 0;                        // 54
    virtual HRESULT STDMETHODCALLTYPE CaptureStateBlock(DWORD Token) = 0;                      // 55
    virtual HRESULT STDMETHODCALLTYPE DeleteStateBlock(DWORD Token) = 0;                       // 56
    virtual HRESULT STDMETHODCALLTYPE CreateStateBlock(DWORD Type, DWORD* pToken) = 0;         // 57
    virtual HRESULT STDMETHODCALLTYPE SetClipStatus(const D3DCLIPSTATUS8* pClipStatus) = 0;    // 58
    virtual HRESULT STDMETHODCALLTYPE GetClipStatus(D3DCLIPSTATUS8* pClipStatus) = 0;          // 59
    virtual HRESULT STDMETHODCALLTYPE GetTexture(DWORD Stage, IDirect3DBaseTexture8** ppTexture) = 0; // 60
    virtual HRESULT STDMETHODCALLTYPE SetTexture(DWORD Stage, IDirect3DBaseTexture8* pTexture) = 0; // 61
    virtual HRESULT STDMETHODCALLTYPE GetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue) = 0; // 62
    virtual HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value) = 0; // 63
    virtual HRESULT STDMETHODCALLTYPE ValidateDevice(DWORD* pNumPasses) = 0;                   // 64
    virtual HRESULT STDMETHODCALLTYPE GetInfo(DWORD DevInfoID, void* pDevInfoStruct, DWORD DevInfoStructSize) = 0; // 65
    virtual HRESULT STDMETHODCALLTYPE SetPaletteEntries(UINT PaletteNumber, const PALETTEENTRY* pEntries) = 0; // 66
    virtual HRESULT STDMETHODCALLTYPE GetPaletteEntries(UINT PaletteNumber, PALETTEENTRY* pEntries) = 0; // 67
    virtual HRESULT STDMETHODCALLTYPE SetCurrentTexturePalette(UINT PaletteNumber) = 0;        // 68
    virtual HRESULT STDMETHODCALLTYPE GetCurrentTexturePalette(UINT* PaletteNumber) = 0;       // 69
    virtual HRESULT STDMETHODCALLTYPE DrawPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) = 0; // 70
    virtual HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT minIndex, UINT NumVertices, UINT startIndex, UINT primCount) = 0; // 71
    virtual HRESULT STDMETHODCALLTYPE DrawPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT PrimitiveCount, const void* pVertexStreamZeroData, UINT VertexStreamZeroStride) = 0; // 72
    virtual HRESULT STDMETHODCALLTYPE DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertexIndices, UINT PrimitiveCount, const void* pIndexData, D3DFORMAT IndexDataFormat, const void* pVertexStreamZeroData, UINT VertexStreamZeroStride) = 0; // 73
    virtual HRESULT STDMETHODCALLTYPE ProcessVertices(UINT SrcStartIndex, UINT DestIndex, UINT VertexCount, IDirect3DVertexBuffer8* pDestBuffer, DWORD Flags) = 0; // 74
    virtual HRESULT STDMETHODCALLTYPE CreateVertexShader(const DWORD* pDeclaration, const DWORD* pFunction, DWORD* pHandle, DWORD Usage) = 0; // 75
    virtual HRESULT STDMETHODCALLTYPE SetVertexShader(DWORD Handle) = 0;                       // 76
    virtual HRESULT STDMETHODCALLTYPE GetVertexShader(DWORD* pHandle) = 0;                     // 77
    virtual HRESULT STDMETHODCALLTYPE DeleteVertexShader(DWORD Handle) = 0;                    // 78
    virtual HRESULT STDMETHODCALLTYPE SetVertexShaderConstant(DWORD Register, const void* pConstantData, DWORD ConstantCount) = 0; // 79
    virtual HRESULT STDMETHODCALLTYPE GetVertexShaderConstant(DWORD Register, void* pConstantData, DWORD ConstantCount) = 0; // 80
    virtual HRESULT STDMETHODCALLTYPE GetVertexShaderDeclaration(DWORD Handle, void* pData, DWORD* pSizeOfData) = 0; // 81
    virtual HRESULT STDMETHODCALLTYPE GetVertexShaderFunction(DWORD Handle, void* pData, DWORD* pSizeOfData) = 0; // 82
    virtual HRESULT STDMETHODCALLTYPE SetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer8* pStreamData, UINT Stride) = 0; // 83
    virtual HRESULT STDMETHODCALLTYPE GetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer8** ppStreamData, UINT* pStride) = 0; // 84
    virtual HRESULT STDMETHODCALLTYPE SetIndices(IDirect3DIndexBuffer8* pIndexData, UINT BaseVertexIndex) = 0; // 85
    virtual HRESULT STDMETHODCALLTYPE GetIndices(IDirect3DIndexBuffer8** ppIndexData, UINT* pBaseVertexIndex) = 0; // 86
    virtual HRESULT STDMETHODCALLTYPE CreatePixelShader(const DWORD* pFunction, DWORD* pHandle) = 0; // 87
    virtual HRESULT STDMETHODCALLTYPE SetPixelShader(DWORD Handle) = 0;                        // 88
    virtual HRESULT STDMETHODCALLTYPE GetPixelShader(DWORD* pHandle) = 0;                      // 89
    virtual HRESULT STDMETHODCALLTYPE DeletePixelShader(DWORD Handle) = 0;                     // 90
    virtual HRESULT STDMETHODCALLTYPE SetPixelShaderConstant(DWORD Register, const void* pConstantData, DWORD ConstantCount) = 0; // 91
    virtual HRESULT STDMETHODCALLTYPE GetPixelShaderConstant(DWORD Register, void* pConstantData, DWORD ConstantCount) = 0; // 92
    virtual HRESULT STDMETHODCALLTYPE GetPixelShaderFunction(DWORD Handle, void* pData, DWORD* pSizeOfData) = 0; // 93
    virtual HRESULT STDMETHODCALLTYPE DrawRectPatch(UINT Handle, const float* pNumSegs, const D3DRECTPATCH_INFO* pRectPatchInfo) = 0; // 94
    virtual HRESULT STDMETHODCALLTYPE DrawTriPatch(UINT Handle, const float* pNumSegs, const D3DTRIPATCH_INFO* pTriPatchInfo) = 0; // 95
    virtual HRESULT STDMETHODCALLTYPE DeletePatch(UINT Handle) = 0;                            // 96
};

static_assert(sizeof(D3DMATRIX) == 64, "D3DMATRIX must be 64 bytes");
static_assert(sizeof(D3DVIEWPORT8) == 24, "D3DVIEWPORT8 must be 24 bytes");
static_assert(sizeof(D3DLOCKED_RECT) == 8, "D3DLOCKED_RECT must be 8 bytes");
