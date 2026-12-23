#include "city.h"
#include <DirectXMath.h>
#include <cmath>
using namespace DirectX;

void City::Take(City& o) {
    root = o.root; buildMs = o.buildMs;
    boxes.swap(o.boxes); nodeIndex.swap(o.nodeIndex); statics.swap(o.statics);
    bombs.clear(); debris.clear(); sinking.clear(); updates.clear();
    staticDirty = true;
}

void City::Build(const Model& m, uint32_t r, const std::atomic<bool>* quit) {
    double t0 = NowSec();
    root = r;
    boxes.clear();
    Treemap tm; tm.quit = quit;
    tm.Build(m, r, 0, 0, (float)WORLD, (float)WORLD);
    if (quit && *quit) return;
    // folders that were subdivided become terraces
    for (size_t i = 0; i < tm.rects.size(); i++) {
        const TmRect& rc = tm.rects[i];
        if (rc.end <= i + 1) continue;  // laid out as a leaf (drawn by the leaf pass)
        if (!(m.n[rc.node].flags & NF_DIR)) continue;
        double w = rc.x1 - rc.x0, h = rc.y1 - rc.y0;
        double g = std::min(3.0, 0.012 * std::min(w, h));
        Box b{};
        b.b.x0 = (float)(rc.x0 + g); b.b.y0 = (float)(rc.y0 + g); b.b.x1 = (float)(rc.x1 - g); b.b.y1 = (float)(rc.y1 - g);
        b.b.z0 = (float)(rc.depth * H); b.b.z1 = (float)((rc.depth + 1) * H);
        b.b.color = HslColor(0.60, 0.16, std::min(0.42, 0.16 + 0.028 * rc.depth));
        b.b.flags = 64;
        b.node = rc.node;
        boxes.push_back(b);
    }
    // files (and folders too small to open) become buildings on their terrace
    for (const RectInst& ri : tm.inst) {
        double w = ri.x1 - ri.x0, h = ri.y1 - ri.y0;
        if (w <= 0.05 || h <= 0.05) continue;
        double g = std::min(1.0, 0.08 * std::min(w, h));
        Box b{};
        b.b.x0 = (float)(ri.x0 + g); b.b.y0 = (float)(ri.y0 + g); b.b.x1 = (float)(ri.x1 - g); b.b.y1 = (float)(ri.y1 - g);
        double base = ri.pad * H;
        bool dir = (m.n[ri.node].flags & NF_DIR) != 0;
        double hgt = dir ? H * 0.8 : H * 0.6 + 0.55 * std::sqrt(w * h);
        b.b.z0 = (float)base; b.b.z1 = (float)(base + std::min(hgt, 1400.0));
        b.b.color = ri.color;
        b.b.flags = 0;
        b.node = ri.node;
        boxes.push_back(b);
    }
    if (boxes.size() > 16000000) boxes.resize(16000000);  // GPU culling counts in a float and one dispatch dimension
    nodeIndex.clear();
    nodeIndex.reserve(boxes.size());
    for (size_t i = 0; i < boxes.size(); i++) nodeIndex.push_back({boxes[i].node, (int)i});
    std::sort(nodeIndex.begin(), nodeIndex.end());
    bombs.clear(); debris.clear(); sinking.clear();
    statics.resize(boxes.size());
    for (size_t i = 0; i < boxes.size(); i++) statics[i] = boxes[i].b;
    staticDirty = true;
    buildMs = (NowSec() - t0) * 1000;
}

void City::ResetCamera() {
    EndOrbit();
    gyaw = -0.78; gpitch = 0.72; gdist = 6200; gtx = WORLD / 2; gty = WORLD / 2; gtz = 0;
}

int City::ExactBox(uint32_t node) const {
    if (node == NONE) return -1;
    auto it = std::lower_bound(nodeIndex.begin(), nodeIndex.end(), std::make_pair(node, -1));
    return (it != nodeIndex.end() && it->first == node) ? it->second : -1;
}

int City::BoxOf(const Model& m, uint32_t node) const {
    for (uint32_t c = node; c != NONE; c = m.n[c].parent) {
        auto it = std::lower_bound(nodeIndex.begin(), nodeIndex.end(), std::make_pair(c, -1));
        if (it != nodeIndex.end() && it->first == c) return it->second;
        if (c == root || c == 0) break;
    }
    return -1;
}

