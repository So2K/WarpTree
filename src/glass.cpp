#include "zoommap.h"
#include <cmath>
#include <algorithm>
#include <execution>

using P = Glass::P;

static double Area(const std::vector<P>& p, P* centre = nullptr) {
    double a = 0, x = 0, y = 0;
    for (size_t i = 0, n = p.size(); i < n; i++) {
        const P &s = p[i], &t = p[i + 1 == n ? 0 : i + 1];
        double c = s.x * t.y - t.x * s.y;
        a += c; x += (s.x + t.x) * c; y += (s.y + t.y) * c;
    }
    if (centre && std::fabs(a) > 1e-300) *centre = {x / (3 * a), y / (3 * a)};
    return std::fabs(a) / 2;
}

namespace {
struct Work { std::vector<P> p; std::vector<int> e; };  // e[i]: who is on the other side of the edge i -> i+1, -1 the frame
}

// keep the side dot(q, n) <= t
static void Clip(Work& w, Work& tmp, double nx, double ny, double t, int who) {
    tmp.p.clear(); tmp.e.clear();
    const size_t n = w.p.size();
    for (size_t i = 0; i < n; i++) {
        const P &a = w.p[i], &b = w.p[i + 1 == n ? 0 : i + 1];
        double da = a.x * nx + a.y * ny - t, db = b.x * nx + b.y * ny - t;
        if (da <= 0) {
            tmp.p.push_back(a); tmp.e.push_back(w.e[i]);
            if (db > 0) { double f = da / (da - db); tmp.p.push_back({a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f}); tmp.e.push_back(who); }
        } else if (db <= 0) { double f = da / (da - db); tmp.p.push_back({a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f}); tmp.e.push_back(w.e[i]); }
    }
    std::swap(w, tmp);
}

