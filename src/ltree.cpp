#include "zoommap.h"
#include <cmath>
#include <algorithm>

static const double PI = 3.14159265358979;

double Hash01(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return (x & 0xFFFFFF) / 16777216.0;
}

uint32_t FileColor(const Model& m, uint32_t node) {
    const Node& n = m.n[m.Dominant(node)];
    if (n.flags & NF_DIR) return 0x505860;
    return n.ext < m.exts.size() ? m.exts[n.ext].color : 0x808080;
}

uint32_t MixColor(uint32_t a, uint32_t b, double t) {
    uint32_t c = 0;
    for (int s = 0; s <= 16; s += 8) c |= (uint32_t)std::clamp(((a >> s) & 255) * (1 - t) + ((b >> s) & 255) * t, 0.0, 255.0) << s;
    return c;
}

// ======================= camera, hits, labels =======================

void ZoomMap::FitAll(D2D1_RECT_F v, bool instant) {
    Box b = Bounds();
    double w = v.right - v.left, h = v.bottom - v.top;
    double top = std::min(40.0, h * 0.08), bottom = std::min(30.0, h * 0.06);  // the path bar and the hint line
    tS = std::max(1.0, std::min(w * 0.97 / (b.x1 - b.x0), (h - top - bottom) / (b.y1 - b.y0)));
    tX = (b.x0 + b.x1) / 2;
    tY = (b.y0 + b.y1) / 2 - (top - bottom) / 2 / tS;
    if (instant) Settle();
    fitted = whole = true; fitVp = v;
    focus = root;
}

void ZoomMap::KeepFit(D2D1_RECT_F v) {
    if (!fitted) FitAll(v, true);
    else if (whole && (v.left != fitVp.left || v.top != fitVp.top || v.right != fitVp.right || v.bottom != fitVp.bottom)) FitAll(v, true);
}

void ZoomMap::ZoomAt(double f, float px, float py, D2D1_RECT_F v) {
    double ccx = (v.left + v.right) / 2, ccy = (v.top + v.bottom) / 2;
    double wx = (px - ccx) / tS + tX, wy = (py - ccy) / tS + tY;
    double ns = std::clamp(tS * f, std::min(20.0, tS), maxS);
    tX = wx - (px - ccx) / ns; tY = wy - (py - ccy) / ns; tS = ns;
    whole = false;
}

bool ZoomMap::Animate(double dt) {
    double k = 1 - std::exp(-dt * 10.0);
    double ls = std::log(camS), lt = std::log(tS);
    // keep the point that does not move on screen fixed: position follows the change of scale, not of time
    double ns = std::exp(ls + (lt - ls) * k);
    double kp = std::fabs(lt - ls) > 1e-6 ? std::clamp((1 / camS - 1 / ns) / (1 / camS - 1 / tS), 0.0, 1.0) : k;
    camS = ns;
    camX += (tX - camX) * kp; camY += (tY - camY) * kp;
    bool moving = std::fabs(lt - std::log(camS)) > 1e-3 || std::fabs(tX - camX) * camS > 0.3 || std::fabs(tY - camY) * camS > 0.3;
    if (!moving) Settle();
    return moving;
}

bool ZoomMap::FlyTo(const Model& m, uint32_t node, D2D1_RECT_F v) {
    if (node == root) { FitAll(v, false); return true; }
    double x, y, r;
    if (!WorldOf(m, node, x, y, r)) return false;
    tX = x; tY = y;
    tS = std::clamp((m.IsDir(node) ? 0.45 : 0.22) * std::min(v.right - v.left, v.bottom - v.top) / std::max(r, 1e-13), 20.0, maxS);
    whole = false;
    focus = node;
    return true;
}

void ZoomMap::Begin(D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale) {
    vp = v; hover = hov; sel = se; S = scale;
    cx = (v.left + v.right) / 2; cy = (v.top + v.bottom) / 2;
    needMore = built = false;
    ClearFrame();
}

void ZoomMap::SortLabels(size_t keep) {
    std::stable_sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) { return a.r > b.r; });
    if (labels.size() > keep) labels.resize(keep);
}

