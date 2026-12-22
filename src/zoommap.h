#pragma once
#include "views.h"

// Common part of the endless-zoom maps (L-tree, galaxy, stained glass): camera, hit testing, labels.
// Every folder is laid out once in its own unit frame and cached; a frame walks only what is on screen.
class ZoomMap {
public:
    uint32_t root = NONE, focus = NONE;
    double camX = 0, camY = 0, camS = 200;   // world -> screen: s = (w - cam) * camS + view centre
    double tX = 0, tY = 0, tS = 200;
    bool fitted = false;
    bool needMore = false;                    // layouts are still being computed: draw again
    std::vector<CircleInst> back, circles;    // under and over the branches
    std::vector<SegInst> segs;
    std::vector<TriInst> tris;
    struct Hit { uint32_t node; float x0, y0, x1, y1, r; bool round; };  // capsule, or a disc when round
    std::vector<Hit> hits;
    struct Label {
        uint32_t node; float x, y, r; bool dir, tag;                      // r: room around the point; tag: on a plate
        float room = 0, big = 0, a = 1; uint32_t more = 0;                // room > 0: the name hangs under (x, y); big: size of its dot
    };
    std::vector<Label> labels;

    virtual ~ZoomMap() = default;
    virtual void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale, double dt) = 0;
    virtual bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) = 0;
    virtual uint32_t Pick(float x, float y) const;
    virtual void Forget(uint32_t node) = 0;   // the contents of this folder changed
    virtual void ForgetAll() = 0;
    virtual size_t Cached() const = 0;

    void Reset(uint32_t r) { root = focus = r; fitted = false; ForgetAll(); ClearFrame(); }
    virtual void ClearFrame() { back.clear(); circles.clear(); segs.clear(); tris.clear(); hits.clear(); labels.clear(); }
    void FitAll(D2D1_RECT_F vp, bool instant);
    virtual void KeepFit(D2D1_RECT_F vp);             // the window was resized while everything was in view
    void ZoomAt(double f, float px, float py, D2D1_RECT_F vp);
    void Pan(float dx, float dy) { camX -= dx / camS; camY -= dy / camS; tX = camX; tY = camY; whole = false; }
    bool Animate(double dt);
    void Settle() { camX = tX; camY = tY; camS = tS; }
    bool FlyTo(const Model& m, uint32_t node, D2D1_RECT_F vp);

protected:
    double maxS = 1e13;                       // closest zoom
    struct Box { double x0, y0, x1, y1; };
    virtual Box Bounds() const { return {-1, -1, 1, 1}; }
    void Begin(D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale);
    void SortLabels(size_t keep);
    bool Seen(double sx, double sy, double sr) const { return sx + sr >= vp.left && sx - sr <= vp.right && sy + sr >= vp.top && sy - sr <= vp.bottom; }
    double X(double wx) const { return (wx - camX) * camS + cx; }
    double Y(double wy) const { return (wy - camY) * camS + cy; }
    D2D1_RECT_F vp{};
    double cx = 0, cy = 0;
    uint32_t hover = NONE, sel = NONE;
    float S = 1;
    bool whole = true;
    bool built = false;                       // this frame has already laid something out
    // Out of time for this frame? The first layout is always allowed, or a slow walk would never get any further.
    bool Late(double deadline) { if (built && NowSec() > deadline) { needMore = true; return true; } built = true; return false; }
    D2D1_RECT_F fitVp{};
};

double Hash01(uint32_t x);
uint32_t FileColor(const Model& m, uint32_t node);                 // by type; a folder takes its biggest file's
uint32_t MixColor(uint32_t a, uint32_t b, double t);
void PackCircles(std::vector<PackItem>& items);                    // sizes in r, largest first -> fitted into the unit disc

// "L-дерево": folders are branches that end in crowns, files are the leaves of a crown.
class LTree : public ZoomMap {
public:
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale, double dt) override;
    bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) override;
    void Forget(uint32_t node) override { cache.erase(node); }
    void ForgetAll() override { cache.clear(); }
    size_t Cached() const override { return cache.size(); }