// A power diagram whose cells have exactly their share of the area, relaxed so that they come out round.
std::vector<Glass::Cell> Glass::Split(const std::vector<P>& poly, const std::vector<double>& weight, uint32_t seed) {
    const int n = (int)weight.size();
    std::vector<Cell> out;
    if (n == 0 || poly.size() < 3) return out;
    double sum = 0;
    for (double w : weight) sum += w;
    const double area = Area(poly);
    std::vector<P> site(n);
    std::vector<double> want(n), w(n), got(n);
    std::vector<Work> cell(n);
    std::vector<std::vector<int>> nbr(n);
    double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
    for (auto& p : poly) { x0 = std::min(x0, p.x); x1 = std::max(x1, p.x); y0 = std::min(y0, p.y); y1 = std::max(y1, p.y); }
    auto inside = [&](P q) {
        int s = 0;
        for (size_t i = 0; i < poly.size(); i++) { const P &a = poly[i], &b = poly[(i + 1) % poly.size()]; double c = (b.x - a.x) * (q.y - a.y) - (b.y - a.y) * (q.x - a.x); if (c > 0) s |= 1; else if (c < 0) s |= 2; }
        return s != 3;
    };
    uint32_t h = seed * 2654435761u;
    for (int i = 0; i < n; i++) {
        want[i] = std::max(weight[i] / sum, 1e-5) * area;
        w[i] = want[i] / 3.14159;
        // the candidate farthest from the sites already placed: big cells start apart
        double best = -1e300;
        for (int t = 0, tries = 0; t < 8 && tries < 200; tries++) {
            P q{x0 + Hash01(h++) * (x1 - x0), y0 + Hash01(h++) * (y1 - y0)};
            if (!inside(q)) continue;
            t++;
            double d = 1e300;
            for (int j = 0; j < i; j++) d = std::min(d, std::hypot(q.x - site[j].x, q.y - site[j].y) - std::sqrt(w[j]));
            if (d > best) { best = d; site[i] = q; }
        }
        if (best == -1e300) site[i] = poly[i % poly.size()];
    }
    Work tmp;
    std::vector<char> done(n);
    auto build = [&] {
        for (int i = 0; i < n; i++) {
            Work& c = cell[i];
            c.p = poly; c.e.assign(poly.size(), -1);
            std::fill(done.begin(), done.end(), 0);
            done[i] = 1;
            double reach = 0;
            auto span = [&] { reach = 0; for (auto& p : c.p) reach = std::max(reach, (p.x - site[i].x) * (p.x - site[i].x) + (p.y - site[i].y) * (p.y - site[i].y)); reach = std::sqrt(reach); };
            span();
            auto cut = [&](int j) {
                if (done[j] || c.p.empty()) return;
                done[j] = 1;
                double dx = site[j].x - site[i].x, dy = site[j].y - site[i].y, d2 = dx * dx + dy * dy;
                if (d2 < 1e-24) { dx = 1e-12; d2 = 1e-24; }
                double d = std::sqrt(d2), t = (d2 + w[i] - w[j]) / (2 * d);
                if (t >= reach) return;
                size_t before = c.p.size();
                Clip(c, tmp, dx / d, dy / d, t + (site[i].x * dx + site[i].y * dy) / d, j);
                if (c.p.size() != before || !c.p.empty()) span();
            };
            for (int j : nbr[i]) cut(j);  // last round's neighbours first: the rest is then rejected by distance alone
            for (int j = 0; j < n; j++) cut(j);
            nbr[i].clear();
            for (int j : c.e) if (j >= 0) nbr[i].push_back(j);
        }
    };
    auto measure = [&](double& least, double& err) {
        build();
        least = 1e300; err = 0;
        for (int i = 0; i < n; i++) {
            got[i] = cell[i].p.size() >= 3 ? Area(cell[i].p) : 0;
            least = std::min(least, got[i]); err = std::max(err, std::fabs(got[i] - want[i]));
        }
    };
    const double smallest = *std::min_element(want.begin(), want.end());
    // Weights for fixed sites. The areas are the gradient of a concave function of the weights, so Newton steps that
    // never let a cell vanish always arrive (Kitagawa, Merigot, Thibert).
    auto balance = [&](double tolerance, int most) {
        double least, err;
        measure(least, err);
        if (least <= 0) { std::fill(w.begin(), w.end(), 0.0); measure(least, err); }  // plain Voronoi: nobody is empty
        const double keep = 0.4 * std::min(least, smallest);
        const int k = n - 1;  // the last weight stays: only differences matter
        std::vector<double> A((size_t)k * k), step(n), old(n);
        for (int it = 0; it < most; it++) {
            bool good = true;
            for (int i = 0; i < n; i++) good &= std::fabs(got[i] - want[i]) <= tolerance * want[i];
            if (good) return;
            std::fill(A.begin(), A.end(), 0.0);
            for (int i = 0; i < k; i++) {
                const Work& c = cell[i];
                for (size_t e = 0; e < c.p.size(); e++) if (int j = c.e[e]; j >= 0) {
                    const P &u = c.p[e], &v = c.p[e + 1 == c.p.size() ? 0 : e + 1];
                    double s = std::hypot(v.x - u.x, v.y - u.y) / (2 * std::max(std::hypot(site[j].x - site[i].x, site[j].y - site[i].y), 1e-9));
                    A[(size_t)i * k + i] += s;
                    if (j < k) A[(size_t)i * k + j] -= s;
                }
                A[(size_t)i * k + i] += 1e-12;
                step[i] = want[i] - got[i];
            }
            step[k] = 0;
            // Cholesky, in place
            for (int i = 0; i < k; i++) for (int j = 0; j <= i; j++) {
                double s = A[(size_t)i * k + j];
                for (int q = 0; q < j; q++) s -= A[(size_t)i * k + q] * A[(size_t)j * k + q];
                A[(size_t)i * k + j] = i == j ? std::sqrt(std::max(s, 1e-14)) : s / A[(size_t)j * k + j];
            }
            for (int i = 0; i < k; i++) { for (int q = 0; q < i; q++) step[i] -= A[(size_t)i * k + q] * step[q]; step[i] /= A[(size_t)i * k + i]; }
            for (int i = k; i-- > 0;) { for (int q = i + 1; q < k; q++) step[i] -= A[(size_t)q * k + i] * step[q]; step[i] /= A[(size_t)i * k + i]; }
            old = w;
            const double was = err;
            double f = 1;
            for (int tries = 0; tries < 14; tries++, f *= 0.5) {
                for (int i = 0; i < n; i++) w[i] = old[i] + f * step[i];
                measure(least, err);
                if (least >= keep && err <= (1 - f * 0.4) * was) break;
            }
        }
    };
    if (n > 1) {
        // a rough balance, then sites to the centres of their cells for rounder shapes; the last one is exact
        for (int round = 0; round < 6; round++) {
            balance(0.25, 12);
            for (int i = 0; i < n; i++) if (cell[i].p.size() >= 3) Area(cell[i].p, &site[i]);
        }
        balance(0.01, 40);
    } else build();
    out.resize(n);
    for (int i = 0; i < n; i++) {
        Cell& c = out[i];
        c.node = NONE; c.x = site[i].x; c.y = site[i].y; c.s = 0; c.inner = 0;
        auto& p = cell[i].p;
        // drop corners that fell together
        std::vector<P> q;
        for (auto& v : p) if (q.empty() || std::hypot(v.x - q.back().x, v.y - q.back().y) > 1e-9) q.push_back(v);
        while (q.size() > 1 && std::hypot(q[0].x - q.back().x, q[0].y - q.back().y) <= 1e-9) q.pop_back();
        P mid;
        if (q.size() < 3 || Area(q, &mid) < 1e-14) continue;
        c.x = mid.x; c.y = mid.y;
        for (auto& v : q) c.s = std::max(c.s, std::hypot(v.x - mid.x, v.y - mid.y));
        c.inner = 1e300;
        for (auto& v : q) c.poly.push_back({(v.x - mid.x) / c.s, (v.y - mid.y) / c.s});
        for (size_t e = 0; e < c.poly.size(); e++) {
            const P &a = c.poly[e], &b = c.poly[(e + 1) % c.poly.size()];
            c.inner = std::min(c.inner, std::fabs(a.x * b.y - b.x * a.y) / std::max(1e-12, std::hypot(b.x - a.x, b.y - a.y)));
        }
    }
    return out;
}