uint32_t ZoomMap::Pick(float x, float y) const {
    // discs first (drawn on top), then the nearest branch
    for (size_t i = hits.size(); i-- > 0;) {
        const Hit& h = hits[i];
        if (!h.round) continue;
        float dx = x - h.x0, dy = y - h.y0;
        if (dx * dx + dy * dy <= h.r * h.r) return h.node;
    }
    uint32_t best = NONE; float bd = 4;
    for (const Hit& h : hits) {
        if (h.round) continue;
        float vx = h.x1 - h.x0, vy = h.y1 - h.y0, l2 = vx * vx + vy * vy;
        float t = l2 > 0 ? std::clamp(((x - h.x0) * vx + (y - h.y0) * vy) / l2, 0.f, 1.f) : 0;
        float qx = h.x0 + vx * t - x, qy = h.y0 + vy * t - y;
        float d = std::sqrt(qx * qx + qy * qy) - h.r;
        if (d < bd) { bd = d; best = h.node; }
    }
    return best;
}

// ======================= L-tree =======================
// A crown is a unit disc. Its parts (sub-folders, the bunch of files) get wedges of a fan around the fork,
// and each part is the biggest disc that fits both its wedge and the crown, so nothing can ever overlap.

const LTree::Layout* LTree::Get(const Model& m, uint32_t node, bool must) {
    auto it = cache.find(node);
    if (it != cache.end()) return &it->second;
    if (!must && Late(deadline)) return nullptr;
    Layout L;
    const Node& n = m.n[node];
    const uint32_t* k = m.Kids(node);
    std::vector<Part> parts;
    double fileAlloc = 0, leafRest = 0, dirRest = 0;
    int dirs = 0;
    for (uint32_t j = 0; j < n.count; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc) continue;
        double a = (double)m.n[c].alloc;
        if (m.n[c].flags & NF_DIR) {
            if (dirs < 160 && a * 20000 >= (double)n.alloc) { parts.push_back({std::pow(a, 0.36), a, 0, c, {}}); dirs++; }
            else dirRest += a;
        } else {
            fileAlloc += a;
            if (L.leaves.size() < 260 && (L.leaves.empty() || a * 3000 >= m.n[L.leaves[0].node].alloc)) L.leaves.push_back({c, 0, 0, (float)std::sqrt(a)});
            else leafRest += a;
        }
    }
    if (dirRest + leafRest > 0) {
        // everything too small to show on its own: one grey leaf
        PackItem rest{NONE, 0, 0, (float)std::sqrt(dirRest + leafRest)};
        auto at = std::find_if(L.leaves.begin(), L.leaves.end(), [&](const PackItem& p) { return p.r < rest.r; });
        L.leaves.insert(at, rest);
        fileAlloc += dirRest;
    }
    if (!L.leaves.empty()) {
        L.leafColor = 0x808080;
        for (auto& p : L.leaves) if (p.node != NONE) { L.leafColor = FileColor(m, p.node); break; }
        PackCircles(L.leaves);
        parts.push_back({std::pow(fileAlloc, 0.36) * 1.35, fileAlloc, 1, NONE, {}});  // leaves get a little more room than bare boughs
    }
    // many parts: the smallest ones share a branch, again and again, until a handful is left at the fork
    auto bigger = [](const Part& a, const Part& b) { return a.q > b.q; };
    std::stable_sort(parts.begin(), parts.end(), bigger);
    while (parts.size() > 6) {
        size_t take = std::min<size_t>(5, parts.size() - 5);
        Part g{0, 0, 2, NONE, {}};
        for (size_t i = 0; i < take; i++) { g.q += parts.back().q * parts.back().q; g.alloc += parts.back().alloc; g.sub.push_back(std::move(parts.back())); parts.pop_back(); }
        g.q = std::sqrt(g.q);
        std::stable_sort(g.sub.begin(), g.sub.end(), bigger);
        parts.insert(std::upper_bound(parts.begin(), parts.end(), g, bigger), std::move(g));
    }
    if (!parts.empty()) Place(L, parts, 0, 0, 1, 0, node, (double)std::max<uint64_t>(1, n.alloc));
    return &cache.emplace(node, std::move(L)).first->second;
}