void City::FlyTo(const Model& m, uint32_t node) {
    EndOrbit();
    int bi = BoxOf(m, node);
    if (bi < 0) { ResetCamera(); return; }
    const BoxInst& b = boxes[bi].b;
    gtx = (b.x0 + b.x1) / 2; gty = (b.y0 + b.y1) / 2; gtz = b.z1;
    double size = std::max({(double)b.x1 - b.x0, (double)b.y1 - b.y0, ((double)b.z1 - b.z0) * 0.8});
    gdist = std::clamp(size * 2.4 + 30, 25.0, 9000.0);
}

void City::Frame(D2D1_RECT_F viewport, uint32_t hover, uint32_t sel) {
    vp = viewport;
    double cp = std::cos(pitch), sp = std::sin(pitch);
    eye[0] = (float)(tx + dist * cp * std::cos(yaw));
    eye[1] = (float)(ty + dist * cp * std::sin(yaw));
    eye[2] = (float)(tz + dist * sp);
    XMMATRIX V = XMMatrixLookAtLH(XMVectorSet(eye[0], eye[1], eye[2], 1), XMVectorSet((float)tx, (float)ty, (float)tz, 1), XMVectorSet(0, 0, 1, 0));
    float aspect = std::max(0.1f, (vp.right - vp.left) / std::max(1.f, vp.bottom - vp.top));
    float nearZ = (float)std::max(0.5, dist * 0.004), farZ = (float)(dist * 6 + WORLD * 3);
    XMMATRIX P = XMMatrixPerspectiveFovLH(XMConvertToRadians(45), aspect, nearZ, farZ);
    XMFLOAT4X4 vpm;
    XMStoreFloat4x4(&vpm, XMMatrixMultiply(V, P));
    memcpy(viewProj, &vpm, 64);
    selIdx = ExactBox(sel);
    hoverIdx = ExactBox(hover);
    drawList.clear();
    updates.clear();
    for (auto& s : sinking) {
        int bi = ExactBox(s.first);
        if (bi < 0) continue;
        BoxInst b = boxes[bi].b;
        double k = std::min(1.0, s.second);
        b.z1 = (float)(b.z0 + (b.z1 - b.z0) * (1 - k) + 0.2);
        b.color = 0x2A2522;
        if (memcmp(&b, &statics[bi], sizeof(b)) != 0) { statics[bi] = b; updates.push_back({bi, b}); }
    }
    // bombs: a dark shell with a glowing fuse
    for (auto& bm : bombs) {
        if (bm.exploded) continue;
        double r = std::max(2.0, dist * 0.012);
        drawList.push_back({(float)(bm.x - r), (float)(bm.y - r), (float)(bm.z - r), (float)(bm.x + r), (float)(bm.y + r), (float)(bm.z + r), 0x1A1A1E, 0});
        drawList.push_back({(float)(bm.x - r * 0.25), (float)(bm.y - r * 0.25), (float)(bm.z + r), (float)(bm.x + r * 0.25), (float)(bm.y + r * 0.25), (float)(bm.z + r * 1.6), 0xFFB030, 32});
    }
    for (auto& d : debris) {
        double s = d.size * std::max(0.15, d.life);
        drawList.push_back({(float)(d.x - s), (float)(d.y - s), (float)(d.z - s), (float)(d.x + s), (float)(d.y + s), (float)(d.z + s), d.color, d.life > 0.7 ? 32u : 0u});
    }
}