void Glass::Shape(double t) {
    if (t == tall) return;
    tall = t;
    frame.clear();
    const double rad = 0.16;  // rounded corners
    for (int q = 0; q < 4; q++) for (int i = 0; i <= 9; i++) {
        double a = (q + i / 9.0) * 1.5707963267949;
        double ox = q == 0 || q == 3 ? 1 - rad : rad - 1, oy = q < 2 ? t - rad : rad - t;
        frame.push_back({ox + rad * std::cos(a), oy + rad * std::sin(a)});
    }
}

// The window takes the proportions of the view, in steps, so a small resize does not cut everything anew.
void Glass::KeepFit(D2D1_RECT_F v) {
    double t = std::clamp((v.bottom - v.top - 66.0) / std::max(1.0, (v.right - v.left) * 0.98), 0.4, 1.3);
    t = std::round(t * 20) / 20;
    if (whole || !fitted) if (t != tall) { Shape(t); fitted = false; }
    ZoomMap::KeepFit(v);
}

// What a folder holds, or a run [from, to) of it. Too many items for one cut are dealt into runs of about equal
// weight, and each run is cut again as soon as it is big enough to see: nothing ever ends up in a nameless lump.
std::vector<Glass::Cell> Glass::Make(const Model& m, const Want& q) {
    const bool folder = q.from == NONE;
    // runs count in a copy of the list: the model reorders children while files grow and vanish
    const auto order = folder ? std::make_shared<const std::vector<uint32_t>>(m.Kids(q.node), m.Kids(q.node) + m.n[q.node].count) : q.order;
    const uint32_t* k = order->data();
    const uint32_t lo = folder ? 0 : q.from, hi = folder ? (uint32_t)order->size() : q.to;
    double total = 0; size_t count = 0;
    for (uint32_t j = lo; j < hi; j++) if (m.Live(k[j]) && m.n[k[j]].alloc) { total += (double)m.n[k[j]].alloc; count++; }
    if (!count) return {};
    const double single = count <= 90 ? total / 1500 : total / 90, heap = total / 45;
    struct Item { uint32_t node, from, to; };
    std::vector<Item> items;
    std::vector<double> weight;
    Item run{NONE, NONE, NONE}; double sum = 0; int in = 0; uint32_t last = NONE;
    auto close = [&] {
        if (!in) return;
        items.push_back(in == 1 ? Item{last, NONE, NONE} : run);
        weight.push_back(std::max(sum, total / 1500));
        sum = 0; in = 0;
    };
    for (uint32_t j = lo; j < hi; j++) {
        uint32_t c = k[j];
        if (!m.Live(c) || !m.n[c].alloc) continue;
        const double a = (double)m.n[c].alloc;
        if (a >= single) { close(); items.push_back({c, NONE, NONE}); weight.push_back(a); continue; }
        if (!in) run = {NONE, j, j + 1};
        run.to = j + 1; last = c; sum += a; in++;
        if (sum >= heap) close();
    }
    close();
    std::vector<P> in2 = q.poly;
    if (folder) for (auto& p : in2) { p.x *= 0.94; p.y *= 0.94; }  // the folder's own frame stays visible around its contents
    auto cells = Split(in2, weight, q.node + (folder ? 0 : q.from * 31 + 17));
    for (size_t i = 0; i < cells.size(); i++) { cells[i].node = items[i].node; cells[i].from = items[i].from; cells[i].to = items[i].to; if (items[i].node == NONE) cells[i].order = order; }
    return cells;
}