void LTree::Place(Layout& L, std::vector<Part>& parts, double x, double y, double r, double rot, uint32_t seed, double alloc) {
    const double c = std::cos(rot), s = std::sin(rot);
    auto px = [&](double ux, double uy) { return x + (ux * c - uy * s) * r; };
    auto py = [&](double ux, double uy) { return y + (ux * s + uy * c) * r; };
    auto twig = [&](double ax, double ay, double bx, double by, double ex, double ey, double fx, double fy, double a, double from, double r1) {
        L.twigs.push_back({px(ax, ay), py(ax, ay), px(bx, by), py(bx, by), px(ex, ey), py(ex, ey), px(fx, fy), py(fx, fy), a, from, r, r * r1});
    };
    auto put = [&](Part& p, double ux, double uy, double ur, double turn) {
        double wx = px(ux, uy), wy = py(ux, uy), wr = ur * r;
        if (p.kind == 0) L.crowns.push_back({p.node, wx, wy, wr, rot + turn});
        else if (p.kind == 1) { L.lx = wx; L.ly = wy; L.lr = wr; }
        else Place(L, p.sub, wx, wy, wr, rot + turn, seed * 31 + (uint32_t)L.twigs.size(), p.alloc);
    };
    const size_t n = parts.size();
    if (n == 1) {
        Part& p = parts[0];
        double ur = p.kind == 1 ? 0.76 : 0.90, uy = -1 + ur;
        twig(0, 1, 0, 0.9, 0, uy + ur + 0.05, 0, uy + ur * (p.kind == 1 ? 0.55 : 1), p.alloc, alloc, ur);
        put(p, 0, uy, ur, 0);
        return;
    }
    static const double fan[7] = {0, 0, 118, 160, 182, 196, 206};
    const double fy = n == 2 ? 0.76 : 0.70;
    // the heaviest part goes up the middle, the others alternate to its sides
    std::vector<size_t> order;
    const bool flip = Hash01(seed) < 0.5;
    for (size_t i = 0; i < n; i++) if (((i & 1) != 0) != flip) order.insert(order.begin(), i); else order.push_back(i);
    double sum = 0;
    for (auto& p : parts) sum += p.q;
    std::vector<double> half(n);
    double total = 0;
    for (size_t i = 0; i < n; i++) { half[i] = std::min(fan[n] / 2 * parts[i].q / sum, 54.0) * PI / 180; total += 2 * half[i]; }
    twig(0, 1, 0, 0.92, 0, fy + 0.08, 0, fy, alloc, alloc, 1);
    double at = -total / 2;
    for (size_t i : order) {
        double th = at + half[i], sn = std::sin(half[i]);
        at += 2 * half[i];
        double ux = std::sin(th), uy = -std::cos(th);
        double lo = 0, hi = 2;
        for (int q = 0; q < 40; q++) { double d = (lo + hi) / 2; if (std::hypot(ux * d, fy + uy * d) + d * sn <= 1) lo = d; else hi = d; }
        double d = lo, ur = d * sn * 0.97, bx = ux * d, by = fy + uy * d;
        double reach = d - ur * (parts[i].kind == 1 ? 0.55 : 1);  // leaves hide the end of their branch
        double ex = ux * reach, ey = fy + uy * reach;
        double bend = reach * 0.42;
        twig(0, fy, 0, fy - bend * 0.9, ex - ux * bend, ey - uy * bend, ex, ey, parts[i].alloc, alloc, ur);
        put(parts[i], bx, by, ur, th);
    }
}

bool LTree::WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) {
    std::vector<uint32_t> chain;
    uint32_t top = node;
    while (top != NONE && top != root) { chain.push_back(top); top = top == 0 ? NONE : m.n[top].parent; }
    if (top != root || root == NONE) return false;
    x = y = 0; r = 1;
    double rot = 0;
    for (size_t q = chain.size(); q-- > 0;) {
        const Layout* L = Get(m, m.n[chain[q]].parent, true);
        double c = std::cos(rot), s = std::sin(rot);
        bool found = false;
        for (auto& k : L->crowns) if (k.node == chain[q]) {
            x += (k.x * c - k.y * s) * r; y += (k.x * s + k.y * c) * r; r *= k.r; rot += k.rot; found = true; break;
        }
        if (found) continue;
        for (auto& p : L->leaves) if (p.node == chain[q]) {
            double lx = L->lx + p.x * L->lr, ly = L->ly + p.y * L->lr;
            x += (lx * c - ly * s) * r; y += (lx * s + ly * c) * r; r *= p.r * L->lr; break;
        }
        return true;  // a file, or something inside the grey leaf: stop at its folder
    }
    return true;
}