bool City::Animate(double dt) {
    bool input = false;
    if (!dragging && (std::fabs(velYaw) > 1e-4 || std::fabs(velPitch) > 1e-4)) {
        gyaw += velYaw * dt; gpitch = std::clamp(gpitch + velPitch * dt, 0.06, 1.53);
        double damp = std::exp(-dt * 3.5);
        velYaw *= damp; velPitch *= damp;
        if (std::fabs(velYaw) < 0.002) velYaw = 0;
        if (std::fabs(velPitch) < 0.002) velPitch = 0;
        input = true;
    }
    if (keyX || keyY || keyTurn || keyUp) {
        EndOrbit();
        double sp = gdist * 0.9 * dt;
        double fx = -std::cos(gyaw), fy = -std::sin(gyaw);  // forward on the ground (from eye to target)
        double rx = -fy, ry = fx;  // screen right, as in PanPx
        gtx += (fx * keyY + rx * keyX) * sp; gty += (fy * keyY + ry * keyX) * sp;
        gyaw += keyTurn * dt * 1.6;
        gdist = std::clamp(gdist * std::exp(-keyUp * dt * 1.5), 6.0, 20000.0);
        input = true;
    }
    double k = 1 - std::exp(-dt * 9.0);
    auto ang = [](double a, double b) { double d = std::remainder(b - a, 6.283185307179586); return d; };
    yaw += ang(yaw, gyaw) * k; pitch += (gpitch - pitch) * k;
    dist = std::exp(std::log(dist) + (std::log(gdist) - std::log(dist)) * k);
    if (orbitPivot) {
        OrbitTarget(yaw, pitch, tx, ty, tz);
        OrbitTarget(gyaw, gpitch, gtx, gty, gtz);
    } else {
        tx += (gtx - tx) * k; ty += (gty - ty) * k; tz += (gtz - tz) * k;
    }
    bool moving = std::fabs(ang(yaw, gyaw)) > 1e-4 || std::fabs(gpitch - pitch) > 1e-4 || std::fabs(std::log(gdist / dist)) > 1e-3 ||
                  std::fabs(gtx - tx) + std::fabs(gty - ty) + std::fabs(gtz - tz) > dist * 1e-4;
    if (!moving) { yaw = gyaw; pitch = gpitch; dist = gdist; tx = gtx; ty = gty; tz = gtz; }
    // bombs fall, explode into debris and fire
    for (auto& bm : bombs) {
        if (bm.exploded) continue;
        bm.t += dt;
        double fall = 0.5 * 2600 * bm.t * bm.t * std::max(0.3, dist / 1500);
        bm.z = std::max(bm.ztop, bm.ztop + dist * 0.9 - fall);
        if (bm.z <= bm.ztop + 0.01) {
            bm.exploded = true;
            flash = 1;
            uint32_t seed = (uint32_t)(bm.node * 2654435761u) | 1;
            auto rnd = [&]() { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return (seed & 0xFFFFFF) / 16777216.0; };
            const BoxInst& b = boxes[bm.box].b;
            double span = std::max(6.0, (double)std::max(b.x1 - b.x0, b.y1 - b.y0));
            double speed = std::min(std::max(span, dist * 0.08), dist * 0.35) * 2.2;
            for (int q = 0; q < 220; q++) {
                double a = rnd() * 6.2831853, up = 0.25 + rnd() * 0.9, v = speed * (0.3 + rnd());
                bool fire = q < 90;
                Debris d{bm.x + (rnd() - 0.5) * span * 0.5, bm.y + (rnd() - 0.5) * span * 0.5, bm.ztop + rnd() * 4,
                         std::cos(a) * v * (1 - up * 0.5), std::sin(a) * v * (1 - up * 0.5), v * up * 1.6,
                         1.0, std::max(0.6, std::min(span * (fire ? 0.06 : 0.035), dist * (fire ? 0.010 : 0.007)) * (0.5 + rnd())),
                         fire ? (q % 3 == 0 ? 0xFFE08A : (q % 3 == 1 ? 0xFF8A20 : 0xE0401A)) : b.color};
                debris.push_back(d);
            }
            sinking.push_back({bm.node, 0});
        }
    }
    double g = 1800 * std::max(0.3, dist / 1500);
    for (auto& d : debris) {
        d.vz -= g * dt;
        d.x += d.vx * dt; d.y += d.vy * dt; d.z += d.vz * dt;
        if (d.z < 0) { d.z = 0; d.vz = -d.vz * 0.3; d.vx *= 0.6; d.vy *= 0.6; }
        d.life -= dt * 0.55;
    }
    debris.erase(std::remove_if(debris.begin(), debris.end(), [](const Debris& d) { return d.life <= 0; }), debris.end());
    bombs.erase(std::remove_if(bombs.begin(), bombs.end(), [](const Bomb& b) { return b.exploded; }), bombs.end());
    for (auto& s : sinking) s.second = std::min(1.0, s.second + dt * 1.4);
    flash = std::max(0.0, flash - dt * 3);
    return moving || input || !bombs.empty() || !debris.empty() || flash > 0 ||
           std::any_of(sinking.begin(), sinking.end(), [](auto& s) { return s.second < 1; });
}

