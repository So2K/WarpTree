#include "fractal.h"
#include <cmath>
#include <algorithm>
#include <cstring>

static const double PI = 3.14159265358979, TAN = 0.42;  // half of the vertical field of view
static const double CLOSEST = 0.004;
static const uint32_t BLOCK = 254;     // a tile that is a folder: the ground its files stand on
static const double TALL = 3;          // blocks on blocks with a plate on top, in lifts
using V3 = Fractal::V3;
using Quat = Fractal::Quat;

static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
static double Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static double Len(V3 a) { return std::sqrt(Dot(a, a)); }
static V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static Quat Mul(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static Quat Unit(Quat q) { const double l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); return {q.x / l, q.y / l, q.z / l, q.w / l}; }
static V3 Turn(Quat q, V3 v) { const V3 u{q.x, q.y, q.z}, t = Cross(u, v) * 2; return v + t * q.w + Cross(u, t); }
static Quat Inverse(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
static Quat Around(V3 axis, double a) { const double s = std::sin(a / 2); return {axis.x * s, axis.y * s, axis.z * s, std::cos(a / 2)}; }
// the camera that looks at the centre from this direction, poles upright
static Quat LookFrom(V3 d) { return Unit(Mul(Around({0, 1, 0}, std::atan2(d.x, d.z)), Around({1, 0, 0}, -std::asin(std::clamp(d.y / Len(d), -1.0, 1.0))))); }
static double Share(const Fractal::Area& a) { return (double)(a.u1 - a.u0) * (a.v1 - a.v0); }

// ======================= the surface =======================
// z -> z^8 + k * p + j: k = j = 0 is exactly the unit sphere, k = 1 the Mandelbulb, j alone a Julia set.

static const double DISH_AT = 1.327, DISH_R = 0.5, DISH_R0 = 0.327, TRENCH = 0.015, TRENCH_DEEP = 0.035;

double Fractal::Distance(V3 p) const {
    if (shape == 0) {
        const double g = grown * grown * (3 - 2 * grown), r = Len(p);
        double b = std::max(r - 1, DISH_R0 + (DISH_R - DISH_R0) * g - Len(p - dish * DISH_AT));
        return std::max(b, -std::max(std::fabs(p.y) - TRENCH, 1 - TRENCH_DEEP * g - r));
    }
    double wx = p.x, wy = p.y, wz = p.z, m = Dot(p, p), dz = 1;
    const double cx = p.x * k + jx, cy = p.y * k + jy, cz = p.z * k + jz;
    for (int i = 0; i < iterations; i++) {
        dz = 8 * m * m * m * std::sqrt(m) * dz + k;
        const double x = wx, y = wy, z = wz, x2 = x * x, y2 = y * y, z2 = z * z, x4 = x2 * x2, y4 = y2 * y2, z4 = z2 * z2;
        const double k3 = std::max(x2 + z2, 1e-5), k2 = 1 / (k3 * k3 * k3 * std::sqrt(k3));
        const double k1 = x4 + y4 + z4 - 6 * y2 * z2 - 6 * x2 * y2 + 2 * z2 * x2, k4 = x2 - y2 + z2;
        wx = cx + 64 * x * y * z * (x2 - z2) * k4 * (x4 - 6 * x2 * z2 + z4) * k1 * k2;
        wy = cy - 16 * y2 * k3 * k4 * k4 + k1 * k1;
        wz = cz - 8 * y * k4 * (x4 * x4 - 28 * x4 * x2 * z2 + 70 * x4 * z4 - 28 * x2 * z2 * z4 + z4 * z4) * k1 * k2;
        m = wx * wx + wy * wy + wz * wz;
        if (m > 256 || (m < 1e-3 && k + std::fabs(jx) + std::fabs(jy) + std::fabs(jz) < 0.4)) break;
    }
    m = std::max(m, 1e-20);
    return std::clamp(0.25 * std::log(m) * std::sqrt(m) / std::max(dz, 1e-30), -0.02, 10.0);
}

bool Fractal::March(V3 o, V3 d, double& t, double px) const {
    const double R = 1.35, b = Dot(o, d), c = Dot(o, o) - R * R, h = b * b - c;
    if (h < 0) return false;
    const double end = -b + std::sqrt(h);
    t = std::max(0.0, -b - std::sqrt(h));
    for (int i = 0; i < 220 && t < end; i++) {
        const double s = Distance(o + d * t);
        if (s < std::max(px * t, 1e-6)) return true;
        t += s;
    }
    return false;
}

void Fractal::ToUv(V3 p, double& u, double& v) {
    u = std::atan2(p.z, p.x) / (2 * PI) + 0.5;
    v = (1 - p.y / std::max(Len(p), 1e-12)) / 2;
}

V3 Fractal::FromUv(double u, double v) {
    const double a = (u - 0.5) * 2 * PI, y = 1 - 2 * v, s = std::sqrt(std::max(0.0, 1 - y * y));
    return {std::cos(a) * s, y, std::sin(a) * s};
}

// The same as brickAt() in the shader.
double Fractal::Rise(V3 p) const {
    const double len = Len(p); double u, v; uint32_t node;
    ToUv(p, u, v);
    const FracTile* t = TileAt(u, v, node);
    if (!t) return 0;
    const double y = p.y / len, s = std::max(std::sqrt(std::max(0.0, 1 - y * y)), 0.004);
    double d[4] = {(u - t->u0) * 2 * PI * s, (v - t->v0) * 2 / s, (t->u1 - u) * 2 * PI * s, (t->v1 - v) * 2 / s};
    const double small_ = std::min(d[0] + d[2], d[1] + d[3]);
    const double low = (t->kind >> 8 & 4095) / 2047.5 * lift, high = (t->kind >> 20) / 2047.5 * lift;
    const double g = grown * grown * (3 - 2 * grown);
    const double calm = std::clamp((std::fabs(p.y) - 0.022) / 0.006, 0.0, 1.0) * std::clamp(std::fabs(DISH_R0 + (DISH_R - DISH_R0) * g - Len(p - dish * DISH_AT)) / 0.012, 0.0, 1.0);
    if ((t->kind & 255) == BLOCK) return calm * (low + (high - low) * std::clamp(std::min({d[0], d[1], d[2], d[3]}) / std::max(1e-9, std::min(0.3 * (high - low), 0.01 * small_)), 0.0, 1.0));
    const double gap = std::min(0.0012 * lift / 0.014, 0.05 * small_);
    const double ex = std::min(d[0], d[2]) - gap, ey = std::min(d[1], d[3]) - gap, e = std::min({ex, ey, (ex + ey - std::min(0.2 * small_, 0.06)) * 0.7071});
    uint32_t a, b; memcpy(&a, &t->u0, 4); memcpy(&b, &t->v0, 4);
    uint32_t x = a * 73856093u ^ b * 19349663u;
    x = (x ^ 61) ^ (x >> 16); x *= 9; x ^= x >> 4; x *= 0x27d4eb2d; x ^= x >> 15;
    const double top_ = std::min(lift, 0.16 * small_) * (0.45 + 0.55 * ((x & 0xFFFFFF) / 16777216.0));
    return calm * (low + top_ * std::clamp(e / std::max(1e-9, std::min(0.045 * small_, lift * 0.5)), 0.0, 1.0));
}

void Fractal::SetFormula() {
    const double g = grown * grown * (3 - 2 * grown), j = shape == 2 ? g : 0;
    k = shape == 1 ? g : 0;
    jx = 0.42 * j; jy = -0.56 * j; jz = 0.38 * j;
}

// ======================= files on the surface =======================

// edges: for each side (left, top, right, bottom; 8 bits each) the depth of the outermost folder that ends there
void Fractal::Add(const Model& m, uint32_t node, uint32_t colorNode, double x0, double y0, double x1, double y1, uint32_t edges) {
    const uint32_t d = m.Dominant(colorNode);
    const double h = Hash01(colorNode * 2654435761u) - 0.5;  // every file its own shade
    const uint32_t shade = MixColor(paint, h > 0 ? 0xFFFFFF : 0x0A0D14, std::fabs(h) * 0.62);
    const uint32_t ext = m.IsDir(d) ? NONE : m.n[d].ext;
    // node != colorNode, or a folder: files too small to be told apart from here
    const uint32_t kind = node != colorNode || m.IsDir(node) ? 255 : ext < kinds.size() ? kinds[ext] : 0;
    (clip.on ? close.tiles : tiles).push_back({(float)(x0 / (2 * PI)), (float)(y0 / 2), (float)(x1 / (2 * PI)), (float)(y1 / 2), shade, edges, ext, kind | (uint32_t)std::lround(std::min(ground, 2.0) * 2047.5) << 8});
    (clip.on ? close.tileNode : tileNode).push_back(node);
}

void Fractal::Lay(const Model& m, uint32_t node, double x0, double y0, double x1, double y1, uint32_t edges, int depth) {
    if (quit) return;
    const double tx = clip.tx, ty = clip.ty, w = x1 - x0, h = y1 - y0;
    if (clip.on) {
        bool in = false;
        for (int s = -1; s <= 1; s++) in |= x1 + s * 2 * PI > clip.x0 && x0 + s * 2 * PI < clip.x1;
        if (!in || y1 <= clip.y0 || y0 >= clip.y1) return;
    }
    if (node != top) (clip.on ? close.areas : areas).push_back({node, (float)(x0 / (2 * PI)), (float)(y0 / 2), (float)(x1 / (2 * PI)), (float)(y1 / 2), m.IsDir(node)});
    if (depth >= (int)scratch.size() || !m.IsDir(node) || w * h < 12 * tx * ty || w < 1.5 * tx || h < 1.5 * ty) { Add(m, node, node, x0, y0, x1, y1, edges); return; }
    auto& kids = scratch[depth];
    kids.clear();
    // the children come biggest first: from the first one that is dust on, the others need not even be read
    double left = (double)m.Room(node);
    const double dust = left * 4 * tx * ty / (w * h);
    bool more = false;
    for (uint32_t j = 0; j < m.n[node].count && !more; j++) if (uint32_t c = m.Kids(node)[j]; m.Live(c) && m.Share(c)) { kids.push_back(c); more = (double)m.Share(c) < dust; }
    if (kids.empty()) { Add(m, node, node, x0, y0, x1, y1, edges); return; }
    auto bigger = [&](uint32_t a, uint32_t b) { return m.Share(a) > m.Share(b); };
    if (!std::is_sorted(kids.begin(), kids.end(), bigger)) std::stable_sort(kids.begin(), kids.end(), bigger);
    const int levelWas = level; const double groundWas = ground;
    if (shape == 0 && (node == base || (depth > baseDepth && (kids.size() > 1 || !m.IsDir(kids[0]))))) {
        // the folder is a block: it stands back from its share, which leaves a street, and its files stand on it
        if (node != base) {
            static const double street[] = {0.017, 0.0085, 0.0042, 0.0021, 0.001}, step[] = {0.95, 0.50, 0.28, 0.14, 0.05};
            const double ya = 1 - y0, yb = 1 - y1, sine = std::sqrt(std::max(0.01, 1 - (ya * ya + ya * yb + yb * yb) / 3)), least = std::min(w * sine, h / sine);
            const int k = std::min(level, 4);
            const double back = std::min(street[k] / 2, 0.028 * least), edge = std::min(street[k] * 0.28, 0.014 * least);
            const bool north = y0 < 1e-9, south = y1 > 2 - 1e-9;  // no street round a pole: it would be a bald spot
            x0 += back / sine; x1 -= back / sine; if (!north) y0 += back * sine; if (!south) y1 -= back * sine;
            ground = std::min(2.0, ground + step[k] * (0.5 + 0.5 * Hash01(node * 7919u + 3)));
            level++;
            auto& own = (clip.on ? close.areas : areas).back();
            if (node != top) { own.u0 = (float)(x0 / (2 * PI)); own.v0 = (float)(y0 / 2); own.u1 = (float)(x1 / (2 * PI)); own.v1 = (float)(y1 / 2); }
            const uint32_t heights = (uint32_t)std::lround(groundWas * 2047.5) << 8 | (uint32_t)std::lround(ground * 2047.5) << 20;
            (clip.on ? close.tiles : tiles).push_back({(float)(x0 / (2 * PI)), (float)(y0 / 2), (float)(x1 / (2 * PI)), (float)(y1 / 2), paint, (uint32_t)level, NONE, BLOCK | heights});
            x0 += edge / sine; x1 -= edge / sine; if (!north) y0 += edge * sine; if (!south) y1 -= edge * sine;
        } else (clip.on ? close.tiles : tiles).push_back({(float)(x0 / (2 * PI)), (float)(y0 / 2), (float)(x1 / (2 * PI)), (float)(y1 / 2), 0x3A4250, 0, NONE, BLOCK});
        (clip.on ? close.tileNode : tileNode).push_back(node);
    }
    const uint32_t mine = (uint32_t)std::clamp(depth - baseDepth + 1, 1, 255), before = paint;
    double ax = x0, ay = y0;
    // a side that lies on the side of this folder belongs to it, the others are walls between its items
    auto sides = [&](double l, double t, double r, double b) {
        const double e = 1e-10;
        return (l - x0 < e ? edges & 0xFF : mine) | (t - y0 < e ? edges & 0xFF00 : mine << 8) | (x1 - r < e ? edges & 0xFF0000 : mine << 16) | (y1 - b < e ? edges & 0xFF000000 : mine << 24);
    };
    for (size_t a = 0; a < kids.size();) {
        const double rw = x1 - ax, rh = y1 - ay;
        if (rw <= 0 || rh <= 0) break;
        const double unit = rw * rh / left;
        if (m.Share(kids[a]) * unit < 4 * tx * ty) { if (node == base) paint = 0x6B7688; Add(m, node, kids[a], ax, ay, x1, y1, sides(ax, ay, x1, y1)); break; }  // the rest is dust
        // the true proportions on the ball: towards a pole everything gets narrow and tall, so it is cut across
        const double ya = 1 - ay, yb = 1 - y1, sine = std::sqrt(std::max(0.01, 1 - (ya * ya + ya * yb + yb * yb) / 3));
        const bool column = rw * sine >= rh / sine;
        const double side = column ? rh : rw, look = column ? rh / sine : rw * sine, first = m.Share(kids[a]) * unit;
        double sum = 0, worst = 1e300;
        size_t b = a;
        for (; b < kids.size(); b++) {
            if (more && b > a && b + 1 == kids.size()) break;  // it stands for all the rest
            const double s = m.Share(kids[b]) * unit, all = sum + s;
            const double q = std::max(look * look * first / (all * all), all * all / (look * look * s));
            if (q > worst) break;
            worst = q; sum = all;
        }
        const double thick = b == kids.size() ? (column ? rw : rh) : sum / side;
        double at = column ? ay : ax;
        for (size_t i = a; i < b; i++) {
            const uint32_t c = kids[i];
            const double s = m.Share(c) * unit / sum * side, to = i + 1 == b ? (column ? y1 : x1) : at + s;
            left -= (double)m.Share(c);
            if (node == base) {
                static const uint32_t own[] = {0x4C8DFF, 0xFF8A3D, 0x3CCB6E, 0xE858B8, 0xF4CF3A, 0x9B6BFF, 0x2EC9D2, 0xF0504E, 0xA6D23C, 0xC48A5E};
                paint = i < std::size(own) ? own[i] : 0x6B7688;
                if (!clip.on) groups.push_back({c, paint});
            } else if (m.n[node].parent == base) paint = MixColor(before, Hash01(c * 40503u + 7) > 0.5 ? 0xFFFFFF : 0x0A0D14, Hash01(c * 40503u) * 0.30);
            if (column) Lay(m, c, ax, at, ax + thick, to, sides(ax, at, ax + thick, to), depth + 1);
            else Lay(m, c, at, ay, to, ay + thick, sides(at, ay, to, ay + thick), depth + 1);
            at = to;
        }
        (column ? ax : ay) += thick;
        a = b;
    }
    paint = before; level = levelWas; ground = groundWas;
}

void Fractal::Paint() {
    std::vector<uint32_t> c(tiles.size());
    for (size_t i = 0; i < tiles.size(); i++) {
        uint32_t q = tiles[i].color;
        if (hi != NONE && tiles[i].ext != hi) { const uint32_t g = (((q >> 16) & 255) * 3 + ((q >> 8) & 255) * 5 + (q & 255) * 2) / 40; q = g << 16 | g << 8 | g; }
        c[i] = 0xFF000000 | q;
    }
    colors.resize(ids.size());
    for (size_t i = 0; i < ids.size(); i++) colors[i] = ids[i] < c.size() ? c[ids[i]] : 0xFF000000;
    // walls of the outer folders, so that they still show from far away
    for (const FracTile& t : tiles) {
        if ((t.kind & 255) == BLOCK) continue;
        const int x0 = std::max(0, (int)std::ceil(t.u0 * TW - 0.5)), x1 = std::min(TW, (int)std::ceil(t.u1 * TW - 0.5)) - 1;
        const int y0 = std::max(0, (int)std::ceil(t.v0 * TH - 0.5)), y1 = std::min(TH, (int)std::ceil(t.v1 * TH - 0.5)) - 1;
        if (x1 < x0 || y1 < y0) continue;
        auto dark = [&](int ax, int ay, int bx, int by) {
            for (int y = ay; y <= by; y++) for (int x = ax; x <= bx; x++) { uint32_t& p = colors[(size_t)y * TW + x]; p = 0xFF000000 | ((p >> 2) & 0x3F3F3F); }
        };
        if ((t.edges & 0xFF) <= 3) dark(x0, y0, x0, y1);
        if ((t.edges >> 8 & 0xFF) <= 3) dark(x0, y0, x1, y0);
        if ((t.edges >> 16 & 0xFF) <= 3) dark(x1, y0, x1, y1);
        if ((t.edges >> 24) <= 3) dark(x0, y1, x1, y1);
    }
    newColors = false; newTiles = true;
}

void Fractal::Build(const Model& m) {
    const double t0 = NowSec();
    const size_t tilesWere = tiles.size();
    if (top == NONE || top >= m.n.size()) top = root;
    while (top != root && !m.Live(top)) top = m.n[top].parent == NONE ? root : m.n[top].parent;
    tiles.clear(); tileNode.clear(); areas.clear(); index.clear(); groups.clear();
    base = top < m.n.size() ? Skip(m, top) : top; baseDepth = 0; paint = 0x6B7688; level = 0; ground = 0;
    kinds.resize(m.exts.size());
    for (size_t i = 0; i < kinds.size(); i++) kinds[i] = (uint8_t)FaceOf(m.exts[i].name);
    clip = {}; clip.tx = 2 * PI / TW; clip.ty = 2.0 / TH;
    close.on = false; close.at = 0; close.seen[0] = 0; close.index.clear(); close.areas.clear();
    for (uint32_t c = base; c != top && c != NONE; c = m.n[c].parent) baseDepth++;
    if (scratch.empty()) scratch.resize(220);
    if (top < m.n.size() && m.n[top].alloc) Lay(m, top, 0, 0, 2 * PI, 2, 0x01010101, 0);
    ids.assign((size_t)TW * TH, 0);
    for (size_t i = 0; i < tiles.size(); i++) {
        const FracTile& t = tiles[i];
        const int x0 = std::max(0, (int)std::ceil(t.u0 * TW - 0.5)), x1 = std::min(TW, (int)std::ceil(t.u1 * TW - 0.5));
        const int y0 = std::max(0, (int)std::ceil(t.v0 * TH - 0.5)), y1 = std::min(TH, (int)std::ceil(t.v1 * TH - 0.5));
        if (x1 > x0) for (int y = y0; y < y1; y++) std::fill_n(ids.begin() + (size_t)y * TW + x0, x1 - x0, (uint32_t)i);
    }
    std::stable_sort(areas.begin(), areas.end(), [](const Area& a, const Area& b) { return Share(a) > Share(b); });
    index.reserve(areas.size());
    for (size_t i = 0; i < areas.size(); i++) index.emplace(areas[i].node, (int)i);
    if (!groups.empty() && frontFor != top) {
        frontFor = top;
        // the first look goes where the most of the large folders are in view, the bigger the better
        std::unordered_map<uint32_t, int> of;
        for (size_t i = 0; i < groups.size() && i < 10; i++) of.emplace(groups[i].node, (int)i);
        struct Dot3 { V3 d; int g; };
        std::vector<Dot3> dots;
        for (int y = 0; y < 24; y++) for (int x = 0; x < 48; x++) {
            const double u = (x + 0.5) / 48, v = (y + 0.5) / 24;
            const uint32_t t = ids[(size_t)(v * TH) * TW + (size_t)(u * TW)];
            if (t >= tileNode.size()) continue;
            if (auto it = of.find(GroupOf(m, tileNode[t])); it != of.end()) dots.push_back({FromUv(u, v), it->second});
        }
        double best = -1;
        for (int yaw = 0; yaw < 36; yaw++) for (double v : {0.34, 0.62}) {
            const V3 to = FromUv((yaw + 0.5) / 36, v);
            double seen[10] = {}, score = 0;
            for (const Dot3& d : dots) if (const double c = Dot(d.d, to); c > 0.25) seen[d.g] += c;
            for (double q : seen) score += std::sqrt(q);
            if (score > best * (v > 0.5 ? 1.08 : 1)) { best = score; front = to; }
        }
        auto dishOf = [](V3 f) { const V3 d = Turn(LookFrom(f), {0.36, 0.43, 0}) + f * 0.82; return d * (1 / Len(d)); };
        dish = dishOf(front);
        // the big dish is dug where one of the heaviest files lies, as long as that is neither at a pole nor in the trench
        if (shape == 0) for (size_t i = 0, files = 0; i < areas.size() && files < 24; i++) {
            const Area& a = areas[i];
            if (a.dir) continue;
            files++;
            const V3 at = FromUv((a.u0 + a.u1) / 2, (a.v0 + a.v1) / 2);
            if (std::fabs(at.y) < 0.44 || std::fabs(at.y) > 0.82) continue;
            double near_ = -1;
            for (int yaw = 0; yaw < 144; yaw++) for (int q = 0; q < 24; q++) {
                const V3 f = FromUv((yaw + 0.5) / 144, 0.22 + 0.56 * q / 23);
                if (const double c = Dot(dishOf(f), at); c > near_) { near_ = c; front = f; }
            }
            dish = at;
            break;
        }
        if (whole && !turned) { goal.q = LookFrom(front); if (tilesWere == 0) cur.q = goal.q; }
    }
    Paint();
    stale = hard = false; labelsOld = true; builtAt = NowSec();
    buildMs = (builtAt - t0) * 1000;
}

const FracTile* Fractal::TileAt(double u, double v, uint32_t& node) const {
    node = NONE;
    auto look = [&](const std::vector<FracTile>& ts, const std::vector<uint32_t>& of, const std::vector<uint32_t>& map, int w, int h, double fx, double fy, bool round) -> const FracTile* {
        const int x = std::clamp((int)(fx * w), 0, w - 1), y = std::clamp((int)(fy * h), 0, h - 1);
        const float fu = (float)u, fv = (float)v;
        auto in = [&](uint32_t i) { return i < ts.size() && fu >= ts[i].u0 && fu <= ts[i].u1 && fv >= ts[i].v0 && fv <= ts[i].v1; };
        uint32_t i = map[(size_t)y * w + x];
        // a block lies under all its files: near an edge the file wins, and the inner block over the outer one
        uint32_t under = in(i) ? i : NONE;
        const bool plain = under != NONE && (ts[i].kind & 255) != BLOCK;
        for (int k = 0; k < 9 && !plain; k++) {
            const int ax = x + k % 3 - 1, ay = std::clamp(y + k / 3 - 1, 0, h - 1);
            const uint32_t o = map[(size_t)ay * w + (round ? (ax + w) % w : std::clamp(ax, 0, w - 1))];
            if (!in(o)) continue;
            if ((ts[o].kind & 255) != BLOCK) { under = o; break; }
            if (under == NONE || o > under) under = o;
        }
        if (under != NONE) i = under;
        if (i >= ts.size()) return nullptr;
        node = of[i];
        return &ts[i];
    };
    const double uc = u + std::round((close.u0 + close.u1) / 2 - u);
    if (close.on && uc >= close.u0 && uc <= close.u1 && v >= close.v0 && v <= close.v1)
        if (auto* t = look(close.tiles, close.tileNode, close.ids, DW, DH, (uc - close.u0) / (close.u1 - close.u0), (v - close.v0) / (close.v1 - close.v0), false)) return t;
    if (tiles.empty() || ids.empty()) return nullptr;
    return look(tiles, tileNode, ids, TW, TH, u, v, true);
}

double Fractal::Closest() const { return shape == 0 ? 0.0008 : CLOSEST; }

// Laid out from the same rectangles with a finer limit: every piece stays where it was, "too small to see" splits into files.
void Fractal::Zoom(const Model& m) {
    if (Morphing() || tiles.empty()) { close.on = false; close.seen[0] = 0; return; }
    const double now[14] = {1, cur.q.x, cur.q.y, cur.q.z, cur.q.w, cur.dist, cur.ox, cur.oy, vp.left, vp.top, vp.right, vp.bottom, (double)shape, (double)top};
    if (!memcmp(now, close.seen, sizeof(now))) return;
    memcpy(close.seen, now, sizeof(now));
    const V3 e = Eye();
    struct Uv { double u, v; } hit[121]; int n = 0;
    double least = 1e9, sx = 0, sz = 0;
    for (int i = 0; i < 121; i++) {
        const V3 d = RayOf(vp.left + (vp.right - vp.left) * (i % 11) / 10.f, vp.top + (vp.bottom - vp.top) * (i / 11) / 10.f, cur, vp);
        double t;
        if (!March(e, d, t, 1e-3)) continue;
        const V3 p = e + d * t;
        ToUv(p, hit[n].u, hit[n].v); n++;
        least = std::min(least, t); sx += p.x; sz += p.z;
    }
    const double f = (vp.bottom - vp.top) / 2 / TAN;
    if (n < 4 || 2 * PI / TW * f / std::max(1e-6, least) < 1.6) { close.on = false; return; }  // the whole map is fine enough
    const double mid = std::atan2(sz, sx) / (2 * PI) + 0.5;
    double a = 1, b = -1, c = 1, d = 0;
    for (int i = 0; i < n; i++) {
        double du = hit[i].u - mid; du -= std::round(du);
        a = std::min(a, du); b = std::max(b, du); c = std::min(c, hit[i].v); d = std::max(d, hit[i].v);
    }
    auto wall = [](double x) { return std::clamp(x, 0.0, 1.0); };
    const double have = (close.u1 - close.u0) * (close.v1 - close.v0), need = std::max(1e-14, (b - a) * (d - c));
    const double at_ = mid + std::round((close.u0 + close.u1) / 2 - mid);
    if (close.on && (close.u1 - close.u0 > 0.999 || (at_ + a >= close.u0 && at_ + b <= close.u1)) && wall(c) >= close.v0 && wall(d) <= close.v1 && have < need * 8) return;
    if (worker.joinable() || NowSec() - close.at < close.ms * 0.003) { needMore = true; close.seen[0] = 0; return; }
    const double gu = std::max(1e-7, (b - a) * 0.3), gv = std::max(1e-7, (d - c) * 0.3);
    double u0 = mid + a - gu, u1 = mid + b + gu;
    if (u1 - u0 > 1) { u0 = mid - 0.5; u1 = mid + 0.5; }
    const double v0 = wall(c - gv), v1 = wall(d + gv);
    if (u1 <= u0 || v1 <= v0) { close.on = false; return; }
    if (aside) { Start(m, true, u0, v0, u1, v1); needMore = true; close.seen[0] = 0; return; }
    Closer(m, u0, v0, u1, v1);
}

void Fractal::Closer(const Model& m, double u0, double v0, double u1, double v1) {
    const double t0 = NowSec();
    close.tiles.clear(); close.tileNode.clear(); close.areas.clear(); close.index.clear();
    close.on = false;
    close.u0 = u0; close.v0 = v0; close.u1 = u1; close.v1 = v1;
    const double wu = u1 - u0, wv = v1 - v0;
    clip = {true, close.u0 * 2 * PI, close.v0 * 2, close.u1 * 2 * PI, close.v1 * 2, std::min(wu * 2 * PI / DW, 2 * PI / TW), std::min(wv * 2 / DH, 2.0 / TH)};
    paint = 0x6B7688;
    Lay(m, top, 0, 0, 2 * PI, 2, 0x01010101, 0);
    clip.on = false;
    close.ids.assign((size_t)DW * DH, NONE);
    for (size_t i = 0; i < close.tiles.size(); i++) {
        const FracTile& t = close.tiles[i];
        auto at = [](double x, int n) { return std::max(0, (int)std::ceil(std::clamp(x, 0.0, 1.0) * n - 0.5)); };
        const int y0 = at((t.v0 - close.v0) / wv, DH), y1 = at((t.v1 - close.v0) / wv, DH);
        for (int s = -1; s <= 1; s++) if (const int x0 = at((t.u0 + s - close.u0) / wu, DW), x1 = at((t.u1 + s - close.u0) / wu, DW); x1 > x0) for (int y = y0; y < y1; y++) std::fill_n(close.ids.begin() + (size_t)y * DW + x0, x1 - x0, (uint32_t)i);
    }
    std::stable_sort(close.areas.begin(), close.areas.end(), [](const Area& p, const Area& q) { return Share(p) > Share(q); });
    close.index.reserve(close.areas.size());
    for (size_t i = 0; i < close.areas.size(); i++) close.index.emplace(close.areas[i].node, (int)i);
    close.on = close.fresh = true; close.at = NowSec(); close.ms = (close.at - t0) * 1000;
    labelsOld = true;
}

// ======================= laying out beside the window =======================
// Millions of files take a moment, and on a PC short of memory much longer. The picture is laid out by a second Fractal on
// a thread of its own; the window goes on showing the last one and takes the new one over when it is whole.

void Fractal::Start(const Model& m, bool near_, double u0, double v0, double u1, double v1) {
    if (!twin) twin = std::make_unique<Fractal>();
    Fractal& t = *twin;
    t.root = root; t.top = top; t.shape = shape; t.hi = hi; t.front = front; t.frontFor = frontFor; t.quit = false; t.done = false;
    t.base = base; t.baseDepth = baseDepth; t.kinds = kinds; t.whole = false;
    twinNear = near_; twinAge = builtAt;
    if (!near_) stale = hard = false;  // what changes from now on is seen by the next one
    auto run = [&t, &m, near_, u0, v0, u1, v1] {
        { WT_READS_TREE; if (near_) { if (t.scratch.empty()) t.scratch.resize(220); t.Closer(m, u0, v0, u1, v1); } else t.Build(m); }
        t.done = true;
    };
    try { worker = std::thread(run); } catch (const std::system_error&) { run(); }
}

void Fractal::Take() {
    if (!twin || !twin->done) return;
    if (worker.joinable()) worker.join();
    Fractal& t = *twin;
    t.done = false;
    if (t.quit || t.shape != shape || t.top != top) { if (!twinNear) stale = hard = true; return; }
    if (twinNear) {
        if (twinAge != builtAt) return;  // the surface itself was laid out again meanwhile
        std::swap(close.tiles, t.close.tiles); std::swap(close.tileNode, t.close.tileNode); std::swap(close.ids, t.close.ids);
        std::swap(close.areas, t.close.areas); std::swap(close.index, t.close.index);
        close.u0 = t.close.u0; close.v0 = t.close.v0; close.u1 = t.close.u1; close.v1 = t.close.v1;
        close.on = close.fresh = true; close.at = NowSec(); close.ms = t.close.ms;
    } else {
        const bool first = tiles.empty();
        std::swap(tiles, t.tiles); std::swap(tileNode, t.tileNode); std::swap(areas, t.areas); std::swap(index, t.index); std::swap(groups, t.groups);
        std::swap(ids, t.ids); std::swap(colors, t.colors); std::swap(kinds, t.kinds);
        base = t.base; baseDepth = t.baseDepth; buildMs = t.buildMs; builtAt = NowSec();
        if (frontFor != t.frontFor) {
            frontFor = t.frontFor; front = t.front; dish = t.dish;
            if (whole && !turned) { goal.q = LookFrom(front); if (first) cur.q = goal.q; }
        }
        close.on = false; close.at = 0; close.seen[0] = 0;
        newTiles = true; newColors = t.hi != hi;
    }
    labelsOld = true;
}

void Fractal::Halt() {
    if (!worker.joinable()) return;
    twin->quit = true;
    worker.join();
    twin->done = false;
    if (!twinNear) stale = hard = true;
}

Fractal::~Fractal() { Halt(); }

void Fractal::SetHighlight(uint32_t ext) { if (ext != hi) { hi = ext; newColors = true; } }

void Fractal::ClearFrame() {
    Halt();
    if (twin) twin->done = false;  // laid out from the model that is going away
    ZoomMap::ClearFrame();
    model = nullptr; tiles.clear(); tileNode.clear(); areas.clear(); index.clear(); ids.clear(); groups.clear(); point = frontFor = NONE; close = {};
    top = next = NONE; stale = hard = labelsOld = true;
}

// ======================= camera =======================

V3 Fractal::EyeOf(const Cam& c) const { return Turn(c.q, {c.ox, c.oy, c.dist}); }

V3 Fractal::RayOf(float x, float y, const Cam& c, D2D1_RECT_F v) const {
    const double h = std::max(1.f, v.bottom - v.top), sx = (x - (v.left + v.right) / 2) / h * 2 * TAN, sy = -(y - (v.top + v.bottom) / 2) / h * 2 * TAN;
    const V3 d{sx, sy, -1};
    return Turn(c.q, d * (1 / Len(d)));
}

bool Fractal::Project(V3 p, float& x, float& y, double& depth) const {
    const V3 c = Turn(Inverse(cur.q), p) - V3{cur.ox, cur.oy, cur.dist};
    depth = -c.z;
    if (depth < 1e-4) return false;
    const double f = (vp.bottom - vp.top) / 2 / TAN / depth;
    x = (float)((vp.left + vp.right) / 2 + c.x * f); y = (float)((vp.top + vp.bottom) / 2 - c.y * f);
    return true;
}

void Fractal::KeepOut(Cam& c) const {
    for (int i = 0; i < 60; i++) {
        const double d = Distance(EyeOf(c));
        if (d >= Closest() * 0.5) return;
        c.dist += std::max(Closest() * 0.5, std::fabs(d));
    }
}

void Fractal::SetHome(D2D1_RECT_F v) {
    const double h = std::max(1.f, v.bottom - v.top), w = std::max(1.f, v.right - v.left);
    home = 1.24 / std::sin(std::atan(TAN * std::min(1.0, w / h) * 0.93));
    fitVp = v;
}

void Fractal::FitAll(D2D1_RECT_F v, bool instant) {
    SetHome(v);
    goal.q = LookFrom(front); turned = false; goal.ox = goal.oy = 0; goal.dist = home;
    fitted = whole = true; focus = root;
    if (instant) { if (top != root || next != NONE) { top = root; next = NONE; stale = hard = true; } Settle(); }
    else if (next != NONE || (top != NONE && top != root)) Dive(root);
}

void Fractal::KeepFit(D2D1_RECT_F v) {
    if (!fitted) { FitAll(v, true); return; }
    if (v.left == fitVp.left && v.top == fitVp.top && v.right == fitVp.right && v.bottom == fitVp.bottom) return;
    const double was = home;
    SetHome(v);
    if (whole) { goal.dist = home; cur.dist *= home / was; }
}

void Fractal::Settle() { cur = goal; labelsOld = true; }

void Fractal::ZoomAt(double f, float px, float py, D2D1_RECT_F v) {
    KeepFit(v);
    double t = 0;
    if (f > 1) {
        // towards the point under the cursor, never through the surface
        const V3 dir = RayOf(px, py, goal, v);
        if (!March(EyeOf(goal), dir, t, 5e-4)) t = std::max(0.0, goal.dist - 1.3);
        const double go = std::min(t * (1 - 1 / f), t - Closest());
        if (go <= 0) return;
        const V3 e = Turn(Inverse(goal.q), EyeOf(goal) + dir * go);
        goal.ox = e.x; goal.oy = e.y; goal.dist = e.z;
        whole = false;
    } else {
        if (!March(EyeOf(goal), Turn(goal.q, {0, 0, -1}), t, 5e-4)) t = std::max(0.05, goal.dist - 0.9);
        const double to = std::min(home, goal.dist + std::max(t, Closest()) * (1 / f - 1));
        const double s = home - goal.dist > 1e-6 ? std::clamp((home - to) / (home - goal.dist), 0.0, 1.0) : 0;
        goal.ox *= s; goal.oy *= s; goal.dist = to;
        whole = to >= home - 1e-6;
    }
    KeepOut(goal);
}

void Fractal::Pan(float dx, float dy) {
    turned = true;
    double t;
    if (!March(EyeOf(cur), Turn(cur.q, {0, 0, -1}), t, 1e-3)) t = std::max(0.1, cur.dist - 1.0);
    const double a = 2 * TAN / std::max(1.f, fitVp.bottom - fitVp.top) * t / 1.1;  // the surface follows the hand
    const Quat turn = Mul(Around({0, 1, 0}, -dx * a), Around({1, 0, 0}, -dy * a));
    cur.q = Unit(Mul(cur.q, turn)); goal.q = Unit(Mul(goal.q, turn));
    KeepOut(goal); KeepOut(cur);
    labelsOld = true;
}

bool Fractal::Animate(double dt) {
    // folding into a sphere and growing out of it again
    if (Morphing()) {
        if (next != NONE) {
            grown = std::max(0.0, grown - dt * 3.2);
            if (grown <= 0) { top = next; next = NONE; stale = hard = true; }
        } else grown = std::min(1.0, grown + dt * 0.9);
        labelsOld = true;
    }
    SetFormula();
    const double f = 1 - std::exp(-dt * 9.0);
    const double dot = cur.q.x * goal.q.x + cur.q.y * goal.q.y + cur.q.z * goal.q.z + cur.q.w * goal.q.w, sg = dot < 0 ? -1 : 1;
    const double off = std::fabs(cur.dist - goal.dist) + std::fabs(cur.ox - goal.ox) + std::fabs(cur.oy - goal.oy);
    const bool moving = 1 - std::fabs(dot) > 1e-9 || off > 2e-4 * std::max(0.02, goal.dist - 1);
    if (moving) {
        cur.q = Unit({cur.q.x + (goal.q.x * sg - cur.q.x) * f, cur.q.y + (goal.q.y * sg - cur.q.y) * f, cur.q.z + (goal.q.z * sg - cur.q.z) * f, cur.q.w + (goal.q.w * sg - cur.q.w) * f});
        cur.ox += (goal.ox - cur.ox) * f; cur.oy += (goal.oy - cur.oy) * f; cur.dist += (goal.dist - cur.dist) * f;
        KeepOut(cur);
        labelsOld = true;
    } else if (off > 0) { Settle(); KeepOut(cur); goal = cur; }
    return moving || Morphing();
}

void Fractal::SetShape(int s) {
    if (s == shape) return;
    if (s == 0 || shape == 0) { stale = hard = true; frontFor = NONE; }  // only the star has streets: the files are laid out anew
    shape = s; grown = 0;
}

void Fractal::Dive(uint32_t folder) {
    if (folder == NONE) return;
    goal.ox = goal.oy = 0; goal.dist = home; whole = true; turned = false; focus = folder;
    next = folder == top ? NONE : folder;
}

bool Fractal::DiveTowards(const Model& m, uint32_t node) {
    const uint32_t from = Skip(m, next != NONE ? next : top);
    uint32_t c = node;
    while (c != NONE && c != from && m.n[c].parent != from) c = m.n[c].parent;
    if (c == NONE || c == from) return c == from;
    if (!m.IsDir(c)) return false;
    Dive(c);
    return true;
}

bool Fractal::FlyTo(const Model& m, uint32_t node, D2D1_RECT_F v) {
    KeepFit(v);
    if (node == root) { FitAll(v, false); return true; }
    if (node >= m.n.size() || !m.Live(node)) return false;
    const uint32_t dir = m.IsDir(node) ? node : m.n[node].parent;
    if (dir == NONE) return false;
    auto it = next == NONE ? index.find(node) : index.end();
    if (node == top || it == index.end() || Share(areas[it->second]) < 0.001) { Dive(dir); return true; }
    // it is on the surface already: turn it to the front and come closer
    const Area& a = areas[it->second];
    goal.q = LookFrom(FromUv((a.u0 + a.u1) / 2, (a.v0 + a.v1) / 2));
    goal.ox = goal.oy = 0;
    goal.dist = std::clamp(1.15 + 1.9 * std::sqrt(Share(a) * 4 * PI), 1.45, std::max(1.45, home));
    whole = goal.dist >= home; focus = node;
    KeepOut(goal);
    return true;
}

bool Fractal::WorldOf(const Model&, uint32_t node, double& x, double& y, double& r) {
    auto it = index.find(node);
    if (it == index.end()) return false;
    const Area& a = areas[it->second];
    x = (a.u0 + a.u1) / 2; y = (a.v0 + a.v1) / 2; r = std::sqrt(Share(a) * 4);
    return true;
}

uint32_t Fractal::Pick(float x, float y) const {
    if (!model || tiles.empty() || next != NONE) return NONE;
    double t, u, v;
    const V3 o = Eye(), d = RayOf(x, y, cur, vp);
    const double px = TAN / std::max(1.f, vp.bottom - vp.top);
    V3 at;
    if (shape == 0) {  // blocks and plates stand out of the hull: the same walk as in the shader
        const double top_ = TALL * lift, R = 1 + top_, b = Dot(o, d), h = b * b - (Dot(o, o) - R * R);
        if (h < 0) return NONE;
        const double end = -b + std::sqrt(h);
        t = std::max(0.0, -b - std::sqrt(h));
        bool hit = false;
        for (int i = 0; i < 260 && t < end; i++) {
            at = o + d * t;
            const double eps = std::max(px * t * 0.4, 1e-7);
            double s = Distance(at);
            if (s > top_) { t += std::max(s - top_, eps); continue; }
            s -= Rise(at);
            if (s < eps) { hit = true; break; }
            t += std::max(std::min(s * 0.6, lift * 0.3), eps);
        }
        if (!hit) return NONE;
    } else {
        if (!March(o, d, t, px)) return NONE;
        at = o + d * t;
    }
    ToUv(at, u, v);
    uint32_t node;
    TileAt(u, v, node);
    return node != NONE && node < model->n.size() && model->Live(node) ? node : NONE;
}

// ======================= frame =======================

uint32_t Fractal::Skip(const Model& m, uint32_t node) {
    for (int i = 0; i < 200; i++) {
        uint32_t only = NONE;
        for (uint32_t j = 0; j < m.n[node].count; j++) if (uint32_t c = m.Kids(node)[j]; m.Live(c) && m.n[c].alloc) {
            if (only != NONE || !m.IsDir(c)) return node;
            only = c;
        }
        if (only == NONE) return node;
        node = only;
    }
    return node;
}

uint32_t Fractal::GroupOf(const Model& m, uint32_t node) const {
    while (node != NONE && node < m.n.size() && m.n[node].parent != base) node = m.n[node].parent;
    return node < m.n.size() ? node : NONE;
}

// A name stands where its piece is seen best: not in the middle of the piece, which may be round the corner.
void Fractal::Labels(const Model& m) {
    labels.clear(); labelsOld = false;
    if (Morphing()) return;
    const V3 eye = Eye(), to_ = eye * (1 / Len(eye));
    const double f = (vp.bottom - vp.top) / 2 / TAN, near_ = std::max(0.01, Len(eye) - 1.1);
    int looked = 0;
    const auto& all = close.on ? close.areas : areas;
    for (size_t i = 0; i < all.size() && i < 1500 && looked < 40; i++) {
        const Area& a = all[i];
        if (std::sqrt(Share(a) * 4 * PI) * f / near_ < 40 * S) break;  // they only get smaller
        if (!m.Live(a.node)) continue;
        struct Spot { double score; V3 d; } best[3] = {{-9}, {-9}, {-9}};
        for (int s = 0; s < 35; s++) {
            const double u = 0.14 + 0.12 * (s % 7), v = 0.18 + 0.16 * (s / 7);
            const V3 d = FromUv(a.u0 + (a.u1 - a.u0) * u, a.v0 + (a.v1 - a.v0) * v);
            const double facing = Dot(d, to_);
            float x, y; double depth;
            if (facing < 0.12 || !Project(d * 1.05, x, y, depth) || x < vp.left + 30 * S || x > vp.right - 30 * S || y < vp.top + 40 * S || y > vp.bottom - 40 * S) continue;
            const double score = std::min(facing, 0.85) - 0.55 * (std::fabs(u - 0.5) + std::fabs(v - 0.5));
            for (int b = 0; b < 3; b++) if (score > best[b].score) { for (int c = 2; c > b; c--) best[c] = best[c - 1]; best[b] = {score, d}; break; }
        }
        if (best[0].score < -5) continue;
        looked++;
        for (const Spot& b : best) {
            if (b.score < -5) break;
            double t; float x, y; double depth;
            const double r = March(b.d * 1.34, b.d * -1, t, 4e-4) ? 1.34 - t : 0.9;
            const V3 p = b.d * r, way = p - eye;
            const double away = Len(way);
            if (March(eye, way * (1 / away), t, 5e-4) && t < away - 0.05) continue;  // behind a bump
            if (!Project(p, x, y, depth)) continue;
            const double wide = (a.u1 - a.u0) * 2 * PI * std::max(0.05, std::sqrt(std::max(0.0, 1 - b.d.y * b.d.y)));
            const double px = std::min(wide * 1.3, std::sqrt(Share(a) * 4 * PI)) * r * f / depth * (0.35 + 0.65 * Dot(b.d, to_));
            if (px >= (a.dir ? 40 : 52) * S) labels.push_back({a.node, x, y, (float)(px / 2), a.dir, a.dir});
            break;
        }
    }
}

void Fractal::Frame(const Model& m, D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale, double) {
    if (v.left != vp.left || v.top != vp.top || v.right != vp.right || v.bottom != vp.bottom || scale != S) labelsOld = true;
    vp = v; hover = hov; sel = se; S = scale; model = &m;
    needMore = false;
    // small changes on a busy disk are gathered: every time the whole surface is laid out again
    Take();
    if (worker.joinable()) needMore = true;
    else if (hard || (stale && NowSec() - builtAt > std::clamp(buildMs * 0.1, 4.0, 60.0))) { if (aside) { Start(m, false); needMore = true; } else Build(m); }
    if (newColors) Paint();
    const V3 e = Eye();
    iterations = std::clamp((int)(9 + std::log2(1 / std::clamp(Distance(e), Closest(), 1.0)) * 0.8), 9, 15);
    Zoom(m);
    if (labelsOld) Labels(m);
    view = {};
    view.eye[0] = (float)e.x; view.eye[1] = (float)e.y; view.eye[2] = (float)e.z; view.tan = (float)TAN;
    view.q[0] = (float)cur.q.x; view.q[1] = (float)cur.q.y; view.q[2] = (float)cur.q.z; view.q[3] = (float)cur.q.w;
    view.shape[0] = (float)k; view.shape[1] = (float)jx; view.shape[2] = (float)jy; view.shape[3] = (float)jz;
    auto put = [&](uint32_t node, float* q) {
        q[0] = q[1] = q[2] = q[3] = -1;
        if (node == NONE || node == top) return;
        if (auto it = close.index.find(node); close.on && it != close.index.end()) { const Area& a = close.areas[it->second]; q[0] = a.u0; q[1] = a.v0; q[2] = a.u1; q[3] = a.v1; return; }
        if (auto it = index.find(node); it != index.end()) { const Area& a = areas[it->second]; q[0] = a.u0; q[1] = a.v0; q[2] = a.u1; q[3] = a.v1; }
    };
    if (point != NONE) hov = point;
    put(hov, view.hover); put(se, view.sel); put(hov != NONE ? GroupOf(m, hov) : NONE, view.group);
    double around = 0.5;
    if (close.on) { view.win[0] = (float)close.u0; view.win[1] = (float)close.v0; view.win[2] = (float)close.u1; view.win[3] = (float)close.v1; around = (close.u0 + close.u1) / 2; }
    else view.win[0] = view.win[1] = view.win[2] = view.win[3] = -1;
    // angles are measured from the middle of what is in view: a float has no digits left for them otherwise
    view.mid[0] = (float)std::cos((around - 0.5) * 2 * PI); view.mid[1] = (float)std::sin((around - 0.5) * 2 * PI); view.mid[2] = (float)around;
    if (shape == 0) {
        double ahead = 0;
        if (!March(e, Turn(cur.q, {0, 0, -1}), ahead, 1e-4)) ahead = Distance(e);
        const double g = grown * grown * (3 - 2 * grown);
        lift = std::min(0.014, 0.10 * std::max(Closest(), std::min(ahead, Distance(e) * 2))) * g;
        view.shape[0] = 9; view.shape[1] = (float)dish.x; view.shape[2] = (float)dish.y; view.shape[3] = (float)dish.z;
        view.star = (float)g; view.mid[3] = (float)lift;
    }
    view.iterations = (float)iterations; view.hiExt = hi;
}
