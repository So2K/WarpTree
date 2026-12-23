#include "zoommap.h"
#include <cmath>
#include <algorithm>
#include <queue>
#include <unordered_set>
#include <immintrin.h>

static const double TAU = 6.28318530717959;
static const double U = 0.001;            // physics units -> world
static const size_t FIRST = 420, MOST = 1800;
static const uint32_t BACKDROP = 0x101318;

// ======================= emoji mode: what a file is, as something edible =======================

static const struct { const wchar_t *glyph, *ru, *en; } FACES[] = {
    {L"🥚", L"прочее", L"other"}, {L"🍓", L"фото и картинки", L"pictures"}, {L"🍌", L"видео", L"video"}, {L"🍉", L"музыка и звук", L"music and sound"},
    {L"🥫", L"архивы", L"archives"}, {L"🥦", L"код", L"code"}, {L"🌭", L"программы", L"programs"}, {L"🧀", L"библиотеки", L"libraries"},
    {L"🥐", L"документы", L"documents"}, {L"🍔", L"игры и движки", L"games and engines"}, {L"🥕", L"3D-модели", L"3D models"}, {L"🥑", L"нейросети", L"AI models"},
    {L"💩", L"логи и временное", L"logs and temp"}, {L"🧊", L"системное", L"system"}, {L"🥥", L"образы дисков", L"disk images"}, {L"🍯", L"базы данных", L"databases"},
    {L"🍪", L"настройки и данные", L"configs and data"}, {L"🧅", L"сборка и отладка", L"build and debug"}, {L"🥨", L"шрифты", L"fonts"},
    {L"🧺", L"открытая папка", L"open folder"}, {L"🌳", L"корень", L"root"},
};
int FaceCount() { return (int)std::size(FACES); }
const wchar_t* FaceGlyph(int kind) { return FACES[kind].glyph; }
const wchar_t* FaceName(int kind, bool en) { return en ? FACES[kind].en : FACES[kind].ru; }

int FaceOf(const std::wstring& ext) {
    static const std::unordered_map<std::wstring, int> kinds = [] {
        std::unordered_map<std::wstring, int> k;
        const std::pair<int, const wchar_t*> lists[] = {
            {1, L"png jpg jpeg jfif webp avif gif bmp tif tiff tga dds psd psb svg ico heic heif raw cr2 cr3 nef arw dng exr hdr xcf kra spp"},
            {2, L"mp4 mkv avi mov webm wmv m4v mpg mpeg flv bk2 bik m2ts mts vob ogv prproj aep"},
            {3, L"wav mp3 flac ogg opus m4a aac wma aif aiff mid midi ape wem bnk nki ncw rpp als flp vst3 sf2"},
            {4, L"zip rar 7z gz tgz tar xz bz2 zst lz4 cab whl jar nupkg br"},
            {5, L"c cc cpp cxx h hh hpp inl js jsx mjs cjs ts tsx py pyi java kt cs go rs rb php swift lua sh bat cmd ps1 html htm css scss vue sql hlsl glsl usf ush gd asm ipynb"},
            {6, L"exe msi msix appx com scr apk lnk"},
            {7, L"dll ocx so dylib pyd node mui"},
            {8, L"pdf doc docx odt rtf txt md xls xlsx csv ppt pptx epub fb2 djvu tex chm"},
            {9, L"pak ucas utoc uasset umap ubulk uexp vpk bsa ba2 assets ress bundle unity unity3d wad rpf forge sav psarc"},
            {10, L"fbx obj blend blend1 glb gltf stl step stp max ma mb ply usd usda usdc usdz abc ztl spm 3ds skp"},
            {11, L"safetensors gguf ggml ckpt pt pth onnx pb tflite h5 npz npy engine"},
            {12, L"log tmp temp dmp mdmp etl bak old cache crdownload part evtx"},
            {13, L"sys efi inf cat drv mum manifest winmd reg msp cpl"},
            {14, L"iso img vhd vhdx vmdk vdi qcow2 wim esd dmg avhdx ova"},
            {15, L"db sqlite sqlite3 db3 mdb accdb ldb edb mdf ndf dbf realm wal pack idx"},
            {16, L"json jsonl xml yaml yml toml ini cfg conf plist properties dat parquet arrow"},
            {17, L"pdb o lib a ilk pch ipch exp map d tlog class pyc suo ncb sdf rlib rmeta"},
            {18, L"ttf otf woff woff2 ttc fon eot"},
        };
        for (auto& [kind, list] : lists) {
            std::wstring w;
            for (const wchar_t* p = list;; p++) {
                if (*p && *p != L' ') { w += *p; continue; }
                if (!w.empty()) k.emplace(w, kind);
                w.clear();
                if (!*p) break;
            }
        }
        return k;
    }();
    auto it = kinds.find(ext);
    return it == kinds.end() ? 0 : it->second;
}

// ======================= graph =======================

