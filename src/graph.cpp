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

double Graph::Radius(const Dot& d) const { return !fun || d.more ? d.r : d.dir ? std::max(d.r, 10.0f) : std::max(d.r * 1.5f, 13.0f); }

void Graph::SetFun(bool on) { if (on == fun) return; fun = on; Heat(0.5); }

// Picks which folders and files are on the map. Dots are known by their path, so they keep their places when the
// drive is read again and every index changes.
void Graph::Sync(const Model& m) {
    dirty = false;
    index.clear(); spots.clear();  // spots point into the old dots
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
    std::unordered_set<uint32_t> chain;
    if (want != NONE && want < m.n.size() && m.Live(want)) for (uint32_t u = want; u != NONE; u = u == 0 || u == root ? NONE : m.n[u].parent) chain.insert(u);
    const double all = (double)m.n[root].alloc;
    auto size = [&](double a) { return (float)std::sqrt(2.6 * 2.6 + 42.0 * 42.0 * a / all); };
    Dot top;
    top.key = rootKey; top.node = root; top.dir = m.IsDir(root); top.r = size(all); top.h0 = 0.02f; top.h1 = 0.95f; top.color = 0xDDE6F5;
    dots.push_back(top);
    std::priority_queue<std::pair<uint64_t, int>> next;
    next.push({m.n[root].alloc, 0});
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
        uint32_t live = 0;
        for (uint32_t j = 0; j < n.count; j++) {
            const uint32_t c = k[j];
            if (!m.Live(c) || !m.n[c].alloc) continue;
            live++;
            bool in = (int)take.size() < limit && dots.size() + take.size() < MOST;
            if (pick && take.size() >= 5 && m.n[c].alloc * 250 < n.alloc) in = false;
            if (in || chain.contains(c)) take.push_back(c);
        }
        if (seed) open[dots[i].key] = pick ? (int)take.size() : limit;
        dots[i].open = !take.empty();
        dots[i].shut = live > 0 && take.empty();
        int dirs = 0, at = 0;
        for (uint32_t c : take) dirs += m.IsDir(c);
        for (uint32_t c : take) {
            Dot d;
            const auto name = m.Name(c);
            d.key = Hash(dots[i].key ^ 0x9E3779B97F4A7C15ull, name.data(), name.size() * 2);
            d.node = c; d.parent = i; d.depth = dots[i].depth + 1; d.dir = m.IsDir(c); d.r = size((double)m.n[c].alloc);
            const float h0 = dots[i].h0, hw = dots[i].h1 - h0;
            if (d.dir) {
                d.h0 = h0 + hw * at / dirs; d.h1 = h0 + hw * (at + 1) / dirs; at++;
                d.color = HslColor((d.h0 + d.h1) / 2, 0.62, std::min(0.74, 0.56 + 0.03 * d.depth));
                const uint32_t big = m.n[m.Dominant(c)].ext;  // a closed folder shows what fills it
                d.face = big < m.exts.size() ? FaceOf(m.exts[big].name) : 0;
                next.push({m.n[c].alloc, (int)dots.size()});
            } else {
                d.color = FileColor(m, c);
                d.face = m.n[c].ext < m.exts.size() ? FaceOf(m.exts[m.n[c].ext].name) : 0;
            }
            dots.push_back(d);
        }
        if (!take.empty() && live > take.size()) {
            Dot d;
            d.key = dots[i].key * 31 + 7; d.node = node; d.parent = i; d.depth = dots[i].depth + 1; d.more = live - (uint32_t)take.size(); d.r = 4; d.color = 0x7C8796;
            dots.push_back(d);
        }
    }
    // places: old dots stay, new ones grow out of their folder, a new graph starts as a fan
    const int n = (int)dots.size();
    std::vector<float> leaves(n, 0.f), a0(n, 0.f), a1(n, 0.f), used(n, 0.f);
    for (int i = n; i-- > 1;) { leaves[i] = std::max(leaves[i], 1.f); leaves[dots[i].parent] += leaves[i]; dots[i].deg++; dots[dots[i].parent].deg++; }
    bool changed = was.size() != dots.size();
    a1[0] = (float)TAU;
    for (int i = 0; i < n; i++) {
        Dot& d = dots[i];
        if (!d.more) index.emplace(d.node, i);
        const int p = d.parent;
        if (p >= 0) {
            const float share = (a1[p] - a0[p]) / std::max(leaves[p], 1.f);
            a0[i] = a0[p] + used[p] * share; used[p] += leaves[i]; a1[i] = a0[p] + used[p] * share;
        }
        if (auto it = was.find(d.key); it != was.end()) {
            const Dot& o = it->second;
            d.x = d.px = o.x; d.y = d.py = o.y; d.vx = o.vx; d.vy = o.vy; d.grow = o.grow; d.lit = o.lit;
        } else {
            changed = true;
            if (p >= 0) {
                const Dot& q = dots[p];
                double ang = (a0[i] + a1[i]) / 2, away = Rest(d);
                if (!was.empty()) {
                    // away from what the folder itself hangs on
                    const double out = q.parent >= 0 ? std::atan2(q.y - dots[q.parent].y, q.x - dots[q.parent].x) : 0;
                    ang = out + (Hash01((uint32_t)d.key) - 0.5) * (q.parent >= 0 ? 3.6 : TAU);
                    away *= 0.5;
                }
                d.x = q.x + (float)(std::cos(ang) * away); d.y = q.y + (float)(std::sin(ang) * away);
            }
            d.px = d.x; d.py = d.y;
        }
        if (holding && d.key == heldKey) held = i;
    }
    if (!changed) return;
    const bool fresh = was.empty();
    Heat(fresh ? 1 : 0.5);
    if (!fresh) return;
    for (int i = 0; i < 90; i++) Step();  // the first tangle is sorted out before anybody sees it
    for (auto& d : dots) { d.px = d.x; d.py = d.y; }
    refit = true;
}

