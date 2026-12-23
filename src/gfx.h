#pragma once
#include <array>
#include <future>
#include "common.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;

struct RectInst {          // treemap tile with van Wijk cushion
    float x0, y0, x1, y1;
    float s1x, s2x, s1y, s2y;  // cushion coefficients in tile-local pixels
    uint32_t color;            // 0xRRGGBB
    uint32_t ext;
    uint32_t node;
    uint32_t pad;
};
static_assert(sizeof(RectInst) == 48, "rect");

struct ArcInst {           // sunburst ring segment (screen angles: 0 at top, clockwise, radians)
    float bx0, by0, bx1, by1;  // screen bounding box
    float cx, cy, r0, r1;
    float a0, a1;
    uint32_t color;
    uint32_t flags;            // 16 selected, 32 hovered, 64 file
};
static_assert(sizeof(ArcInst) == 48, "arc");

struct BoxInst {           // 3D city block (world units, Z up)
    float x0, y0, z0, x1, y1, z1;
    uint32_t color;
    uint32_t flags;            // 16 selected, 32 hovered, 64 slab (folder terrace)
};
static_assert(sizeof(BoxInst) == 32, "box");

struct SegInst {           // tapered capsule: a branch of the L-tree (screen pixels)
    float x0, y0, x1, y1;
    float r0, r1;
    uint32_t color;
    uint32_t flags;            // 16 selected, 32 hovered, 128 flat line (bits 8-15: opacity)
};
static_assert(sizeof(SegInst) == 32, "seg");

struct TriInst {           // one facet of a stained-glass cell: centre a, edge b-c (screen pixels)
    float ax, ay, bx, by, cx, cy;
    float h, size;             // distance from the centre to the edge; inner radius of the cell
    uint32_t color, flags;     // 16 selected, 32 hovered, 64 folder frame
    uint32_t ext;
};
static_assert(sizeof(TriInst) == 44, "tri");

// 16-byte packed city box ("primitive data"): coordinates in 1/16 world units, colour + flags in one word.
struct PackedBox { uint32_t xy0, xy1, z01, colFlags; };
inline PackedBox PackBox(const BoxInst& b) {
    auto q = [](float v) { int x = (int)(v * 16.f + 0.5f); return (uint32_t)(x < 0 ? 0 : (x > 65535 ? 65535 : x)); };
    PackedBox p;
    p.xy0 = q(b.x0) | (q(b.y0) << 16);
    p.xy1 = q(b.x1) | (q(b.y1) << 16);
    p.z01 = q(b.z0) | (q(b.z1) << 16);
    p.colFlags = (b.color & 0xFFFFFF) | ((b.flags & 0xFF) << 24);
    return p;
}

struct CircleInst {        // bubble
    float cx, cy, r, rim;
    uint32_t color;
    uint32_t kind;   // 0 dir bubble, 1 file ball, 2 "other" cluster, 3 glow, 4 orbit line, 5 planet (rim = angle to its star), 6 star, 7 asteroid belt, 8 spiral (rim = turn), 9 flat dot; +16 = selected, +32 = hovered
    uint32_t ext;
    float depthFade;
};
static_assert(sizeof(CircleInst) == 32, "circle");

struct FracTile {          // one file on the fractal: its area on the map wrapped round it
    float u0, v0, u1, v1;
    uint32_t color, edges, ext, kind;  // kind: of file | ground height << 8 | top << 20, 4095 = 2 lifts; 254 a block (folder), edges = its level
};
static_assert(sizeof(FracTile) == 32, "fractile");

struct FracView {          // camera, formula and marks; laid out as the start of the shader constants
    float eye[3], tan;
    float q[4], shape[4], hover[4], sel[4], group[4];
    float iterations; uint32_t hiExt, moving; float star;  // shape[0] > 8: the Death Star, the rest of shape is where the dish looks
    float win[4];          // the close-up on the map; all -1: none
    float mid[4];          // cos and sin of the longitude u = mid[2], height of the tallest plate
};
static_assert(sizeof(FracView) == 144, "fracview");

class Gfx {
public:
    bool Init(HWND h, bool software = true);  // software: may fall back to the processor
    void Resize(UINT w, UINT h);
    bool BeginFrame(uint32_t bg);         // clears; false if device lost
    void ClearRect(D2D1_RECT_F r, uint32_t color);  // fills a rect on the D3D side (under the maps)
    void DrawRects(const RectInst* r, size_t n, D2D1_RECT_F clip, uint32_t hiExt, float dim);
    void DrawCircles(const CircleInst* c, size_t n, D2D1_RECT_F clip, uint32_t hiExt);
    void DrawArcs(const ArcInst* a, size_t n, D2D1_RECT_F clip);
    void DrawSegs(const SegInst* s, size_t n, D2D1_RECT_F clip);
    void DrawTris(const TriInst* t, size_t n, D2D1_RECT_F clip, uint32_t hiExt);
    // viewProj: row-major 4x4 (DirectXMath layout), eye: camera position; fogNear/Far in world units
    void DrawBoxes(const BoxInst* b, size_t n, D2D1_RECT_F vp, const float* viewProj, const float* eye, float fogNear, float fogFar, uint32_t bg);
    // Static city: the whole set lives on the GPU; only changed boxes are re-sent.
    void SetStaticBoxes(const BoxInst* b, size_t n);
    void UpdateStaticBox(size_t i, const BoxInst& b);
    // GPU timing of the map pass (ms, a few frames late) and the last culled instance count (perf mode)
    double gpuMs = 0; uint32_t lastVisible = 0; bool readVisible = false;
    void GpuTimerBegin(); void GpuTimerEnd();
    void DrawCity(D2D1_RECT_F vp, const float* viewProj, const float* eye, float fogNear, float fogFar, uint32_t bg,
                  int selIdx, int hoverIdx, const BoxInst* dyn, size_t nDyn);
    // The fractal: files, texel -> file and texel -> colour of the wrapped map. Drawing returns true while more passes make it finer.
    void SetFractalNear(const FracTile* t, size_t n, const uint32_t* ids, int w, int h);  // the close-up
    void SetFractal(const FracTile* t, size_t n, const uint32_t* ids, const uint32_t* colors, int w, int h);
    bool DrawFractal(D2D1_RECT_F clip, const FracView& v, uint32_t bg);
    void WarmFractal();
    std::shared_future<std::array<ComPtr<ID3DBlob>, 4>> fracCode;
    double fracCompileMs = 0; float fracScale = 1;
    void BeginUI();
    void EndFrame(bool vsync);
    bool Snapshot(const wchar_t* pngPath);
    bool ReadPixels(std::vector<uint8_t>& out);  // BGRA, width*height*4, before Present
    ComPtr<ID3D11Texture2D> readStage;  // reads back the last drawn frame (call before EndFrame's present)
    void EndUIOnly();
    bool lost = false, occluded = false;  // the card dropped everything we had on it; nobody can see the window
    void Drop();

