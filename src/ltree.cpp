#include "ltree.h"
#include <cmath>
#include <algorithm>

static inline double Hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return (x & 0xFFFFFF) / 16777216.0;
}

void LTree::FitAll(D2D1_RECT_F vp, bool instant) {
    double h = vp.bottom - vp.top, w = vp.right - vp.left;
    tS = std::min(h / 5.7, w / 6.6);
    tX = 0; tY = -2.6;
    if (instant) { camX = tX; camY = tY; camS = tS; }
    fitted = true;
    focus = root;
}

void LTree::ZoomAt(double f, float px, float py, D2D1_RECT_F vp) {
    double ccx = (vp.left + vp.right) / 2, ccy = (vp.top + vp.bottom) / 2;
    double wx = (px - ccx) / tS + tX, wy = (py - ccy) / tS + tY;
    double ns = std::clamp(tS * f, 5.0, 1e12);
    tX = wx - (px - ccx) / ns; tY = wy - (py - ccy) / ns; tS = ns;
}

bool LTree::Animate(double dt) {
    double k = 1 - std::exp(-dt * 10.0);
    camS = std::exp(std::log(camS) + (std::log(tS) - std::log(camS)) * k);
    camX += (tX - camX) * k; camY += (tY - camY) * k;
    bool moving = std::fabs(std::log(tS / camS)) > 1e-3 || std::fabs(tX - camX) * camS > 0.3 || std::fabs(tY - camY) * camS > 0.3;
    if (!moving) { camS = tS; camX = tX; camY = tY; }
    return moving;
}

bool LTree::FlyTo(uint32_t node, D2D1_RECT_F vp) {
    for (auto& p : placed)
        if (p.first == node) {
            double h = vp.bottom - vp.top;
            tX = p.second.x; tY = p.second.y - p.second.len * 0.6;
            tS = std::clamp(h / (p.second.len * 4.5 + 1e-9), 5.0, 1e12);
            focus = node;
            return true;
        }
    return false;
}

void LTree::Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale) {
    S = scale;
    segs.clear(); fruits.clear(); hits.clear(); labels.clear(); placed.clear();
    if (root == NONE || !m.n[root].alloc) return;
    cx = (vp.left + vp.right) / 2; cy = (vp.top + vp.bottom) / 2;
    Grow(m, root, 0, 0, 0, 1.35, 0.16, 0, (double)m.n[root].alloc, 1e9, 0, vp, hover, sel);
    // parents last: a thicker bough's round end then covers the bases of its children, so forks read as one knot
    std::reverse(segs.begin(), segs.end());
    std::sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) { return a.size > b.size; });
    if (labels.size() > 300) labels.resize(300);
}

