#include "model.h"
#include <intrin.h>
#include <unordered_map>

std::atomic<const wchar_t*> g_pcName{L"Этот компьютер"};  // name of the virtual root (set by the UI language)

static bool ModelCancelled(const std::atomic<bool>* cancel) {
    return cancel && cancel->load(std::memory_order_relaxed);
}

std::wstring FormatSize(uint64_t v) {
    wchar_t b[64];
    const wchar_t* u[] = {L"KB", L"MB", L"GB", L"TB", L"PB"};
    if (v < 1024) { swprintf_s(b, L"%llu B", (unsigned long long)v); return b; }
    double d = (double)v / 1024; int k = 0;
    while (d >= 1000 && k < 4) { d /= 1024; k++; }
    swprintf_s(b, d < 10 ? L"%.2f %s" : (d < 100 ? L"%.1f %s" : L"%.0f %s"), d, u[k]);
    return b;
}

std::wstring FormatCount(uint64_t v) {
    wchar_t b[32]; swprintf_s(b, L"%llu", (unsigned long long)v);
    std::wstring s = b, r;
    int c = 0;
    for (int i = (int)s.size() - 1; i >= 0; i--) {
        r.insert(r.begin(), s[i]);
        if (++c % 3 == 0 && i > 0) r.insert(r.begin(), L' ');
    }
    return r;
}

std::wstring Model::Path(uint32_t i) const {
    std::vector<uint32_t> chain;
    while (i != 0 && i != NONE) { chain.push_back(i); if (n[i].flags & NF_VOLROOT) break; i = n[i].parent; }
    std::wstring p;
    for (size_t k = chain.size(); k-- > 0;) {
        auto nm = Name(chain[k]);
        if (!p.empty() && p.back() != L'\\') p += L'\\';
        p.append(nm.data(), nm.size());
    }
    return p;
}

int Model::VolumeOf(uint32_t i) const {
    for (int guard = 0; i != 0 && i != NONE && n[i].parent != 0 && n[i].parent != NONE && guard < 32768; guard++) i = n[i].parent;
    for (size_t v = 0; v < vols.size(); v++) if (vols[v].node == i) return (int)v;
    return -1;
}

uint32_t Model::Dominant(uint32_t i) const {
    for (int guard = 0; guard < 512; guard++) {
        if (!(n[i].flags & NF_DIR)) return i;
        uint32_t best = NONE;
        const uint32_t* k = Kids(i);
        for (uint32_t c = 0; c < n[i].count; c++)
            if (Live(k[c])) { best = k[c]; break; }
        if (best == NONE) return i;
        i = best;
    }
    return i;
}

void Model::Remove(uint32_t i, bool resort) {
    if (!Live(i) || i == 0) return;
    WT_CHANGES_TREE;
    Node& x = n[i];
    uint64_t s = x.size, a = x.alloc;
    uint32_t f = (x.flags & NF_DIR) ? x.files : 1;
    uint32_t d = (x.flags & NF_DIR) ? x.folders + 1 : 0;
    // extension stats for every live file in the subtree
    std::vector<uint32_t> st{i};
    while (!st.empty()) {
        uint32_t c = st.back(); st.pop_back();
        if (!Live(c)) continue;
        if (c != i) n[c].flags |= NF_DELETED;  // descendants die with the subtree root
        if (n[c].flags & NF_DIR) {
            const uint32_t* k = Kids(c);
            for (uint32_t j = 0; j < n[c].count; j++) st.push_back(k[j]);
        } else if (n[c].ext < exts.size()) {
            auto& e = exts[n[c].ext];
            e.size -= std::min(e.size, +n[c].size);
            e.alloc -= std::min(e.alloc, +n[c].alloc);
            if (e.files) e.files--;
        }
    }
    for (uint32_t p = x.parent; p != NONE; p = n[p].parent) {
        Node& y = n[p];
        y.size -= std::min(+y.size, +s);
        y.alloc -= std::min(+y.alloc, +a);
        y.files -= std::min(y.files, f);
        y.folders -= std::min(y.folders, d);
        if (p == 0) break;
    }
    x.flags |= NF_DELETED;
    liveNodes -= std::min(liveNodes, uint64_t(f) + d);
    if (resort) Reposition(i);
}

