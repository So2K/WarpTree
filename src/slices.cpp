// Sunburst ("Солнце") and flame ("Пламя") views: one geometry, two projections.
#include "views.h"
#include <cmath>

static const double TAU = 6.283185307179586;

uint32_t HslColor(double h, double s, double l) {
    h = h - std::floor(h);
    auto f = [&](double n) {
        double k = std::fmod(n + h * 12, 12.0);
        double a = s * std::min(l, 1 - l);
        return l - a * std::max(-1.0, std::min({k - 3, 9 - k, 1.0}));
    };
    auto c = [](double v) { return (uint32_t)std::clamp((int)std::lround(v * 255), 0, 255); };
    return (c(f(0)) << 16) | (c(f(8)) << 8) | c(f(4));
}

bool SliceView::Slice(const Model& m, uint32_t node, double& f0, double& f1, int& depth) const {
    std::vector<uint32_t> chain;
    for (uint32_t c = node; c != NONE && c != root; c = m.n[c].parent) { chain.push_back(c); if (c == 0) return false; }
    if (node != root && (chain.empty() || m.n[chain.back()].parent != root)) return false;
    f0 = 0; f1 = 1; depth = 0;
    uint32_t parent = root;
    for (size_t q = chain.size(); q-- > 0;) {
        const Node& p = m.n[parent];
        if (!p.alloc) return false;
        const double room = (double)m.Room(parent);
        double span = f1 - f0, acc = f0;
        const uint32_t* k = m.Kids(parent);
        bool found = false;
        for (uint32_t j = 0; j < p.count; j++) {
            uint32_t ch = k[j];
            if (!m.Live(ch) || m.Share(ch) == 0) continue;
            double w = span * (double)m.Share(ch) / room;
            if (ch == chain[q]) { f0 = acc; f1 = acc + w; found = true; break; }
            acc += w;
        }
        if (!found) return false;
        parent = chain[q];
        depth++;
    }
    return true;
}

void SliceView::ZoomTo(const Model& m, uint32_t node) {
    double f0, f1; int d;
    if (!Slice(m, node, f0, f1, d)) return;
    if (f1 - f0 < 1e-15) return;
    // Zooming in or out along one branch reads well animated; jumping sideways to an unrelated
    // folder would sweep the window across the whole wheel (the "flicker"), so that switches at once.
    auto isAncestor = [&](uint32_t a, uint32_t b) { for (uint32_t c = b; c != NONE; c = m.n[c].parent) { if (c == a) return true; if (c == root) break; } return false; };
    bool related = focus == NONE || isAncestor(focus, node) || isAncestor(node, focus);
    t0 = f0; t1 = f1; td = d; focus = node;
    if (!related) { v0 = t0; v1 = t1; vd = td; }
}

void SliceView::ZoomAt(double factor, float px, D2D1_RECT_F vp) {
    double W = vp.right - vp.left;
    double at = t0 + (px - vp.left) / W * (t1 - t0);
    double span = std::clamp((t1 - t0) / factor, 1e-14, 1.0);
    double n0 = at - (at - t0) / (t1 - t0) * span;
    n0 = std::clamp(n0, 0.0, 1.0 - span);
    t0 = n0; t1 = n0 + span;
}

void SliceView::PanPx(float dx, D2D1_RECT_F vp) {
    double W = vp.right - vp.left;
    double span = v1 - v0;
    double n0 = std::clamp(v0 - dx / W * span, 0.0, 1.0 - span);
    v0 = t0 = n0; v1 = t1 = n0 + span;
}