void LTree::Grow(const Model& m, uint32_t node, double px, double py, double ang, double len, double width, int depth,
                 double rootAlloc, double s0, double s1, D2D1_RECT_F vp, uint32_t hover, uint32_t sel) {
    if (segs.size() + fruits.size() > 300000 || depth > 60) return;
    double ex = px + std::sin(ang) * len, ey = py - std::cos(ang) * len;
    // everything below this bough fits in a circle of about 2.6 lengths around its tip
    double sx = (ex - camX) * camS + cx, sy = (ey - camY) * camS + cy, reach = len * 4.6 * camS + 8;  // a crown spans ~3.5 lengths
    if (sx + reach < vp.left || sx - reach > vp.right || sy + reach < vp.top || sy - reach > vp.bottom) return;
    double spx = (px - camX) * camS + cx, spy = (py - camY) * camS + cy;
    double sw = width * camS;
    if (len * camS < 1.2 && depth > 0) return;  // shorter than a pixel: the crown above it would not show either
    const Node& n = m.n[node];
    // bark: dark brown trunk, lighter and greener towards the twigs
    double t = std::min(1.0, depth / 10.0);
    uint32_t bark = HslColor(0.09 - 0.02 * t, 0.10 + 0.06 * t, 0.62 + 0.30 * t);  // pale wood to almost white twigs
    if (n.flags & NF_PENDING) bark = 0x303030;
    SegInst sg{};
    sg.x0 = (float)spx; sg.y0 = (float)spy; sg.x1 = (float)sx; sg.y1 = (float)sy;
    sg.r0 = (float)std::min(std::max(0.45, sw * 0.5), s0); sg.r1 = (float)std::max(0.40, sg.r0 * 0.86);
    sg.color = bark; sg.flags = (node == sel && depth > 0 ? 16 : 0) | (node == hover && depth > 0 ? 32 : 0);
    segs.push_back(sg);
    hits.push_back({node, sg.x0, sg.y0, sg.x1, sg.y1, std::max(sg.r0, 3.f), false});
    placed.push_back({node, {ex, ey, len}});
    if (len * camS > 110 * S && sw > 2.5 * S) labels.push_back({node, (float)((spx + sx) / 2), (float)((spy + sy) / 2), (float)(len * camS), false});
    if (!(n.flags & NF_DIR) || n.count == 0) return;

    // children: sub-folders become boughs, files become fruit
    const uint32_t* k = m.Kids(node);
    uint64_t dirAlloc = 0;
    int nd = 0;
    for (uint32_t j = 0; j < n.count; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc) continue;
        if (m.n[c].flags & NF_DIR) { dirAlloc += m.n[c].alloc; nd++; }
    }
    // Sub-folders hang off a binary fork tree: the group splits into two halves of about equal size,
    // each half leans ~24 degrees off the parent and is 0.78 as long. Repeated forks turn the tips into
    // the dome of a fractal tree; a half with a single folder becomes that folder's own branch.
    const int MAXB = 32;
    Kid kids[MAXB]; int cnt = 0;
    for (uint32_t j = 0; j < n.count && cnt < MAXB; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc || !(m.n[c].flags & NF_DIR)) continue;
        kids[cnt++] = {c, (double)m.n[c].alloc};
    }
    if (cnt > 0) Fork(m, node, kids, cnt, ex, ey, ang, len * 0.78, width, depth, rootAlloc, sg.r1, vp, hover, sel);
    // fruit: the biggest files of this folder hang around the tip, radius by size
    int fi = 0;
    const double golden = 2.399963229728653;
    for (uint32_t j = 0; j < n.count && fi < 40; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc || (m.n[c].flags & NF_DIR)) continue;
        double r = 0.55 * std::sqrt((double)m.n[c].alloc / rootAlloc);
        double rs = r * camS;
        if (rs < 0.5) break;  // files are sorted by size: the rest are smaller still
        double a = fi * golden + Hash01(c) * 0.6;
        double dd = width * 0.7 + r * 1.15 + std::sqrt((double)fi) * r * 1.9;
        double fx = ex + std::cos(a) * dd, fy = ey + std::sin(a) * dd * 0.8 + r * 0.6;
        CircleInst ci{};
        ci.cx = (float)((fx - camX) * camS + cx); ci.cy = (float)((fy - camY) * camS + cy); ci.r = (float)rs;
        ci.rim = 1; ci.kind = 1 | (c == sel ? 16 : 0) | (c == hover ? 32 : 0);
        ci.ext = m.n[c].ext; ci.color = m.n[c].ext < m.exts.size() ? m.exts[m.n[c].ext].color : 0x808080;
        ci.depthFade = 0;
        fruits.push_back(ci);
        hits.push_back({c, ci.cx, ci.cy, ci.cx, ci.cy, ci.r, true});
        placed.push_back({c, {fx, fy, r * 3}});
        if (rs > 22 * S) labels.push_back({c, ci.cx, ci.cy, ci.r, true});
        fi++;
    }
}

