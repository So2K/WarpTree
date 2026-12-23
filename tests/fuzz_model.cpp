// Coverage guided fuzzing of the tree: any set of parents, then any order of live changes. Totals must always add up.
// The same input also goes through the reader of GitHub's answer.
#include "../src/model.h"
#include <cstdio>
#include <cstdlib>
static void Must(bool good, const char* what) { if (!good) { fprintf(stderr, "BROKEN: %s\n", what); abort(); } }
static void Whole(const Model& m) {
    std::vector<uint8_t> seen(m.n.size());
    std::vector<uint32_t> st{0}; uint64_t live = 0;
    while (!st.empty()) {
        const uint32_t i = st.back(); st.pop_back();
        Must(i < m.n.size() && !seen[i], "every item is reached once"); seen[i] = 1;
        if (i) { live++; m.Path(i); m.Dominant(i); m.VolumeOf(i); }
        if (!m.IsDir(i) && i) continue;
        uint64_t size = 0, alloc = 0, files = 0, folders = 0; uint64_t last = ~0ull;
        const uint32_t* k = m.Kids(i);
        for (uint32_t c = 0; c < m.n[i].count; c++) {
            const Node& x = m.n[k[c]]; if (!m.Live(k[c])) continue;
            Must(x.parent == i, "a child knows its folder"); Must(x.alloc <= last, "children stand by size"); last = x.alloc;
            size += x.size; alloc += x.alloc; files += x.files; folders += x.folders + (m.IsDir(k[c]) && i ? 1 : 0); st.push_back(k[c]);
        }
        Must(size == m.n[i].size && alloc == m.n[i].alloc && files == m.n[i].files, "a folder weighs what lies in it");
        if (i) Must(folders == m.n[i].folders, "a folder counts its folders");
    }
    Must(live + 1 == m.liveNodes, "the number of live items");  // and This PC
}
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t n) {
    { UpdateInfo u; ParseRelease(std::string((const char*)p, n), "0.1.0", u); }
    if (n < 4) return 0;
    auto s = std::make_shared<VolScan>(); s->root = L"Z:\\"; s->rootIdx = 0;
    const uint32_t count = 2 + p[0] % 60; p++; n--;
    auto next = [&] { if (!n) return 0; n--; return (int)*p++; };
    for (uint32_t i = 0; i < count; i++) {
        Node x{}; const int f = next(); x.parent = i ? next() % count : NONE; x.flags = !i || f & 3 ? NF_LIVE : 0; const bool dir = !i || (f & 12) == 0;
        if (dir) x.flags |= NF_DIR; else { x.size = next() * 1000; x.alloc = next() * 4096; }
        x.nameOff = (uint32_t)s->names.size(); x.nameLen = (uint16_t)(1 + f % 9); for (int c = 0; c < x.nameLen; c++) s->names.push_back(c == f % 5 ? L'.' : wchar_t(L'a' + (f + c) % 26));
        s->nodes.push_back(x);
    }
    for (uint32_t i = 1; i < count; i++) if (!(s->nodes[s->nodes[i].parent].flags & NF_DIR)) s->nodes[i].parent = 0;
    auto m = BuildModel({s}); if (!m || m->vols.empty()) return 0;
    Whole(*m);
    while (n >= 3) {
        const int op = next(), a = next() | next() << 8; const uint32_t i = 1 + a % (uint32_t)(m->n.size() - 1);
        if (!m->Live(i)) continue;
        switch (op % 4) {
        case 0: if (i != m->vols[0].node) m->Remove(i, true); break;
        case 1: m->Resize(i, next() * 7, next() * 4096, 5); break;
        case 2: if (m->IsDir(i)) m->Add(i, L"new.bin", NF_LIVE, next() * 5, next() * 4096, 9); break;
        case 3: if (m->IsDir(i)) m->Add(i, L"folder", NF_LIVE | NF_DIR, 0, 0, 9); break;
        }
        Whole(*m);
    }
    auto again = ExtractScan(*m, 0);
    if (again) { const uint64_t was = m->n[0].alloc; auto b = BuildModel({again}); Must(b && b->n[0].alloc == was, "taken out and built again it weighs the same"); Whole(*b); }
    return 0;
}