private:
    // All coordinates are in the crown's unit disc: the branch enters at (0, 1) and grows towards -y.
    struct Crown { uint32_t node; double x, y, r, rot; };                 // sub-folder
    struct Twig { double x0, y0, x1, y1, x2, y2, x3, y3; double alloc, from, r0, r1; };  // cubic; sizes and crown radii at its start and end
    struct Layout {
        std::vector<Crown> crowns;
        std::vector<Twig> twigs;
        std::vector<PackItem> leaves;     // unit disc of the leaf cluster
        double lx = 0, ly = 0, lr = 0;    // where that cluster sits
        uint32_t leafColor = 0;
    };
    struct Part { double q, alloc; int kind; uint32_t node; std::vector<Part> sub; };  // 0 folder, 1 leaves, 2 bunch
    std::unordered_map<uint32_t, Layout> cache;
    double deadline = 0, rootAlloc = 1;
    const Layout* Get(const Model& m, uint32_t node, bool must);
    void Place(Layout& L, std::vector<Part>& parts, double x, double y, double r, double rot, uint32_t seed, double alloc);
    void Walk(const Model& m, uint32_t node, double wx, double wy, double wr, double rot, double width, int depth);
    void Curve(const double p[8], double w0, double w1, uint32_t color, uint32_t flags, uint32_t node);
    Box Bounds() const override { return {-1.02, -1.02, 1.02, 1.17}; }
};

// "Галактика": folders are star systems, sub-folders orbit as smaller systems, files as planets.
class Galaxy : public ZoomMap {
public:
    bool Turning() const { return rate > 0; }
    int pace = 1;                             // 0 stands still, 1 slow, 2 faster
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale, double dt) override;
    bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) override { return WorldAt(m, node, time, x, y, r); }
    void Forget(uint32_t node) override { cache.erase(node); }
    void ForgetAll() override { cache.clear(); anchor = NONE; }
    size_t Cached() const override { return cache.size(); }

private:
    struct Body { uint32_t node; float r; float orbit, phase; double speed; };
    struct Layout { std::vector<Body> bodies; std::vector<float> rings; float star = 0.2f, belt0 = 0, belt1 = 0; uint32_t color = 0; };
    std::unordered_map<uint32_t, Layout> cache;
    double time = 0, deadline = 0, rate = 0;
    uint32_t anchor = NONE, nextAnchor = NONE;
    const Layout* Get(const Model& m, uint32_t node, bool must);
    bool WorldAt(const Model& m, uint32_t node, double t, double& x, double& y, double& r);
    void Walk(const Model& m, uint32_t node, double wx, double wy, double wr, int depth);
};

// "Витраж": a Voronoi treemap. Cell area follows size, files are cut glass, folders are the leading around them.
class Glass : public ZoomMap {
public:
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale, double dt) override;
    bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) override;
    uint32_t Pick(float x, float y) const override;
    void KeepFit(D2D1_RECT_F vp) override;
    void ClearFrame() override { ZoomMap::ClearFrame(); polys.clear(); pts.clear(); pending.clear(); }  // Pick() must not see an old model
    void Forget(uint32_t node) override { cache.erase(node); }
    void ForgetAll() override { cache.clear(); }
    size_t Cached() const override { return cache.size(); }

    struct P { double x, y; };
    // poly around (0,0), farthest corner at 1. node == NONE: a run [from, to) of `order`, its folder's children as they stood when it was cut
    struct Cell { uint32_t node; double x, y, s, inner; std::vector<P> poly; uint32_t from = NONE, to = NONE; std::shared_ptr<const std::vector<uint32_t>> order; };
    // Splits a convex polygon into cells whose areas follow the weights. Exposed for the tests.
    static std::vector<Cell> Split(const std::vector<P>& poly, const std::vector<double>& weight, uint32_t seed);

