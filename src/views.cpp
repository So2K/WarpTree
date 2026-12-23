#include "zoommap.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

// ======================= Treemap (squarified + van Wijk cushions) =======================

void Treemap::Build(const Model& m, uint32_t r, float x0, float y0, float x1, float y1) {
    double t0 = NowSec();
    rects.clear(); inst.clear();
    root = r; bx0 = x0; by0 = y0; bx1 = x1; by1 = y1;
    if (r == NONE || x1 - x0 < 2 || y1 - y0 < 2) return;
    double s[4] = {0, 0, 0, 0};
    depth = 0;
    if (scratch.size() < 210) scratch.resize(210);  // never resized during recursion (refs stay valid)
    Lay(m, r, x0, y0, x1, y1, s, 0.5);
    buildMs = (NowSec() - t0) * 1000;
    if (const char* dbg = getenv("WT_DEBUGPX")) {
        float px = 0, py = 0; sscanf_s(dbg, "%f,%f", &px, &py);
        FILE* f = nullptr; fopen_s(&f, "tmdebug.txt", "w");
        if (f) {
            for (auto& r : inst) if (px >= r.x0 && px < r.x1 && py >= r.y0 && py < r.y1)
                fprintf(f, "inst %.3f %.3f %.3f %.3f s %g %g %g %g col %06X ext %u node %u name %ls\n", r.x0, r.y0, r.x1, r.y1, r.s1x, r.s2x, r.s1y, r.s2y, r.color, r.ext, r.node, std::wstring(m.Name(r.node)).c_str());
            fclose(f);
        }
    }
}

// One more parabolic bump over a tile: every file gets its own cushion with dark edges,
// whatever its depth (the per-level ridges alone fade to flat after 6-8 levels).
static void AddRidge(double s[4], double x0, double y0, double x1, double y1, double h) {
    double w = x1 - x0, hh = y1 - y0;
    if (w > 0) { s[0] += 4 * h * (x1 + x0) / w; s[1] -= 4 * h / w; }
    if (hh > 0) { s[2] += 4 * h * (y1 + y0) / hh; s[3] -= 4 * h / hh; }
}

void Treemap::Leaf(const Model& m, uint32_t node, uint32_t colorNode, double x0, double y0, double x1, double y1, const double s[4]) {
    RectInst ri;
    ri.x0 = (float)x0; ri.y0 = (float)y0; ri.x1 = (float)x1; ri.y1 = (float)y1;
    // convert global cushion to tile-local coordinates: d/du of s2(x0+u)^2 + s1(x0+u)
    ri.s1x = (float)(s[0] + 2 * s[1] * x0); ri.s2x = (float)s[1];
    ri.s1y = (float)(s[2] + 2 * s[3] * y0); ri.s2y = (float)s[3];
    uint32_t d = m.Dominant(colorNode);
    const Node& dn = m.n[d];
    if (dn.flags & NF_DIR) { ri.color = 0x505860; ri.ext = NONE; }
    else { ri.ext = dn.ext; ri.color = dn.ext < m.exts.size() ? m.exts[dn.ext].color : 0x808080; }
    if (m.n[node].flags & NF_PENDING) ri.color = 0x303030;
    ri.node = node; ri.pad = (uint32_t)depth;  // tree depth of the tile (used by the 3D city)
    inst.push_back(ri);
}