bool SliceView::Animate(double dt) {
    double k = 1 - std::exp(-dt * 10.0);
    // glide in log-span space so deep zooms move smoothly instead of jumping
    double s = v1 - v0, ts = t1 - t0;
    double c = (v0 + v1) / 2, tc = (t0 + t1) / 2;
    double ls = std::log(std::max(s, 1e-300)), lt = std::log(std::max(ts, 1e-300));
    double ns = std::exp(ls + (lt - ls) * k);
    // the point under the cursor stays: the centre follows the change of the span, not of time
    double nc = c + (tc - c) * (std::fabs(lt - ls) > 1e-6 ? std::clamp((s - ns) / (s - ts), 0.0, 1.0) : k);
    v0 = nc - ns / 2; v1 = nc + ns / 2;
    vd += (td - vd) * k;
    bool moving = std::fabs(lt - std::log(ns)) > 1e-3 || std::fabs(nc - tc) > ts * 1e-3 || std::fabs(td - vd) > 1e-3;
    if (!moving) { v0 = t0; v1 = t1; vd = td; }
    return moving;
}

void SliceView::Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, float scale) {
    S = scale;
    arcs.clear(); rects.clear(); hits.clear(); labels.clear();
    if (root == NONE) return;
    float w = vp.right - vp.left, h = vp.bottom - vp.top;
    cx = vp.left + w / 2; cy = vp.top + h / 2 + 8 * S;
    R = std::min(w, h) / 2 - 16 * S;
    rc = std::max(44.f * S, R * 0.17f);
    ringW = std::max(14.f * S, (R - rc) / 7.f);
    rowH = std::round(24 * S);
    Walk(m, root, 0, 1, 0, 0, vp, hover, sel);
}

