#include "zoommap.h"
#include <cmath>
#include <algorithm>

static const double TAU = 6.28318530717959;

// A folder is a star in the middle of a unit disc. What it holds is dealt onto circular orbits, largest first
// from the inside; discs on one orbit do not touch, and a whole orbit turns together, so nothing ever collides.
const Galaxy::Layout* Galaxy::Get(const Model& m, uint32_t node, bool must) {
    auto it = cache.find(node);
    if (it != cache.end()) return &it->second;
    if (!must && Late(deadline)) return nullptr;
    Layout L;
    const Node& n = m.n[node];
    const uint32_t* k = m.Kids(node);
    double rest = 0;
    for (uint32_t j = 0; j < n.count; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc) continue;
        double a = (double)m.n[c].alloc;
        if (L.bodies.size() < 220 && a * 6000 >= (double)n.alloc) L.bodies.push_back({c, (float)std::sqrt(a / (double)n.alloc), 0, 0, 0});
        else rest += a;
    }
    std::stable_sort(L.bodies.begin(), L.bodies.end(), [](const Body& a, const Body& b) { return a.r > b.r; });
    L.color = FileColor(m, node);
    if (L.bodies.size() == 1 && m.IsDir(L.bodies[0].node)) {
        // a folder that only wraps another one: a shell around it, not a system of its own
        L.bodies[0].r = 0.90f;
        return &cache.emplace(node, std::move(L)).first->second;
    }
    double big = L.bodies.empty() ? 0.4 : L.bodies[0].r;
    double star = std::max(0.11, big * 0.26), edge = star * 1.45;
    for (size_t i = 0; i < L.bodies.size();) {
        double rm = L.bodies[i].r, orbit = edge + rm, used = 0;
        size_t e = i;
        while (e < L.bodies.size()) {
            double need = 2 * std::asin(std::min(1.0, L.bodies[e].r * 1.10 / orbit));
            if (e > i && used + need > TAU) break;
            used += need; e++;
        }
        double gap = std::max(0.0, TAU - used) / (double)(e - i), at = Hash01(node * 7 + (uint32_t)L.rings.size()) * TAU;
        for (size_t q = i; q < e; q++) {
            Body& b = L.bodies[q];
            double half = std::asin(std::min(1.0, b.r * 1.10 / orbit));
            at += half; b.phase = (float)at; at += half + gap;
            b.orbit = (float)orbit;
        }
        L.rings.push_back((float)orbit);
        edge = orbit + rm * 1.06;
        i = e;
    }
    double total = edge;
    if (rest > 0) { total = edge * 1.10; L.belt0 = (float)(edge * 1.02 / total); L.belt1 = 0.985f; }
    double sc = 0.97 / total;
    L.star = (float)(star * sc);
    for (auto& r : L.rings) r = (float)(r * sc);
    for (auto& b : L.bodies) { b.r = (float)(b.r * sc * 0.94); b.orbit = (float)(b.orbit * sc); b.speed = std::min(0.018, 0.0045 * std::pow((double)b.orbit, -1.3)); }
    return &cache.emplace(node, std::move(L)).first->second;
}

bool Galaxy::WorldAt(const Model& m, uint32_t node, double t, double& x, double& y, double& r) {
    std::vector<uint32_t> chain;
    uint32_t top = node;
    while (top != NONE && top != root) { chain.push_back(top); top = top == 0 ? NONE : m.n[top].parent; }
    if (top != root || root == NONE) return false;
    x = y = 0; r = 1;
    for (size_t q = chain.size(); q-- > 0;) {
        const Layout* L = Get(m, m.n[chain[q]].parent, true);
        bool found = false;
        for (auto& b : L->bodies) if (b.node == chain[q]) {
            double a = b.phase + b.speed * t;
            x += std::cos(a) * b.orbit * r; y += std::sin(a) * b.orbit * r; r *= b.r; found = true; break;
        }
        if (!found) return true;  // one of the asteroids: stop at its folder
    }
    return true;
}

