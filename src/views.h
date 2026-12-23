#pragma once
#include "model.h"
#include "gfx.h"
#include <unordered_map>

// ---------------- Treemap ----------------
struct TmRect { float x0, y0, x1, y1; uint32_t node; uint32_t end; uint32_t depth; };

class Treemap {
public:
    std::vector<TmRect> rects;
    std::vector<RectInst> inst;
    uint32_t root = NONE;
    float bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    uint64_t builtVersion = ~0ull;
    double buildMs = 0;
    const std::atomic<bool>* quit = nullptr;  // laid out on another thread: the result is not wanted any more
    void Build(const Model& m, uint32_t root, float x0, float y0, float x1, float y1);
    int Hit(float x, float y) const;
    int Find(const Model& m, uint32_t node) const;  // rect index of node or nearest visible ancestor

private:
    void Lay(const Model& m, uint32_t i, double x0, double y0, double x1, double y1, const double s[4], double h);
    void Leaf(const Model& m, uint32_t node, uint32_t colorNode, double x0, double y0, double x1, double y1, const double s[4]);
    std::vector<std::vector<uint32_t>> scratch;
    int depth = 0;
};

// ---------------- Bubbles ----------------
struct PackItem { uint32_t node; float x, y, r; };  // node == NONE: "the rest" cluster

struct Drawn { uint32_t node; float x, y, r; uint16_t kind; uint16_t depth; };

class Bubbles {
public:
    std::unordered_map<uint32_t, std::vector<PackItem>> packs;
    double camX = 0, camY = 0, camS = 1;   // world -> screen: s = (w - cam) * camS + viewCenter
    double tX = 0, tY = 0, tS = 1;
    bool fitted = false, whole = true;     // whole: nobody has moved the camera since everything was fitted
    D2D1_RECT_F fitVp{};
    uint32_t root = NONE;
    uint32_t focus = NONE;
    std::vector<CircleInst> inst;
    std::vector<Drawn> drawn;
    float bar = 0;  // height of the path bar over the map: the whole picture stays below it
    struct Label { uint32_t node; float x, y, r; bool dir; };
    std::vector<Label> labels;
    bool needMore = false;

    void Reset(uint32_t rootNode) { packs.clear(); root = rootNode; fitted = false; whole = true; focus = rootNode; }
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, uint32_t hiExt);
    bool Animate(double dt);  // true while still moving
    void FitAll(D2D1_RECT_F vp, bool instant);
    void FlyTo(const Model& m, uint32_t node, D2D1_RECT_F vp);
    void ZoomAt(double factor, float px, float py, D2D1_RECT_F vp);
    void Pan(float dx, float dy) { camX -= dx / camS; camY -= dy / camS; tX -= dx / camS; tY -= dy / camS; whole = false; }  // a zoom under way goes on around its own point
    void KeepFit(D2D1_RECT_F v) { if (!fitted || (whole && (v.left != fitVp.left || v.top != fitVp.top || v.right != fitVp.right || v.bottom != fitVp.bottom))) FitAll(v, true); }
    int HitDrawn(float x, float y) const;
    bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r);
    const std::vector<PackItem>& Pack(const Model& m, uint32_t node);

private:
    void Walk(const Model& m, uint32_t node, double wx, double wy, double wr, int depth, D2D1_RECT_F vp, uint32_t hover, uint32_t sel);
    int budget = 0;
    double until = 0;  // folders are packed up to this time, the rest in the next frame
};
uint32_t DepthColor(int depth);

// ---------------- Sunburst and flame (shared "fraction of root" geometry) ----------------
// Every node owns a slice [f0,f1) of the root: children split the parent's slice by allocated size,
// in the order the model keeps them (largest first). Both views animate a window into that.
struct SegHit { uint32_t node; float a, b, c, d; uint16_t depth; };  // sunburst: r0 r1 a0 a1; flame: x0 y0 x1 y1
struct SegLabel { uint32_t node; float a, b, c, d; };

class SliceView {
public:
    uint32_t root = NONE, focus = NONE;
    double v0 = 0, v1 = 1, vd = 0;   // visible fraction window and depth offset
    double t0 = 0, t1 = 1, td = 0;   // targets
    bool flame = false;
    std::vector<ArcInst> arcs;
    std::vector<RectInst> rects;
    std::vector<SegHit> hits;
    std::vector<SegLabel> labels;
    float cx = 0, cy = 0, R = 0, rc = 0, ringW = 0, rowH = 22;

    void Reset(uint32_t r) { root = focus = r; v0 = t0 = 0; v1 = t1 = 1; vd = td = 0; }
    bool Slice(const Model& m, uint32_t node, double& f0, double& f1, int& depth) const;
    void ZoomTo(const Model& m, uint32_t node);
    void ZoomAt(double factor, float px, D2D1_RECT_F vp);  // flame: horizontal zoom around px
    void PanPx(float dx, D2D1_RECT_F vp);
    bool Animate(double dt);
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale);
    int Hit(float x, float y) const;

private:
    void Walk(const Model& m, uint32_t node, double f0, double f1, int depth, double hue, D2D1_RECT_F vp, uint32_t hover, uint32_t sel);
    float S = 1;
};
uint32_t HslColor(double h, double s, double l);
