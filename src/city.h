#pragma once
#include "views.h"

// 3D "Город": the squarified treemap laid out once in world units, every folder a terrace,
// every file a building standing on its folder. Drawn as GPU-instanced boxes with depth.
class City {
public:
    struct Box { BoxInst b; uint32_t node; };
    std::vector<Box> boxes;
    std::vector<BoxInst> drawList;  // effects only (bombs, debris); the city itself is static on the GPU
    std::vector<BoxInst> statics;   // what the GPU copy holds
    bool staticDirty = true;
    std::vector<std::pair<int, BoxInst>> updates;  // single boxes to re-send this frame
    int selIdx = -1, hoverIdx = -1;
    int ExactBox(uint32_t node) const;
    uint32_t root = NONE;
    uint64_t builtVersion = ~0ull;
    double buildMs = 0;

    // camera: orbit around a target point
    double yaw = -0.78, pitch = 0.72, dist = 6500, tx = 2048, ty = 2048, tz = 0;
    double gyaw = -0.78, gpitch = 0.72, gdist = 6500, gtx = 2048, gty = 2048, gtz = 0;
    float viewProj[16] = {}, eye[3] = {};
    D2D1_RECT_F vp{};

    // bombs
    struct Bomb { uint32_t node; int box; double t; double x, y, ztop, z; bool exploded; };
    struct Debris { double x, y, z, vx, vy, vz, life, size; uint32_t color; };
    std::vector<Bomb> bombs;
    std::vector<Debris> debris;
    std::vector<std::pair<uint32_t, double>> sinking;  // node, progress 0..1
    double flash = 0;

    void Build(const Model& m, uint32_t root);
    void ResetCamera();
    void Frame(D2D1_RECT_F viewport, uint32_t hover, uint32_t sel);
    bool Animate(double dt);     // camera + effects; true while anything moves
    int Pick(float x, float y) const;  // index into boxes
    bool Project(double x, double y, double z, float& sx, float& sy) const;
    void Orbit(float dx, float dy, double dtEv = 1 / 60.0) {
        double ky = -dx * 0.0055, kp = dy * 0.0045;
        gyaw += ky; gpitch = std::clamp(gpitch + kp, 0.06, 1.53);
        yaw = gyaw; pitch = gpitch;            // direct while dragging: no lag under the hand
        double inv = 1.0 / std::clamp(dtEv, 1 / 500.0, 1 / 20.0);
        velYaw = velYaw * 0.6 + ky * inv * 0.4; velPitch = velPitch * 0.6 + kp * inv * 0.4;  // per second, smoothed
    }
    double velYaw = 0, velPitch = 0; bool dragging = false;
    double keyX = 0, keyY = 0, keyTurn = 0, keyUp = 0;  // WASD / QE input, -1..1
    void SetPivot(float x, float y);          // orbit around the point under the cursor, no jump
    bool HitPoint(float x, float y, double out[3]) const;
    void PanPx(float dx, float dy);
    void ZoomAt(double factor, float x, float y);
    void FlyTo(const Model& m, uint32_t node);
    int BoxOf(const Model& m, uint32_t node) const;
    void DropBomb(int box);
    // the folder terrace height: depth * H
    static constexpr double H = 7.0, WORLD = 4096.0;
private:
    void Ray(float x, float y, double o[3], double d[3]) const;
    std::vector<std::pair<uint32_t, int>> nodeIndex;  // sorted (node, box)
};