// One branch: a tapered cubic drawn as short capsules, as many as its length on screen needs.
void LTree::Curve(const double p[8], double w0, double w1, uint32_t color, uint32_t flags, uint32_t node) {
    double q[8];
    for (int i = 0; i < 8; i += 2) { q[i] = X(p[i]); q[i + 1] = Y(p[i + 1]); }
    double len = std::hypot(q[2] - q[0], q[3] - q[1]) + std::hypot(q[4] - q[2], q[5] - q[3]) + std::hypot(q[6] - q[4], q[7] - q[5]);
    bool straight = std::fabs((q[2] - q[0]) * (q[7] - q[1]) - (q[3] - q[1]) * (q[6] - q[0])) < len * 0.5;
    int n = straight ? 1 : (int)std::clamp(std::sqrt(len) * 1.3, 2.0, 40.0);
    double ax = q[0], ay = q[1];
    float r0 = (float)std::max(0.4, w0 * camS / 2), r1 = (float)std::max(0.35, w1 * camS / 2);
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        double b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
        double bx = b0 * q[0] + b1 * q[2] + b2 * q[4] + b3 * q[6], by = b0 * q[1] + b1 * q[3] + b2 * q[5] + b3 * q[7];
        SegInst sg{};
        sg.x0 = (float)ax; sg.y0 = (float)ay; sg.x1 = (float)bx; sg.y1 = (float)by;
        sg.r0 = r0 + (r1 - r0) * (float)((i - 1.0) / n); sg.r1 = r0 + (r1 - r0) * (float)t;
        sg.color = color; sg.flags = flags;
        double pad = std::max(sg.r0, sg.r1) + 2, mx = (ax + bx) / 2, my = (ay + by) / 2, reach = std::hypot(bx - ax, by - ay) / 2 + pad;
        if (Seen(mx, my, reach)) { segs.push_back(sg); if (node != NONE) hits.push_back({node, sg.x0, sg.y0, sg.x1, sg.y1, std::max(sg.r0, 2.5f), false}); }
        ax = bx; ay = by;
    }
}

static uint32_t Bark(int depth) {
    double t = std::min(1.0, depth / 9.0);
    return HslColor(0.065 + 0.05 * t, 0.30 - 0.06 * t, 0.40 + 0.20 * t);  // brown trunk, lighter and greener twigs
}