void Treemap::Lay(const Model& m, uint32_t i, double x0, double y0, double x1, double y1, const double sIn[4], double h) {
    if (quit && *quit) return;
    size_t idx = rects.size();
    rects.push_back({(float)x0, (float)y0, (float)x1, (float)y1, i, 0, (uint32_t)depth});
    double w = x1 - x0, hh = y1 - y0;
    double s[4] = {sIn[0], sIn[1], sIn[2], sIn[3]};
    if (w > 0) { s[0] += 4 * h * (x1 + x0) / w; s[1] -= 4 * h / w; }
    if (hh > 0) { s[2] += 4 * h * (y1 + y0) / hh; s[3] -= 4 * h / hh; }
    const Node& n = m.n[i];
    bool leaf = !(n.flags & NF_DIR) || w < 2.5 || hh < 2.5 || n.alloc == 0 || depth > 200;
    if (!leaf) {
        auto& kids = scratch[depth];
        kids.clear();
        const uint64_t total = m.Room(i);
        const double dust = 0.75 * (double)total / (w * hh);
        bool more = false;  // biggest first: from the first one below a pixel on, the others need not even be read
        const uint32_t* k = m.Kids(i);
        for (uint32_t c = 0; c < n.count && !more; c++) {
            uint32_t ch = k[c];
            if (const uint64_t s2 = m.Live(ch) ? m.Share(ch) : 0) { kids.push_back(ch); more = (double)s2 < dust; }
        }
        if (kids.empty() || total == 0) leaf = true;
        else {
            depth++;
            double rx0 = x0, ry0 = y0, rx1 = x1, ry1 = y1;
            double remaining = (double)total;
            size_t a = 0, cnt = kids.size();
            while (a < cnt) {
                double rw = rx1 - rx0, rh = ry1 - ry0;
                if (rw <= 0.01 || rh <= 0.01) break;
                double scale = rw * rh / remaining;
                const double first = (double)m.Share(kids[a]);
                if (first * scale < 0.75) {  // everything left is sub-pixel: one tile for the rest
                    double sl[4] = {s[0], s[1], s[2], s[3]};
                    AddRidge(sl, rx0, ry0, rx1, ry1, 0.2);
                    Leaf(m, i, kids[a], rx0, ry0, rx1, ry1, sl);
                    break;
                }
                bool vertical = rw >= rh;  // lay a column on the left
                double side = vertical ? rh : rw;
                double side2 = side * side;
                double rmax = first * scale;
                size_t b = a; double sum = 0, worst = 1e300; uint64_t sumBytes = 0;
                while (b < cnt) {
                    if (more && b > a && b + 1 == cnt) break;  // it stands for all the rest
                    double ar = m.Share(kids[b]) * scale;
                    double ns = sum + ar;
                    double wst = std::max(side2 * rmax / (ns * ns), (ns * ns) / (side2 * ar));
                    if (b > a && wst > worst) break;
                    worst = wst; sum = ns; sumBytes += m.Share(kids[b]); b++;
                }
                if (b == cnt) sum = rw * rh;  // last row fills the rest exactly
                double thick = sum / side;
                double pos = vertical ? ry0 : rx0;
                double endPos = vertical ? ry1 : rx1;
                for (size_t q = a; q < b; q++) {
                    double ar = (q + 1 == b) ? 0 : m.Share(kids[q]) * scale;
                    double len = (q + 1 == b) ? endPos - pos : ar / thick;
                    if (vertical) Lay(m, kids[q], rx0, pos, std::min(rx1, rx0 + thick), pos + len, s, h * 0.75);
                    else Lay(m, kids[q], pos, ry0, pos + len, std::min(ry1, ry0 + thick), s, h * 0.75);
                    pos += len;
                }
                if (vertical) rx0 += thick; else ry0 += thick;
                remaining -= (double)sumBytes;
                if (remaining <= 0) break;
                a = b;
            }
            depth--;
        }
    }
    if (leaf) {
        double sl[4] = {s[0], s[1], s[2], s[3]};
        AddRidge(sl, x0, y0, x1, y1, 0.34);
        Leaf(m, i, i, x0, y0, x1, y1, sl);
    }
    rects[idx].end = (uint32_t)rects.size();
}

int Treemap::Hit(float x, float y) const {
    if (rects.empty()) return -1;
    auto in = [&](const TmRect& r) { return x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1; };
    if (!in(rects[0])) return -1;
    int best = 0; uint32_t i = 1, end = rects[0].end;
    while (i < end) {
        if (in(rects[i])) { best = (int)i; end = rects[i].end; i++; }
        else i = rects[i].end;
    }
    return best;
}