double Graph::Rest(const Dot& d) const {
    const Dot& p = dots[d.parent];
    const double crowd = d.dir && d.deg > 1 ? 9 * std::sqrt((double)d.deg) + 14 : 0;
    return Radius(p) + Radius(d) + 13 + 1.1 * std::sqrt((double)p.deg) + crowd;
}

// One tick of 1/60 s: every dot pushes every other, threads pull, everything is drawn to the middle.
void Graph::Step() {
    const int n = (int)dots.size(), pad = (n + 7) & ~7;
    alpha += ((held >= 0 && moved ? 0.32 : 0.0) - alpha) * 0.021;
    X8.assign(pad, 1e9f); Y8.assign(pad, 1e9f); Q8.assign(pad, 0.f); R8.assign(pad, 0.f);
    for (int i = 0; i < n; i++) { X8[i] = dots[i].x; Y8[i] = dots[i].y; R8[i] = (float)Radius(dots[i]) + 1.8f; Q8[i] = 34 + 3.2f * R8[i]; }
    const __m256 one = _mm256_set1_ps(1), eps = _mm256_set1_ps(1e-2f), zero = _mm256_setzero_ps(), heat = _mm256_set1_ps((float)alpha), reach = _mm256_set1_ps(900.f * 900.f);
    for (int i = 0; i < n; i++) {
        const __m256 x = _mm256_set1_ps(X8[i]), y = _mm256_set1_ps(Y8[i]), r = _mm256_set1_ps(R8[i]), qi = _mm256_set1_ps(Q8[i]);
        __m256 fx = zero, fy = zero;
        for (int j = 0; j < pad; j += 8) {
            const __m256 dx = _mm256_sub_ps(x, _mm256_loadu_ps(&X8[j])), dy = _mm256_sub_ps(y, _mm256_loadu_ps(&Y8[j])), qj = _mm256_loadu_ps(&Q8[j]);
            const __m256 d2 = _mm256_add_ps(_mm256_mul_ps(dx, dx), _mm256_mul_ps(dy, dy));
            // charge, softened close by
            __m256 f = _mm256_div_ps(_mm256_mul_ps(heat, qj), _mm256_add_ps(d2, _mm256_set1_ps(36)));
            f = _mm256_and_ps(f, _mm256_cmp_ps(d2, reach, _CMP_LT_OQ));
            // touching discs move apart, the lighter one further
            const __m256 sum = _mm256_add_ps(r, _mm256_loadu_ps(&R8[j]));
            const __m256 hit = _mm256_cmp_ps(d2, _mm256_mul_ps(sum, sum), _CMP_LT_OQ);
            if (_mm256_movemask_ps(hit)) {
                const __m256 d = _mm256_sqrt_ps(_mm256_add_ps(d2, eps));
                const __m256 push = _mm256_mul_ps(_mm256_mul_ps(_mm256_sub_ps(_mm256_div_ps(sum, d), one), _mm256_set1_ps(0.7f)), _mm256_div_ps(qj, _mm256_add_ps(qi, qj)));
                f = _mm256_add_ps(f, _mm256_and_ps(_mm256_max_ps(push, zero), hit));
            }
            fx = _mm256_add_ps(fx, _mm256_mul_ps(dx, f)); fy = _mm256_add_ps(fy, _mm256_mul_ps(dy, f));
        }
        alignas(32) float a[8], b[8];
        _mm256_store_ps(a, fx); _mm256_store_ps(b, fy);
        float sx = 0, sy = 0;
        for (int q = 0; q < 8; q++) { sx += a[q]; sy += b[q]; }
        const float cap = 60, l = std::hypot(sx, sy), k = l > cap ? cap / l : 1;
        dots[i].vx += sx * k; dots[i].vy += sy * k;
    }
    const float pull = (float)(0.022 * alpha);
    for (int i = 0; i < n; i++) {
        Dot& d = dots[i];
        d.vx -= d.x * pull; d.vy -= d.y * pull;
        if (d.parent < 0) continue;
        Dot& p = dots[d.parent];
        const double dx = d.x + d.vx - p.x - p.vx, dy = d.y + d.vy - p.y - p.vy, l = std::max(1e-3, std::hypot(dx, dy));
        // springs keep some of their strength in a cold graph, so a pulled dot always comes back
        const double f = (l - Rest(d)) / l * std::max(alpha, 0.1) * (d.deg > 1 ? 0.75 : 1.0);
        const double own = (double)p.deg / (p.deg + d.deg);
        d.vx -= (float)(dx * f * own); d.vy -= (float)(dy * f * own);
        p.vx += (float)(dx * f * (1 - own)); p.vy += (float)(dy * f * (1 - own));
    }
    for (int i = 0; i < n; i++) {
        Dot& d = dots[i];
        d.px = d.x; d.py = d.y;
        if (i == held) { d.x += (holdX - d.x) * 0.55f; d.y += (holdY - d.y) * 0.55f; d.vx = d.vy = 0; continue; }
        d.vx *= 0.62f; d.vy *= 0.62f;
        d.x += d.vx; d.y += d.vy;
    }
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

uint32_t Graph::Pick(float x, float y) const { const int i = At(x, y); return i < 0 || dots[i].more ? NONE : dots[i].node; }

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
    Heat(0.32);
}