    ID2D1DeviceContext* dc() { return d2dc.Get(); }
    IDWriteFactory* dw() { return dwf.Get(); }
    ID2D1SolidColorBrush* Brush(uint32_t rgb, float a = 1.f);
    UINT width = 1, height = 1;

private:
    bool CreateTargets();
    void Upload(ComPtr<ID3D11Buffer>& buf, ComPtr<ID3D11ShaderResourceView>& srv, UINT& cap, const void* data, size_t bytes, UINT stride);
    void SetCommon(D2D1_RECT_F clip, uint32_t hiExt, float dim);

    HWND hwnd = nullptr;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11VertexShader> vsRect, vsCirc, vsArc, vsBox;
    ComPtr<ID3D11PixelShader> psRect, psCirc, psArc, psBox;
    ComPtr<ID3D11Buffer> cb;
    ComPtr<ID3D11Buffer> rectBuf, circBuf, arcBuf, boxBuf, cb3;
    ComPtr<ID3D11Texture2D> depthTex;
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11DepthStencilState> dsLess;
    ComPtr<ID3D11RasterizerState> rsBox;
    UINT depthW = 0, depthH = 0;
    ComPtr<ID3D11Buffer> staticBuf; ComPtr<ID3D11ShaderResourceView> staticSrv; UINT staticN = 0;
    ComPtr<ID3D11Buffer> visBuf, argsBuf, cbCull, countStage;
    ComPtr<ID3D11UnorderedAccessView> visUav;
    ComPtr<ID3D11ShaderResourceView> visSrv;
    ComPtr<ID3D11ComputeShader> csCull;
    ComPtr<ID3D11VertexShader> vsBoxP, vsSeg;
    ComPtr<ID3D11PixelShader> psSeg;
    ComPtr<ID3D11Buffer> segBuf; ComPtr<ID3D11ShaderResourceView> segSrv; UINT segCap = 0;
    ComPtr<ID3D11VertexShader> vsTri; ComPtr<ID3D11PixelShader> psTri;
    ComPtr<ID3D11Buffer> triBuf; ComPtr<ID3D11ShaderResourceView> triSrv; UINT triCap = 0;
    UINT visCap = 0;
    struct TQ { ComPtr<ID3D11Query> dis, t0, t1; bool used = false; };
    TQ tq[4]; int tqi = 0;
    void BindBoxPipeline(D2D1_RECT_F vp, const float* viewProj, const float* eye, float fogNear, float fogFar, uint32_t bg, int selIdx, int hoverIdx);
    ComPtr<ID3D11ShaderResourceView> rectSrv, circSrv, arcSrv, boxSrv;
    UINT rectCap = 0, circCap = 0, arcCap = 0, boxCap = 0;
    ComPtr<ID3D11BlendState> blendPre;
    ComPtr<ID3D11RasterizerState> rsScissor;
    ComPtr<ID2D1Factory1> d2f;
    ComPtr<ID2D1Device> d2dev;
    ComPtr<ID2D1DeviceContext> d2dc;
    ComPtr<ID2D1Bitmap1> d2target;
    ComPtr<IDWriteFactory> dwf;
    ComPtr<ID2D1SolidColorBrush> brush;
    bool uiOpen = false;
    ComPtr<ID3D11VertexShader> vsFull; ComPtr<ID3D11PixelShader> psFractal, psStar, psCopy;
    ComPtr<ID3D11Buffer> cbFrac, fracBuf; ComPtr<ID3D11ShaderResourceView> fracSrv, fracIds, fracFar, fracAccSrv; UINT fracCap = 0;
    ComPtr<ID3D11Buffer> nearBuf; ComPtr<ID3D11ShaderResourceView> nearSrv, nearIds; UINT nearCap = 0; ComPtr<ID3D11Texture2D> nearTex;
    ComPtr<ID3D11Texture2D> fracAcc; ComPtr<ID3D11RenderTargetView> fracRtv; UINT fracW = 0, fracH = 0;
    ComPtr<ID3D11BlendState> blendMean; ComPtr<ID3D11SamplerState> smpMap, smpLin;
    FracView fracLast{}; int fracPass = 0, fracSoft = 0; bool fracFresh = true, fracFailed = false;
    bool InitFractal();
};
