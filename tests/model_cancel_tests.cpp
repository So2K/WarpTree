#include "../src/model.h"
#include <chrono>
#include <cstdio>
#include <future>

extern std::atomic<const wchar_t*> g_pcName;
#ifdef WT_MODEL_BASELINE
std::unique_ptr<Model> BuildModel(std::vector<std::shared_ptr<VolScan>> scans);
std::shared_ptr<VolScan> ExtractScan(const Model& m, int vol);
#endif

static int checks = 0, failures = 0;
static void Check(bool good, const char* label) {
    ++checks; if (!good) ++failures;
    std::printf("%s %s\n", good ? "PASS" : "FAIL", label);
}
static std::unique_ptr<Model> Build(std::vector<std::shared_ptr<VolScan>> scans, const std::atomic<bool>* cancel = nullptr) {
#ifdef WT_MODEL_BASELINE
    (void)cancel;
    using Old = std::unique_ptr<Model>(*)(std::vector<std::shared_ptr<VolScan>>);
    Old old = &BuildModel; return old(std::move(scans));
#else
    return BuildModel(std::move(scans), cancel);
#endif
}
static std::shared_ptr<VolScan> Extract(const Model& model, int vol, const std::atomic<bool>* cancel = nullptr) {
#ifdef WT_MODEL_BASELINE
    (void)cancel;
    using Old = std::shared_ptr<VolScan>(*)(const Model&, int);
    Old old = &ExtractScan; return old(model, vol);
#else
    return ExtractScan(model, vol, cancel);
#endif
}
static uint32_t Add(VolScan& scan, uint32_t parent, const wchar_t* name, bool dir, uint64_t size = 0, uint64_t alloc = 0) {
    Node node{}; node.parent = parent; node.nameOff = (uint32_t)scan.names.size(); node.nameLen = (uint16_t)wcslen(name);
    node.flags = NF_LIVE | (dir ? NF_DIR : 0); node.ext = NONE; node.size = size; node.alloc = alloc;
    node.mtime = 100 + (uint32_t)scan.nodes.size();
    scan.names.insert(scan.names.end(), name, name + node.nameLen);
    scan.nodes.push_back(node); return (uint32_t)scan.nodes.size() - 1;
}
static std::shared_ptr<VolScan> Fixture() {
    auto scan = std::make_shared<VolScan>(); scan->root = L"X:\\Fixture"; scan->total = 1000000; scan->freeBytes = 700000;
    const uint32_t root = Add(*scan, NONE, L"X:\\Fixture", true); scan->nodes[root].flags |= NF_VOLROOT;
    const uint32_t a = Add(*scan, root, L"alpha", true), b = Add(*scan, root, L"beta", true);
    Add(*scan, a, L"one.PNG", false, 100, 128); Add(*scan, a, L"two.bin", false, 200, 256);
    Add(*scan, b, L"three.png", false, 300, 384); Add(*scan, root, L"four.bin", false, 400, 512);
    uint32_t dead = Add(*scan, b, L"deleted.txt", false, 9999, 12288); scan->nodes[dead].flags |= NF_DELETED;
    return scan;
}
static uint64_t Hash(const void* data, size_t size, uint64_t value = 1469598103934665603ull) {
    auto bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) value = (value ^ bytes[i]) * 1099511628211ull;
    return value;
}
static uint64_t Signature(const Model& model) {
    uint64_t value = Hash(model.n.data(), model.n.size() * sizeof(Node));
    value = Hash(model.names.data(), model.names.size() * sizeof(wchar_t), value);
    value = Hash(model.kids.data(), model.kids.size() * sizeof(uint32_t), value);
    for (const auto& ext : model.exts) {
        value = Hash(ext.name.data(), ext.name.size() * sizeof(wchar_t), value);
        value = Hash(&ext.size, sizeof(ext.size), value); value = Hash(&ext.alloc, sizeof(ext.alloc), value);
        value = Hash(&ext.files, sizeof(ext.files), value); value = Hash(&ext.color, sizeof(ext.color), value);
    }
    return value;
}
static std::shared_ptr<VolScan> LargeScan(size_t count) {
    auto scan = std::make_shared<VolScan>(); scan->root = L"X:\\Synthetic";
    Add(*scan, NONE, L"X:\\Synthetic", true); scan->nodes[0].flags |= NF_VOLROOT;
    const uint32_t name = (uint32_t)scan->names.size(); const wchar_t* file = L"entry.bin";
    scan->names.insert(scan->names.end(), file, file + 9); scan->nodes.resize(count + 1);
    for (size_t i = 1; i <= count; ++i) {
        Node& n = scan->nodes[i]; n.parent = 0; n.flags = NF_LIVE; n.ext = NONE;
        n.nameOff = name; n.nameLen = 9; n.size = n.alloc = (count - i + 1) * 4096;
    }
    return scan;
}
static Model LargeModel(size_t count) {
    Model model; model.n.resize(count + 2); model.names = {L'X', L':', L'\\', L'f', L'.', L'b', L'i', L'n'};
    model.n[0].parent = NONE; model.n[0].flags = NF_LIVE | NF_DIR; model.n[0].count = 1;
    model.n[1].parent = 0; model.n[1].flags = NF_LIVE | NF_DIR | NF_VOLROOT; model.n[1].first = 1;
    model.n[1].count = (uint32_t)count; model.n[1].nameLen = 3; model.kids.resize(count + 1); model.kids[0] = 1;
    for (size_t i = 2; i < model.n.size(); ++i) {
        Node& n = model.n[i]; n.parent = 1; n.flags = NF_LIVE; n.ext = NONE; n.nameOff = 3; n.nameLen = 5;
        n.size = n.alloc = i; model.kids[i - 1] = (uint32_t)i;
    }
    VolInfo volume; volume.root = L"X:\\"; volume.node = volume.offset = 1; model.vols.push_back(volume);
    return model;
}
template<class F> static bool CancelOnce(F&& action, double& elapsedMs) {
    std::atomic<bool> cancel{false}, entered{false};
    auto result = std::async(std::launch::async, [&] {
        entered.store(true, std::memory_order_release);
        return !action(cancel);
    });
    while (!entered.load(std::memory_order_acquire)) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const auto begin = std::chrono::steady_clock::now(); cancel = true;
    const bool finished = result.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    const bool cancelled = result.get();
    elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    return finished && cancelled;
}
// On a busy PC the work may be over before the cancel arrives: then once more.
template<class F> static bool CancelInFlight(F&& action, double& elapsedMs) {
    for (int i = 0; i < 8; i++) if (CancelOnce(action, elapsedMs)) return elapsedMs < 5000;
    return false;
}
int main() {
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    SetProcessAffinityMask(GetCurrentProcess(), 15);
    g_pcName = L"This PC";
    auto scan = Fixture(); const auto sourceNodes = scan->nodes; const auto sourceNames = scan->names;
    auto normal = Build({scan});
    Check(normal && normal->n.size() == 8 && normal->liveNodes == 8, "complete build keeps every live node and drops deleted MFT records");
    Check(normal && normal->n[0].size == 1000 && normal->n[0].alloc == 1280 && normal->n[0].files == 4 && normal->n[0].folders == 3,
          "complete build preserves logical/allocated totals and subtree counts");
    Check(normal && normal->exts.size() == 2 && normal->exts[0].name == L"bin" && normal->exts[0].size == 600 && normal->exts[0].alloc == 768 && normal->exts[0].files == 2,
          "extension aggregation and descending allocated rank are unchanged");
    uint32_t png = 0; for (uint32_t i = 1; normal && i < normal->n.size(); i++) if (normal->Name(i) == L"one.PNG") png = i;
    bool tidy = normal != nullptr;  // the children of a folder lie side by side, the biggest first, behind their folder
    if (normal) for (uint32_t i = 1; i < normal->n.size(); i++) { const Node& q = normal->n[i]; for (uint32_t j = 0; j < q.count; j++) { const uint32_t c = normal->Kids(i)[j]; tidy &= c == normal->Kids(i)[0] + j && c > i && normal->n[c].parent == i && (!j || normal->n[c].alloc <= normal->n[c - 1].alloc); } }
    Check(tidy, "the index is in reading order");
    Check(normal && normal->Path(png) == L"X:\\Fixture\\alpha\\one.PNG", "complete model preserves names and parent paths");
    std::atomic<bool> noCancel{false}; auto tokenBuild = Build({scan}, &noCancel);
    Check(normal && tokenBuild && Signature(*normal) == Signature(*tokenBuild), "unused token is exactly equivalent to ordinary model build");
    std::printf("normal_signature=%016llx\n", (unsigned long long)Signature(*normal));
    std::atomic<bool> cancelled{true};
    Check(!Build({scan}, &cancelled), "pre-cancelled build publishes no model");
    Check(!Extract(*normal, 0, &cancelled), "pre-cancelled extraction publishes no scan");
    auto extracted = Extract(*normal, 0); auto rebuilt = Build({extracted});
    Check(extracted && rebuilt && normal->n[0].size == rebuilt->n[0].size && normal->n[0].alloc == rebuilt->n[0].alloc && normal->n[0].files == rebuilt->n[0].files,
          "ordinary extract/rebuild preserves complete totals");
    Check(scan->nodes.size() == sourceNodes.size() && scan->names == sourceNames &&
          std::memcmp(scan->nodes.data(), sourceNodes.data(), sourceNodes.size() * sizeof(Node)) == 0,
          "building and cancellation leave caller-owned scan data unchanged");
    const uint64_t free = normal->vols[0].freeBytes;
    uint32_t file = NONE; for (uint32_t i = 1; i < normal->n.size(); ++i) if (normal->Name(i) == L"one.PNG") file = i;
    normal->Remove(file);
    Check(!normal->Live(file) && normal->n[0].size == 900 && normal->n[0].alloc == 1152, "deletion removes the file and exact ancestor totals");
    Check(normal->liveNodes == 7, "file deletion reduces the displayed live-item count exactly once");
    Check(normal->vols[0].freeBytes == free, "removing indexed data never invents free capacity for a recycled or hard-linked file");
    normal->Remove(file);
    Check(normal->vols[0].freeBytes == free && normal->n[0].size == 900 && normal->liveNodes == 7, "repeated deletion cannot credit capacity or subtract twice");
    uint32_t folder = NONE; for (uint32_t i = 1; i < normal->n.size(); ++i) if (normal->Name(i) == L"alpha") folder = i;
    normal->Remove(folder);
    Check(normal->liveNodes == 5 && normal->n[0].files == 2 && normal->n[0].folders == 2 && normal->n[0].size == 700,
          "subtree deletion subtracts the remaining file and folder from live-item and ancestor counts");
    normal->Remove(folder);
    Check(normal->liveNodes == 5 && normal->n[0].size == 700, "repeated subtree deletion preserves counts");
    normal->Remove(0);
    Check(normal->Live(0) && normal->liveNodes == 5 && normal->n[0].size == 700, "virtual root cannot be removed or change live-item counts");
    double buildMs = 0, extractMs = 0;
    auto large = LargeScan(750000);
    Check(CancelInFlight([&](const auto& token) { return Build({large}, &token); }, buildMs), "in-flight large synthetic build cooperatively cancels without publishing a partial model");
    Model largeModel = LargeModel(750000); const auto oldSize = largeModel.n.size();
    Check(CancelInFlight([&](const auto& token) { return Extract(largeModel, 0, &token); }, extractMs), "in-flight large extraction cooperatively cancels without publishing a partial scan");
    Check(largeModel.n.size() == oldSize && largeModel.Live(2) && large->nodes.size() == 750001, "in-flight cancellation retains all prior caller-owned data");
    std::printf("cancel_observed_ms build=%.3f extract=%.3f\n", buildMs, extractMs);
    std::printf("%d assertions, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