int Treemap::Find(const Model& m, uint32_t node) const {
    for (uint32_t cur = node; cur != NONE; cur = m.n[cur].parent) {
        for (size_t i = 0; i < rects.size(); i++) if (rects[i].node == cur) return (int)i;
        if (cur == root || cur == 0) break;
    }
    return -1;
}

// ======================= Bubbles (front-chain circle packing) =======================
namespace {
struct C { double x, y, r; };

void Place(const C& b, const C& a, C& c) {
    double dx = b.x - a.x, dy = b.y - a.y, d2 = dx * dx + dy * dy;
    if (d2 > 0) {
        double a2 = a.r + c.r; a2 *= a2;
        double b2 = b.r + c.r; b2 *= b2;
        if (a2 > b2) {
            double x = (d2 + b2 - a2) / (2 * d2), y = std::sqrt(std::max(0.0, b2 / d2 - x * x));
            c.x = b.x - x * dx - y * dy; c.y = b.y - x * dy + y * dx;
        } else {
            double x = (d2 + a2 - b2) / (2 * d2), y = std::sqrt(std::max(0.0, a2 / d2 - x * x));
            c.x = a.x + x * dx - y * dy; c.y = a.y + x * dy + y * dx;
        }
    } else { c.x = a.x + c.r; c.y = a.y; }
}
bool Intersects(const C& a, const C& b) {
    double dr = a.r + b.r - 1e-6, dx = b.x - a.x, dy = b.y - a.y;
    return dr > 0 && dr * dr > dx * dx + dy * dy;
}

void PackSiblings(std::vector<C>& c) {
    size_t n = c.size();
    if (n == 0) return;
    c[0].x = 0; c[0].y = 0;
    if (n == 1) return;
    c[0].x = -c[1].r; c[1].x = c[0].r; c[1].y = 0;
    if (n == 2) return;
    Place(c[1], c[0], c[2]);
    std::vector<int> next(n), prev(n);
    int a = 0, b = 1, cc = 2;
    next[a] = b; prev[cc] = b; next[b] = cc; prev[a] = cc; next[cc] = a; prev[b] = a;
    auto score = [&](int node) {
        const C& p = c[node]; const C& q = c[next[node]];
        double ab = p.r + q.r, dx = (p.x * q.r + q.x * p.r) / ab, dy = (p.y * q.r + q.y * p.r) / ab;
        return dx * dx + dy * dy;
    };
    size_t guard = 0;
    for (size_t i = 3; i < n; i++) {
        for (;;) {
            Place(c[a], c[b], c[i]);
            int j = next[b], k = prev[a];
            double sj = c[b].r, sk = c[a].r;
            bool restart = false;
            do {
                if (sj <= sk) {
                    if (Intersects(c[j], c[i])) { b = j; next[a] = b; prev[b] = a; restart = true; break; }
                    sj += c[j].r; j = next[j];
                } else {
                    if (Intersects(c[k], c[i])) { a = k; next[a] = b; prev[b] = a; restart = true; break; }
                    sk += c[k].r; k = prev[k];
                }
            } while (j != next[k]);
            if (!restart) break;
            if (++guard > n * 8) {  // numeric trouble: park the circle outside
                double mx = 0; for (size_t q = 0; q < i; q++) mx = std::max(mx, std::hypot(c[q].x, c[q].y) + c[q].r);
                c[i].x = mx + c[i].r; c[i].y = 0;
                break;
            }
        }
        int ii = (int)i;
        prev[ii] = a; next[ii] = b; next[a] = ii; prev[b] = ii; b = ii;
        double aa = score(a);
        int cur = ii;
        while ((cur = next[cur]) != b) { double ca = score(cur); if (ca < aa) { a = cur; aa = ca; } }
        b = next[a];
    }
}

void Enclose(const std::vector<C>& c, double& ex, double& ey, double& er) {
    double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
    for (auto& q : c) { minx = std::min(minx, q.x - q.r); maxx = std::max(maxx, q.x + q.r); miny = std::min(miny, q.y - q.r); maxy = std::max(maxy, q.y + q.r); }
    ex = (minx + maxx) / 2; ey = (miny + maxy) / 2;
    for (int it = 0; it < 80; it++) {  // Badoiu-Clarkson towards the farthest extent
        size_t farI = 0; double fd = -1;
        for (size_t q = 0; q < c.size(); q++) {
            double d = std::hypot(c[q].x - ex, c[q].y - ey) + c[q].r;
            if (d > fd) { fd = d; farI = q; }
        }
        double dx = c[farI].x - ex, dy = c[farI].y - ey, l = std::hypot(dx, dy);
        double px = l > 1e-12 ? c[farI].x + dx / l * c[farI].r : c[farI].x + c[farI].r, py = l > 1e-12 ? c[farI].y + dy / l * c[farI].r : c[farI].y;
        double f = 1.0 / (it + 2);
        ex += (px - ex) * f * 0.5; ey += (py - ey) * f * 0.5;
    }
    er = 0;
    for (auto& q : c) er = std::max(er, std::hypot(q.x - ex, q.y - ey) + q.r);
}
}  // namespace