void City::DropBomb(int box) {
    if (box < 0 || box >= (int)boxes.size()) return;
    const BoxInst& b = boxes[box].b;
    Bomb bm{boxes[box].node, box, 0, (b.x0 + b.x1) / 2.0, (b.y0 + b.y1) / 2.0, (double)b.z1, (double)b.z1 + dist, false};
    bombs.push_back(bm);
}

void City::Ray(float x, float y, double o[3], double d[3]) const {
    XMFLOAT4X4 f; memcpy(&f, viewProj, 64);
    XMMATRIX inv = XMMatrixInverse(nullptr, XMLoadFloat4x4(&f));
    float nx = (x - vp.left) / std::max(1.f, vp.right - vp.left) * 2 - 1;
    float ny = 1 - (y - vp.top) / std::max(1.f, vp.bottom - vp.top) * 2;
    XMVECTOR a = XMVector3TransformCoord(XMVectorSet(nx, ny, 0, 1), inv);
    XMVECTOR b = XMVector3TransformCoord(XMVectorSet(nx, ny, 1, 1), inv);
    XMFLOAT3 A, B; XMStoreFloat3(&A, a); XMStoreFloat3(&B, b);
    o[0] = A.x; o[1] = A.y; o[2] = A.z;
    double dx = B.x - A.x, dy = B.y - A.y, dz = B.z - A.z, l = std::sqrt(dx * dx + dy * dy + dz * dz);
    d[0] = dx / l; d[1] = dy / l; d[2] = dz / l;
}

static int PickRay(const std::vector<City::Box>& boxes, const double o[3], const double d[3], double& tOut);

bool City::HitPoint(float x, float y, double out[3]) const {
    if (boxes.empty() || x < vp.left || x >= vp.right || y < vp.top || y >= vp.bottom) return false;
    double o[3], d[3];
    Ray(x, y, o, d);
    double t;
    if (PickRay(boxes, o, d, t) >= 0) { for (int k = 0; k < 3; k++) out[k] = o[k] + d[k] * t; return true; }
    if (d[2] < -1e-6) { t = -o[2] / d[2]; for (int k = 0; k < 3; k++) out[k] = o[k] + d[k] * t; return true; }  // ground plane
    return false;
}

void City::SetPivot(float x, float y) {
    pivot[0] = tx; pivot[1] = ty; pivot[2] = tz;
    HitPoint(x, y, pivot);
    const double dx = tx - pivot[0], dy = ty - pivot[1], dz = tz - pivot[2];
    const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    // Keep the clicked pivot separate from the look-at target so pressing the mouse does not reframe the scene.
    pivotOffset[0] = dx * sy - dy * cy;
    pivotOffset[1] = -dx * cy * sp - dy * sy * sp + dz * cp;
    pivotOffset[2] = dx * cy * cp + dy * sy * cp + dz * sp;
    orbitPivot = true;
    gtx = tx; gty = ty; gtz = tz; gdist = dist; gyaw = yaw; gpitch = pitch;
}

void City::OrbitTarget(double y, double p, double& x, double& yy, double& z) const {
    const double cy = std::cos(y), sy = std::sin(y), cp = std::cos(p), sp = std::sin(p);
    x = pivot[0] + pivotOffset[0] * sy - pivotOffset[1] * cy * sp + pivotOffset[2] * cy * cp;
    yy = pivot[1] - pivotOffset[0] * cy - pivotOffset[1] * sy * sp + pivotOffset[2] * sy * cp;
    z = pivot[2] + pivotOffset[1] * cp + pivotOffset[2] * sp;
}

