// Name search over the in-memory index: case folding inline (Latin + Cyrillic), several terms
// (all must match), "*.ext" by type id, parallel over all cores, cancellable at any moment.
#include "model.h"

static inline wchar_t Fold(wchar_t c) {
    if ((unsigned)(c - L'A') < 26u) return (wchar_t)(c + 32);
    if (c < 0xC0) return c;
    if ((unsigned)(c - 0x410) < 32u) return (wchar_t)(c + 32);           // Russian
    if ((unsigned)(c - 0x400) < 16u) return (wchar_t)(c + 80);           // Ё Є І Ї Ў ... -> ё є і ї ў
    if (c == 0x490) return 0x491;                                        // Ґ
    if ((unsigned)(c - 0xC0) < 31u && c != 0xD7) return (wchar_t)(c + 32);  // Latin-1 accented
    if ((unsigned)(c - 0x391) < 25u && c != 0x3A2) return (wchar_t)(c + 32); // Greek
    return c;
}

// 64-bit signature of a name: bits 0..31 = which characters occur, bits 32..63 = which character
// pairs occur (hashed). A name can only contain the query if it has every bit the query has, so a
// single AND rejects almost every file without touching its name.
static inline int CharBit(wchar_t c) {
    if ((unsigned)(c - L'a') < 26u) return c - L'a';
    if ((unsigned)(c - L'0') < 10u) return 26;
    if ((unsigned)(c - 0x430) < 32u || c == 0x451) return 27 + (c & 3);
    return 31;
}
static inline int PairBit(wchar_t a, wchar_t b) { return 32 + (int)((((uint32_t)a * 31u + (uint32_t)b) * 2654435761u) >> 27); }

uint64_t NameMask(const wchar_t* s, int n) {
    uint64_t m = 0;
    wchar_t prev = 0;
    for (int i = 0; i < n; i++) {
        wchar_t c = Fold(s[i]);
        m |= 1ull << CharBit(c);
        if (i) m |= 1ull << PairBit(prev, c);
        prev = c;
    }
    return m;
}

bool BuildMasks(const Model& m, const std::vector<uint32_t>& files, std::vector<uint64_t>& out,
                const std::atomic<uint64_t>* gen, uint64_t myGen, const std::atomic<bool>* cancel) {
    auto cancelled = [&] { return (gen && gen->load(std::memory_order_relaxed) != myGen) ||
                                 (cancel && cancel->load(std::memory_order_relaxed)); };
    if (cancelled()) { out.clear(); return false; }
    out.resize(files.size());
    size_t n = files.size(), B = 65536;
    ParallelFor((n + B - 1) / B, [&](size_t b) {
        for (size_t k = b * B, e = std::min(n, k + B); k < e; k++) {
            if ((k & 255) == 0 && cancelled()) return;
            const Node& x = m.n[files[k]];
            out[k] = NameMask(m.names.data() + x.nameOff, x.nameLen);
        }
    });
    if (cancelled()) { out.clear(); return false; }
    return true;
}

struct SearchQuery {
    std::vector<std::wstring> terms;  // folded
    uint32_t extId = NONE;
    bool hasExt = false;
    bool impossible = false;          // e.g. an extension nobody has
};

SearchQuery ParseQuery(const Model& m, const std::wstring& q) {
    SearchQuery r;
    size_t p = 0;
    while (p < q.size()) {
        while (p < q.size() && q[p] == L' ') p++;
        size_t e = q.find(L' ', p);
        if (e == std::wstring::npos) e = q.size();
        if (e > p) {
            std::wstring t = q.substr(p, e - p);
            for (auto& c : t) c = Fold(c);
            if (t.size() > 2 && t[0] == L'*' && t[1] == L'.') {
                std::wstring ext = t.substr(2);
                r.hasExt = true; r.extId = NONE;
                for (size_t k = 0; k < m.exts.size(); k++) if (m.exts[k].name == ext) { r.extId = (uint32_t)k; break; }
                if (r.extId == NONE) r.impossible = true;
            } else r.terms.push_back(t);
        }
        p = e;
    }
    return r;
}

// True when every result of `nq` is also a result of `oq`, so the new search may run inside the old results.
bool QueryRefines(const std::wstring& nq, const std::wstring& oq, const Model& m) {
    if (oq.empty()) return false;
    SearchQuery a = ParseQuery(m, nq), b = ParseQuery(m, oq);
    if (b.hasExt && (!a.hasExt || a.extId != b.extId)) return false;
    for (auto& ot : b.terms) {
        bool covered = false;
        for (auto& nt : a.terms) if (nt.find(ot) != std::wstring::npos) { covered = true; break; }
        if (!covered) return false;
    }
    return true;
}

static inline bool Contains(const wchar_t* s, int n, const std::wstring& q) {
    int m = (int)q.size();
    if (m > n) return false;
    const wchar_t* qq = q.data();
    wchar_t q0 = qq[0];
    for (int i = 0, last = n - m; i <= last; i++) {
        if (Fold(s[i]) != q0) continue;
        int j = 1;
        while (j < m && Fold(s[i + j]) == qq[j]) j++;
        if (j == m) return true;
    }
    return false;
}

bool RunSearch(const Model& m, const uint32_t* src, size_t n, const SearchQuery& q,
               const std::atomic<uint64_t>& gen, uint64_t myGen, std::vector<uint32_t>& out, const uint64_t* masks) {
    out.clear();
    if (q.impossible) return true;
    uint64_t qm = 0;
    for (auto& t : q.terms) qm |= NameMask(t.data(), (int)t.size());
    unsigned T = std::max(1u, std::min(32u, std::thread::hardware_concurrency()));
    const size_t BLOCK = 16384;
    size_t nb = (n + BLOCK - 1) / BLOCK;
    std::vector<std::vector<uint32_t>> parts(nb);
    std::atomic<size_t> next{0};
    std::atomic<bool> cancelled{false};
    const Node* N = m.n.data();
    const wchar_t* NM = m.names.data();
    auto work = [&] {
        size_t b;
        try { while ((b = next.fetch_add(1)) < nb) {
            if (gen.load(std::memory_order_relaxed) != myGen) { cancelled = true; return; }
            auto& v = parts[b];
            size_t a = b * BLOCK, e = std::min(n, a + BLOCK);
            for (size_t k = a; k < e; k++) {
                if (masks && (masks[k] & qm) != qm) continue;  // cannot contain the query
                uint32_t i = src[k];
                const Node& x = N[i];
                if ((x.flags & (NF_LIVE | NF_DELETED)) != NF_LIVE) continue;
                if (q.hasExt && x.ext != q.extId) continue;
                bool ok = true;
                for (auto& t : q.terms) if (!Contains(NM + x.nameOff, x.nameLen, t)) { ok = false; break; }
                if (ok) v.push_back(i);
            }
        } } catch (...) { cancelled = true; }  // out of memory
    };
    std::vector<std::thread> ws;
    try { for (unsigned t = 1; t < T; t++) ws.emplace_back(work); } catch (...) {}  // fewer threads are fine too
    work();
    for (auto& w : ws) w.join();
    if (cancelled) return false;
    size_t tot = 0; for (auto& p : parts) tot += p.size();
    out.reserve(tot);
    for (auto& p : parts) out.insert(out.end(), p.begin(), p.end());  // blocks keep the source order (biggest first)
    return true;
}
