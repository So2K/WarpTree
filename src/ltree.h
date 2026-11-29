#pragma once
#include "views.h"

// "L-дерево": the folder tree grown as a fractal plant whose tips form a dome. Trunk = root, boughs = folders (cross-section area
// conserved at every fork, da Vinci's rule), fruits = files coloured by type. Laid out on the fly
// each frame from the root, deterministic per node, and only where it is visible on screen.
class LTree {
public:
    uint32_t root = NONE, focus = NONE;
    double camX = 0, camY = -2.0, camS = 200, tX = 0, tY = -2.0, tS = 200;
    bool fitted = false;
    std::vector<SegInst> segs;
    std::vector<CircleInst> fruits;
    struct Hit { uint32_t node; float x0, y0, x1, y1, r; bool fruit; };
    std::vector<Hit> hits;
    struct Label { uint32_t node; float x, y, size; bool fruit; };
    std::vector<Label> labels;
    struct Pos { double x, y, len; };
    std::vector<std::pair<uint32_t, Pos>> placed;  // world positions seen in the last frame (for FlyTo)

    void Reset(uint32_t r) { root = focus = r; fitted = false; }
    void FitAll(D2D1_RECT_F vp, bool instant);
    void Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale);
    bool Animate(double dt);
    void ZoomAt(double f, float px, float py, D2D1_RECT_F vp);
    void Pan(float dx, float dy) { camX -= dx / camS; camY -= dy / camS; tX = camX; tY = camY; }
    bool FlyTo(uint32_t node, D2D1_RECT_F vp);
    int Hit(float x, float y) const;

private:
    void Grow(const Model& m, uint32_t node, double px, double py, double ang, double len, double width, int depth,
              double rootAlloc, double s0, double s1, double a0, double a1, D2D1_RECT_F vp, uint32_t hover, uint32_t sel);
    struct Kid { uint32_t node; double w; };
    void Fork(const Model& m, uint32_t owner, Kid* kids, int n, double px, double py, double ang, double len, double width, int depth,
              double rootAlloc, double parentR, double a0, double a1, D2D1_RECT_F vp, uint32_t hover, uint32_t sel);
    float S = 1;
    double cx = 0, cy = 0;
};
