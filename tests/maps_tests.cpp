// L-tree, galaxy and stained glass: layouts are checked as geometry, without a window or a GPU.
#include "../src/zoommap.h"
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
        size_t leaf = 0; for (size_t i = 1; i < g.dots.size(); i++) if (!g.dots[i].dir && !g.dots[i].more) { leaf = i; break; }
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
        auto kids = [&] { int c = 0; for (auto& d : g.dots) if (d.parent >= 0 && g.dots[d.parent].node == id && !g.dots[d.parent].more) c++; return c; };
        p = at(shut); const bool a = g.Toggle(p.x, p.y); g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0); const int closed = kids(); const size_t fewer = g.dots.size();
        run(2000); g.FitAll(vp, true); g.Frame(m3, vp, NONE, NONE, 1, 0);
        for (size_t i = 0; i < g.dots.size(); i++) if (g.dots[i].node == id && !g.dots[i].more) p = at(i);
        const bool c = g.Toggle(p.x, p.y); g.Frame(m3, vp, NONE, NONE, 1, 1 / 60.0);
        printf("folder closed: %zu -> %zu dots, opened again: %d inside\n", many, fewer, kids());
        Check(a && c && closed == 0 && fewer < many && kids() > 0, "a folder closes and opens");
        g.SetFun(true); run(2000);
        size_t files = 0; for (auto& d : g.dots) files += !d.more;
        Check(!g.faces.empty() && FaceOf(L"png") == 1 && FaceOf(L"mp4") == 2 && FaceOf(L"nonsense") == 0, "emoji mode has a face for things");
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
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