void Model::Reposition(uint32_t i) {
    // every ancestor's child on the path changed size: slide it back into order
    for (uint32_t c = i, p = n[i].parent; p != NONE; c = p, p = n[p].parent) {
        uint32_t* k = kids.data() + n[p].first;
        uint32_t cnt = n[p].count;
        uint32_t pos = cnt && k[cnt - 1] == c ? cnt - 1 : 0;  // a new item stands last
        while (pos < cnt && k[pos] != c) pos++;
        if (pos < cnt) {
            uint32_t q = pos;
            while (q + 1 < cnt && n[k[q + 1]].alloc > n[c].alloc) { k[q] = k[q + 1]; q++; }
            while (q > 0 && n[k[q - 1]].alloc < n[c].alloc) { k[q] = k[q - 1]; q--; }
            k[q] = c;
        }
        if (p == 0) break;
    }
}

// Lower-case extension without the dot, the same rule for the build and for live additions.
static int ExtOf(const wchar_t* s, int len, wchar_t (&buf)[17]) {
    int dot = -1, el = 0;
    for (int k = len - 1; k >= 0 && len - k <= 17; k--) if (s[k] == L'.') { dot = k; break; }
    if (dot > 0) for (int k = dot + 1; k < len && el < 16; k++) { wchar_t c = s[k]; if (c >= L'A' && c <= L'Z') c += 32; else if (c >= 0x410 && c <= 0x42F) c += 32; buf[el++] = c; }
    return el;
}

uint32_t Model::ExtId(std::wstring_view name) {
    if (extIndex.empty()) for (size_t i = 0; i < exts.size(); i++) extIndex.emplace(exts[i].name, (uint32_t)i);
    wchar_t buf[17];
    std::wstring e(buf, ExtOf(name.data(), (int)name.size(), buf));
    auto [it, fresh] = extIndex.try_emplace(e, (uint32_t)exts.size());
    if (fresh) { ExtInfo x; x.name = e; x.color = ExtColor(exts.size(), e); exts.push_back(std::move(x)); }
    return it->second;
}

uint32_t Model::Add(uint32_t parent, std::wstring_view name, uint16_t flags, uint64_t size, uint64_t alloc, uint32_t mtime) {
    if (parent >= n.size() || !Live(parent) || !IsDir(parent) || name.empty() || name.size() > 65535 ||
        n.size() >= NONE - 1 || names.size() + name.size() >= NONE || kids.size() >= NONE / 2) return NONE;
    WT_CHANGES_TREE;
    if (!built) built = (uint32_t)n.size();
    const bool dir = (flags & NF_DIR) != 0;
    const uint32_t id = (uint32_t)n.size();
    Node x{};
    x.parent = parent; x.flags = (uint16_t)(flags | NF_LIVE); x.mtime = mtime;
    x.nameOff = (uint32_t)names.size(); x.nameLen = (uint16_t)name.size();
    names.insert(names.end(), name.begin(), name.end());
    x.size = dir ? 0 : size; x.alloc = dir ? 0 : alloc; x.files = dir ? 0 : 1;
    x.ext = dir ? NONE : ExtId(name);
    if (!dir) { auto& e = exts[x.ext]; e.size += x.size; e.alloc += x.alloc; e.files++; }
    n.push_back(x);
    Node& p = n[parent];
    auto room = kidRoom.find(parent);
    if (room == kidRoom.end() || room->second <= p.count) {  // the list is packed: move it to the end with spare room
        const uint32_t cap = std::max<uint32_t>(8, p.count + p.count / 2 + 1), at = (uint32_t)kids.size();
        kids.resize((size_t)at + cap, NONE);
        std::copy_n(kids.data() + p.first, p.count, kids.data() + at);
        p.first = at; kidRoom[parent] = cap;
    }
    kids[p.first + p.count++] = id;
    for (uint32_t a = parent; a != NONE; a = n[a].parent) {
        Node& y = n[a];
        y.size += x.size; y.alloc += x.alloc;
        if (dir) y.folders++; else y.files++;
        y.mtime = std::max(y.mtime, mtime);
        if (a == 0) break;
    }
    liveNodes++;
    Reposition(id);
    return id;
}