static uint64_t Hash(uint64_t h, const void* p, size_t n) {
    auto* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

int Graph::Find(uint32_t node) const { auto it = index.find(node); return it == index.end() ? -1 : it->second; }

double Graph::Radius(const Dot& d) const { return !fun ? d.r : d.dir ? std::max(d.r, 10.0f) : std::max(d.r * 1.5f, 13.0f); }

double Graph::Body(const Dot& d) const {
    const double k = d.rest;
    return Radius(d) + (k > 0 ? 2 + std::min(5 * std::sqrt(k), 16 + 6.5 * std::log2(1 + k)) : 0);
}

// Rings of discs, the largest inside; every ring holds as many as fit and spreads them evenly.
void Graph::Arrange(std::vector<Petal>& p, float hole) {
    if (p.empty()) return;
    std::stable_sort(p.begin(), p.end(), [](const Petal& a, const Petal& b) { return a.r > b.r; });
    double area = 0;
    for (auto& q : p) area += (double)q.r * q.r;
    auto rings = [&](double s, bool set, double stretch) {
        double R = hole; size_t i = 0; int ring_ = 0;
        while (i < p.size()) {
            const double big = p[i].r * s, c = R + big;
            double turn_ = 0; size_t j = i;
            for (; j < p.size(); j++) {
                const double a = 2 * std::asin(std::min(1.0, p[j].r * s / c));
                if (j > i && turn_ + a > TAU) break;
                turn_ += a;
            }
            if (set) {
                const double gap = (TAU - std::min(turn_, TAU)) / (j - i), at = hole + (c - hole) * stretch;
                double t = ring_ * 2.39996;
                for (size_t q = i; q < j; q++) {
                    const double r = p[q].r * s, a = 2 * std::asin(std::min(1.0, r / c)) + gap;
                    t += a / 2; p[q].x = (float)(std::cos(t) * at); p[q].y = (float)(std::sin(t) * at); t += a / 2;
                }
            }
            R = c + big; i = j; ring_++;
        }
        return R;
    };
    double s = std::sqrt(0.75 * (1 - hole * hole) / area), good = 0, bad = 0;
    for (int i = 0; i < 9; i++) {
        const double R = rings(s, false, 1);
        (R <= 1 ? good : bad) = s;
        if (good > 0 && (R > 0.97 && R <= 1)) break;
        s = good > 0 && bad > 0 ? (good + bad) / 2 : s * std::clamp((1 - hole) / std::max(1e-9, R - hole), 0.3, 1.6) * (R > 1 ? 0.995 : 1.0);
    }
    while (good <= 0) { if (rings(s, false, 1) <= 1) good = s; else s *= 0.8; }
    const double R = rings(good, false, 1);
    rings(good, true, (1 - hole) / std::max(1e-9, R - hole));
    for (auto& q : p) q.r = (float)(q.r * good);
}

const Graph::Flower* Graph::Bloom(const Model& m, uint32_t node, uint64_t taken, float hole) {
    auto it = flowers.find(node);
    if (it != flowers.end() && it->second.taken == taken && std::fabs(it->second.hole - hole) < 0.02f) { used += it->second.p.size(); return &it->second; }
    if (spent > 0.008) { needMore = true; return it != flowers.end() && it->second.taken == taken ? &it->second : nullptr; }
    const double t0 = NowSec();
    Wilt(node);
    Flower& f = flowers[node];
    f.taken = taken; f.hole = hole;
    const Node& n = m.n[node]; const uint32_t* k = m.Kids(node);
    const double all = std::max(1.0, (double)n.alloc), many = n.count;
    f.p.reserve(n.count);
    for (uint32_t j = 0; j < n.count; j++) {
        const uint32_t c = k[j];
        if (!m.Live(c) || (taken && index.count(c))) continue;
        const Node& q = m.n[c]; const bool dir = m.IsDir(c);
        double a = 1 + std::min(24.0, many * q.alloc / all);
        if (dir) a = std::max(a, 1 + 1.6 * std::log2(1.0 + q.count));
        const uint32_t ext = m.n[dir ? m.Dominant(c) : c].ext;
        f.p.push_back({0, 0, (float)std::sqrt(a), c, dir ? 0 : FileColor(m, c), ext, ext < m.exts.size() ? FaceOf(m.exts[ext].name) : 0});
    }
    Arrange(f.p, hole);
    petals += f.p.size(); used += f.p.size();
    spent += NowSec() - t0;
    return &f;
}

static const float HOLE = 0.34f;   // the dot of a folder inside somebody else's flower

void Graph::Draw(const Model& m, const Flower& f, double x, double y, double R, uint32_t color, int depth, const Pen& pen) {
    if (f.p.empty() || !Seen(x, y, R)) return;
    // things smaller than a dot can be are thinned out evenly: the cloud keeps its shape and its colours
    const size_t large = std::partition_point(f.p.begin(), f.p.end(), [&](const Petal& q) { return q.r * R >= fine; }) - f.p.begin();
    const double mean = large < f.p.size() ? f.p[large + (f.p.size() - large) / 2].r * R : fine;
    const size_t step = mean >= fine ? 1 : (size_t)std::ceil((fine / mean) * (fine / mean));
    const bool few = f.p.size() <= 24;
    for (size_t i = 0; i < f.p.size(); i += i < large ? 1 : step) {
        const Petal& q = f.p[i];
        const double px = x + q.x * R, py = y + q.y * R, cell = q.r * R, r = std::max(cell * 0.86, fine * 0.8);
        if (!Seen(px, py, cell + 2)) continue;
        const bool under = q.node == hover, chosen = q.node == sel, plain = cell > 2.5 * S;
        bool gone = false, dir = !q.color;
        if (plain) { if (!m.Live(q.node)) continue; gone = m.n[q.node].flags & NF_PENDING; dir = m.IsDir(q.node); }
        const uint32_t own = gone ? 0x404040 : dir ? MixColor(color, 0xFFFFFF, 0.10) : q.color;
        const uint32_t c = MixColor(own, BACKDROP, under ? 0 : pen.dim);
        auto add = [&](double rad, uint32_t kind, uint32_t col, double rim, double fade) {
            circles.push_back({(float)px, (float)py, (float)rad, (float)rim, col, kind, kind == 9 ? q.ext : NONE, (float)fade});
        };
        double shown = r;
        if (dir && cell > 3.5 * S) {
            const double t = std::clamp((cell / S - 3.5) / 8, 0.0, 1.0);
            const Flower* in = depth < 60 ? Bloom(m, q.node, 0, HOLE) : nullptr;
            if (in && !in->p.empty()) {
                if (cell > 9 * S) add(cell * 0.97, 4, c, 0.8 * S, 0.22);
                shown = r * (1 - t) + cell * HOLE * 0.80 * t;
                Draw(m, *in, px, py, cell * 0.94, own, depth + 1, pen);
            }
        }
        if (under || (few && cell > 2 * S)) {
            SegInst s{};
            s.x0 = (float)x; s.y0 = (float)y; s.x1 = (float)px; s.y1 = (float)py; s.r0 = s.r1 = (float)((under ? 1.2 : 0.6) * S);
            s.color = under ? 0xFFF4C0 : color; s.flags = 128 | (uint32_t)std::clamp((under ? 220 : 80) * (1 - (under ? 0 : pen.dim)) * pen.grow, 0.0, 255.0) << 8;
            segs.push_back(s);
        }
        const double big = dir ? shown * 0.95 : cell * 0.95;
        if (fun && big > 5.5 * S && faces.size() < 3000) {
            if (dir) add(shown, 9, MixColor(c, 0x0E1116, 0.80), 0, 0);
            faces.push_back({q.face, (float)px, (float)py, (float)big, (float)(1 - pen.dim), q.ext});
        } else add(shown, 9, c, 0, 0);
        if (under || chosen) add(shown + 2.5 * S, 4, chosen ? 0xFFFFFF : 0xFFF4C0, 1.6 * S, 0.95);
        tiny.push_back({q.node, (float)px, (float)py, (float)std::max(shown, 2.0 * S)});
        if (under || chosen || shown > 9 * S) {
            Label l{q.node, (float)px, (float)(py + shown + 3 * S), (float)(shown + (dir ? 6 * S : 0) + (under || chosen ? 3000 : 0)), dir, false};
            l.room = (float)std::clamp(shown * 2.6, under || chosen ? 160.0 * S : 60.0 * S, 260.0 * S); l.big = (float)shown;
            l.a = (float)((1 - pen.dim * (under ? 0 : 1)) * pen.grow);
            labels.push_back(l);
        }
    }
}

void Graph::SetFun(bool on) { if (on == fun) return; fun = on; dirty = asked = true; }

// Picks which folders and files are on the map. Dots are known by their path, so they keep their places when the
// drive is read again and every index changes.
void Graph::Sync(const Model& m) {
    dirty = false;
    index.clear(); spots.clear(); tiny.clear();  // spots point into the old dots
    std::unordered_map<uint64_t, Dot> was;
    for (auto& d : dots) was.emplace(d.key, d);
    const bool holding = held >= 0 && held < (int)dots.size();
    const uint64_t heldKey = holding ? dots[held].key : 0;
    dots.clear(); held = -1;
    if (root == NONE || !m.Live(root) || !m.n[root].alloc) return;
    std::wstring path = root == 0 ? L"" : m.Path(root);
    const uint64_t rootKey = Hash(14695981039346656037ull, path.data(), path.size() * 2);
    uint64_t sign = rootKey;
    if (root == 0) for (auto& v : m.vols) sign = Hash(sign, v.root.data(), v.root.size() * 2);
    const bool seed = sign != seeded;  // other drives than before: choose what is open anew
    if (seed) { open.clear(); was.clear(); seeded = sign; }
    const bool quiet = !asked && !was.empty();  // files came and went by themselves: new ones join the flower, no dot moves
    const uint64_t pin = anchor;
    asked = false; anchor = 0;
    std::unordered_set<uint32_t> chain;
    if (want != NONE && want < m.n.size() && m.Live(want)) for (uint32_t u = want; u != NONE; u = u == 0 || u == root ? NONE : m.n[u].parent) chain.insert(u);
    const double all = (double)m.n[root].alloc;
    auto size = [&](double a) { return (float)std::sqrt(2.6 * 2.6 + 42.0 * 42.0 * a / all); };
    Dot top;
    top.key = rootKey; top.node = root; top.dir = m.IsDir(root); top.r = size(all); top.h0 = 0.02f; top.h1 = 0.95f; top.color = 0xDDE6F5;
    dots.push_back(top);
    std::priority_queue<std::pair<uint64_t, int>> next;
    next.push({+m.n[root].alloc, 0});
    std::vector<uint32_t> take;
    while (!next.empty()) {
        const int i = next.top().second; next.pop();
        const uint32_t node = dots[i].node;
        const Node& n = m.n[node];
        const uint32_t* k = m.Kids(node);
        int limit = 0; bool pick = false;
        if (auto it = open.find(dots[i].key); it != open.end()) limit = it->second;
        else if (seed && dots.size() < FIRST) { limit = 16; pick = true; }
        take.clear();
        uint32_t live = 0, total = 0;  // total: with the empty ones
        for (uint32_t j = 0; j < n.count; j++) {
            const uint32_t c = k[j];
            if (!m.Live(c)) continue;
            total++;
            if (!m.Share(c)) continue;
            live++;
            bool in = (int)take.size() < limit && dots.size() + take.size() < MOST;
            if (quiet && limit > 0) {
                in = false;
                if (j < (uint32_t)limit * 4 + 64 && dots.size() + take.size() < MOST) { const auto name = m.Name(c); in = was.count(Hash(dots[i].key ^ 0x9E3779B97F4A7C15ull, name.data(), name.size() * 2)) > 0; }
            }
            if (pick && take.size() >= 5 && m.Share(c) * 250 < n.alloc) in = false;
            if (in || chain.contains(c)) take.push_back(c);
        }
        if (!quiet && limit > 0 && live > take.size() && live - take.size() <= 16 && dots.size() + live < MOST) {  // a short tail gets dots of its own
            take.clear();
            for (uint32_t j = 0; j < n.count; j++) if (m.Live(k[j]) && m.Share(k[j])) take.push_back(k[j]);
        }
        if (seed) open[dots[i].key] = pick ? (int)take.size() : limit;
        dots[i].open = !take.empty();
        dots[i].rest = total - (uint32_t)take.size(); dots[i].taken = 0;
        for (uint32_t c : take) dots[i].taken = Hash(dots[i].taken ^ 0x51ED, &c, 4) | 1;
        int dirs = 0, at = 0;
        for (uint32_t c : take) dirs += m.IsDir(c);
        for (uint32_t c : take) {
            Dot d;
            const auto name = m.Name(c);
            d.key = Hash(dots[i].key ^ 0x9E3779B97F4A7C15ull, name.data(), name.size() * 2);
            d.node = c; d.parent = i; d.depth = dots[i].depth + 1; d.dir = m.IsDir(c); d.r = size((double)m.Share(c));
            const float h0 = dots[i].h0, hw = dots[i].h1 - h0;
            if (d.dir) {
                d.h0 = h0 + hw * at / dirs; d.h1 = h0 + hw * (at + 1) / dirs; at++;
                d.color = HslColor((d.h0 + d.h1) / 2, 0.62, std::min(0.74, 0.56 + 0.03 * d.depth));
                const uint32_t big = m.n[m.Dominant(c)].ext;  // a closed folder shows what fills it
                d.face = big < m.exts.size() ? FaceOf(m.exts[big].name) : 0;
                next.push({m.Share(c), (int)dots.size()});
            } else {
                d.color = FileColor(m, c);
                d.face = m.n[c].ext < m.exts.size() ? FaceOf(m.exts[m.n[c].ext].name) : 0;
            }
            dots.push_back(d);
        }
    }
    // places: they are worked out only when something came, went or changed its size
    const int n = (int)dots.size();
    bool changed = was.size() != dots.size();
    for (int i = 0; i < n; i++) {
        Dot& d = dots[i];
        index.emplace(d.node, i);
        if (i) { d.deg++; dots[d.parent].deg++; }
        if (auto it = was.find(d.key); it != was.end()) {
            const Dot& o = it->second;
            d.x = d.px = o.x; d.y = d.py = o.y; d.vx = o.vx; d.vy = o.vy; d.grow = o.grow; d.lit = o.lit;
            d.hx = o.hx; d.hy = o.hy; d.ang = o.ang; d.laid = o.laid; d.plan = o.plan;
        } else changed = true;
        if (holding && d.key == heldKey) held = i;
    }
    if (quiet) changed = false;
    for (auto& d : dots) { const double b = Body(d); changed |= !d.plan || (quiet ? b > d.laid * 1.3 + 6 : b > d.laid * 1.04 + 1.5 || b < d.laid * 0.8 - 3); }
    if (!changed) return;
    const bool fresh = was.empty();
    std::vector<bool> old(n);
    for (int i = 0; i < n; i++) old[i] = dots[i].plan;
    const double t0 = NowSec();
    Plan(m);
    planMs = (NowSec() - t0) * 1000;
    if (fresh) { for (auto& d : dots) { d.x = d.px = d.hx; d.y = d.py = d.hy; } refit = true; return; }
    // the folder that was opened or closed stays under the cursor, the others make room
    if (!whole && pin && !holding) for (int i = 0; i < n; i++) if (dots[i].key == pin && old[i]) { const float dx = dots[i].x - dots[i].hx, dy = dots[i].y - dots[i].hy; for (auto& d : dots) { d.hx += dx; d.hy += dy; } break; }
    for (int i = 0; i < n; i++) if (!old[i]) { Dot& d = dots[i]; if (d.parent >= 0) { d.x = dots[d.parent].x; d.y = dots[d.parent].y; } d.px = d.x; d.py = d.y; }  // new ones come out of their folder
    awake = true;
}

// Works out every place and every thread length before anything is drawn. From the last folder up to the root, a folder
// takes the finished figures of its children one by one, largest first, and pushes each against what already stands round
// it, in the direction where its thread comes out shortest. Figures are sets of discs, so they fit into each other's gaps.
void Graph::Plan(const Model& m) {
    (void)m;
    const int n = (int)dots.size();
    if (!n) return;
    struct Disc { float x, y, r; };
    std::vector<std::vector<Disc>> fig(n);
    std::vector<std::vector<int>> kids(n);
    std::vector<float> wide(n, 0.f), at(n, 0.f), far_(n, 0.f);
    for (int i = 1; i < n; i++) kids[dots[i].parent].push_back(i);
    std::vector<float> bx, by, br, bu, bv;
    for (int i = n; i-- > 0;) {
        const float own = (float)Body(dots[i]), air = dots[i].dir ? 4.f : 1.6f;
        auto& F = fig[i];
        F.push_back({0, 0, own + air});
        auto& K = kids[i];
        std::stable_sort(K.begin(), K.end(), [&](int a, int b) { return wide[a] > wide[b]; });
        bx.clear(); by.clear(); br.clear();
        auto put = [&](float x, float y, float r) { bx.push_back(x); by.push_back(y); br.push_back(r); };
        put(0, 0, own + air);
        if (i) for (int s = 0; 6 + s * 12 < 300; s++) put(-(own + 6 + s * 12), 0, 4);  // the way to its own folder stays free
        // are there few enough to stand evenly?
        float need = i ? 0.5f : 0.f;
        for (int k : K) need += 2 * std::asin(std::min(1.f, (wide[k] + 1) / (own + (float)Body(dots[k]) + 14)));
        const bool roomy = need < TAU * 0.8;
        std::vector<float> taken;
        for (int k : K) {
            auto& A = fig[k];
            const float body = (float)Body(dots[k]), t0 = own + body + (dots[k].dir ? 13.f : 7.f);
            const size_t nb = bx.size(), pad = (nb + 7) & ~size_t(7);
            bx.resize(pad, 0.f); by.resize(pad, 0.f); br.resize(pad, -1e9f); bu.resize(pad); bv.resize(pad);
            const int turns = A.size() > 1 ? 72 : 60;
            const float hint = dots[k].plan ? dots[k].ang : 9.f;
            float best = 1e30f, bestT = t0, bestA = 0;
            for (int q = 0; q < turns; q++) {
                const float th = (q & 1 ? 1 : -1) * (float)((q + 1) / 2) * (float)(TAU / turns), co = std::cos(th), si = std::sin(th);  // outward first
                float extra = i ? 1.2f * std::fabs(th) : 0.02f * q;
                if (hint < 8) extra += 22 * std::min(1.5f, std::fabs(std::remainder(th - hint, (float)TAU)));
                if (roomy && !taken.empty()) { float near_ = 9; for (float a : taken) near_ = std::min(near_, std::fabs(std::remainder(th - a, (float)TAU))); extra += 26 * std::max(0.f, 1 - near_ * (K.size() + (i ? 1 : 0)) / (float)TAU); }
                if (t0 + extra >= best) continue;
                const __m256 cc = _mm256_set1_ps(co), ss = _mm256_set1_ps(si);
                for (size_t j = 0; j < pad; j += 8) {
                    const __m256 x = _mm256_loadu_ps(&bx[j]), y = _mm256_loadu_ps(&by[j]);
                    _mm256_storeu_ps(&bu[j], _mm256_add_ps(_mm256_mul_ps(x, cc), _mm256_mul_ps(y, ss)));
                    _mm256_storeu_ps(&bv[j], _mm256_sub_ps(_mm256_mul_ps(y, cc), _mm256_mul_ps(x, ss)));
                }
                // how far out must it go: each pair of discs forbids one stretch of the ray
                float dist = t0; bool again = true;
                while (again && dist + extra < best) {
                    again = false;
                    for (const Disc& a : A) {
                        const __m256 ax = _mm256_set1_ps(a.x), ay = _mm256_set1_ps(a.y), ar = _mm256_set1_ps(a.r), tt = _mm256_set1_ps(dist + 0.01f);
                        __m256 top_ = tt;
                        for (size_t j = 0; j < pad; j += 8) {
                            const __m256 s = _mm256_max_ps(_mm256_add_ps(ar, _mm256_loadu_ps(&br[j])), _mm256_setzero_ps()), d = _mm256_sub_ps(ay, _mm256_loadu_ps(&bv[j]));
                            const __m256 in = _mm256_sub_ps(_mm256_mul_ps(s, s), _mm256_mul_ps(d, d)), mid = _mm256_sub_ps(_mm256_loadu_ps(&bu[j]), ax);
                            const __m256 off = _mm256_sub_ps(tt, mid), hit = _mm256_cmp_ps(_mm256_mul_ps(off, off), in, _CMP_LT_OQ);
                            if (_mm256_movemask_ps(hit)) top_ = _mm256_max_ps(top_, _mm256_and_ps(hit, _mm256_add_ps(mid, _mm256_sqrt_ps(_mm256_max_ps(in, _mm256_setzero_ps())))));
                        }
                        alignas(32) float v[8]; _mm256_store_ps(v, top_);
                        const float most = *std::max_element(v, v + 8);
                        if (most > dist + 0.02f) { dist = most + 0.02f; again = true; }
                    }
                }
                float cost = dist + extra;
                if (cost >= best) continue;
                for (size_t j = 0; j < nb && cost < best; j++) if (bu[j] > own && bu[j] < dist - body && std::fabs(bv[j]) < br[j] + 1) cost += 160;  // the thread would run over something
                if (cost < best) { best = cost; bestT = dist; bestA = th; }
            }
            bx.resize(nb); by.resize(nb); br.resize(nb);
            dots[k].ang = bestA; at[k] = bestT; taken.push_back(bestA);
            const float co = std::cos(bestA), si = std::sin(bestA);
            for (const Disc& a : A) { const float x = a.x + bestT, X_ = x * co - a.y * si, Y_ = x * si + a.y * co; F.push_back({X_, Y_, a.r}); put(X_, Y_, a.r); }
            for (float d = own + 6; d < bestT - body - 3; d += 8) { F.push_back({d * co, d * si, 2}); put(d * co, d * si, 2); }  // nothing is put on a thread either
            std::vector<Disc>().swap(A);
        }
        for (const Disc& f : F) { wide[i] = std::max(wide[i], std::fabs(f.y) + f.r); far_[i] = std::max(far_[i], std::hypot(f.x, f.y) + f.r); }
    }
    if (!dots[0].plan) {  // a new graph lies the way it fills the window best
        const double shape_ = vp.bottom > vp.top ? std::clamp((double)(vp.right - vp.left) / (vp.bottom - vp.top), 0.4, 3.0) : 1.2;
        double least = 1e30;
        for (int q = 0; q < 72; q++) {
            const float co = std::cos((float)(q * TAU / 72)), si = std::sin((float)(q * TAU / 72));
            float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            for (const Disc& f : fig[0]) { const float x = f.x * co - f.y * si, y = f.x * si + f.y * co; x0 = std::min(x0, x - f.r); x1 = std::max(x1, x + f.r); y0 = std::min(y0, y - f.r); y1 = std::max(y1, y + f.r); }
            if (const double need = std::max((x1 - x0) / shape_, (double)(y1 - y0)); need < least) { least = need; dots[0].ang = (float)(q * TAU / 72); }
        }
    }
    std::vector<float> turn_(n, 0.f);
    turn_[0] = dots[0].ang;
    dots[0].hx = dots[0].hy = 0; dots[0].plan = true;
    for (int i = 1; i < n; i++) {
        const Dot& p = dots[dots[i].parent];
        turn_[i] = turn_[dots[i].parent] + dots[i].ang;
        dots[i].hx = p.hx + std::cos(turn_[i]) * at[i]; dots[i].hy = p.hy + std::sin(turn_[i]) * at[i]; dots[i].plan = true;
    }
    for (auto& d : dots) d.laid = (float)Body(d);
}

// One tick of 1/60 s. Every dot has its place; it goes there without passing it. A dot in the hand takes what hangs on it
// along and tugs at the folders above it.
void Graph::Step() {
    const int n = (int)dots.size();
    std::vector<float> tug(n, 0.f);
    const bool pulling = held >= 0 && moved;
    float ex = 0, ey = 0;
    if (pulling) {
        Dot& q = dots[held];
        q.px = q.x; q.py = q.y; q.x += (holdX - q.x) * 0.55f; q.y += (holdY - q.y) * 0.55f; q.vx = q.vy = 0;
        ex = q.x - q.hx; ey = q.y - q.hy;
        float s = 0.42f;
        for (int i = q.parent; i >= 0; i = dots[i].parent) { tug[i] = s; s *= 0.42f; }
    }
    float most = pulling ? 1.f : 0.f;
    for (int i = 0; i < n; i++) {
        Dot& d = dots[i];
        if (pulling && i == held) continue;
        d.px = d.x; d.py = d.y;
        float gx = 0, gy = 0;
        if (tug[i] > 0) { gx = ex * tug[i]; gy = ey * tug[i]; }
        else if (pulling && d.parent >= 0) { const Dot& p = dots[d.parent]; gx = p.x - p.hx; gy = p.y - p.hy; }
        const float tx_ = d.hx + gx - d.x, ty_ = d.hy + gy - d.y;
        d.vx = d.vx * 0.40f + tx_ * 0.13f; d.vy = d.vy * 0.40f + ty_ * 0.13f;  // just short of swinging past
        d.x += d.vx; d.y += d.vy;
        most = std::max({most, std::fabs(tx_), std::fabs(ty_), std::fabs(d.vx), std::fabs(d.vy)});
    }
    if (most < 0.02f) { awake = false; for (auto& d : dots) { d.px = d.x = d.hx; d.py = d.y = d.hy; d.vx = d.vy = 0; } }
}

int Graph::At(float x, float y) const {
    if (dirty) return -1;
    int best = -1; double least = 1e30;
    for (auto& h : spots) {
        const double d = std::hypot(x - h.x, y - h.y);
        if (d <= h.r && d < least) { least = d; best = h.dot; }
    }
    return best;
}

uint32_t Graph::Pick(float x, float y) const { 
    if (dirty) return NONE;
    const int i = At(x, y);
    if (i >= 0) for (auto& h : spots) if (h.dot == i && std::hypot(x - h.x, y - h.y) <= h.drawn) return dots[i].node;
    uint32_t best = NONE; float least = 1e30f;
    for (auto& t : tiny) {
        const float dx = x - t.x, dy = y - t.y, d2 = dx * dx + dy * dy;
        if (d2 <= t.r * t.r && d2 < least) { least = d2; best = t.node; }
    }
    return best != NONE || i < 0 ? best : dots[i].node;  // next to a small dot, but not on anything else
}

bool Graph::Grab(float x, float y) {
    const int i = At(x, y);
    if (i < 0) return false;
    held = i; holdX = dots[i].x; holdY = dots[i].y; moved = false;
    return true;
}

void Graph::DragTo(float x, float y) {
    if (held < 0) return;
    if (!moved) { moved = true; whole = false; focus = root; tX = camX; tY = camY; tS = camS; }  // the camera must not run away from the hand
    holdX = (float)(((x - cx) / camS + camX) / U); holdY = (float)(((y - cy) / camS + camY) / U);
    awake = true;
}

void Graph::Drop() { if (held >= 0 && moved) awake = true; held = -1; moved = false; }

bool Graph::Toggle(float x, float y) {
    const int i = At(x, y);
    if (i < 0 || !dots[i].dir) return false;
    const Dot& d = dots[i];
    anchor = d.key; asked = true;
    if (d.open) { open[d.key] = 0; want = NONE; }
    else open[d.key] = 24;
    dirty = true;
    return true;
}

bool Graph::WorldOf(const Model& m, uint32_t node, double& x, double& y, double& r) {
    uint32_t top = node;
    while (top != NONE && top != root) top = top == 0 ? NONE : m.n[top].parent;
    if (top != root || root == NONE || !m.Live(node) || !m.n[node].alloc) return false;
    if (dirty) Sync(m);
    int i = Find(node);
    if (i < 0) { want = node; asked = true; Sync(m); i = Find(node); }
    if (i < 0) return false;
    const Dot& d = dots[i];
    double reach = std::max(d.r * (d.dir ? 5.0 : 6.0), Body(d) * 1.15);
    for (auto& k : dots) if (k.parent == i) reach = std::max(reach, (double)std::hypot(k.hx - d.hx, k.hy - d.hy) + Body(k));
    x = followX = d.hx * U; y = followY = d.hy * U; r = reach * U;
    return true;
}

ZoomMap::Box Graph::Bounds() const {
    if (dots.empty()) return {-0.5, -0.5, 0.5, 0.5};
    Box b{1e9, 1e9, -1e9, -1e9};
    for (auto& d : dots) {
        const double r = Body(d) + 12;
        b.x0 = std::min(b.x0, (d.hx - r) * U); b.y0 = std::min(b.y0, (d.hy - r) * U); b.x1 = std::max(b.x1, (d.hx + r) * U); b.y1 = std::max(b.y1, (d.hy + r) * U);
    }
    return b;
}

void Graph::Frame(const Model& m, D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale, double dt) {
    Begin(v, hov, se, scale);
    maxS = 3e8; spent = 0;
    if (petals > std::max<size_t>(4000000, used * 2)) { flowers.clear(); petals = 0; }  // never what was on screen a moment ago alone
    used = 0;
    if (root == NONE || !m.Live(root) || !m.n[root].alloc) { dots.clear(); index.clear(); held = -1; dirty = true; return; }
    if (dirty) Sync(m);
    if (refit) { refit = false; if (whole) FitAll(v, true); }
    const bool live = dt > 0;
    if (!live && awake && held < 0) { awake = false; for (auto& d : dots) { d.px = d.x = d.hx; d.py = d.y = d.hy; d.vx = d.vy = 0; } }  // no time passes: everything is where it belongs
    double part = 1;
    if (live && (awake || (held >= 0 && moved))) {
        clock += std::min(dt, 0.05);
        for (; clock >= 1 / 60.0; clock -= 1 / 60.0) Step();
        part = clock * 60;
        needMore = true;
        if (whole && held < 0) FitAll(v, false);
    } else clock = 0;
    auto PX = [&](const Dot& d) { return d.px + (d.x - d.px) * part; };
    auto PY = [&](const Dot& d) { return d.py + (d.y - d.py) * part; };
    // a dot that was flown to may still be drifting: go with it until the user takes the camera
    if (const int f = !whole && focus != root && tX == followX && tY == followY ? Find(focus) : -1; f >= 0) { tX = followX = PX(dots[f]) * U; tY = followY = PY(dots[f]) * U; }
    // what the cursor is on: the way up to the root and what is inside it stay lit
    const int n = (int)dots.size(), over = [&] {
        if (held >= 0) return held;
        for (uint32_t u = hover; u != NONE && u < m.n.size(); u = u == 0 || u == root ? NONE : m.n[u].parent) if (const int i = Find(u); i >= 0) return i;  // a petal lights the way of its folder
        return -1;
    }();
    std::vector<char> on(n, 0);
    if (over >= 0) {
        for (int i = over; i >= 0; i = dots[i].parent) on[i] = 1;
        for (int i = 0; i < n; i++) if (dots[i].parent == over) on[i] = 1;
    }
    auto ease = [&](float& a, float to, double speed) {
        if (!live || std::fabs(a - to) < 0.01f) a = to;
        else { a += (to - a) * (float)(1 - std::exp(-dt * speed)); needMore = true; }
    };
    ease(shadow, over >= 0 ? 1.f : 0.f, 9);
    const double k = camS * U;
    auto tone = [&](uint32_t c, float lit) { return MixColor(c, BACKDROP, 0.80 * shadow * (1 - lit)); };
    for (int i = 0; i < n; i++) { ease(dots[i].grow, 1, 7); ease(dots[i].lit, on[i], 12); }
    for (int i = 0; i < n; i++) {
        const Dot& d = dots[i];
        if (!d.rest) continue;
        const double x = X(PX(d) * U), y = Y(PY(d) * U), R = Body(d) * k * d.grow;
        if (R < 2 * S || !Seen(x, y, R)) continue;
        if (const Flower* f = Bloom(m, d.node, d.taken, (float)((Radius(d) + 1.5) / Body(d)))) Draw(m, *f, x, y, R, d.color, 0, {S, d.grow, 0.80 * shadow * (1 - d.lit), d.lit > 0.5f});
    }
    if (tiny.size() > 140000) { fine *= 1.2; needMore = true; } else if (tiny.size() < 40000 && fine > 0.7) { fine = std::max(0.7, fine / 1.1); needMore = true; }
    for (int i = 0; i < n; i++) {
        const Dot& d = dots[i];
        const double x = X(PX(d) * U), y = Y(PY(d) * U), g = d.grow, base = Radius(d) * k * g;
        const double sr = std::max(base, (d.dir ? 2.2 : 1.3) * S * g);
        const bool gone = m.n[d.node].flags & NF_PENDING;
        const uint32_t color = tone(gone ? 0x404040 : d.color, d.lit);
        const bool chosen = d.node == sel, under = held >= 0 ? i == held : d.node == hover;
        if (d.parent >= 0) {
            const Dot& p = dots[d.parent];
            const double qx = X(PX(p) * U), qy = Y(PY(p) * U);
            if (Seen((x + qx) / 2, (y + qy) / 2, std::hypot(x - qx, y - qy) / 2 + 4)) {
                const float hot = std::min(d.lit, p.lit) * shadow;
                SegInst s{};
                s.x0 = (float)qx; s.y0 = (float)qy; s.x1 = (float)x; s.y1 = (float)y;
                const double w = std::clamp(0.10 * d.r * k, 0.45 * S, 7.0 * S) + 0.7 * S * hot;
                s.r0 = (float)(d.dir ? w * 1.25 : w); s.r1 = (float)w;
                s.color = MixColor(d.dir ? d.color : p.color, 0xFFFFFF, 0.35 * hot);
                const double a = (d.dir ? 0.50 : 0.30) * (1 - 0.75 * shadow * (1 - hot)) + 0.45 * hot;
                s.flags = 128 | (uint32_t)std::clamp(a * 255 * g, 0.0, 255.0) << 8;
                segs.push_back(s);
            }
        }
        if (!Seen(x, y, sr * 3 + 4)) continue;
        auto add = [&](std::vector<CircleInst>& to, double r, uint32_t kind, uint32_t c, double rim, double fade, uint32_t ext) {
            CircleInst q{};
            q.cx = (float)x; q.cy = (float)y; q.r = (float)r; q.kind = kind; q.color = c; q.rim = (float)rim; q.depthFade = (float)fade; q.ext = ext;
            to.push_back(q);
        };
        const bool face = fun;
        if ((d.dir || d.lit * shadow > 0.05) && sr < 3000) add(back, sr * 2.7 + 4 * S, 3, color, 1, (d.dir ? 0.30 : 0.0) + 0.45 * d.lit * shadow, NONE);
        if (!face || d.dir) {
            if (face) add(circles, sr + 1.4 * S, 4, color, 1.5 * S, 0.95, NONE);  // under an emoji the folder is a dark plate with a coloured rim
            add(circles, sr, 9, face ? MixColor(color, 0x0E1116, 0.80) : color, 0, 0, d.dir ? m.n[m.Dominant(d.node)].ext : m.n[d.node].ext);
        }
        if (face) {
            const double big = (d.dir ? sr * 0.88 : std::max(sr * 1.15, 6.5 * S * g)) * (1 + 0.30 * (under ? d.lit : 0));
            if (big > 2.4 * S) faces.push_back({d.parent < 0 ? 20 : d.dir && d.open ? 19 : d.face, (float)x, (float)y, (float)big, (float)(1 - 0.78 * shadow * (1 - d.lit)), m.n[d.dir ? m.Dominant(d.node) : d.node].ext});
        }
        if (chosen || under) add(circles, sr + 3.5 * S, 4, chosen ? 0xFFFFFF : 0xFFF4C0, 1.6 * S, 0.95, NONE);
        spots.push_back({i, (float)x, (float)y, (float)std::max(sr + 2 * S, 6.0 * S), (float)sr + 0.5f});
        // names: folders first, more of them the closer one looks
        const double wreath = d.rest ? Body(d) * k * g : 0;
        const bool told = shadow > 0.5f && d.lit > 0.5f && (under || d.dir || sr > 3 * S);
        if (told || chosen || sr > (d.dir ? 5.0 : 9.0) * S || (d.rest && wreath > 26 * S)) {
            Label l{d.node, (float)x, (float)(y + (!d.rest || wreath > 150 * S ? sr : wreath) + 3 * S), (float)(std::max(sr, wreath * 0.25) + (d.dir ? 6 * S : 0) + (told || chosen ? 3000 : 0)), d.dir, false};
            l.room = (float)std::clamp(sr * 3.4, 110.0 * S, 260.0 * S); l.big = (float)sr;
            l.a = (float)std::clamp(1 - 0.85 * shadow * (1 - d.lit), 0.0, 1.0) * d.grow;
            labels.push_back(l);
        }
    }
    SortLabels(400);
}