void LTree::Walk(const Model& m, uint32_t node, double wx, double wy, double wr, double rot, double width, int depth) {
    double sx = X(wx), sy = Y(wy), sr = wr * camS;
    if (sr < 0.7 || !Seen(sx, sy, sr * 1.05) || depth > 90 || segs.size() + circles.size() > 400000) return;
    const Node& n = m.n[node];
    auto ball = [&](uint32_t id, double bx, double by, double br, uint32_t color, uint32_t ext) {
        CircleInst c{};
        c.cx = (float)bx; c.cy = (float)by; c.r = (float)br; c.rim = 1;
        c.kind = 1 | (id != NONE && id == sel ? 16 : 0) | (id != NONE && id == hover ? 32 : 0);
        c.color = color; c.ext = ext;
        circles.push_back(c);
    };
    const uint32_t dom = m.n[m.Dominant(node)].ext;
    const Layout* L = sr < 5 ? nullptr : Get(m, node, false);
    if (!L) {
        // too small (or not laid out yet): a tuft in the colour of what fills it
        ball(node, sx, sy, std::min(sr * 0.8, 40.0), n.flags & NF_PENDING ? 0x404040 : MixColor(FileColor(m, node), 0x5E7F4A, 0.25), dom);
        return;
    }
    const double c = std::cos(rot), s = std::sin(rot);
    auto PX = [&](double x, double y) { return wx + (x * c - y * s) * wr; };
    auto PY = [&](double x, double y) { return wy + (x * s + y * c) * wr; };
    if (depth > 0 && sr > 7 && sr < 420) {
        // the crown's own foliage: haze that adds up where many small branches meet
        CircleInst g{};
        g.cx = (float)sx; g.cy = (float)sy; g.r = (float)(sr * 1.15); g.kind = 3; g.ext = NONE; g.rim = 1;
        g.color = MixColor(FileColor(m, node), 0x3FA04A, 0.62);
        g.depthFade = (float)(0.30 * std::min(1.0, (420 - sr) / 200));
        back.push_back(g);
    }
    const uint32_t hl = (node == sel && depth > 0 ? 16 : 0) | (node == hover && depth > 0 ? 32 : 0);
    auto thick = [&](double alloc) { return std::min(width, 0.125 * std::sqrt(alloc / rootAlloc)); };
    for (auto& t : L->twigs) {
        const double p[8] = {PX(t.x0, t.y0), PY(t.x0, t.y0), PX(t.x1, t.y1), PY(t.x1, t.y1), PX(t.x2, t.y2), PY(t.x2, t.y2), PX(t.x3, t.y3), PY(t.x3, t.y3)};
        // thickness follows size; very thin and very thick ones are held to what the crown can carry
        auto hold = [&](double alloc, double r) { return std::clamp(thick(alloc), r * wr * 0.012, r * wr * 0.15); };
        double w0 = hold(t.from, t.r0), w1 = hold(t.alloc, t.r1);
        if (t.r1 != t.r0) w0 = std::min(w0, w1 * 1.45);
        Curve(p, w0, w1, n.flags & NF_PENDING ? 0x404040 : Bark(depth), hl, node);
    }
    if (!L->leaves.empty()) {
        double lx = X(PX(L->lx, L->ly)), ly = Y(PY(L->lx, L->ly)), lr = L->lr * sr;
        if (Seen(lx, ly, lr * 1.5)) {
            if (lr > 5) {
                CircleInst g{};  // foliage glow behind the leaves
                g.cx = (float)lx; g.cy = (float)ly; g.r = (float)std::min(lr * 1.6, 1e6); g.kind = 3; g.ext = NONE; g.rim = 1;
                g.color = MixColor(L->leafColor, 0x3F9A4A, 0.5); g.depthFade = 0.42f;
                back.push_back(g);
            }
            if (lr < 3.5) ball(node, lx, ly, lr, L->leafColor, dom);
            else for (auto& p : L->leaves) {
                double dx = p.x * c - p.y * s, dy = p.x * s + p.y * c;
                double bx = lx + dx * lr, by = ly + dy * lr, br = p.r * lr;
                if (br < 0.45 || !Seen(bx, by, br)) continue;
                bool rest = p.node == NONE;
                ball(rest ? NONE : p.node, bx, by, br, rest ? 0x59636B : FileColor(m, p.node), rest ? NONE : m.n[p.node].ext);
                if (br > 1.5) hits.push_back({rest ? node : p.node, (float)bx, (float)by, 0, 0, (float)br, true});
                if (!rest && br > 24 * S) labels.push_back({p.node, (float)bx, (float)by, (float)br, false, false});
            }
        }
    }
    if (sr > 46 * S && depth > 0) labels.push_back({node, (float)X(PX(0, 0.86)), (float)Y(PY(0, 0.86)), (float)sr, true, true});
    for (auto& k : L->crowns) Walk(m, k.node, PX(k.x, k.y), PY(k.x, k.y), wr * k.r, rot + k.rot, std::min(width, std::clamp(thick((double)m.n[k.node].alloc), k.r * wr * 0.012, k.r * wr * 0.15)), depth + 1);
}

void LTree::Frame(const Model& m, D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale, double) {
    Begin(v, hov, se, scale);
    if (cache.size() > 60000) cache.clear();
    if (root == NONE || !m.Live(root) || !m.n[root].alloc) return;
    deadline = NowSec() + 0.008;
    rootAlloc = (double)m.n[root].alloc;
    // the foot of the trunk: a flare and a few roots running into the ground
    const double w = 0.125;
    for (int i = 0; i < 6; i++) {
        double side = i < 3 ? -1 : 1, k = 0.35 + 0.33 * (i % 3), h = Hash01(i + 7);
        const double p[8] = {side * 0.02, 1.02, side * 0.05 * k, 1.10, side * 0.14 * k, 1.115 + 0.01 * h, side * (0.34 * k + 0.04 * h), 1.135 + 0.015 * h};
        Curve(p, w * 0.55, 0.012, Bark(0), 0, NONE);
    }
    const double trunk[8] = {0, 1.11, 0, 1.08, 0, 1.03, 0, 1.0};
    Curve(trunk, w * 1.22, w, Bark(0), 0, root);
    const size_t foot = segs.size();
    Walk(m, root, 0, 0, 1, 0, w, 0);
    // parents over children: a bough's round end then covers the bases of the branches that leave it
    std::reverse(segs.begin() + foot, segs.end());
    if (0.3 * camS > 40 * S) labels.push_back({root, (float)X(0), (float)Y(1.0), (float)camS, true, true});
    SortLabels(300);
}