void SliceView::Walk(const Model& m, uint32_t node, double f0, double f1, int depth, double hue, D2D1_RECT_F vp, uint32_t hover, uint32_t sel) {
    if (arcs.size() + rects.size() > 400000) return;
    double span = v1 - v0;
    double s0 = (f0 - v0) / span, s1 = (f1 - v0) / span;  // 0..1 across the view
    if (s1 <= 0 || s0 >= 1) return;
    double pos = depth - vd;  // ring / row index
    const Node& n = m.n[node];
    bool dir = (n.flags & NF_DIR) != 0;
    if (depth == 1) hue = (f0 + f1) / 2;  // each top-level branch gets its own hue around the wheel
    uint32_t col;
    if (flame) {
        uint32_t hsh = 2166136261u;
        for (wchar_t ch : m.Name(node)) hsh = (hsh ^ ch) * 16777619u;
        double hh = ((hsh & 255) / 255.0) * 0.13;  // red .. orange-yellow, like a flame graph
        col = HslColor(hh, 0.80, dir ? 0.50 + ((hsh >> 8) & 31) / 380.0 : 0.38);
        if (depth == 0) col = 0xC8925A;
    } else {
        if (depth == 0) col = 0x343C4A;
        else col = HslColor(hue, dir ? 0.66 : 0.32, std::min(0.74, 0.40 + 0.045 * depth) - (dir ? 0 : 0.06));
    }
    if (n.flags & NF_PENDING) col = 0x303030;
    uint32_t flags = (node == sel ? 16 : 0) | (node == hover ? 32 : 0) | (dir ? 0 : 64);
    if (!flame) {
        auto rad = [&](double t) { return t <= 1 ? rc * t : rc + (t - 1) * ringW; };
        double r0 = rad(std::max(0.0, pos)), r1 = rad(pos + 1);
        if (r0 > R + 1) return;
        if (r1 > 0.5) {
            double a0 = std::max(0.0, s0) * TAU, a1 = std::min(1.0, s1) * TAU;
            if ((a1 - a0) * r1 < 0.6) return;
            ArcInst ai{};
            ai.cx = cx; ai.cy = cy; ai.r0 = (float)r0; ai.r1 = (float)std::min(r1, (double)R + 1);
            ai.a0 = (float)a0; ai.a1 = (float)a1; ai.color = col; ai.flags = flags;
            double bx0 = 1e9, by0 = 1e9, bx1 = -1e9, by1 = -1e9;
            auto addp = [&](double ang, double r) {
                double x = cx + std::sin(ang) * r, y = cy - std::cos(ang) * r;
                bx0 = std::min(bx0, x); bx1 = std::max(bx1, x); by0 = std::min(by0, y); by1 = std::max(by1, y);
            };
            for (double rr : {r0, (double)ai.r1}) {
                addp(a0, rr); addp(a1, rr);
                for (int q = 0; q < 4; q++) { double qa = q * TAU / 4; if (qa > a0 && qa < a1) addp(qa, rr); }
            }
            if (r0 < 1) { bx0 = std::min(bx0, (double)cx); bx1 = std::max(bx1, (double)cx); by0 = std::min(by0, (double)cy); by1 = std::max(by1, (double)cy); }
            ai.bx0 = (float)bx0; ai.by0 = (float)by0; ai.bx1 = (float)bx1; ai.by1 = (float)by1;
            arcs.push_back(ai);
            hits.push_back({node, ai.r0, ai.r1, ai.a0, ai.a1, (uint16_t)depth});
            double mid = (r0 + r1) / 2;
            if (r0 < 1) labels.push_back({node, 0, ai.r1, 0, (float)TAU});
            else if ((a1 - a0) * mid > 14 * S && r1 - r0 > 12 * S) labels.push_back({node, ai.r0, ai.r1, ai.a0, ai.a1});
        }
    } else {
        double y0 = vp.top + 34 * S + pos * rowH, y1 = y0 + rowH - 1;
        if (y0 > vp.bottom) return;
        double W = vp.right - vp.left;
        double x0 = vp.left + std::max(0.0, s0) * W, x1 = vp.left + std::min(1.0, s1) * W;
        if (x1 - x0 < 0.6) return;
        if (y1 > vp.top + 30 * S) {
            RectInst ri{};
            ri.x0 = (float)x0; ri.y0 = (float)y0;
            ri.x1 = (float)std::max(x0 + 0.6, x1 - (x1 - x0 > 3 ? 1 : 0)); ri.y1 = (float)y1;
            double ww = ri.x1 - ri.x0, hh = ri.y1 - ri.y0;
            // tile-local cushion: rounded vertically, almost flat horizontally
            if (hh > 0) { ri.s1y = (float)(4 * 0.38); ri.s2y = (float)(-4 * 0.38 / hh); }
            if (ww > 0) { ri.s1x = (float)(4 * 0.10); ri.s2x = (float)(-4 * 0.10 / ww); }
            ri.color = col; ri.ext = NONE; ri.node = node;
            rects.push_back(ri);
            hits.push_back({node, ri.x0, ri.y0, ri.x1, ri.y1, (uint16_t)depth});
            if (x1 - x0 > 30 * S) labels.push_back({node, ri.x0, ri.y0, ri.x1, ri.y1});
        }
    }
    if (!dir || n.count == 0 || n.alloc == 0) return;
    const double room = (double)m.Room(node);
    double sp = f1 - f0, acc = f0;
    const uint32_t* k = m.Kids(node);
    double fullPx = flame ? (vp.right - vp.left) : TAU * R;
    for (uint32_t j = 0; j < n.count; j++) {
        uint32_t ch = k[j];
        if (!m.Live(ch) || m.Share(ch) == 0) continue;
        double c0 = acc, c1 = acc + sp * (double)m.Share(ch) / room;
        acc = c1;
        if (c1 <= v0) continue;
        if (c0 >= v1) break;
        // children are sorted largest first: once one is thinner than a pixel, so are the rest
        if ((c1 - c0) / span * fullPx < 0.6) break;
        Walk(m, ch, c0, c1, depth + 1, hue, vp, hover, sel);
    }
}

int SliceView::Hit(float x, float y) const {
    if (!flame) {
        float dx = x - cx, dy = y - cy;
        float r = std::sqrt(dx * dx + dy * dy);
        float a = std::atan2(dx, -dy);
        if (a < 0) a += (float)TAU;
        for (size_t i = hits.size(); i-- > 0;) {
            const SegHit& h = hits[i];
            if (r >= h.a && r < h.b && a >= h.c && a < h.d) return (int)i;
        }
        return -1;
    }
    for (size_t i = hits.size(); i-- > 0;) {
        const SegHit& h = hits[i];
        if (x >= h.a && x < h.c && y >= h.b && y < h.d) return (int)i;
    }
    return -1;
}