const std::vector<Glass::Cell>* Glass::Get(const Model& m, uint32_t node, const Cell& c, bool must) {
    const std::vector<P>& poly = c.poly;
    // the cells depend on the shape they fill: a folder whose own cell moved is cut again
    auto same = [&](const Cut& u) { return u.order == c.order && u.poly.size() == poly.size() && std::equal(u.poly.begin(), u.poly.end(), poly.begin(), [](const P& a, const P& b) { return a.x == b.x && a.y == b.y; }); };
    if (auto it = cache.find(node); it != cache.end()) if (auto f = it->second.find(Run(c.from, c.to)); f != it->second.end() && same(f->second)) return &f->second.cells;
    Want w{node, c.from, c.to, poly, c.order};
    if (!must) { needMore = true; pending.push_back(std::move(w)); return nullptr; }
    Cut& cut = cache[node][Run(c.from, c.to)];
    cut.cells = Make(m, w); cut.order = w.order; cut.poly = std::move(w.poly);
    return &cut.cells;
}

bool Glass::WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) {
    std::vector<uint32_t> chain;
    uint32_t top = node;
    while (top != NONE && top != root) { chain.push_back(top); top = top == 0 ? NONE : m.n[top].parent; }
    if (top != root || root == NONE) return false;
    x = y = 0; r = 1;
    Cell at = Whole();
    for (size_t q = chain.size(); q-- > 0;) {
        const uint32_t up = m.n[chain[q]].parent;
        auto holds = [&](const Cell& c) { return c.node == chain[q] || (c.node == NONE && std::find(c.order->begin() + c.from, c.order->begin() + c.to, chain[q]) != c.order->begin() + c.to); };
        // down through the runs until the item has a pane of its own
        do {
            const auto* cells = Get(m, up, at, true);
            const Cell* f = nullptr;
            for (auto& c : *cells) if (holds(c)) { f = &c; break; }
            if (!f || f->poly.empty()) return true;
            x += f->x * r; y += f->y * r; r *= f->s;
            at = Cell(*f);
        } while (at.node == NONE);
    }
    return true;
}

void Glass::Draw(uint32_t node, const Cell& c, double sx, double sy, double sr, uint32_t color, uint32_t flags, uint32_t ext) {
    const size_t n = c.poly.size();
    Poly h{node, (uint32_t)pts.size(), (uint32_t)n, 1e30f, 1e30f, -1e30f, -1e30f};
    for (auto& p : c.poly) {
        D2D1_POINT_2F q{(float)(sx + p.x * sr), (float)(sy + p.y * sr)};
        pts.push_back(q);
        h.x0 = std::min(h.x0, q.x); h.y0 = std::min(h.y0, q.y); h.x1 = std::max(h.x1, q.x); h.y1 = std::max(h.y1, q.y);
    }
    polys.push_back(h);
    for (size_t i = 0; i < n; i++) {
        const P &a = c.poly[i], &b = c.poly[(i + 1) % n];
        double l = std::hypot(b.x - a.x, b.y - a.y);
        if (l < 1e-9) continue;
        const auto &u = pts[h.first + i], &v = pts[h.first + (i + 1) % n];
        TriInst t{};
        t.ax = (float)sx; t.ay = (float)sy; t.bx = u.x; t.by = u.y; t.cx = v.x; t.cy = v.y;
        t.h = (float)(std::fabs(a.x * b.y - b.x * a.y) / l * sr);
        t.color = color; t.flags = flags; t.ext = ext;
        t.size = (float)(c.inner * sr);
        tris.push_back(t);
    }
}