void Model::Resize(uint32_t i, uint64_t size, uint64_t alloc, uint32_t mtime) {
    if (!Live(i) || IsDir(i)) return;
    WT_CHANGES_TREE;
    const uint64_t s = n[i].size, a = n[i].alloc;
    auto shift = [&](auto& x) { x.size = x.size - std::min(+x.size, +s) + size; x.alloc = x.alloc - std::min(+x.alloc, +a) + alloc; };
    if (n[i].ext < exts.size()) shift(exts[n[i].ext]);
    for (uint32_t p = i; p != NONE; p = n[p].parent) {
        shift(n[p]);
        n[p].mtime = std::max(n[p].mtime, mtime);
        if (p == 0) break;
    }
    Reposition(i);
}

std::shared_ptr<VolScan> ExtractScan(const Model& m, int v, const std::atomic<bool>* cancel) {
    // Rebuilds a compact scan of one volume from the live model (deleted subtrees dropped),
    // so a rescan of another drive never needs a second copy of every scan in memory.
    if (ModelCancelled(cancel)) return nullptr;
    auto s = std::make_shared<VolScan>();
    const VolInfo& vi = m.vols[v];
    s->root = vi.root; s->label = vi.label; s->fs = vi.fs; s->total = vi.total; s->freeBytes = vi.freeBytes;
    s->mft = vi.mft; s->seconds = vi.seconds;
    uint32_t off = vi.offset, end = (size_t)v + 1 < m.vols.size() ? m.vols[v + 1].offset : (m.built ? m.built : (uint32_t)m.n.size());
    // nodes of this volume: its own range from the build, then whatever was added live
    const uint32_t added = m.built ? m.built : (uint32_t)m.n.size(), span = end - off;
    auto slot = [&](uint32_t i) { return i < added ? i - off : span + (i - added); };
    std::vector<uint32_t> idx((size_t)span + (m.n.size() - added), NONE);
    std::vector<uint32_t> order;
    order.reserve(end - off);
    if (!m.Live(vi.node)) return s;
    order.push_back(vi.node);
    idx[slot(vi.node)] = 0;
    for (size_t q = 0; q < order.size(); q++) {
        if ((q & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        const Node& x = m.n[order[q]];
        const uint32_t* k = m.Kids(order[q]);
        for (uint32_t j = 0; j < x.count; j++) {
            if ((j & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
            if (m.Live(k[j])) { idx[slot(k[j])] = (uint32_t)order.size(); order.push_back(k[j]); }
        }
    }
    s->nodes.resize(order.size());
    size_t nameTotal = 0;
    for (size_t q = 0; q < order.size(); q++) {
        if ((q & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        nameTotal += m.n[order[q]].nameLen;
    }
    s->names.resize(nameTotal);
    size_t np = 0;
    for (size_t q = 0; q < order.size(); q++) {
        if ((q & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        Node x = m.n[order[q]];
        x.parent = q == 0 ? NONE : idx[slot(x.parent)];
        memcpy(s->names.data() + np, m.names.data() + x.nameOff, x.nameLen * 2);
        x.nameOff = (uint32_t)np; np += x.nameLen;
        x.flags &= ~(NF_PENDING | NF_MOVED);
        s->nodes[q] = x;
    }
    s->rootIdx = 0;
    return ModelCancelled(cancel) ? nullptr : s;
}

uint32_t ExtColor(size_t rank, const std::wstring& name) {
    // Saturated distinct colours for the biggest types, muted ones for the tail.
    static const uint32_t top[] = {
        0xE8892B, 0xE8D234, 0x4FBF4A, 0x3C8CE7, 0xB45AE0, 0xE04848, 0x38C9C9, 0xE060B0,
        0x9ACD32, 0xF0A060, 0x6A7FF0, 0xC8A050, 0x50D890, 0xD86F6F, 0x8FBFE8, 0xC090F0,
        0x30A0A0, 0xE0C080, 0x70B040, 0xA05030, 0x5070C0, 0xC04080, 0x80C0A0, 0xB0B040,
    };
    if (rank < sizeof(top) / sizeof(top[0])) return top[rank];
    uint32_t hsh = 2166136261u;
    for (wchar_t c : name) hsh = (hsh ^ c) * 16777619u;
    uint32_t g = 0x88 + (hsh & 0x3F);
    int dr = (int)((hsh >> 8) & 0x1F) - 16, db = (int)((hsh >> 16) & 0x1F) - 16;
    uint32_t r = (uint32_t)std::clamp((int)g + dr, 0, 255), b = (uint32_t)std::clamp((int)g + db, 0, 255);
    return (r << 16) | (g << 8) | b;
}

// A disk lists its files in the order they were made, so the children of one folder lie all over the index and every look
// into a folder waits for memory; on a PC short of it, for the page file, and a map of 17 million files took seconds.
// Here each drive is put in the order it is read: first everything big enough to be seen on a map of the whole computer
// (a few megabytes in all), then the rest; both level by level, the children of a folder side by side, the biggest first.
// The lists of children and the names follow the same order.
static void Tidy(Model& m, std::vector<uint32_t>& to, const std::atomic<bool>* cancel) {
    const size_t total = m.n.size(), vols = m.vols.size(), B = 65536;
    if (m.n[0].count != vols || m.kids.size() != total - 1) return;
    auto end = [&](size_t v) { return v + 1 < vols ? (size_t)m.vols[v + 1].offset : total; };
    size_t widest = 0;
    for (size_t v = 0; v < vols; v++) widest = std::max(widest, end(v) - m.vols[v].offset);
    std::vector<uint32_t> seq, kids; std::vector<wchar_t> names; std::unique_ptr<Node[]> part;
    try {  // everything at once: after this nothing can fail half way
        seq.resize(total); part.reset(new Node[widest]);
        kids.reserve(m.kids.capacity()); kids.resize(total - 1);
    } catch (const std::bad_alloc&) { return; }
    Node* N = m.n.data(); const uint32_t* K = m.kids.data();
    const uint64_t big = N[0].alloc / 2000000;
    std::atomic<bool> whole{true};
    ParallelFor(vols, [&](size_t v) {
        const size_t off = m.vols[v].offset, e = end(v);
        size_t tail = off;
        to[tail++] = m.vols[v].node;
        for (size_t q = off; q < tail; q++) {
            if ((q & 4095) == 0 && ModelCancelled(cancel)) { whole = false; return; }
            if (q + 24 < tail) _mm_prefetch((const char*)(N + to[q + 24]), _MM_HINT_T0);
            const Node& x = N[to[q]];
            if (tail + x.count > e) { whole = false; return; }
            memcpy(to.data() + tail, K + x.first, x.count * 4ull); tail += x.count;
        }
        if (tail != e) { whole = false; return; }
        size_t at = off;
        for (int pass = 0; pass < 2; pass++) for (size_t q = off; q < e; q++) {
            const uint32_t i = to[q];
            if (i < off || i >= e) { whole = false; return; }
            if (q + 24 < e) _mm_prefetch((const char*)(N + to[q + 24]), _MM_HINT_T0);
            if ((N[i].alloc >= big || q == off) == (pass == 0)) seq[at++] = i;
        }
    });
    if (!whole) return;
    seq[0] = 0; to[0] = 0;
    ParallelFor((total + B - 1) / B, [&](size_t b) { for (size_t q = std::max<size_t>(1, b * B), e = std::min(total, (b + 1) * B); q < e; q++) to[seq[q]] = (uint32_t)q; });
    for (size_t v = 0; v < vols; v++) kids[v] = to[K[N[0].first + v]];
    uint32_t next = (uint32_t)vols;
    for (size_t v = 0; v < vols; v++) {
        const size_t off = m.vols[v].offset, cnt = end(v) - off;
        ParallelFor((cnt + B - 1) / B, [&](size_t b) {
            for (size_t i = b * B, e = std::min(cnt, i + B); i < e; i++) { part[i] = N[seq[off + i]]; part[i].parent = i ? to[part[i].parent] : 0; }
        });
        std::vector<uint32_t>& first = seq;  // done with: now where the children of each item start
        for (size_t i = 0; i < cnt; i++) { first[off + i] = next; next += part[i].count; }
        ParallelFor((cnt + B - 1) / B, [&](size_t b) {
            for (size_t i = b * B, e = std::min(cnt, i + B); i < e; i++) {
                Node& x = part[i];
                for (uint32_t j = 0; j < x.count; j++) kids[(size_t)first[off + i] + j] = to[K[x.first + j]];
                x.first = x.count ? first[off + i] : 0;
            }
            const size_t i = b * B; memcpy(N + off + i, part.get() + i, (std::min(cnt, i + B) - i) * sizeof(Node));
        });
        m.vols[v].node = (uint32_t)off;
    }
    N[0].first = 0;
    m.kids.swap(kids);
    std::vector<uint32_t>().swap(kids); part.reset(); std::vector<uint32_t>().swap(seq);
    // names: only those of living items, one after another
    size_t sum = 0;
    for (size_t i = 0; i < total; i++) { to[i] = (uint32_t)sum; sum += N[i].nameLen; }
    if (sum > 0xFFFFFFFFull) return;
    try { names.reserve(sum + std::max<size_t>(1u << 20, sum / 32)); names.resize(sum); } catch (const std::bad_alloc&) { return; }
    const wchar_t* from = m.names.data();
    ParallelFor((total + B - 1) / B, [&](size_t b) {
        for (size_t i = b * B, e = std::min(total, i + B); i < e; i++) { memcpy(names.data() + to[i], from + N[i].nameOff, N[i].nameLen * 2ull); N[i].nameOff = to[i]; }
    });
    m.names.swap(names);
}

// Asks Windows to bring back, all at once, the part of the index the maps are drawn from. A window nobody used for a while
// loses its memory to other programs, and getting it back page by page holds the window up.
void Model::Warm() const {
    std::vector<WIN32_MEMORY_RANGE_ENTRY> r;
    const uint64_t big = n.empty() ? 0 : n[0].alloc / 2000000;
    auto add = [&](const void* p, size_t bytes) { if (bytes) r.push_back({(void*)p, bytes}); };
    for (size_t v = 0; v < vols.size(); v++) {
        const size_t off = vols[v].offset, end = std::min<size_t>(v + 1 < vols.size() ? vols[v + 1].offset : (built ? built : n.size()), n.size());
        size_t k = 0;
        for (; k < 24 && off + (size_t(4096) << k) < end && n[off + (size_t(4096) << k)].alloc >= big; k++) {}
        const size_t cnt = std::min(end - off, size_t(4096) << k);
        if (!cnt) continue;
        add(&n[off], cnt * sizeof(Node));
        const Node &a = n[off], &z = n[off + cnt - 1];
        if (z.nameOff >= a.nameOff && z.nameOff < names.size()) add(names.data() + a.nameOff, (z.nameOff - a.nameOff) * 2ull);
        if (a.first < kids.size()) add(kids.data() + a.first, std::min(cnt * 2, kids.size() - a.first) * 4);
    }
    if (r.empty()) return;
    try { std::thread([r = std::move(r)]() mutable { PrefetchVirtualMemory(GetCurrentProcess(), r.size(), r.data(), 0); }).detach(); } catch (const std::system_error&) {}  // memory given back meanwhile is simply skipped
}

std::unique_ptr<Model> BuildModel(std::vector<std::shared_ptr<VolScan>> scans, const std::atomic<bool>* cancel) {
    const wchar_t* const pcName = g_pcName;  // once: the language may be switched meanwhile
    if (ModelCancelled(cancel)) return nullptr;
    double t0 = NowSec();
    auto m = std::make_unique<Model>();
    // sort volumes by root path
    std::sort(scans.begin(), scans.end(), [](auto& a, auto& b) { return a->root < b->root; });
    // Map every scan's live records to compact model indices (dead MFT records are dropped).
    const size_t B = 65536;
    std::vector<std::vector<uint32_t>> maps(scans.size());
    std::vector<uint32_t> bases(scans.size()), nameBases(scans.size());
    size_t total = 1, ntot = 0;
    for (size_t si = 0; si < scans.size(); si++) {
        if (ModelCancelled(cancel)) return nullptr;
        auto& s = scans[si];
        size_t cnt = s->nodes.size(), nb = (cnt + B - 1) / B;
        std::vector<uint32_t> live(nb + 1, 0);
        const Node* src = s->nodes.data();
        ParallelFor(nb, [&](size_t b) {
            if (ModelCancelled(cancel)) return;
            uint32_t c = 0;
            for (size_t i = b * B, e = std::min(cnt, i + B); i < e; i++) c += (src[i].flags & (NF_LIVE | NF_DELETED)) == NF_LIVE;
            live[b + 1] = c;
        });
        if (ModelCancelled(cancel)) return nullptr;
        for (size_t b = 0; b < nb; b++) live[b + 1] += live[b];
        auto& mp = maps[si];
        mp.assign(cnt, NONE);
        uint32_t base = (uint32_t)total;
        bases[si] = base; nameBases[si] = (uint32_t)(ntot + wcslen(pcName));
        ParallelFor(nb, [&](size_t b) {
            if (ModelCancelled(cancel)) return;
            uint32_t k = base + live[b];
            for (size_t i = b * B, e = std::min(cnt, i + B); i < e; i++)
                if ((src[i].flags & (NF_LIVE | NF_DELETED)) == NF_LIVE) mp[i] = k++;
        });
        if (ModelCancelled(cancel)) return nullptr;
        total += live[nb];
        ntot += s->names.size();
    }
    size_t pcLen = wcslen(pcName);
    m->n.reserve(total + std::max<size_t>(65536, total / 32));  // room for files that appear later
    m->n.resize(total);
    m->built = (uint32_t)total;
    if (ModelCancelled(cancel)) return nullptr;
    m->names.reserve(ntot + pcLen + std::max<size_t>(1u << 20, ntot / 32));
    m->names.resize(ntot + pcLen);
    memcpy(m->names.data(), pcName, pcLen * 2);
    Node& r0 = m->n[0];
    r0 = Node{};
    r0.parent = NONE; r0.flags = NF_LIVE | NF_DIR; r0.ext = NONE; r0.nameOff = 0; r0.nameLen = (uint16_t)pcLen;
    uint32_t off = 1; uint32_t noff = (uint32_t)pcLen;
    for (size_t si = 0; si < scans.size(); si++) {
        if (ModelCancelled(cancel)) return nullptr;
        auto& s = scans[si];
        auto& mp = maps[si];
        VolInfo vi;
        vi.root = s->root; vi.label = s->label; vi.fs = s->fs; vi.total = s->total; vi.freeBytes = s->freeBytes;
        off = bases[si]; noff = nameBases[si];
        vi.mft = s->mft; vi.seconds = s->seconds; vi.offset = off;
        size_t cnt = s->nodes.size();
        uint32_t rootLocal = s->rootIdx;
        vi.node = rootLocal < cnt ? mp[rootLocal] : NONE;
        if (vi.node == NONE) { mp.clear(); continue; }
        Node* N0 = m->n.data();
        const Node* src = s->nodes.data();
        uint32_t no = noff, rootM = vi.node;
        uint32_t liveHere = 0;
        ParallelFor((cnt + B - 1) / B, [&](size_t b) {
            if (ModelCancelled(cancel)) return;
            for (size_t i = b * B, e = std::min(cnt, i + B); i < e; i++) {
                uint32_t d = mp[i];
                if (d == NONE) continue;
                Node x = src[i];
                if (i == rootLocal) x.parent = 0;
                else { uint32_t p = x.parent < cnt ? mp[x.parent] : NONE; x.parent = p == NONE ? rootM : p; }
                x.nameOff += no;
                x.first = 0; x.count = 0; x.folders = 0;
                x.files = (x.flags & NF_DIR) ? 0 : 1;
                if (x.flags & NF_DIR) { x.size = 0; x.alloc = 0; }
                N0[d] = x;
            }
        });
        if (ModelCancelled(cancel)) return nullptr;
        for (size_t i = 0; i < cnt; i++) {
            if ((i & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
            if (mp[i] != NONE) liveHere++;
        }
        if (!s->names.empty()) memcpy(m->names.data() + noff, s->names.data(), s->names.size() * 2);
        m->vols.push_back(vi);
        off += liveHere; noff += (uint32_t)s->names.size();
        std::vector<uint32_t>().swap(mp);
        // the scan is no longer needed once copied; free it early if nobody else holds it
        if (s.use_count() == 1) { std::vector<Node>().swap(s->nodes); std::vector<wchar_t>().swap(s->names); }
    }
    Node* N = m->n.data();
    // children CSR
    std::vector<uint32_t> cnts(total, 0);
    for (size_t i = 1; i < total; i++) {
        if ((i & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        if ((N[i].flags & NF_LIVE) && N[i].parent != NONE) cnts[N[i].parent]++;
    }
    uint32_t acc = 0;
    for (size_t i = 0; i < total; i++) {
        if ((i & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        N[i].first = acc; acc += cnts[i]; N[i].count = 0;
    }
    m->kids.reserve((size_t)acc + std::max<size_t>(65536, acc / 32));
    m->kids.resize(acc);
    for (size_t i = 1; i < total; i++) {
        if ((i & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        if ((N[i].flags & NF_LIVE) && N[i].parent != NONE) { Node& p = N[N[i].parent]; m->kids[p.first + p.count++] = (uint32_t)i; }
    }
    std::vector<uint32_t>().swap(cnts);
    // BFS order from root, accumulate bottom-up
    std::vector<uint32_t> order;
    order.reserve(total);
    order.push_back(0);
    for (size_t q = 0; q < order.size(); q++) {
        if ((q & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        const Node& x = N[order[q]];
        const uint32_t* k = m->kids.data() + x.first;
        for (uint32_t j = 0; j < x.count; j++) {
            if ((j & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
            order.push_back(k[j]);
        }
    }
    m->liveNodes = order.size();
    if (order.size() < total) {  // folders that only lead to each other (a damaged disk): nothing may walk up from them
        std::vector<uint8_t> reached(total, 0);
        for (uint32_t i : order) reached[i] = 1;
        for (size_t i = 0; i < total; i++) if (!reached[i]) { N[i].flags = NF_DELETED; N[i].parent = NONE; N[i].count = 0; }
        for (auto& v : m->vols) if (!reached[v.node]) v.node = 0;
    }
    for (size_t q = order.size(); q-- > 1;) {
        if ((q & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        const Node& c = N[order[q]];
        Node& p = N[c.parent];
        p.size += c.size; p.alloc += c.alloc; p.files += c.files;
        p.folders += c.folders + ((c.flags & NF_DIR) ? 1 : 0);
        if (c.mtime > p.mtime) p.mtime = c.mtime;
    }
    // used space of the volume as the root size for the virtual PC root: keep sums
    // sort children by allocated size, descending
    std::vector<uint32_t> dirs;
    for (size_t q = 0; q < order.size(); q++) {
        if ((q & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        if (N[order[q]].count > 1) dirs.push_back(order[q]);
    }
    std::sort(dirs.begin(), dirs.end(), [&](uint32_t a, uint32_t b) { return N[a].count > N[b].count; });
    if (ModelCancelled(cancel)) return nullptr;
    uint32_t* K = m->kids.data();
    ParallelFor(dirs.size(), [&](size_t d) {
        if (ModelCancelled(cancel)) return;
        const Node& x = N[dirs[d]];
        std::sort(K + x.first, K + x.first + x.count, [&](uint32_t a, uint32_t b) {
            if (N[a].alloc != N[b].alloc) return N[a].alloc > N[b].alloc;
            return N[a].size > N[b].size;
        });
    });
    if (ModelCancelled(cancel)) return nullptr;
    // extensions: parallel local tables keyed by 64-bit hash
    unsigned T = std::max(1u, std::min(32u, std::thread::hardware_concurrency()));
    struct LocalExt { std::unordered_map<uint64_t, uint32_t> map; std::vector<ExtInfo> list; std::vector<uint64_t> keys; };
    std::vector<LocalExt> le(T);
    size_t per = (order.size() + T - 1) / T;
    const wchar_t* NM = m->names.data();
    ParallelFor(T, [&](size_t t) {
        auto& L = le[t];
        size_t a = t * per, e = std::min(order.size(), a + per);
        for (size_t q = a; q < e; q++) {
            if ((q & 4095) == 0 && ModelCancelled(cancel)) return;
            uint32_t i = order[q];
            Node& x = N[i];
            if (x.flags & NF_DIR) { x.ext = NONE; continue; }
            const wchar_t* s = NM + x.nameOff; int len = x.nameLen;
            wchar_t buf[17]; const int el = ExtOf(s, len, buf);
            uint64_t h = 1469598103934665603ull;
            for (int k = 0; k < el; k++) h = (h ^ buf[k]) * 1099511628211ull;
            auto it = L.map.find(h);
            uint32_t id;
            if (it == L.map.end()) {
                id = (uint32_t)L.list.size();
                L.map.emplace(h, id);
                ExtInfo ei; ei.name.assign(buf, el);
                L.list.push_back(std::move(ei)); L.keys.push_back(h);
            } else id = it->second;
            auto& ei = L.list[id];
            ei.size += x.size; ei.alloc += x.alloc; ei.files++;
            x.ext = id;  // local id, remapped below
        }
    });
    if (ModelCancelled(cancel)) return nullptr;
    std::unordered_map<uint64_t, uint32_t> gmap;
    std::vector<ExtInfo> glist;
    std::vector<std::vector<uint32_t>> remap(T);
    for (unsigned t = 0; t < T; t++) {
        if (ModelCancelled(cancel)) return nullptr;
        auto& L = le[t];
        remap[t].resize(L.list.size());
        for (size_t j = 0; j < L.list.size(); j++) {
            if ((j & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
            auto it = gmap.find(L.keys[j]);
            uint32_t g;
            if (it == gmap.end()) { g = (uint32_t)glist.size(); gmap.emplace(L.keys[j], g); glist.push_back(L.list[j]); }
            else { g = it->second; auto& G = glist[g]; G.size += L.list[j].size; G.alloc += L.list[j].alloc; G.files += L.list[j].files; }
            remap[t][j] = g;
        }
    }
    std::vector<uint32_t> rank(glist.size());
    for (size_t j = 0; j < rank.size(); j++) rank[j] = (uint32_t)j;
    std::sort(rank.begin(), rank.end(), [&](uint32_t a, uint32_t b) { return glist[a].alloc > glist[b].alloc; });
    if (ModelCancelled(cancel)) return nullptr;
    std::vector<uint32_t> pos(glist.size());
    for (size_t j = 0; j < rank.size(); j++) pos[rank[j]] = (uint32_t)j;
    m->exts.resize(glist.size());
    for (size_t j = 0; j < rank.size(); j++) {
        if ((j & 4095) == 0 && ModelCancelled(cancel)) return nullptr;
        m->exts[j] = std::move(glist[rank[j]]);
        m->exts[j].color = ExtColor(j, m->exts[j].name);
    }
    ParallelFor(T, [&](size_t t) {
        size_t a = t * per, e = std::min(order.size(), a + per);
        for (size_t q = a; q < e; q++) {
            if ((q & 4095) == 0 && ModelCancelled(cancel)) return;
            Node& x = N[order[q]];
            if (x.ext != NONE) x.ext = pos[remap[t][x.ext]];
        }
    });
    if (ModelCancelled(cancel)) return nullptr;
    std::vector<uint32_t>().swap(dirs);
    if (order.size() == total) Tidy(*m, order, cancel);
    if (ModelCancelled(cancel)) return nullptr;
    m->buildSeconds = NowSec() - t0;
    return m;
}