void Galaxy::Walk(const Model& m, uint32_t node, double wx, double wy, double wr, int depth) {
    double sx = X(wx), sy = Y(wy), sr = wr * camS;
    if (sr < 0.6 || !Seen(sx, sy, sr) || circles.size() > 400000 || depth > 120) return;
    const Node& n = m.n[node];
    const uint32_t mark = (node == sel ? 16 : 0) | (node == hover ? 32 : 0);
    auto add = [&](std::vector<CircleInst>& to, double x, double y, double r, uint32_t kind, uint32_t color, double rim, double fade, uint32_t ext) {
        CircleInst c{};
        c.cx = (float)x; c.cy = (float)y; c.r = (float)std::min(r, 1e7); c.kind = kind; c.color = color; c.rim = (float)rim; c.depthFade = (float)fade; c.ext = ext;
        to.push_back(c);
    };
    const uint32_t dom = m.n[m.Dominant(node)].ext;
    const Layout* L = sr < 4 ? nullptr : Get(m, node, false);
    if (!L) { add(circles, sx, sy, std::min(sr, 30.0), 6, FileColor(m, node), 1, 1, dom); return; }
    // the system we are inside of carries the camera along its orbit
    if (sr > 0.32 * std::min(vp.right - vp.left, vp.bottom - vp.top) && std::hypot(sx - cx, sy - cy) < sr) nextAnchor = node;
    const uint32_t hue = MixColor(DepthColor(depth), L->color, 0.45);
    const bool covers = std::hypot(std::max(std::fabs(vp.left - sx), std::fabs(vp.right - sx)), std::max(std::fabs(vp.top - sy), std::fabs(vp.bottom - sy))) < sr;
    // spiral arms, turning slowly; they fade out when the system fills the view
    if (sr < 6000) add(back, sx, sy, sr, sr > 10 ? 8 : 3, hue, Hash01(node + 3) * TAU + time * 0.006, 0.62 * std::clamp((6000 - sr) / 4000, 0.0, 1.0), NONE);
    if (!covers && sr > 7) add(back, sx, sy, sr, 4 | mark, mark ? 0xFFFFFF : MixColor(hue, 0xFFFFFF, 0.25), mark ? 2.0 : 1.2, mark ? 0.95 : 0.34, NONE);
    if (sr > 26) for (float o : L->rings) if (o * sr > 6 && o * sr < 6000) add(back, sx, sy, o * sr, 4, 0x8FA6C8, 1.0, 0.20, NONE);
    if (L->belt1 > 0 && sr > 26 && sr < 6000) add(back, sx, sy, L->belt1 * sr, 7, 0xA8A298, L->belt0 / L->belt1, 0.5, NONE);
    const double star = L->star * sr;
    const bool shell = L->rings.empty() && !L->bodies.empty();
    if (!shell && Seen(sx, sy, star * 2.6)) {
        add(circles, sx, sy, star * 2.4, 6, MixColor(hue, 0xFFE6B0, 0.22), 1, 1, NONE);
        hits.push_back({node, (float)sx, (float)sy, 0, 0, (float)std::max(star, 3.0), true});
    }
    // the name sits on the rim of a system seen from outside, and under the star once we are in it
    if (sr > 30 * S) {
        const bool inside = !shell && (depth == 0 || sy - sr < vp.top + 40 * S);
        labels.push_back({node, (float)sx, (float)(inside ? sy + star * 1.15 + 14 * S : sy - sr), (float)(sr * 0.62), true, true});
    }
    // what is under the cursor, or selected: its orbit and a line to the star it belongs to
    auto lane = [&](const Body& b, double bx, double by, double br, uint32_t color) {
        if (shell || (b.node != hover && b.node != sel)) return;
        if (b.orbit * sr < 6000) add(back, sx, sy, b.orbit * sr, 4, color, 1.6 * S, b.node == hover ? 0.75 : 0.22, NONE);
        SegInst s{};
        s.x0 = (float)sx; s.y0 = (float)sy; s.x1 = (float)bx; s.y1 = (float)by; s.r0 = s.r1 = 0.8f * S; s.color = color; s.flags = 128 | (b.node == hover ? 130 : 45) << 8;
        if (br > 2 && std::hypot(bx - sx, by - sy) < 20000) segs.push_back(s);
    };
    for (auto& b : L->bodies) {
        double a = b.phase + b.speed * time, ox = std::cos(a) * b.orbit, oy = std::sin(a) * b.orbit;
        if (m.IsDir(b.node)) {
            double bs = b.r * sr;
            if (bs > 2 && Seen(sx + ox * sr, sy + oy * sr, bs)) hits.push_back({b.node, (float)(sx + ox * sr), (float)(sy + oy * sr), 0, 0, (float)bs, true});
            lane(b, sx + ox * sr, sy + oy * sr, bs, 0xFFFFFF);
            Walk(m, b.node, wx + ox * wr, wy + oy * wr, wr * b.r, depth + 1);
            continue;
        }
        double bx = sx + ox * sr, by = sy + oy * sr, br = b.r * sr;
        if (br < 0.45 || !Seen(bx, by, br)) continue;
        const uint32_t color = m.n[b.node].flags & NF_PENDING ? 0x404040 : FileColor(m, b.node);
        // lit by its star: the angle back to the centre
        add(circles, bx, by, br, 5 | (b.node == sel ? 16 : 0) | (b.node == hover ? 32 : 0), color, a + TAU / 2, 0, m.n[b.node].ext);
        if (br > 1.2) hits.push_back({b.node, (float)bx, (float)by, 0, 0, (float)std::max(br, 3.0), true});
        lane(b, bx, by, br, MixColor(color, 0xFFFFFF, 0.3));
        if (br > 26 * S) labels.push_back({b.node, (float)bx, (float)by, (float)br, false, false});
        else if (br > 6 * S || (b.node == hover && br > 2)) {
            Label l{b.node, (float)bx, (float)(by + br + 2 * S), (float)(br * 0.6), false, false};
            l.room = 120 * S; l.big = (float)(br * 0.4); l.a = 0.85f;
            labels.push_back(l);
        }
    }
    (void)n;
}