void Graph::Drop() { held = -1; moved = false; }

bool Graph::Toggle(float x, float y) {
    const int i = At(x, y);
    if (i < 0 || (!dots[i].dir && !dots[i].more)) return false;
    const Dot& d = dots[i];
    if (d.more) { const Dot& p = dots[d.parent]; open[p.key] = std::max(open[p.key], p.deg) + 40; }
    else if (d.open) { open[d.key] = 0; want = NONE; }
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
    if (i < 0) { want = node; Sync(m); i = Find(node); }
    if (i < 0) return false;
    const Dot& d = dots[i];
    double reach = d.r * (d.dir ? 5 : 6);
    for (auto& k : dots) if (k.parent == i) reach = std::max(reach, (double)std::hypot(k.x - d.x, k.y - d.y) + k.r);
    x = followX = d.x * U; y = followY = d.y * U; r = reach * U;
    return true;
}

ZoomMap::Box Graph::Bounds() const {
    if (dots.empty()) return {-0.5, -0.5, 0.5, 0.5};
    Box b{1e9, 1e9, -1e9, -1e9};
    for (auto& d : dots) {
        const double r = Radius(d) + 16;
        b.x0 = std::min(b.x0, (d.x - r) * U); b.y0 = std::min(b.y0, (d.y - r) * U); b.x1 = std::max(b.x1, (d.x + r) * U); b.y1 = std::max(b.y1, (d.y + r) * U);
    }
    return b;
}