void LTree::Fork(const Model& m, uint32_t owner, Kid* kids, int n, double px, double py, double ang, double len, double width, int depth,
                 double rootAlloc, double parentR, D2D1_RECT_F vp, uint32_t hover, uint32_t sel) {
    if (n == 1) { Grow(m, kids[0].node, px, py, ang, len, width * std::sqrt(kids[0].w / std::max(1.0, (double)m.n[owner].alloc)), depth + 1, rootAlloc, parentR, 0, vp, hover, sel); return; }
    if (segs.size() + fruits.size() > 300000 || depth > 90) return;
    if (len * camS < 1.2) return;
    double sx = (px - camX) * camS + cx, sy = (py - camY) * camS + cy, reach = len * 4.6 * camS + 8;
    if (sx + reach < vp.left || sx - reach > vp.right || sy + reach < vp.top || sy - reach > vp.bottom) return;
    // split: children arrive largest first; deal them to the lighter side
    Kid L[32], R[32]; int nl = 0, nr = 0; double wl = 0, wr = 0;
    for (int i = 0; i < n; i++) { if (wl <= wr) { L[nl++] = kids[i]; wl += kids[i].w; } else { R[nr++] = kids[i]; wr += kids[i].w; } }
    double tot = wl + wr;
    double ownerAlloc = std::max(1.0, (double)m.n[owner].alloc);
    double t = std::min(1.0, depth / 10.0);
    uint32_t col = HslColor(0.09 - 0.02 * t, 0.10 + 0.06 * t, 0.62 + 0.30 * t);
    auto side = [&](Kid* g, int gn, double gw, double sign) {
        double frac = gw / tot;
        double theta = 0.42 * (1.15 - 0.6 * frac);      // the heavier half bends less
        double a2 = ang + sign * theta;
        double l2 = len * (0.86 + 0.14 * frac);
        double w2 = width * std::sqrt(gw / ownerAlloc);
        double ex = px + std::sin(a2) * l2, ey = py - std::cos(a2) * l2;
        if (gn == 1) { Grow(m, g[0].node, px, py, a2, l2, w2, depth + 1, rootAlloc, parentR, 0, vp, hover, sel); return; }
        SegInst sg{};
        sg.x0 = (float)sx; sg.y0 = (float)sy;
        sg.x1 = (float)((ex - camX) * camS + cx); sg.y1 = (float)((ey - camY) * camS + cy);
        sg.r0 = (float)std::min(std::max(0.45, w2 * camS * 0.5), parentR); sg.r1 = (float)std::max(0.40, sg.r0 * 0.88);
        sg.color = col; sg.flags = 0;
        segs.push_back(sg);
        hits.push_back({owner, sg.x0, sg.y0, sg.x1, sg.y1, std::max(sg.r0, 3.f), false});
        Fork(m, owner, g, gn, ex, ey, a2, l2 * 0.80, width, depth + 1, rootAlloc, sg.r1, vp, hover, sel);
    };
    side(L, nl, wl, -1);
    side(R, nr, wr, +1);
}

int LTree::Hit(float x, float y) const {
    // fruit first (drawn on top), then the nearest bough
    for (size_t i = hits.size(); i-- > 0;) {
        const auto& h = hits[i];
        if (!h.fruit) continue;
        float dx = x - h.x0, dy = y - h.y0;
        if (dx * dx + dy * dy <= h.r * h.r) return (int)i;
    }
    int best = -1; float bd = 1e9f;
    for (size_t i = 0; i < hits.size(); i++) {
        const auto& h = hits[i];
        if (h.fruit) continue;
        float vx = h.x1 - h.x0, vy = h.y1 - h.y0, l2 = vx * vx + vy * vy;
        float tt = l2 > 0 ? std::clamp(((x - h.x0) * vx + (y - h.y0) * vy) / l2, 0.f, 1.f) : 0;
        float qx = h.x0 + vx * tt - x, qy = h.y0 + vy * tt - y;
        float d = std::sqrt(qx * qx + qy * qy) - h.r;
        if (d < bd) { bd = d; best = (int)i; }
    }
    return bd <= 4 ? best : -1;
}