void PackCircles(std::vector<PackItem>& items) {
    if (items.empty()) return;
    std::vector<C> c;
    for (auto& i : items) c.push_back({0, 0, i.r});
    PackSiblings(c);
    double ex, ey, er;
    Enclose(c, ex, ey, er);
    double sc = er > 0 ? 1 / er : 1;
    for (size_t q = 0; q < c.size(); q++) { items[q].x = (float)((c[q].x - ex) * sc); items[q].y = (float)((c[q].y - ey) * sc); items[q].r = (float)(c[q].r * sc * 0.97); }
}

uint32_t DepthColor(int d) {
    static const uint32_t pal[] = {0x4A8FE0, 0x3FC1B0, 0x9B7BE8, 0xE0A048, 0x62C25A, 0xE0709A, 0x58B8E8, 0xC8C050};
    return pal[d % 8];
}

const std::vector<PackItem>& Bubbles::Pack(const Model& m, uint32_t node) {
    auto it = packs.find(node);
    if (it != packs.end()) return it->second;
    std::vector<PackItem> items;
    const Node& n = m.n[node];
    const uint32_t* k = m.Kids(node);
    std::vector<uint32_t> ids;
    uint64_t rest = 0; uint32_t restCount = 0;
    const size_t LIMIT = 1200;
    for (uint32_t c = 0; c < n.count; c++) {
        uint32_t ch = k[c];
        if (!m.Live(ch) || m.Share(ch) == 0) continue;
        if (ids.size() < LIMIT && (ids.empty() || m.Share(ch) * 4000.0 >= (double)n.alloc)) ids.push_back(ch);
        else { rest += m.n[ch].alloc; restCount++; }
    }
    std::vector<C> cs;
    cs.reserve(ids.size() + 1);
    for (uint32_t id : ids) cs.push_back({0, 0, std::sqrt((double)m.Share(id))});
    if (rest) cs.push_back({0, 0, std::sqrt((double)rest)});
    if (!cs.empty()) {
        // put the rest-cluster in size order so packing stays tight
        std::vector<int> order(cs.size());
        for (size_t q = 0; q < order.size(); q++) order[q] = (int)q;
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return cs[a].r > cs[b].r; });
        std::vector<C> sorted(cs.size());
        for (size_t q = 0; q < order.size(); q++) sorted[q] = cs[order[q]];
        PackSiblings(sorted);
        double ex, ey, er;
        Enclose(sorted, ex, ey, er);
        double sc = er > 0 ? 0.95 / er : 1;
        double gap = cs.size() > 1 ? 0.965 : 0.93;
        items.resize(cs.size());
        for (size_t q = 0; q < order.size(); q++) {
            int src = order[q];
            uint32_t id = (size_t)src < ids.size() ? ids[src] : NONE;
            items[q] = {id, (float)((sorted[q].x - ex) * sc), (float)((sorted[q].y - ey) * sc), (float)(sorted[q].r * sc * gap)};
        }
    }
    return packs.emplace(node, std::move(items)).first->second;
}