void Galaxy::Frame(const Model& m, D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale, double dt) {
    Begin(v, hov, se, scale);
    if (cache.size() > 60000) cache.clear();
    if (root == NONE || !m.Live(root) || !m.n[root].alloc) return;
    deadline = NowSec() + 0.008;
    // it all stops while the cursor is on something, so names can be read and planets caught
    bool aim = hover != NONE && hover != root && hover < m.n.size();
    for (uint32_t u = anchor; aim && u != NONE && u < m.n.size(); u = u == 0 || u == root ? NONE : m.n[u].parent) if (u == hover) aim = false;
    if (dt > 0) rate += ((aim ? 0.0 : pace == 2 ? 5.0 : (double)pace) - rate) * (1 - std::exp(-dt * 5));
    if ((pace == 0 || aim) && rate < 0.01) rate = 0;
    if (rate > 0 && dt > 0) {
        double x0, y0, r0, x1, y1, r1, next = time + dt * rate;
        if (anchor != NONE && anchor != root && WorldAt(m, anchor, time, x0, y0, r0) && WorldAt(m, anchor, next, x1, y1, r1)) {
            camX += x1 - x0; camY += y1 - y0; tX += x1 - x0; tY += y1 - y0;
        }
        time = next;
    }
    // faint fixed stars behind everything
    for (uint32_t i = 0; i < 260; i++) {
        CircleInst c{};
        c.cx = (float)(v.left + Hash01(i * 3 + 1) * (v.right - v.left)); c.cy = (float)(v.top + Hash01(i * 3 + 2) * (v.bottom - v.top));
        double b = Hash01(i * 3 + 3);
        c.r = (float)(0.6 + b * b * 0.9); c.kind = 3; c.color = b > 0.8 ? 0xFFE8C8 : 0xBFD0FF; c.depthFade = (float)(0.25 + 0.6 * b); c.ext = NONE;
        back.push_back(c);
    }
    nextAnchor = NONE;
    Walk(m, root, 0, 0, 1, 0);
    // while flying, stay with the goal; otherwise with the system around the middle of the view
    const bool flying = std::fabs(std::log(tS / camS)) > 1e-3 || std::hypot(tX - camX, tY - camY) * camS > 0.3;
    anchor = flying && focus != NONE && focus != root && m.Live(focus) ? focus : nextAnchor;
    SortLabels(300);
}