void Glass::Walk(const Model& m, uint32_t node, const Cell& c, double wx, double wy, double wr, int depth) {
    double sx = X(wx), sy = Y(wy), sr = wr * camS;
    if (sr < 0.8 || c.poly.empty() || !Seen(sx, sy, sr) || tris.size() > 1500000 || depth > 120) return;
    const bool dir = m.IsDir(node);
    const uint32_t mark = (node == sel ? 16 : 0) | (node == hover ? 32 : 0);
    const uint32_t shade = MixColor(FileColor(m, node), Hash01(node) < 0.5 ? 0x000000 : 0xFFFFFF, 0.16 * Hash01(node * 5 + 1));
    const double in = c.inner * sr;
    const std::vector<Cell>* kids = dir && sr > 9 ? Get(m, node, c, false) : nullptr;
    if (!dir || !kids || kids->empty()) {
        Draw(node, c, sx, sy, sr, m.n[node].flags & NF_PENDING ? 0x404040 : shade, mark, m.n[m.Dominant(node)].ext);
        if (in > (dir ? 34 : 20) * S) labels.push_back({node, (float)sx, (float)sy, (float)in, dir, false});
        return;
    }
    Draw(node, c, sx, sy, sr, DepthColor(depth), 64 | mark, NONE);
    if (in > 34 * S && depth > 0) {
        // the name sits on the top edge of the frame, above the middle of the cell
        double top = 0;
        for (size_t i = 0; i < c.poly.size(); i++) {
            const P &a = c.poly[i], &b = c.poly[(i + 1) % c.poly.size()];
            if ((a.x <= 0) != (b.x <= 0)) top = std::min(top, a.y + (b.y - a.y) * (0 - a.x) / (b.x - a.x));
        }
        labels.push_back({node, (float)sx, (float)(sy + top * sr + 14 * S), (float)(in * 1.6), true, true});
    }
    Panes(m, node, *kids, wx, wy, wr, depth);
}

void Glass::Panes(const Model& m, uint32_t node, const std::vector<Cell>& cells, double wx, double wy, double wr, int depth) {
    for (auto& k : cells) {
        const double x = wx + k.x * wr, y = wy + k.y * wr, r = wr * k.s;
        if (k.node != NONE) { Walk(m, k.node, k, x, y, r, depth + 1); continue; }
        const double sx = X(x), sy = Y(y), sr = r * camS;
        if (sr < 0.8 || k.poly.empty() || !Seen(sx, sy, sr) || tris.size() > 1500000) continue;
        const std::vector<Cell>* in = sr > 7 ? Get(m, node, k, false) : nullptr;
        if (in && !in->empty()) { Panes(m, node, *in, x, y, r, depth); continue; }
        // still a speck: the colour of the biggest item in it
        uint32_t big = node;
        for (uint32_t j = k.from; j < k.to; j++) if (uint32_t c = (*k.order)[j]; m.Live(c) && m.n[c].alloc) { big = c; break; }
        Draw(node, k, sx, sy, sr, FileColor(m, big), 0, m.n[m.Dominant(big)].ext);
    }
}

void Glass::Frame(const Model& m, D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale, double) {
    Begin(v, hov, se, scale);
    polys.clear(); pts.clear();
    if (cache.size() > 60000) cache.clear();
    if (root == NONE || !m.Live(root) || !m.n[root].alloc) return;
    deadline = NowSec() + 0.008;
    if (frame.empty()) Shape(0.7);
    const Cell c = Whole();
    pending.clear();
    Walk(m, root, c, 0, 0, 1, 0);
    SortLabels(300);
    if (pending.empty()) return;
    // cut what was missing on all cores, for a few milliseconds; the next frame shows it and asks for more
    std::vector<std::vector<Cell>> made(pending.size());
    std::vector<size_t> order(pending.size());
    for (size_t i = 0; i < order.size(); i++) order[i] = i;
    std::vector<char> ok(pending.size());
    deadline = NowSec() + 0.007;
    std::for_each(std::execution::par, order.begin(), order.end(), [&](size_t i) {
        if (i != 0 && NowSec() > deadline) return;  // at least one per frame, whatever it costs
        made[i] = Make(m, pending[i]);
        ok[i] = 1;
    });
    for (size_t i = 0; i < made.size(); i++) if (ok[i]) { Want& w = pending[i]; Cut& cut = cache[w.node][Run(w.from, w.to)]; cut.order = w.order; cut.poly = std::move(w.poly); cut.cells = std::move(made[i]); }
}

uint32_t Glass::Pick(float x, float y) const {
    for (size_t i = polys.size(); i-- > 0;) {
        const Poly& p = polys[i];
        if (x < p.x0 || x > p.x1 || y < p.y0 || y > p.y1) continue;
        int s = 0;
        for (uint32_t k = 0; k < p.count && s != 3; k++) {
            const auto &a = pts[p.first + k], &b = pts[p.first + (k + 1) % p.count];
            float c = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
            if (c > 0) s |= 1; else if (c < 0) s |= 2;
        }
        if (s != 3) return p.node;
    }
    return NONE;
}