void Graph::Frame(const Model& m, D2D1_RECT_F v, uint32_t hov, uint32_t se, float scale, double dt) {
    Begin(v, hov, se, scale);
    maxS = 30000;
    if (root == NONE || !m.Live(root) || !m.n[root].alloc) { dots.clear(); index.clear(); held = -1; dirty = true; return; }
    if (dirty) Sync(m);
    if (refit) { refit = false; if (whole) FitAll(v, true); }
    const bool live = dt > 0;
    double part = 1;
    if (live && (alpha > 0.012 || (held >= 0 && moved))) {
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
    const int n = (int)dots.size(), over = held >= 0 ? held : Find(hover);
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
        const double x = X(PX(d) * U), y = Y(PY(d) * U), g = d.grow, base = Radius(d) * k * g;
        const double sr = std::max(base, (d.dir ? 2.2 : 1.3) * S * g);
        const bool gone = !d.more && (m.n[d.node].flags & NF_PENDING);
        const uint32_t color = tone(gone ? 0x404040 : d.color, d.lit);
        const bool chosen = !d.more && d.node == sel, under = i == over;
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
        const bool face = fun && !d.more;
        if (d.dir || d.lit * shadow > 0.05) add(back, sr * 2.7 + 4 * S, 3, color, 1, (d.dir ? 0.30 : 0.0) + 0.45 * d.lit * shadow, NONE);
        if (d.more) {
            add(circles, sr, 4, tone(0xA9B4C4, d.lit), 1.2 * S, 0.9, NONE);
        } else if (!face || d.dir) {
            if (face) add(circles, sr + 1.4 * S, 4, color, 1.5 * S, 0.95, NONE);  // under an emoji the folder is a dark plate with a coloured rim
            add(circles, sr, 9, face ? MixColor(color, 0x0E1116, 0.80) : color, 0, 0, d.dir ? m.n[m.Dominant(d.node)].ext : m.n[d.node].ext);
            if (d.shut && sr > 2.5 * S) add(circles, sr + 3.2 * S, 4, color, 1.1 * S, 0.75, NONE);  // something is inside: double-click
        }
        if (face) {
            const double big = (d.dir ? sr * 0.88 : std::max(sr * 1.15, 6.5 * S * g)) * (1 + 0.30 * (under ? d.lit : 0));
            if (big > 2.4 * S) faces.push_back({d.parent < 0 ? 20 : d.dir && d.open ? 19 : d.face, (float)x, (float)y, (float)big, (float)(1 - 0.78 * shadow * (1 - d.lit)), m.n[d.dir ? m.Dominant(d.node) : d.node].ext});
        }
        if (chosen || under) add(circles, sr + (d.shut ? 6.5 : 3.5) * S, 4, chosen ? 0xFFFFFF : 0xFFF4C0, 1.6 * S, 0.95, NONE);
        spots.push_back({i, (float)x, (float)y, (float)std::max(sr + 2 * S, 6.0 * S)});
        // names: folders first, more of them the closer one looks
        const bool told = shadow > 0.5f && d.lit > 0.5f && (under || d.dir || sr > 3 * S);
        if (told || chosen || sr > (d.dir ? 5.0 : 9.0) * S || (d.more && k > 1.1)) {
            Label l{d.node, (float)x, (float)(y + sr + (d.shut ? 6 : 3) * S), (float)(sr + (d.dir ? 6 * S : 0) + (told || chosen ? 3000 : 0)), d.dir, false};
            l.room = (float)std::clamp(sr * 3.4, 110.0 * S, 260.0 * S); l.big = (float)sr; l.more = d.more;
            l.a = (float)std::clamp(1 - 0.85 * shadow * (1 - d.lit), 0.0, 1.0) * d.grow;
            labels.push_back(l);
        }
    }
    SortLabels(400);
}