private:
    struct Cut { std::vector<P> poly; std::vector<Cell> cells; std::shared_ptr<const std::vector<uint32_t>> order; };
    static uint64_t Run(uint32_t from, uint32_t to) { return (uint64_t)from << 32 | to; }
    std::unordered_map<uint32_t, std::unordered_map<uint64_t, Cut>> cache;  // folder -> its runs; Run(NONE, NONE): the folder itself
    struct Want { uint32_t node, from, to; std::vector<P> poly; std::shared_ptr<const std::vector<uint32_t>> order; };
    Cell Whole() const { return {root, 0, 0, 1, std::min(1.0, tall), frame}; }
    struct Poly { uint32_t node, first, count; float x0, y0, x1, y1; };
    std::vector<Poly> polys;
    std::vector<D2D1_POINT_2F> pts;
    double deadline = 0;
    std::vector<P> frame;             // the window itself, shaped to the view
    double tall = 0;
    void Shape(double t);
    std::vector<Want> pending;        // folders this frame wanted to see inside, biggest first
    static std::vector<Cell> Make(const Model& m, const Want& q);
    const std::vector<Cell>* Get(const Model& m, uint32_t node, const Cell& c, bool must);
    void Panes(const Model& m, uint32_t node, const std::vector<Cell>& cells, double wx, double wy, double wr, int depth);
    void Walk(const Model& m, uint32_t node, const Cell& c, double wx, double wy, double wr, int depth);
    void Draw(uint32_t node, const Cell& c, double sx, double sy, double sr, uint32_t color, uint32_t flags, uint32_t ext);
    Box Bounds() const override { return {-1, -tall - 0.015, 1, tall + 0.015}; }
};

// "Граф": dots on threads, like the graph of notes in Obsidian. Dots repel, threads pull, any dot can be dragged.
// Folders open and close; what is open and where every dot lies is kept by path, across rescans.
class Graph : public ZoomMap {
public:
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale, double dt) override;
    bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) override;
    uint32_t Pick(float x, float y) const override;
    void ClearFrame() override { ZoomMap::ClearFrame(); spots.clear(); faces.clear(); }
    void Forget(uint32_t) override { dirty = true; }
    void ForgetAll() override { dirty = true; want = NONE; }
    size_t Cached() const override { return dots.size(); }

    bool Grab(float x, float y);              // takes the dot under the cursor
    void DragTo(float x, float y);
    void Drop();
    bool Held() const { return held >= 0; }
    bool Toggle(float x, float y);            // opens or closes a folder, or shows more of it
    void SetFun(bool on);
    bool Fun() const { return fun; }
    struct Face { int kind; float x, y, r, a; uint32_t ext; };
    std::vector<Face> faces;                  // emoji to draw instead of dots
    struct Dot {
        uint64_t key = 0; uint32_t node = NONE; int parent = -1, depth = 0, deg = 0, face = 0;
        uint32_t more = 0;                    // a stand-in for this many items that are not shown
        bool dir = false, open = false, shut = false;
        float r = 3, h0 = 0, h1 = 1; uint32_t color = 0;
        float x = 0, y = 0, px = 0, py = 0, vx = 0, vy = 0, grow = 0, lit = 0;
    };
    std::vector<Dot> dots;

private:
    std::unordered_map<uint64_t, int> open;   // folder -> how many of its items are shown
    std::unordered_map<uint32_t, int> index;
    struct Spot { int dot; float x, y, r; };
    std::vector<Spot> spots;
    std::vector<float> X8, Y8, Q8, R8;
    uint64_t seeded = 0;
    uint32_t want = NONE;                     // flown to, shown even in a closed folder
    int held = -1; bool moved = false, dirty = true, fun = false, refit = false;
    float holdX = 0, holdY = 0, shadow = 0;
    double alpha = 0, clock = 0, followX = 0, followY = 0;
    void Heat(double a) { alpha = std::max(alpha, a); }
    int At(float x, float y) const;
    int Find(uint32_t node) const;
    double Radius(const Dot& d) const;
    double Rest(const Dot& d) const;
    void Sync(const Model& m);
    void Step();
    Box Bounds() const override;
};
int FaceCount();
int FaceOf(const std::wstring& ext);          // lower-case extension -> kind of food
const wchar_t* FaceGlyph(int kind);
const wchar_t* FaceName(int kind, bool en);
