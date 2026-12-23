#include <chrono>
// L-tree, galaxy and stained glass: layouts are checked as geometry, without a window or a GPU.
#include "../src/fractal.h"
#include <cmath>
#include <cstdio>

std::shared_ptr<VolScan> MakeDemoScan();
static int checks = 0, failures = 0;
static void Check(bool ok, const char* what) { checks++; if (!ok) failures++; printf("%s %s\n", ok ? "PASS" : "FAIL", what); }

static double Area(const std::vector<Glass::P>& p) {
    double a = 0;
    for (size_t i = 0; i < p.size(); i++) { auto &s = p[i], &t = p[(i + 1) % p.size()]; a += s.x * t.y - t.x * s.y; }
    return std::fabs(a) / 2;
}

int main() {
    // ---- cells: areas follow the weights and add up to the whole
    std::vector<Glass::P> box = {{-1, -0.7}, {1, -0.7}, {1, 0.7}, {-1, 0.7}};
    double worst = 0, cover = 1; int empty = 0;
    for (uint32_t seed = 1; seed <= 60; seed++) {
        std::vector<double> w;
        int n = 1 + (int)(Hash01(seed) * 80);
        for (int i = 0; i < n; i++) w.push_back(std::exp(6 * Hash01(seed * 100 + i)));
        std::sort(w.rbegin(), w.rend());
        double sum = 0, total = 0;
        for (double x : w) sum += x;
        auto cells = Glass::Split(box, w, seed);
        for (int i = 0; i < n; i++) {
            if (cells[i].poly.empty()) { empty++; continue; }
            double a = Area(cells[i].poly) * cells[i].s * cells[i].s; total += a;
            if (w[i] > sum / 100) worst = std::max(worst, std::fabs(a / 2.8 - w[i] / sum) / (w[i] / sum));
        }
        cover = std::min(cover, total / 2.8);
    }
    printf("glass: worst area error of a cell over 1%% is %.1f%%, coverage %.4f, empty cells %d\n", worst * 100, cover, empty);
    Check(worst < 0.10, "cell areas follow sizes within 10%");
    Check(cover > 0.995, "cells cover the pane without gaps");
    Check(empty == 0, "no item loses its cell");

    std::vector<std::shared_ptr<VolScan>> scans{MakeDemoScan()};
    auto model = BuildModel(scans);
    Model& m = *model;
    const uint32_t root = m.vols[0].node;
    D2D1_RECT_F vp{500, 60, 1600, 900};
    std::vector<uint32_t> pickable;
    for (uint32_t i = 1; i < m.n.size() && pickable.size() < 400; i += 97) if (m.Live(i) && m.n[i].alloc && i != root) pickable.push_back(i);

    LTree lt; Galaxy gal; Glass glass; Graph graph;
    struct { ZoomMap* z; const char* name; bool discs; } maps[] = {{&lt, "ltree", true}, {&gal, "galaxy", true}, {&glass, "glass", false}, {&graph, "graph", false}};
    for (auto& t : maps) {
        ZoomMap& z = *t.z;
        printf("-- %s\n", t.name);
        z.Reset(root); z.KeepFit(vp);
        int frames = 0;
        do z.Frame(m, vp, NONE, NONE, 1, 0); while (z.needMore && ++frames < 5000);
        Check(!z.needMore, "overview finishes");
        Check(z.circles.size() + z.tris.size() > 100, "overview is not empty");
        bool finite = true;
        for (auto& c : z.circles) finite &= std::isfinite(c.cx) && std::isfinite(c.cy) && std::isfinite(c.r) && c.r >= 0;
        for (auto& s : z.segs) finite &= std::isfinite(s.x0) && std::isfinite(s.y1) && std::isfinite(s.r0);
        for (auto& s : z.tris) finite &= std::isfinite(s.ax) && std::isfinite(s.by) && std::isfinite(s.h);
        Check(finite, "every shape is finite");
        if (t.discs) {
            int outside = 0, overlap = 0, n = 0;
            for (uint32_t i = 1; i < m.n.size(); i += 13) {
                if (!m.Live(i) || !m.IsDir(i) || !m.n[i].alloc) continue;
                double x, y, r; if (!z.WorldOf(m, i, x, y, r)) continue;
                std::vector<double> kids;
                const uint32_t* k = m.Kids(i);
                for (uint32_t j = 0; j < m.n[i].count && kids.size() < 180; j++) {
                    double a, b, c;
                    if (!m.Live(k[j]) || !m.n[k[j]].alloc || !z.WorldOf(m, k[j], a, b, c) || c >= r) continue;
                    if (std::hypot(a - x, b - y) + c > r * 1.001) outside++;
                    for (size_t q = 0; q < kids.size(); q += 3) if (std::hypot(a - kids[q], b - kids[q + 1]) < (c + kids[q + 2]) * 0.999) overlap++;
                    kids.insert(kids.end(), {a, b, c}); n++;
                }
            }
            printf("%d children, %d outside, %d overlapping\n", n, outside, overlap);
            Check(n > 500 && outside == 0, "children stay inside their folder");
            Check(overlap == 0, "neighbours never overlap");
        }
        int hit = 0, tried = 0;
        for (uint32_t i : pickable) {
            double x, y, r;
            z.FlyTo(m, i, vp); z.Settle();
            if (!z.WorldOf(m, i, x, y, r)) continue;
            double px, py, pr; z.WorldOf(m, m.n[i].parent, px, py, pr);
            if (px == x && py == y && pr == r) continue;  // too small for a shape of its own
            int f = 0; do z.Frame(m, vp, NONE, NONE, 1, 0); while (z.needMore && ++f < 2000);
            uint32_t p = z.Pick((vp.left + vp.right) / 2, (vp.top + vp.bottom) / 2);
            tried++;
            // a folder is under the cursor when it, or something in it, is hit; empty space of a crown is fine too
            uint32_t up = p; while (up != NONE && up != i && up != 0) up = m.n[up].parent;
            if (up == i || (p == NONE && m.IsDir(i))) hit++;
        }
        printf("%d of %d\n", hit, tried);
        Check(tried > 100 && hit == tried, "flying to an item puts that item under the cursor");
        // something is deleted: nothing of it may be drawn or hit
        uint32_t victim = NONE;
        for (uint32_t j = 0; j < m.n[root].count; j++) if (m.Live(m.Kids(root)[j]) && m.IsDir(m.Kids(root)[j])) victim = m.Kids(root)[j];
        m.Remove(victim); z.Forget(root); z.FitAll(vp, true);
        int f = 0; do z.Frame(m, vp, NONE, NONE, 1, 0); while (z.needMore && ++f < 2000);
        bool gone = true;
        for (auto& h : z.hits) for (uint32_t u = h.node; u != NONE && u != 0; u = m.n[u].parent) gone &= u != victim;
        for (float px = vp.left; px < vp.right; px += 11) for (float py = vp.top; py < vp.bottom; py += 11) for (uint32_t u = z.Pick(px, py); u != NONE && u != 0; u = m.n[u].parent) gone &= u != victim;
        Check(gone, "a deleted folder leaves the map");
    }
    // every map: nothing of the old model can be hit after a reset, and a deleted root draws nothing
    {
        auto m2p = BuildModel(scans); Model& m2 = *m2p; const uint32_t r2 = m2.vols[0].node;
        bool cleared = true, dead = true;
        for (auto& t : maps) {
            ZoomMap& z = *t.z;
            auto any = [&] { for (float px = vp.left; px < vp.right; px += 9) for (float py = vp.top; py < vp.bottom; py += 9) if (z.Pick(px, py) != NONE) return true; return false; };
            z.Reset(r2); z.KeepFit(vp); z.Frame(m2, vp, NONE, NONE, 1, 0);
            if (!any()) cleared = false;  // the check itself must have something to clear
            z.ClearFrame(); cleared &= !any();
        }
        m2.Remove(r2);
        for (auto& t : maps) { ZoomMap& z = *t.z; z.ForgetAll(); z.Frame(m2, vp, NONE, NONE, 1, 0); dead &= z.circles.empty() && z.segs.empty() && z.tris.empty() && z.Pick((vp.left + vp.right) / 2, (vp.top + vp.bottom) / 2) == NONE; }
        Check(cleared, "a cleared map has nothing to hit");
        Check(dead, "a deleted root is not drawn");
    }
    // glass: a folder with thousands of items has a pane for each of them, no lump of "the rest"
    {
        auto scan = std::make_shared<VolScan>(); scan->root = L"Z:\\";
        auto put = [&](uint32_t parent, const std::wstring& name, bool dir, uint64_t size) {
            Node n{}; n.parent = parent; n.nameOff = (uint32_t)scan->names.size(); n.nameLen = (uint16_t)name.size(); n.ext = NONE;
            scan->names.insert(scan->names.end(), name.begin(), name.end());
            n.flags = NF_LIVE | (dir ? NF_DIR : 0); n.size = n.alloc = dir ? 0 : size; scan->nodes.push_back(n);
            return (uint32_t)scan->nodes.size() - 1;
        };
        const uint32_t top = put(NONE, L"Z:\\", true, 0); scan->nodes[top].flags |= NF_VOLROOT;
        for (int i = 0; i < 6000; i++) put(top, L"f" + std::to_wstring(i) + L".bin", false, 4096ull * (100 + (i * 37) % 60));
        auto big = BuildModel({scan}); Model& b = *big; const uint32_t r = b.vols[0].node;
        Glass g; g.Reset(r); g.KeepFit(vp);
        int f = 0; do g.Frame(b, vp, NONE, NONE, 1, 0); while (g.needMore && ++f < 2000);
        std::unordered_map<uint32_t, int> seen; int folder = 0, all = 0;
        for (float px = vp.left + 60; px < vp.right - 60; px += 3) for (float py = vp.top + 90; py < vp.bottom - 90; py += 3) { all++; uint32_t p = g.Pick(px, py); if (p == r) folder++; else if (p != NONE) seen[p]++; }
        int most = 0; for (auto& [id, c] : seen) most = std::max(most, c);
        printf("6000 files: %zu seen, %.1f%% of the pane is not a file, the largest pane %.2f%%\n", seen.size(), 100.0 * folder / all, 100.0 * most / all);
        Check(seen.size() > 5500 && most * 200 < all, "thousands of files: every one has its own pane");
    }
    // a stick with 280 MB beside drives of terabytes: it has a place of its own in every view, and one can fly to it
    {
        std::vector<std::shared_ptr<VolScan>> four;
        const struct { const wchar_t* root; uint64_t size; } drives[] = {{L"C:\\", 1100ull << 30}, {L"D:\\", 750ull << 30}, {L"E:\\", 3500ull << 30}, {L"F:\\", 280ull << 20}};
        for (auto& d : drives) {
            auto scan = std::make_shared<VolScan>(); scan->root = d.root;
            auto put = [&](uint32_t parent, const std::wstring& name, bool dir, uint64_t size) {
                Node n{}; n.parent = parent; n.nameOff = (uint32_t)scan->names.size(); n.nameLen = (uint16_t)name.size(); n.ext = NONE;
                scan->names.insert(scan->names.end(), name.begin(), name.end());
                n.flags = NF_LIVE | (dir ? NF_DIR : 0); n.size = n.alloc = dir ? 0 : size; scan->nodes.push_back(n);
                return (uint32_t)scan->nodes.size() - 1;
            };
            const uint32_t top = put(NONE, d.root, true, 0); scan->nodes[top].flags |= NF_VOLROOT;
            for (int i = 0; i < 40; i++) { const uint32_t in = put(top, L"d" + std::to_wstring(i), true, 0); for (int q = 0; q < 10; q++) put(in, L"f" + std::to_wstring(q) + L".wav", false, d.size / 400); }
            four.push_back(scan);
        }
        auto mp = BuildModel(four); Model& q = *mp; const uint32_t f = q.vols[3].node;
        const double side = std::min(vp.right - vp.left, vp.bottom - vp.top);
        auto inside = [&](uint32_t c) { while (c != NONE && c != f && c != 0) c = q.n[c].parent; return c == f; };
        LTree lt2; Galaxy gal2; Glass glass2; Fractal fr2;
        struct { ZoomMap* z; const char* name; } all[] = {{&lt2, "ltree"}, {&gal2, "galaxy"}, {&glass2, "glass"}, {&fr2, "fractal"}};
        for (auto& t : all) {
            ZoomMap& z = *t.z; z.Reset(0); z.KeepFit(vp);
            int i = 0; do z.Frame(q, vp, NONE, NONE, 1, 0); while (z.needMore && ++i < 3000);
            int hit = 0; for (float px = vp.left + 2; px < vp.right; px += 3) for (float py = vp.top + 2; py < vp.bottom; py += 3) if (const uint32_t p = z.Pick(px, py); p != NONE && inside(p)) hit++;
            double x = 0, y = 0, r = 0; const bool there = &z == (ZoomMap*)&fr2 || (z.WorldOf(q, f, x, y, r) && r * z.camS > side * 0.015);
            printf("%s: the small drive has %d points of the picture, radius %.1f px\n", t.name, hit, r * z.camS);
            Check(hit > 5 && there && z.AllInView(), (std::string(t.name) + ": a tiny drive beside huge ones can be seen and hit").c_str());
        }
        Graph g; g.Reset(0); g.KeepFit(vp); g.Frame(q, vp, NONE, NONE, 1, 0);
        bool dot = false; for (auto& d : g.dots) dot |= d.node == f;
        Bubbles b; b.Reset(0); b.KeepFit(vp); b.Frame(q, vp, NONE, NONE, NONE);
        bool ball = false; for (auto& d : b.drawn) ball |= d.node == f && d.r > side * 0.02;
        b.FlyTo(q, f, vp); double bx, by, br; b.WorldOf(q, f, bx, by, br);
        Check(dot && ball && b.focus == f && br < 0.3 && std::fabs(b.tX - bx) < 1e-9, "graph and bubbles: the tiny drive is there, and one flies to it, not to its neighbours");
        Treemap tm; tm.Build(q, 0, 0, 0, 1000, 600); const int at = tm.Find(q, f);
        const bool tile = at >= 0 && tm.rects[at].node == f && (tm.rects[at].x1 - tm.rects[at].x0) * (tm.rects[at].y1 - tm.rects[at].y0) > 600000 / 60;
        SliceView sv; sv.Reset(0); double a0, a1; int depth; const bool slice = sv.Slice(q, f, a0, a1, depth) && a1 - a0 > 1.0 / 60 && a1 <= 1 + 1e-9;
        double sum = 0; for (auto& v : q.vols) { sv.Slice(q, v.node, a0, a1, depth); sum += a1 - a0; }
        Check(tile && slice && std::fabs(sum - 1) < 1e-9, "treemap, sun and flame: the tiny drive has a share one can see, and the shares fill the whole");
        Check(q.n[f].alloc == (280ull << 20) / 400 * 400 && q.n[0].alloc == q.n[q.vols[0].node].alloc + q.n[q.vols[1].node].alloc + q.n[q.vols[2].node].alloc + q.n[f].alloc, "the sizes themselves stay true");
        // the picture is laid out on another thread; stopping it at any moment leaves the last one whole
        Fractal far_; far_.aside = true; far_.SetShape(0); far_.Reset(0); far_.KeepFit(vp);
        int frames = 0; do { far_.Frame(q, vp, NONE, NONE, 1, 0); if (frames % 7 == 3) far_.Halt(); Sleep(frames < 60 ? 0 : 2); } while ((far_.needMore || frames < 60) && ++frames < 3000);
        Check(!far_.Busy() && far_.tiles.size() == far_.tileNode.size() && far_.tiles.size() > 400, "the fractal laid out beside the window comes out whole after being stopped again and again");
    }
    // the list of dots changes between two frames: the old places under the cursor are not trusted
    {
        auto mp = BuildModel(scans); Model& q = *mp; const uint32_t r = q.vols[0].node;
        Graph g; g.Reset(r); g.KeepFit(vp); g.Frame(q, vp, NONE, NONE, 1, 0);
        const auto h = g.circles.front(); const bool had = g.Pick(h.cx, h.cy) != NONE;
        double x, y, s; uint32_t gone = q.Kids(r)[0]; q.Remove(gone); g.Forget(r); g.WorldOf(q, r, x, y, s);
        Check(had && g.Pick(h.cx, h.cy) == NONE && !g.Grab(h.cx, h.cy), "nothing stale can be hit after a live change");
        // the galaxy stops under the cursor and goes on after it
        Galaxy a; a.Reset(r); a.KeepFit(vp);
        const uint32_t on = q.Kids(r)[1];
        for (int i = 0; i < 60; i++) a.Frame(q, vp, NONE, NONE, 1, 1 / 60.0);
        const bool before = a.Turning(); for (int i = 0; i < 120; i++) a.Frame(q, vp, on, NONE, 1, 1 / 60.0);
        const bool held = !a.Turning(); a.Frame(q, vp, NONE, NONE, 1, 1 / 60.0);
        Check(before && held && a.Turning(), "the galaxy rests under the cursor");
    }
    // graph: settles, comes back after a pull, keeps its places over a rescan, opens and closes
    {
        auto m3p = BuildModel(scans); Model& m3 = *m3p; const uint32_t r3 = m3.vols[0].node;
        Graph g; g.Reset(r3); g.KeepFit(vp);
        auto run = [&](int most) { int f = 0; do g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); while (g.needMore && ++f < most); return f; };
        const int f = run(2000);
        printf("graph: %zu dots, at rest after %d frames\n", g.dots.size(), f);
        Check(f < 600, "the graph comes to rest");
        int overlap = 0; double far2 = 0;
        for (size_t i = 0; i < g.dots.size(); i++) for (size_t j = i + 1; j < g.dots.size(); j++) if (std::hypot(g.dots[i].x - g.dots[j].x, g.dots[i].y - g.dots[j].y) < (g.dots[i].r + g.dots[j].r) * 0.9) overlap++;
        printf("%d overlapping pairs\n", overlap);
        Check(overlap == 0, "dots do not lie on each other");
        // pull a leaf across the map, let go
        size_t leaf = 0; for (size_t i = 1; i < g.dots.size(); i++) if (!g.dots[i].dir) { leaf = i; break; }
        auto at = [&](size_t i) { return D2D1::Point2F((float)((g.dots[i].x * 0.001 - g.camX) * g.camS + (vp.left + vp.right) / 2), (float)((g.dots[i].y * 0.001 - g.camY) * g.camS + (vp.top + vp.bottom) / 2)); };
        auto p = at(leaf); auto len = [&] { return std::hypot(g.dots[leaf].x - g.dots[g.dots[leaf].parent].x, g.dots[leaf].y - g.dots[g.dots[leaf].parent].y); };
        const double before = len(), kx = g.camX, ks = g.camS;
        Check(g.Grab(p.x, p.y), "a dot can be taken");
        for (int i = 1; i <= 40; i++) { g.DragTo(p.x + i * 8.f, p.y + i * 3.f); g.Animate(1 / 60.0); g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); }
        for (int i = 0; i < 20; i++) { g.DragTo(p.x + 320, p.y + 120); g.Animate(1 / 60.0); g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); }
        auto q = at(leaf); far2 = std::hypot(q.x - p.x - 320, q.y - p.y - 120);
        printf("dragged dot is %.2f px from the cursor, thread %.0f -> %.0f\n", far2, before, len());
        Check(far2 < 2 && g.camX == kx && g.camS == ks, "it follows the cursor and the camera stays");
        g.Drop(); run(2000);
        printf("thread after release %.0f\n", len());
        Check(len() < before * 1.6 + 5, "the thread pulls it back");
        // the same drive read again: nothing moves
        std::vector<Graph::Dot> old = g.dots; g.ForgetAll(); g.Frame(m3, vp, NONE, NONE, 1, 0);
        bool same = old.size() == g.dots.size(); for (size_t i = 0; same && i < old.size(); i++) same = old[i].key == g.dots[i].key && old[i].x == g.dots[i].x;
        Check(same, "a rescan leaves every dot in its place");
        size_t shut = 0; for (size_t i = 1; i < g.dots.size(); i++) if (g.dots[i].dir && g.dots[i].open) { shut = i; break; }
        const uint32_t id = g.dots[shut].node; const size_t many = g.dots.size();
        auto kids = [&] { int c = 0; for (auto& d : g.dots) if (d.parent >= 0 && g.dots[d.parent].node == id) c++; return c; };
        p = at(shut); const bool a = g.Toggle(p.x, p.y); g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); const int closed = kids(); const size_t fewer = g.dots.size();
        run(2000); g.FitAll(vp, true); g.Frame(m3, vp, NONE, NONE, 1, 0);
        for (size_t i = 0; i < g.dots.size(); i++) if (g.dots[i].node == id) p = at(i);
        const bool c = g.Toggle(p.x, p.y); g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0);
        printf("folder closed: %zu -> %zu dots, opened again: %d inside\n", many, fewer, kids());
        Check(a && c && closed == 0 && fewer < many && kids() > 0, "a folder closes and opens");
        // every folder that can be opened is opened: children stand round it, not in a heap on one side
        for (int round = 0; round < 6; round++) {
            std::vector<uint32_t> todo; for (auto& d : g.dots) if (d.dir && !d.open && d.rest && todo.size() < 12) todo.push_back(d.node);
            g.FitAll(vp, true); g.Frame(m3, vp, NONE, NONE, 1, 0);
            for (uint32_t t : todo) for (size_t i = 0; i < g.dots.size(); i++) if (g.dots[i].node == t && !g.dots[i].open) { auto o = at(i); g.Toggle(o.x, o.y); g.Frame(m3, vp, NONE, NONE, 1, 0); break; }
            run(2000);
        }
        // nothing lies on anything, threads are no longer than they have to be and seldom cross
        int over_ = 0, cross_ = 0; double thread = 0, span = 0;
        for (size_t i = 1; i < g.dots.size(); i++) {
            const auto& a = g.dots[i]; const auto& ap = g.dots[a.parent];
            thread += std::hypot(a.x - ap.x, a.y - ap.y) - g.Body(a) - g.Body(ap); span = std::max(span, (double)std::hypot(a.x, a.y));
            for (size_t j = 0; j < i; j++) {
                const auto& b = g.dots[j]; over_ += std::hypot(a.x - b.x, a.y - b.y) < g.Body(a) + g.Body(b) - 0.5;
                if (!j || a.parent == b.parent || a.parent == (int)j || b.parent == (int)i) continue;
                const auto& bp = g.dots[b.parent];
                auto side = [](const Graph::Dot& p, const Graph::Dot& q, const Graph::Dot& r) { return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x) > 0; };
                cross_ += side(a, ap, b) != side(a, ap, bp) && side(b, bp, a) != side(b, bp, ap);
            }
        }
        printf("opened wide: %zu dots laid out in %.0f ms, %d overlaps, %d threads cross, free part of a thread %.0f on average, reach %.0f\n", g.dots.size(), g.planMs, over_, cross_, thread / g.dots.size(), span);
        Check(over_ == 0 && cross_ * 5 < (int)g.dots.size() && g.planMs < 700, "the layout is tidy");
        {   // the disk changes by itself: a dot may go, but none of the others moves
            auto mp = BuildModel(scans); Model& q = *mp; const uint32_t top_ = q.vols[0].node;
            Graph z; z.Reset(top_); z.KeepFit(vp); z.Frame(q, vp, NONE, NONE, 1, 1 / 60.0);
            std::unordered_map<uint32_t, std::pair<float, float>> old_; for (auto& d : z.dots) old_[d.node] = {d.x, d.y};
            std::vector<uint32_t> gone; for (auto& d : z.dots) if (!d.dir && gone.size() < 5) gone.push_back(d.node);
            for (uint32_t k : gone) { const uint32_t up = q.n[k].parent; q.Remove(k); z.Forget(up); for (int i = 0; i < 3; i++) z.Frame(q, vp, NONE, NONE, 1, 1 / 60.0); }
            int moved_ = 0, fresh_ = 0; for (auto& d : z.dots) { auto it = old_.find(d.node); if (it == old_.end()) fresh_++; else moved_ += it->second.first != d.x || it->second.second != d.y; }
            printf("graph: 5 files deleted, %zu -> %zu dots, %d moved, %d new\n", old_.size(), z.dots.size(), moved_, fresh_);
            Check(moved_ == 0 && fresh_ == 0 && z.dots.size() + 5 == old_.size(), "a busy disk moves nothing");
        }
        {   // it opens at rest, and a change goes straight to its new places
            Graph z; z.Reset(r3); z.KeepFit(vp); z.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); std::vector<Graph::Dot> first = z.dots;
            for (int i = 0; i < 60; i++) z.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0);
            bool still = true; for (size_t i = 0; i < first.size(); i++) still &= first[i].x == z.dots[i].x && first[i].y == z.dots[i].y;
            size_t c = 0; for (size_t i = 1; i < z.dots.size(); i++) if (z.dots[i].open && z.dots[i].dir) { c = i; break; }
            const uint32_t who = z.dots[c].node; auto pos = [&](size_t i) { return D2D1::Point2F((float)((z.dots[i].x * 0.001 - z.camX) * z.camS + (vp.left + vp.right) / 2), (float)((z.dots[i].y * 0.001 - z.camY) * z.camS + (vp.top + vp.bottom) / 2)); };
            auto o = pos(c); z.Toggle(o.x, o.y); int busy = 0; double back_ = 0, was_ = 1e30;
            do { z.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); double left_ = 0; for (auto& d : z.dots) left_ += std::hypot(d.x - d.hx, d.y - d.hy); if (busy > 12) back_ = std::max(back_, left_ - was_); was_ = left_; } while (z.needMore && ++busy < 400);
            printf("graph: %s when opened, a closed folder settles in %d frames, %.2f back again\n", still ? "still" : "MOVES", busy, back_);
            Check(still && busy < 120 && back_ < 0.5 && who != NONE, "no pushing about");
        }
        {   // nothing is hidden: every item is a dot or stands in a flower, on its own spot
            size_t lost = 0, all_ = 0, big_ = 0; int cross = 0; double wide_ = 0;
            for (auto& d : g.dots) if (d.dir) {
                uint32_t alive = 0, own_ = 0; for (uint32_t j = 0; j < m3.n[d.node].count; j++) alive += m3.Live(m3.Kids(d.node)[j]);
                for (auto& e : g.dots) own_ += e.parent == &d - g.dots.data();
                all_ += alive; lost += alive != own_ + d.rest;
            }
            for (size_t many_ : {1, 2, 7, 60, 1500, 100000}) {
                std::vector<Graph::Petal> v(many_); for (size_t i = 0; i < many_; i++) v[i] = {0, 0, (float)std::sqrt(1 + 20 * std::pow(Hash01((uint32_t)i), 6)), (uint32_t)i, 0, 0, 0};
                const double t0 = NowSec(); Graph::Arrange(v, 0.3f); const double ms = (NowSec() - t0) * 1000; if (many_ > 50000) wide_ = ms;
                for (auto& q : v) big_ += std::hypot(q.x, q.y) + q.r > 1.001 || std::hypot(q.x, q.y) - q.r < 0.299;
                if (many_ <= 1500) for (size_t i = 0; i < many_; i++) for (size_t j = 0; j < i; j++) cross += std::hypot(v[i].x - v[j].x, v[i].y - v[j].y) < (v[i].r + v[j].r) * 0.98;
            }
            int touch = 0; for (size_t i = 0; i < g.dots.size(); i++) for (size_t j = 0; j < i; j++) touch += std::hypot(g.dots[i].x - g.dots[j].x, g.dots[i].y - g.dots[j].y) < (g.Body(g.dots[i]) + g.Body(g.dots[j])) * 0.97;
            printf("flowers: %d touch each other\n", touch);
            printf("flowers: %zu items, %zu folders with something missing, %zu petals out of place, %d overlaps, 100000 laid out in %.0f ms, %zu on screen\n", all_, lost, big_, cross, wide_, g.tiny.size());
            Check(lost == 0 && big_ == 0 && cross == 0 && wide_ < 80 && !g.tiny.empty(), "every file is on the graph");
            {   // a few large folders among thousands of specks: all of them are drawn
                std::vector<Graph::Petal> v(30050); for (size_t i = 0; i < v.size(); i++) v[i] = {0, 0, i < 50 ? 60.f : 1.f, (uint32_t)i, 0, 0, 0};
                Graph::Arrange(v, 0.3f); bool first = true; for (size_t i = 0; i < 50; i++) first &= v[i].node < 50 && v[i].r > v[60].r * 40;
                Check(first, "large petals come first");
            }
            int hit_ = 0, miss = 0; for (size_t i = 0; i < g.tiny.size(); i += 7) { const auto q = g.tiny[i]; (g.Pick(q.x, q.y) == q.node ? hit_ : miss)++; }
            printf("flowers: %d of %d small ones found under the cursor\n", hit_, hit_ + miss);
            Check(hit_ * 10 > (hit_ + miss) * 7, "a small file can be pointed at");
        }
        g.SetFun(true); run(2000);
        size_t files = 0; for (auto& d : g.dots) files += d.rest;
        Check(!g.faces.empty() && FaceOf(L"png") == 1 && FaceOf(L"mp4") == 2 && FaceOf(L"nonsense") == 0, "emoji mode has a face for things");
    }
    // fractal: areas, colours of the folders, picking, and the formula itself
    {
        auto mp = BuildModel(scans); Model& q = *mp; const uint32_t r = q.vols[0].node;
        Fractal f; f.Reset(r); f.KeepFit(vp); f.Frame(q, vp, NONE, NONE, 1, 0);
        double sum = 0, worst2 = 0; for (auto& t : f.tiles) sum += (double)(t.u1 - t.u0) * (t.v1 - t.v0);
        for (auto& a : f.areas) { const double want = (double)q.n[a.node].alloc / q.n[r].alloc, got = (double)(a.u1 - a.u0) * (a.v1 - a.v0); if (want > 0.001) worst2 = std::max(worst2, std::fabs(got / want - 1)); }
        printf("fractal: %zu pieces, laid out in %.0f ms, cover %.4f, worst area error %.2f%%, %zu folders, %zu names\n", f.tiles.size(), f.buildMs, sum, worst2 * 100, f.groups.size(), f.labels.size());
        Check(std::fabs(sum - 1) < 0.002 && worst2 < 0.02, "fractal: areas are shares of the size and cover everything");
        bool own = f.groups.size() >= 4; for (size_t i = 0; i < std::min<size_t>(f.groups.size(), 10); i++) for (size_t j = 0; j < i; j++) own &= f.groups[i].color != f.groups[j].color;
        Check(own && f.labels.size() >= 5, "fractal: every large folder has a colour and names are shown");
        int wrong = 0; for (auto& l : f.labels) { uint32_t p = f.Pick(l.x, l.y); while (p != NONE && p != l.node) p = q.n[p].parent; wrong += p != l.node; }
        printf("fractal: %d names not on their piece\n", wrong);
        Check(wrong * 8 <= (int)f.labels.size(), "fractal: names stand on their own pieces");
        Check(!f.Animate(0.016), "fractal: rests when nothing happens");
        // the Death Star: a ball with a dish and a trench, covered with hexagons
        f.SetShape(0); for (int i = 0; i < 200; i++) f.Animate(0.05); f.Frame(q, vp, NONE, NONE, 1, 0);
        int smooth = 0; double deep = 0;
        for (int i = 0; i < 4000; i++) { double t; const auto d = Fractal::FromUv(Hash01(i), Hash01(i + 9000)); const Fractal::V3 o{d.x * 1.34, d.y * 1.34, d.z * 1.34}, in{-d.x, -d.y, -d.z}; if (!f.March(o, in, t, 1e-5)) { deep = 9; continue; } const double r_ = 1.34 - t; smooth += std::fabs(r_ - 1) < 0.001; deep = std::max(deep, 1 - r_); }
        printf("star: %.1f%% of the hull is round, the dish is %.3f deep, names %zu\n", smooth / 40.0, deep, f.labels.size());
        {   // folders are blocks: every file lies on the block of its folder, streets take little room
            size_t blocks = 0, off = 0, outside = 0; double off2 = 0; std::unordered_map<uint32_t, const FracTile*> of;
            for (size_t i = 0; i < f.tiles.size(); i++) if ((f.tiles[i].kind & 255) == 254) { of[f.tileNode[i]] = &f.tiles[i]; blocks++; }
            for (size_t i = 0; i < f.tiles.size(); i++) {
                if ((f.tiles[i].kind & 255) == 254) continue;
                uint32_t p = f.tileNode[i]; if (!of.count(p)) p = q.n[p].parent; while (p != NONE && !of.count(p)) p = q.n[p].parent;
                if (p == NONE) { off++; continue; }
                const FracTile &b = *of[p], &a = f.tiles[i];
                outside += a.u0 < b.u0 - 1e-6 || a.u1 > b.u1 + 1e-6 || a.v0 < b.v0 - 1e-6 || a.v1 > b.v1 + 1e-6;
            }
            for (auto& a : f.areas) { const double want = (double)q.n[a.node].alloc / q.n[r].alloc, got = (double)(a.u1 - a.u0) * (a.v1 - a.v0); if (want > 0.003 && !a.dir) off2 = std::max(off2, 1 - got / want); }
            printf("star: %zu blocks, %zu files without one, %zu outside theirs, streets take up to %.0f%% of a file\n", blocks, off, outside, off2 * 100);
            Check(blocks > 20 && off == 0 && outside == 0 && off2 < 0.3, "star: folders are blocks");
        }
        Check(smooth > 3400 && deep > 0.10 && deep < 0.25, "star: a ball with a dish and a trench");
        {   // close up, what was too small to see comes apart into its files, and nothing else moves
            Fractal z; z.SetShape(0); z.Reset(r); z.KeepFit(vp); z.Frame(q, vp, NONE, NONE, 1, 0); for (int i = 0; i < 200; i++) z.Animate(0.05);
            int bad = 0, files = 0, lumps = 0, seen = 0; double slow = 0;
            for (int i = 0; i < 14; i++) {
                z.ZoomAt(1.8, 1050, 560, vp); z.Settle(); for (int k = 0; k < 3; k++) { z.Frame(q, vp, NONE, NONE, 1, 0); if (z.needMore) Sleep(60); }
                slow = std::max(slow, z.close.ms);
                if (!z.close.on) continue;
                for (int k = 0; k < 400; k++) {
                    const double u_ = z.close.u0 + (z.close.u1 - z.close.u0) * Hash01(k * 2 + 1), u = u_ - std::floor(u_), v = z.close.v0 + (z.close.v1 - z.close.v0) * Hash01(k * 2 + 2);
                    uint32_t fine = NONE, rough = NONE; const auto* t1 = z.TileAt(u, v, fine);
                    z.close.on = false; const auto* t0 = z.TileAt(u, v, rough); z.close.on = true;
                    if (!t1 || !t0) { bad++; continue; }
                    seen++; uint32_t up = fine; while (up != NONE && up != rough) up = q.n[up].parent;
                    bad += up != rough || t1->u0 < t0->u0 || t1->u1 > t0->u1 || t1->v0 < t0->v0 || t1->v1 > t0->v1;
                }
            }
            // all round the ball, over the seam and by the poles: the close-up covers what is under the cursor
            int bare = 0, looks = 0, coarse = 0; z.FitAll(vp, true); z.ZoomAt(5, 1050, 560, vp); z.Settle();
            for (int i = 0; i < 60; i++) {
                z.Pan(i % 20 < 15 ? 170.f : 0.f, i % 20 < 15 ? 0.f : 120.f); z.Settle(); for (int k = 0; k < 4; k++) { z.Frame(q, vp, NONE, NONE, 1, 0); if (z.needMore) Sleep(70); }
                for (int k = 0; k < 25; k++) {
                    const float px = vp.left + (vp.right - vp.left) * (k % 5 + 0.5f) / 5, py = vp.top + (vp.bottom - vp.top) * (k / 5 + 0.5f) / 5; double u, v;
                    if (!z.Under(px, py, u, v)) continue;
                    looks++; const double c = u + std::round((z.close.u0 + z.close.u1) / 2 - u);
                    bare += !z.close.on || c < z.close.u0 || c > z.close.u1 || v < z.close.v0 || v > z.close.v1;
                    uint32_t fine = NONE, rough = NONE; z.TileAt(u, v, fine); const bool on_ = z.close.on; z.close.on = false; z.TileAt(u, v, rough); z.close.on = on_;
                    while (fine != NONE && fine != rough) fine = q.n[fine].parent; coarse += fine != rough;
                }
            }
            printf("star: %d places looked at all round, %d without a close-up, %d wrong\n", looks, bare, coarse);
            Check(looks > 600 && bare == 0 && coarse * 200 < looks, "star: close-ups work over the seam and at the poles");
            z.FitAll(vp, true); for (int i = 0; i < 14; i++) z.ZoomAt(1.8, 1050, 560, vp); z.Settle(); for (int k = 0; k < 4; k++) { z.Frame(q, vp, NONE, NONE, 1, 0); if (z.needMore) Sleep(70); }
            for (auto& k : z.close.tiles) (k.kind == 255 ? lumps : files)++;
            printf("star: close-ups checked at %d points, %d wrong, slowest %.0f ms; closest: %d files, %d lumps\n", seen, bad, slow, files, lumps);
            Check(seen > 2000 && bad * 500 < seen && files > 0 && lumps == 0, "star: every piece close up is one file");
        }
        Check(f.labels.size() >= 5 && f.Pick(1050, 480) != NONE, "star: files can be picked and named");
        { int got = 0; const auto t0 = std::chrono::steady_clock::now(); for (int i = 0; i < 20000; i++) got += f.Pick(vp.left + Hash01(i) * (vp.right - vp.left), vp.top + Hash01(i + 77777) * (vp.bottom - vp.top)) != NONE;
          const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20000; printf("star: a pick takes %.1f us, %d of 20000 hit\n", us, got); Check(us < 60, "star: picking is cheap"); }
        for (int s : {2, 1}) { f.SetShape(s); for (int i = 0; i < 200; i++) f.Animate(0.05); f.Frame(q, vp, NONE, NONE, 1, 0); }
        // zoom never goes through the surface, and the way back ends at home
        bool outside = true; for (int i = 0; i < 80; i++) { f.ZoomAt(1.25, 1000 + i % 7 * 10.f, 480, vp); f.Settle(); f.Frame(q, vp, NONE, NONE, 1, 0); outside &= f.Distance(f.Eye()) > 0; }
        Check(outside, "fractal: the eye stays outside");
        for (int i = 0; i < 80; i++) f.ZoomAt(0.7, 1000, 480, vp); f.Settle(); f.Frame(q, vp, NONE, NONE, 1, 0);
        Check(f.Pick(502, 62) == NONE && f.Pick(1050, 480) != NONE, "fractal: zooming out comes back to the overview");
        // into a folder and back
        const uint32_t dirNode = f.groups[0].node; f.Dive(dirNode); for (int i = 0; i < 200; i++) { f.Animate(0.05); f.Frame(q, vp, NONE, NONE, 1, 0); }
        bool in = f.top == dirNode && !f.groups.empty(); for (uint32_t id : f.tileNode) { while (id != NONE && id != dirNode) id = q.n[id].parent; in &= id == dirNode; }
        f.FitAll(vp, false); for (int i = 0; i < 200; i++) { f.Animate(0.05); f.Frame(q, vp, NONE, NONE, 1, 0); }
        Check(in && f.top == r, "fractal: a folder unfolds over everything and folds back");
        const uint32_t gone = f.groups[0].node; q.Remove(gone); f.ForgetAll(); f.Frame(q, vp, NONE, NONE, 1, 0);
        bool dead = false; for (uint32_t id : f.tileNode) dead |= !q.Live(id);
        Check(!dead, "fractal: nothing deleted stays on it");
        // an empty drive is laid out once, not on every frame
        for (uint32_t j = 0; j < q.n[r].count; j++) if (uint32_t c = q.Kids(r)[j]; q.Live(c)) q.Remove(c);
        f.ForgetAll(); f.Frame(q, vp, NONE, NONE, 1, 0); f.newTiles = false; f.Frame(q, vp, NONE, NONE, 1, 0);
        Check(f.tiles.empty() && !f.newTiles && f.Pick(1050, 480) == NONE, "fractal: nothing to do on an empty drive");
    }
    // the camera rides along with the system it looks at
    gal.Reset(root); gal.KeepFit(vp);
    uint32_t dir = NONE;
    for (uint32_t i : pickable) if (m.Live(i) && m.IsDir(i) && m.n[i].count > 2 && m.n[i].parent != root) { double x, y, r; if (gal.WorldOf(m, i, x, y, r)) { dir = i; break; } }
    gal.FlyTo(m, dir, vp); gal.Settle(); gal.Frame(m, vp, NONE, NONE, 1, 0);
    double drift = 0, moved = 0, turn = 0, x0, y0, r0; gal.WorldOf(m, dir, x0, y0, r0);
    for (int i = 0; i < 1200; i++) {
        gal.Animate(1 / 60.0); gal.Frame(m, vp, NONE, NONE, 1, 1 / 60.0);
        double x, y, r; gal.WorldOf(m, dir, x, y, r);
        drift = std::max(drift, std::hypot(x - gal.camX, y - gal.camY) * gal.camS); moved = std::max(moved, std::hypot(x - x0, y - y0) / r);
    }
    // calm: on the overview nothing crosses the screen in a hurry
    gal.FitAll(vp, true); gal.Frame(m, vp, NONE, NONE, 1, 0);
    for (uint32_t j = 0; j < m.n[root].count; j++) { uint32_t c = m.Kids(root)[j]; double x, y, r, x2, y2; if (!m.Live(c) || !gal.WorldOf(m, c, x, y, r)) continue; for (int i = 0; i < 60; i++) gal.Frame(m, vp, NONE, NONE, 1, 1 / 60.0); gal.WorldOf(m, c, x2, y2, r); turn = std::max(turn, std::hypot(x2 - x, y2 - y) * gal.camS); }
    printf("galaxy: the fastest top-level body makes %.1f px a second\n", turn);
    Check(turn > 0.5 && turn < 8, "the galaxy turns slowly");
    printf("orbit: moved %.2f radii, drift on screen %.3f px\n", moved, drift);
    Check(moved > 0.05 && drift < 1, "the camera follows an orbiting folder");
    // ---- a quick turn of the wheel: the point under the cursor stays under it all the way
    {
        const float px = vp.left + 150, py = vp.top + 120; const double mx = (vp.left + vp.right) / 2, my = (vp.top + vp.bottom) / 2;
        auto wheel = [&](auto& z, const char* what) {
            double off = 0;
            for (double f : {8.0, 0.2, 30.0}) {
                const double wx = (px - mx) / z.camS + z.camX, wy = (py - my) / z.camS + z.camY;
                z.ZoomAt(f, px, py, vp);
                for (int i = 0; i < 400 && z.Animate(1 / 60.0); i++) off = std::max(off, std::hypot((wx - z.camX) * z.camS + mx - px, (wy - z.camY) * z.camS + my - py));
            }
            printf("%s: under the cursor moves %.3f px\n", what, off);
            Check(off < 0.5, "zooming keeps the point under the cursor in place");
            // a drag in the middle of a zoom moves the picture by the drag and lets the zoom end where it should
            z.ZoomAt(4, px, py, vp); z.Animate(1 / 60.0);
            const double gx = z.tX - z.camX; z.Pan(40, 0);
            Check(std::fabs((z.tX - z.camX) - gx) < 1e-9 * std::max(1.0, std::fabs(gx)), "a drag does not break a zoom under way");
        };
        Bubbles b; b.Reset(root); b.FitAll(vp, true); wheel(b, "bubbles");
        lt.Reset(root); lt.KeepFit(vp); wheel(lt, "ltree"); glass.Reset(root); glass.KeepFit(vp); wheel(glass, "glass");
        SliceView s; s.Reset(root); s.Animate(10); double off = 0;
        for (double f : {8.0, 0.5}) {
            const double at = (px - vp.left) / (vp.right - vp.left), w = s.v0 + at * (s.v1 - s.v0);
            s.ZoomAt(f, px, vp);
            for (int i = 0; i < 400 && s.Animate(1 / 60.0); i++) off = std::max(off, std::fabs((w - s.v0) / (s.v1 - s.v0) - at) * (vp.right - vp.left));
        }
        printf("flame: under the cursor moves %.3f px\n", off);
        Check(off < 1.5, "flame: the same");
        // ---- going deeper: every folder around the view is still painted
        b.FitAll(vp, true); b.Frame(m, vp, NONE, NONE, NONE);
        uint32_t deep = NONE; for (const auto& d : b.drawn) if (d.depth >= 5 && !m.IsDir(d.node)) { deep = d.node; break; }
        bool all = deep != NONE; size_t around = 0;
        if (all) { b.FlyTo(m, deep, vp); b.camX = b.tX; b.camY = b.tY;
            for (; b.camS < 1e12; b.camS *= 1.3) {
                b.Frame(m, vp, NONE, NONE, NONE); size_t dirs = 0, painted = 0;
                for (const auto& d : b.drawn) if (m.IsDir(d.node) && d.kind != 2) dirs++;
                for (const auto& c : b.inst) { if ((c.kind & 15) == 0) painted++; all &= std::isfinite(c.cx) && std::isfinite(c.cy) && c.r > 0; }
                all &= dirs == painted; around = std::max(around, dirs);
            } }
        Check(all && around >= 5, "bubbles: folders around the view do not vanish at any depth");
    }
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
