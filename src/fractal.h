#pragma once
#include "zoommap.h"
#include <atomic>
#include <thread>

// "Фрактал": a sphere that grows into a Mandelbulb. The files are a treemap wrapped round it by an equal-area
// projection, so the solid angle of a file, seen from the centre, is its share of the size.
// Shape 0 is a Death Star built of the files themselves: one file is one plate of the hull, its area is the size, its
// pattern the kind of file. Folders are the blocks between the grooves. Close up the part in view is laid out again, finer.
// Every large folder has a colour of its own; its files are pieces in shades of that colour.
class Fractal : public ZoomMap {
public:
    static constexpr int TW = 4096, TH = 1304;                        // texels of the wrapped map
    struct V3 { double x = 0, y = 0, z = 0; };
    struct Quat { double x = 0, y = 0, z = 0, w = 1; };
    struct Area { uint32_t node; float u0, v0, u1, v1; bool dir; };
    std::vector<FracTile> tiles;
    std::vector<uint32_t> tileNode;                                   // tile -> node
    std::vector<uint32_t> ids, colors;                                // texel -> tile, texel -> colour
    std::vector<Area> areas;                                          // everything laid out, biggest first
    struct Group { uint32_t node, color; };
    std::vector<Group> groups;                                        // the folders and files right inside `top`, biggest first
    uint32_t point = NONE;                                            // pointed at in the list of folders: lit up like under the cursor
    bool newTiles = false;                                            // the GPU copy is out of date
    double buildMs = 0;
    int shape = 1;                                                    // 0 Death Star, 1 bulb, 2 coral
    uint32_t top = NONE;                                              // the folder spread over the whole surface

    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale, double dt) override;
    bool WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) override;
    uint32_t Pick(float x, float y) const override;
    void Forget(uint32_t) override { stale = true; }
    void ForgetAll() override { stale = hard = true; }
    void ClearFrame() override;
    bool aside = false;                                               // lay out on another thread while the last picture stays
    void Collect() { Take(); }                                        // a finished layout is taken over also while another view is open
    bool Busy() const { return worker.joinable(); }                   // that thread is reading the model
    void Halt();                                                      // stops it: the model is about to change
    ~Fractal() override;
    size_t Cached() const override { return tiles.size(); }
    void FitAll(D2D1_RECT_F vp, bool instant) override;
    void KeepFit(D2D1_RECT_F vp) override;
    void ZoomAt(double f, float px, float py, D2D1_RECT_F vp) override;
    void Pan(float dx, float dy) override;                            // turns the thing, it follows the hand
    bool Animate(double dt) override;
    void Settle() override;
    bool FlyTo(const Model& m, uint32_t node, D2D1_RECT_F vp) override;
    void Dive(uint32_t folder);                                       // folds into a sphere, unfolds with this folder on it
    bool DiveTowards(const Model& m, uint32_t node);                  // one level closer to it; false: it is a file right here
    void SetShape(int s);
    void SetHighlight(uint32_t ext);
    bool Stale() const { return stale; }
    bool Morphing() const { return next != NONE || grown < 1; }
    const FracView& View() const { return view; }

    // geometry, the same as in the shader
    double Distance(V3 p) const;
    bool March(V3 o, V3 d, double& t, double px) const;
    static void ToUv(V3 p, double& u, double& v);
    static V3 FromUv(double u, double v);
    static constexpr int DW = 4096, DH = 1024;                        // texels of the close-up; never coarser than the whole map, even at a pole
    struct Near {                                                     // the close-up: what is in view and a little around it
        std::vector<FracTile> tiles; std::vector<uint32_t> tileNode, ids; std::vector<Area> areas;
        std::unordered_map<uint32_t, int> index;
        double u0 = 0, v0 = 0, u1 = 0, v1 = 0, ms = 0, at = 0;        // u0 may be below 0 and u1 above 1: the map goes round
        double seen[14] = {};                                         // the camera it was last checked for
        bool on = false, fresh = false;
    } close;
    const FracTile* TileAt(double u, double v, uint32_t& node) const;
    double Rise(V3 p) const;                                          // how far the plate of a file stands out of the hull here
    bool Project(V3 p, float& x, float& y, double& depth) const;
    V3 Eye() const { return EyeOf(cur); }
    bool Under(float x, float y, double& u, double& v) const { const V3 o = Eye(), d = RayOf(x, y, cur, vp); double t; if (!March(o, d, t, 1e-4)) return false; ToUv({o.x + d.x * t, o.y + d.y * t, o.z + d.z * t}, u, v); return true; }

private:
    struct Cam { Quat q; double ox = 0, oy = 0, dist = 4; };
    Cam cur, goal;
    const Model* model = nullptr;
    FracView view{};
    double k = 1, jx = 0, jy = 0, jz = 0, grown = 1;                  // the formula right now; grown: 0 sphere .. 1 full shape
    int iterations = 9;
    uint32_t next = NONE, hi = NONE, base = NONE, paint = 0;          // base: `top`, or the only folder in it
    int baseDepth = 0;
    struct { bool on = false; double x0 = 0, y0 = 0, x1 = 0, y1 = 0, tx = 0, ty = 0; } clip;  // the window being laid out and its texel
    int level = 0; double ground = 0;                                 // while laying out: how many blocks deep, and how high (in lifts)
    double lift = 0;                                                  // height of the tallest plate, lower close up
    std::vector<uint8_t> kinds;                                       // extension -> kind of file
    V3 dish{0.4, 0.6, 0.69};                                          // where the big dish looks
    V3 front{0.55, 0.42, 1};                                          // the first look: the largest folder and its neighbours
    uint32_t frontFor = NONE;                                         // chosen once for a folder: a busy disk must not turn the view
    bool turned = false;                                              // by hand, away from the first look
    bool stale = true, hard = true, newColors = false, labelsOld = true;
    double builtAt = 0, home = 4;
    std::unordered_map<uint32_t, int> index;                          // node -> area
    std::vector<std::vector<uint32_t>> scratch;
    void Build(const Model& m);
    void Lay(const Model& m, uint32_t node, double x0, double y0, double x1, double y1, uint32_t edges, int depth);
    void Add(const Model& m, uint32_t node, uint32_t colorNode, double x0, double y0, double x1, double y1, uint32_t edges);
    void Paint();
    std::unique_ptr<Fractal> twin; std::thread worker;
    std::atomic<bool> quit{false}, done{false};
    bool twinNear = false; double twinAge = 0;
    void Start(const Model& m, bool near_, double u0 = 0, double v0 = 0, double u1 = 0, double v1 = 0);
    void Take();
    void Closer(const Model& m, double u0, double v0, double u1, double v1);  // the close-up itself
    void Zoom(const Model& m);                                        // keeps the close-up in step with the camera
    double Closest() const;
    void Labels(const Model& m);
    static uint32_t Skip(const Model& m, uint32_t node);              // a folder with nothing but one folder in it: that one
    uint32_t GroupOf(const Model& m, uint32_t node) const;
    void SetFormula();
    void SetHome(D2D1_RECT_F v);
    void KeepOut(Cam& c) const;
    V3 EyeOf(const Cam& c) const;
    V3 RayOf(float x, float y, const Cam& c, D2D1_RECT_F v) const;
};
