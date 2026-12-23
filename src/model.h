#pragma once
#include "common.h"
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <unordered_map>

// Test builds (WT_RACES) stop at once when the tree is changed while a background thread reads it.
#ifdef WT_RACES
inline std::atomic<int> g_treeReaders{0};
struct TreeReader { TreeReader() { g_treeReaders++; } ~TreeReader() { g_treeReaders--; } };
#define WT_READS_TREE TreeReader treeReader_
#define WT_CHANGES_TREE do { if (g_treeReaders.load()) { fprintf(stderr, "RACE: %s:%d changes the tree while a thread reads it\n", __FILE__, __LINE__); fflush(stderr); abort(); } } while (0)
#else
#define WT_READS_TREE (void)0
#define WT_CHANGES_TREE (void)0
#endif

struct ExtInfo {
    std::wstring name;   // lower-case, without dot; empty = no extension
    uint64_t size = 0, alloc = 0;
    uint32_t files = 0;
    uint32_t color = 0x808080;
    std::wstring type;   // shell type name (filled lazily)
    bool typeAsked = false;
};

struct VolInfo {
    std::wstring root, label, fs;
    uint64_t total = 0, freeBytes = 0;
    bool mft = false;
    double seconds = 0;
    uint32_t node = 0;      // model index of the volume root
    uint32_t offset = 0;    // first model index of this volume
};

struct Model {
    std::vector<Node> n;
    std::vector<wchar_t> names;
    std::vector<uint32_t> kids;
    std::vector<ExtInfo> exts;
    std::vector<VolInfo> vols;
    uint64_t liveNodes = 0;
    double buildSeconds = 0;
    uint32_t built = 0;     // nodes from here on were added live, after the build (0: none tracked)

    std::wstring_view Name(uint32_t i) const { return {names.data() + n[i].nameOff, n[i].nameLen}; }
    std::wstring Path(uint32_t i) const;
    bool Live(uint32_t i) const { return (n[i].flags & (NF_LIVE | NF_DELETED)) == NF_LIVE; }
    bool IsDir(uint32_t i) const { return (n[i].flags & NF_DIR) != 0; }
    // How much room an item gets on the maps: its size on disk, but a drive beside much bigger ones never shrinks to a
    // speck (at least 1/40 of everything). Room is the sum over the children. The numbers shown stay the real ones.
    uint64_t Share(uint32_t i) const { return i && n[i].parent == 0 ? std::max<uint64_t>(+n[i].alloc, n[0].alloc / 40) : n[i].alloc; }
    uint64_t Room(uint32_t i) const {
        if (i) return n[i].alloc;
        uint64_t all = 0;
        for (uint32_t j = 0; j < n[0].count; j++) if (const uint32_t c = Kids(0)[j]; Live(c)) all += Share(c);
        return all;
    }
    const uint32_t* Kids(uint32_t i) const { return kids.data() + n[i].first; }
    int VolumeOf(uint32_t i) const;
    void Warm() const;
    uint32_t Dominant(uint32_t i) const;  // first file down the largest-child chain
    // Mark i deleted and subtract its totals from all ancestors and from ext stats.
    void Remove(uint32_t i, bool resort = true);
    void Reposition(uint32_t i);  // move i (and its ancestors) back into size order among siblings
    // Live changes seen on disk after the scan.
    uint32_t Add(uint32_t parent, std::wstring_view name, uint16_t flags, uint64_t size, uint64_t alloc, uint32_t mtime);
    void Resize(uint32_t i, uint64_t size, uint64_t alloc, uint32_t mtime);
private:
    uint32_t ExtId(std::wstring_view name);
    std::unordered_map<std::wstring, uint32_t> extIndex;
    std::unordered_map<uint32_t, uint32_t> kidRoom;  // capacity of child lists that were moved to the end of kids
};

// Build the merged model; node 0 is the virtual "This PC" root.
std::unique_ptr<Model> BuildModel(std::vector<std::shared_ptr<VolScan>> scans, const std::atomic<bool>* cancel = nullptr);
std::shared_ptr<VolScan> ExtractScan(const Model& m, int vol, const std::atomic<bool>* cancel = nullptr);
uint32_t ExtColor(size_t rank, const std::wstring& name);