void City::Orbit(float dx, float dy, double dtEv) {
    const double ky = -dx * 0.0055, oldPitch = gpitch;
    gyaw += ky; gpitch = std::clamp(gpitch + dy * 0.0045, 0.06, 1.53);
    yaw = gyaw; pitch = gpitch;
    if (orbitPivot) { OrbitTarget(yaw, pitch, tx, ty, tz); gtx = tx; gty = ty; gtz = tz; }
    const double inv = 1.0 / std::clamp(dtEv, 1 / 500.0, 1 / 20.0);
    velYaw = velYaw * 0.6 + ky * inv * 0.4;
    velPitch = velPitch * 0.6 + (gpitch - oldPitch) * inv * 0.4;
}

void City::EndOrbit() {
    if (!orbitPivot) return;
    orbitPivot = false; velYaw = velPitch = 0;
    gtx = tx; gty = ty; gtz = tz; gdist = dist; gyaw = yaw; gpitch = pitch;
}

int City::Pick(float x, float y) const {
    if (boxes.empty() || x < vp.left || x >= vp.right || y < vp.top || y >= vp.bottom) return -1;
    double o[3], d[3];
    Ray(x, y, o, d);
    double t;
    return PickRay(boxes, o, d, t);
}

static int PickRay(const std::vector<City::Box>& boxes, const double o[3], const double d[3], double& tOut) {
    double inv[3] = {1 / (std::fabs(d[0]) > 1e-12 ? d[0] : 1e-12), 1 / (std::fabs(d[1]) > 1e-12 ? d[1] : 1e-12), 1 / (std::fabs(d[2]) > 1e-12 ? d[2] : 1e-12)};
    double best = 1e300; int bi = -1;
    for (size_t i = 0; i < boxes.size(); i++) {
        const BoxInst& b = boxes[i].b;
        double t1 = (b.x0 - o[0]) * inv[0], t2 = (b.x1 - o[0]) * inv[0];
        double tmin = std::min(t1, t2), tmax = std::max(t1, t2);
        t1 = (b.y0 - o[1]) * inv[1]; t2 = (b.y1 - o[1]) * inv[1];
        tmin = std::max(tmin, std::min(t1, t2)); tmax = std::min(tmax, std::max(t1, t2));
        if (tmax < tmin) continue;
        t1 = (b.z0 - o[2]) * inv[2]; t2 = (b.z1 - o[2]) * inv[2];
        tmin = std::max(tmin, std::min(t1, t2)); tmax = std::min(tmax, std::max(t1, t2));
        if (tmax < tmin || tmax < 0) continue;
        double t = std::max(0.0, tmin);
        // terraces under a building lose ties to the building on top of them
        if (t < best - 1e-6 || (std::fabs(t - best) <= 1e-6 && !(b.flags & 64))) { best = t; bi = (int)i; }
    }
    tOut = best;
    return bi;
}

bool City::Project(double x, double y, double z, float& sx, float& sy) const {
    const float* m = viewProj;
    double cx = x * m[0] + y * m[4] + z * m[8] + m[12];
    double cy = x * m[1] + y * m[5] + z * m[9] + m[13];
    double cw = x * m[3] + y * m[7] + z * m[11] + m[15];
    if (cw <= 1e-6) return false;
    sx = (float)(vp.left + (cx / cw * 0.5 + 0.5) * (vp.right - vp.left));
    sy = (float)(vp.top + (0.5 - cy / cw * 0.5) * (vp.bottom - vp.top));
    return true;
}

void City::PanPx(float dx, float dy) {
    EndOrbit();
    double h = vp.bottom - vp.top;
    double scale = 2 * dist * std::tan(XMConvertToRadians(22.5)) / std::max(1.0, h);
    double fx = -std::cos(gyaw), fy = -std::sin(gyaw);  // camera forward on the ground
    double rx = -fy, ry = fx;                            // right
    gtx -= (rx * dx - fx * dy) * scale; gty -= (ry * dx - fy * dy) * scale;
    tx = gtx; ty = gty;
}

void City::ZoomAt(double factor, float x, float y) {
    EndOrbit();
    double p[3];
    double nd = std::clamp(gdist * factor, 6.0, 20000.0);
    double f = nd / gdist;
    if (HitPoint(x, y, p)) {
        // scaling the whole camera about the hit point keeps that point under the cursor
        gtx = p[0] + (gtx - p[0]) * f; gty = p[1] + (gty - p[1]) * f; gtz = p[2] + (gtz - p[2]) * f;
    }
    gdist = nd;
}