void Bubbles::FitAll(D2D1_RECT_F vp, bool instant) {
    double s = std::min(0.47 * (vp.right - vp.left), 0.5 * (vp.bottom - vp.top) - std::max(bar, 0.03f * (vp.bottom - vp.top)));
    tX = 0; tY = 0; tS = std::max(1.0, s);
    if (instant) { camX = tX; camY = tY; camS = tS; }
    fitted = whole = true; fitVp = vp;
    focus = root;
}

bool Bubbles::WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) {
    std::vector<uint32_t> chain;
    for (uint32_t c = node; c != NONE && c != root; c = m.n[c].parent) { chain.push_back(c); if (c == 0) break; }
    x = 0; y = 0; r = 1;
    if (node != root && (chain.empty() || m.n[chain.back()].parent != root)) return false;
    for (size_t q = chain.size(); q-- > 0;) {
        uint32_t parent = m.n[chain[q]].parent;
        const auto& p = Pack(m, parent);
        bool found = false;
        for (auto& it : p) if (it.node == chain[q]) { x += it.x * r; y += it.y * r; r *= it.r; found = true; break; }
        if (!found) return true;  // lives inside the rest cluster: stop at the parent
    }
    return true;
}

void Bubbles::FlyTo(const Model& m, uint32_t node, D2D1_RECT_F vp) {
    double x, y, r;
    if (!WorldOf(m, node, x, y, r)) return;
    double s = 0.47 * std::min(vp.right - vp.left, vp.bottom - vp.top) / r;
    tX = x; tY = y; tS = s; whole = false;
    focus = node;
}

void Bubbles::ZoomAt(double f, float px, float py, D2D1_RECT_F vp) {
    double cx = (vp.left + vp.right) / 2, cy = (vp.top + vp.bottom) / 2;
    // zoom relative to the target camera so repeated wheel ticks accumulate
    double wx = (px - cx) / tS + tX, wy = (py - cy) / tS + tY;
    double ns = std::clamp(tS * f, 20.0, 1e13);
    tX = wx - (px - cx) / ns; tY = wy - (py - cy) / ns; tS = ns; whole = false;
}

bool Bubbles::Animate(double dt) {
    double k = 1 - std::exp(-dt * 11.0);
    double ls = std::log(camS), lt = std::log(tS);
    // keep the point under the cursor fixed: position follows the change of scale, not of time
    const double ns = std::exp(ls + (lt - ls) * k);
    const double kp = std::fabs(lt - ls) > 1e-6 ? std::clamp((1 / camS - 1 / ns) / (1 / camS - 1 / tS), 0.0, 1.0) : k;
    camS = ns;
    camX += (tX - camX) * kp; camY += (tY - camY) * kp;
    bool moving = std::fabs(lt - std::log(camS)) > 1e-3 || std::fabs(tX - camX) * camS > 0.3 || std::fabs(tY - camY) * camS > 0.3;
    if (!moving) { camS = tS; camX = tX; camY = tY; }
    return moving;
}

void Bubbles::Frame(const Model& m, D2D1_RECT_F vp, uint32_t hover, uint32_t sel, uint32_t) {
    inst.clear(); drawn.clear(); labels.clear();
    needMore = false;
    budget = 400; until = NowSec() + .012;
    if (root == NONE) return;
    Walk(m, root, 0, 0, 1, 0, vp, hover, sel);
    std::sort(labels.begin(), labels.end(), [](const Label& a, const Label& b) { return a.r > b.r; });
    if (labels.size() > 400) labels.resize(400);
}

