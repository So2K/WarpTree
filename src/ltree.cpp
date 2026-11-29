#include "ltree.h"
#include <cmath>

static inline double Hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return (x & 0xFFFFFF) / 16777216.0;
}

void LTree::FitAll(D2D1_RECT_F vp, bool instant) {
    double h = vp.bottom - vp.top, w = vp.right - vp.left;
    tS = std::min(h / 5.6, w / 6.5);
    tX = 0; tY = -2.35;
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
    Grow(m, root, 0, 0, 0, 1.3, 0.20, 0, (double)m.n[root].alloc, vp, hover, sel);
    std::sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) { return a.size > b.size; });
    if (labels.size() > 300) labels.resize(300);
}

void LTree::Grow(const Model& m, uint32_t node, double px, double py, double ang, double len, double width, int depth,
                 double rootAlloc, D2D1_RECT_F vp, uint32_t hover, uint32_t sel) {
    if (segs.size() + fruits.size() > 300000 || depth > 60) return;
    double ex = px + std::sin(ang) * len, ey = py - std::cos(ang) * len;
    // everything below this bough fits in a circle of about 2.6 lengths around its tip
    double sx = (ex - camX) * camS + cx, sy = (ey - camY) * camS + cy, reach = len * 2.8 * camS + 8;
    if (sx + reach < vp.left || sx - reach > vp.right || sy + reach < vp.top || sy - reach > vp.bottom) return;
    double spx = (px - camX) * camS + cx, spy = (py - camY) * camS + cy;
    double sw = width * camS;
    if (sw < 0.8 && depth > 0) return;  // thinner than a pixel: neither it nor anything above it would show
    const Node& n = m.n[node];
    // bark: dark brown trunk, lighter and greener towards the twigs
    double t = std::min(1.0, depth / 9.0);
    uint32_t bark = HslColor(0.07 + 0.17 * t * t, 0.30 + 0.25 * t, 0.20 + 0.16 * t);
    if (n.flags & NF_PENDING) bark = 0x303030;
    SegInst sg{};
    sg.x0 = (float)spx; sg.y0 = (float)spy; sg.x1 = (float)sx; sg.y1 = (float)sy;
    sg.r0 = (float)std::max(0.35, sw * 0.5); sg.r1 = (float)std::max(0.3, sw * 0.36);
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
    const int MAXB = 14;
    int shown = std::min(nd, MAXB);
    double spread = std::min(1.9, 0.50 + 0.30 * std::sqrt((double)std::max(1, shown)));
    int bi = 0;
    for (uint32_t j = 0; j < n.count && bi < MAXB; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc || !(m.n[c].flags & NF_DIR)) continue;
        double frac = (double)m.n[c].alloc / (double)n.alloc;
        double cw = width * std::sqrt(frac);  // area-preserving fork
        double h = Hash01(c * 2654435761u + 17);
        // biggest continues the stem, the rest alternate left and right, wider for smaller ones
        double side = (bi == 0) ? (h - 0.5) * 0.25 : ((bi & 1) ? 1.0 : -1.0) * spread * (0.30 + 0.70 * std::sqrt((double)((bi + 1) / 2) / ((shown + 1) / 2.0)));
        double ca = ang + side + (h - 0.5) * 0.30;
        // gentle upward pull so the crown stays a crown
        ca = ca * 0.92;
        double cl = len * (0.40 + 0.42 * std::pow(frac, 0.30)) * (0.9 + 0.2 * h);
        double at = (bi == 0) ? 1.0 : 0.55 + 0.45 * Hash01(c * 40503u + 3);
        double ax = px + (ex - px) * at, ay = py + (ey - py) * at;
        Grow(m, c, ax, ay, ca, cl, cw, depth + 1, rootAlloc, vp, hover, sel);
        bi++;
    }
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