void Bubbles::Walk(const Model& m, uint32_t node, double wx, double wy, double wr, int depth, D2D1_RECT_F vp, uint32_t hover, uint32_t sel) {
    double cx = (vp.left + vp.right) / 2, cy = (vp.top + vp.bottom) / 2;
    double sx = (wx - camX) * camS + cx, sy = (wy - camY) * camS + cy, sr = wr * camS;
    if (sr < 0.55) return;
    if (sx + sr < vp.left || sx - sr > vp.right || sy + sr < vp.top || sy - sr > vp.bottom) return;
    if (inst.size() > 600000) { needMore = false; return; }
    const Node& n = m.n[node];
    bool dir = (n.flags & NF_DIR) != 0;
    CircleInst ci{};
    ci.cx = (float)sx; ci.cy = (float)sy; ci.r = (float)sr;
    // too big for the precision of the GPU: a smaller circle whose edge passes the view in the same place
    constexpr double Most = 1 << 18;
    if (sr > Most) {
        const double d = std::hypot(sx - cx, sy - cy), at = std::max(0.0, Most - (sr - d)), f = d > 0 ? at / d : 0;
        ci.cx = (float)(cx + (sx - cx) * f); ci.cy = (float)(cy + (sy - cy) * f); ci.r = (float)Most;
    }
    ci.rim = (float)std::clamp(sr / 120.0, 1.0, 3.0);
    ci.kind = dir ? 0 : 1;
    if (dir) { ci.color = DepthColor(depth); ci.ext = NONE; }
    else { ci.ext = n.ext; ci.color = n.ext < m.exts.size() ? m.exts[n.ext].color : 0x808080; }
    if (n.flags & NF_PENDING) ci.color = 0x404040;
    ci.depthFade = (float)std::min(1.0, depth * 0.12);
    if (node == sel) ci.kind |= 16; else if (node == hover) ci.kind |= 32;
    // its edge is out of sight all around. It is drawn all the same: its tint lies under everything inside it
    bool covers = sx - sr < vp.left && sx + sr > vp.right && sy - sr < vp.top && sy + sr > vp.bottom &&
                  std::hypot(std::max(std::fabs(vp.left - sx), std::fabs(vp.right - sx)), std::max(std::fabs(vp.top - sy), std::fabs(vp.bottom - sy))) < sr;
    inst.push_back(ci);
    drawn.push_back({node, (float)sx, (float)sy, (float)sr, (uint16_t)ci.kind, (uint16_t)depth});
    if (sr >= 20 && !covers) labels.push_back({node, (float)sx, (float)sy, (float)sr, dir});
    if (!dir || sr < 5 || n.count == 0) return;
    if (packs.find(node) == packs.end()) {
        if (budget <= 0) { needMore = true; return; }
        if (--budget < 392 && NowSec() > until) budget = 0;  // some in every frame, however slow the PC
    }
    const auto& p = Pack(m, node);
    for (const auto& it : p) {
        double cwx = wx + it.x * wr, cwy = wy + it.y * wr, cwr = it.r * wr;
        if (it.node == NONE) {
            double ssx = (cwx - camX) * camS + cx, ssy = (cwy - camY) * camS + cy, ssr = cwr * camS;
            if (ssr < 0.55 || ssx + ssr < vp.left || ssx - ssr > vp.right || ssy + ssr < vp.top || ssy - ssr > vp.bottom) continue;
            CircleInst o{};
            o.cx = (float)ssx; o.cy = (float)ssy; o.r = (float)ssr; o.rim = 1; o.kind = 2; o.color = 0x707880; o.ext = NONE;
            o.depthFade = 0.5f;
            inst.push_back(o);
            drawn.push_back({node, (float)ssx, (float)ssy, (float)ssr, 2, (uint16_t)(depth + 1)});
            continue;
        }
        Walk(m, it.node, cwx, cwy, cwr, depth + 1, vp, hover, sel);
    }
}

int Bubbles::HitDrawn(float x, float y) const {
    for (size_t i = drawn.size(); i-- > 0;) {
        const Drawn& d = drawn[i];
        float dx = x - d.x, dy = y - d.y;
        if (dx * dx + dy * dy <= d.r * d.r) return (int)i;
    }
    return -1;
}
