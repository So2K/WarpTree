// Actual application completion/input paths with an owned hidden window.
#include "../src/views.h"
#include <cstdio>
#include <memory>
#include <filesystem>
#include <future>

static HWND WINAPI QuietCapture(HWND) { return nullptr; }
static BOOL WINAPI QuietRelease() { return TRUE; }
static SHORT WINAPI QuietKey(int) { return 0; }
static HCURSOR WINAPI QuietCursor(HCURSOR) { return nullptr; }
#define SetCapture QuietCapture
#define ReleaseCapture QuietRelease
#define GetKeyState QuietKey
#define SetCursor QuietCursor
#define wWinMain InactiveResponsivenessEntry
#include "../src/app.cpp"
#undef wWinMain
#undef SetCursor
#undef GetKeyState
#undef ReleaseCapture
#undef SetCapture

#ifdef WT_RESPONSE_BASELINE
class LegacyApp : public App {
public:
    void BuildAllFiles();
    void OnModel(Model* model);
};
#include "../build/responsiveness-tests/legacy_methods.inc"
using TestApp = LegacyApp;
#else
using TestApp = App;
#endif

static int checks = 0, failures = 0;
static void Check(bool ok, const char* label) {
    ++checks; if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
}
static std::shared_ptr<VolScan> ScanFixture(const wchar_t* file) {
    auto scan = std::make_shared<VolScan>(); scan->root = L"X:\\Fixture";
    auto add = [&](const wchar_t* name, uint32_t parent, bool dir) {
        Node node{}; node.parent = parent; node.flags = NF_LIVE | (dir ? NF_DIR : 0); node.ext = NONE;
        node.nameOff = (uint32_t)scan->names.size(); node.nameLen = (uint16_t)wcslen(name);
        scan->names.insert(scan->names.end(), name, name + node.nameLen);
        node.size = node.alloc = dir ? 0 : 4096;
        scan->nodes.push_back(node);
    };
    add(L"X:\\Fixture", NONE, true); scan->nodes[0].flags |= NF_VOLROOT;
    add(file, 0, false); return scan;
}
static std::unique_ptr<Model> Fixture(const wchar_t* file) { return BuildModel({ScanFixture(file)}); }
static void Initialize(App& app) {
    app.testRun = true; app.demoMode = true; app.modelGen = 3;
    app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"WarpTree responsiveness fixture",
        WS_OVERLAPPED, -32000, -32000, 1100, 700, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    app.model = Fixture(L"old.bin"); app.expanded.assign(app.model->n.size(), 0);
    app.sel = app.model->vols[0].node; app.rcList = RC(0, 0, 420, 400); app.BuildRows();
}
static void Finish(App& app) {
    app.filesCancel = true;
    if (app.filesThread.joinable()) app.filesThread.join();
    app.StopSearch();
    for (auto& job : app.jobs) if (job->th.joinable()) job->th.join();
    app.diskRefresh.Stop();
    MSG message{};
    while (PeekMessageW(&message, app.hwnd, 0, 0, PM_REMOVE)) {
        if (message.message == WM_FILESREADY) delete reinterpret_cast<std::pair<uint64_t, std::vector<uint32_t>>*>(message.lParam);
        else if (message.message == WM_MODELREADY) delete reinterpret_cast<Model*>(message.lParam);
    }
    DestroyWindow(app.hwnd);
}
struct BusyFiles {
    App& app;
    HANDLE gate = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    explicit BusyFiles(App& value) : app(value) {
        app.filesDone = false; app.filesCancel = false;
        app.filesThread = std::thread([this] { WaitForSingleObject(gate, 5000); app.filesDone = true; });
    }
    void Release() { SetEvent(gate); if (app.filesThread.joinable()) app.filesThread.join(); }
    ~BusyFiles() { Release(); CloseHandle(gate); }
};
static void BlockingContracts() {
    {
        TestApp app; Initialize(app); BusyFiles busy(app);
        app.BuildAllFiles();
        Check(!app.filesDone.load(), "opening Files returns while the existing sort is still pending");
        busy.Release(); Finish(app);
    }
    {
        TestApp app; Initialize(app); BusyFiles busy(app);
        Model* previous = app.model.get(); auto incoming = Fixture(L"new.bin");
        app.building = true; app.buildCancel = std::make_shared<std::atomic<bool>>(false);
        app.OnModel(incoming.release());
        Check(!app.filesDone.load() && app.model.get() == previous,
              "model completion defers replacement while the old model is still being read");
#ifndef WT_RESPONSE_BASELINE
        Check(app.pendingModel && app.filesCancel.load(), "deferred model is retained and old file work is asked to stop");
        busy.Release(); app.BackgroundTick();
        Check(app.model.get() != previous && app.modelGen == 4 && !app.pendingModel,
              "background completion adopts exactly one deferred model after readers finish");
#endif
        busy.Release(); Finish(app);
    }
}
#ifndef WT_RESPONSE_BASELINE
static void CancellationContracts() {
    {
        App app; Initialize(app); BusyFiles busy(app);
        Model* previous = app.model.get();
        auto job = std::make_unique<Job>(); Job* original = job.get();
        job->target = L"X:\\Fixture"; app.jobs.push_back(std::move(job));
        app.building = true; app.buildCancel = std::make_shared<std::atomic<bool>>(false);
        auto token = app.buildCancel; app.pendingScans.push_back(ScanFixture(L"unfinished.bin"));
        app.CancelWork();
        Check(original->cancel.load() && token->load() && app.filesCancel.load(), "cancel requests stop for scan, model build and file work");
        Check(app.jobs.size() == 1 && app.jobs[0].get() == original && app.model.get() == previous && !app.filesDone.load(),
              "cancel keeps running job and displayed model alive without joining the busy reader");
        Check(app.pendingScans.empty(), "cancel cannot later publish queued unfinished scans");
        busy.Release(); Finish(app);
    }
    {
        App app; Initialize(app);
        auto job = std::make_unique<Job>(); Job* original = job.get(); app.jobs.push_back(std::move(job));
        app.filterFocus = true; app.OnKey(VK_ESCAPE);
        Check(original->cancel.load(), "Escape cancels scan work even while the filename filter has focus");
        Finish(app);
    }
    {
        App app; Initialize(app); Model* previous = app.model.get();
        auto job = std::make_unique<Job>(); job->target = L"X:\\Fixture"; job->res = ScanFixture(L"cancelled.bin");
        job->cancel = true; job->done = true; job->th = std::thread([] {}); app.jobs.push_back(std::move(job));
        app.OnScanDone();
        Check(app.jobs.empty() && app.pendingScans.empty() && !app.building && app.model.get() == previous,
              "completed cancelled scan result is discarded and never replaces the visible model");
        Finish(app);
    }
    {
        App app; Initialize(app); Model* previous = app.model.get();
        app.building = true; app.buildCancel = std::make_shared<std::atomic<bool>>(false);
        app.OnModel(nullptr);
        Check(app.model.get() == previous && app.modelGen == 3 && !app.building,
              "cancelled builder's null completion retains the previous model");
        app.building = true; app.buildCancel = std::make_shared<std::atomic<bool>>(true);
        app.OnModel(Fixture(L"late.bin").release());
        Check(app.model.get() == previous && app.modelGen == 3 && !app.building,
              "late non-null result from cancelled build cannot replace the previous model");
        Finish(app);
    }
    {
        App app; Initialize(app); BusyFiles busy(app);
        app.filesGeneration = app.modelGen + 1; app.filesModelGeneration = app.modelGen;
        app.OnFilesReady(new std::pair<uint64_t, std::vector<uint32_t>>(app.modelGen, std::vector<uint32_t>{2}));
        Check(!app.filesDone.load() && app.allFiles.empty(),
              "late file-sort result from the same model cannot join or overwrite a newer pending sort");
        busy.Release(); Finish(app);
    }
    {
        App app; Initialize(app);
        app.fileRows = {2}; app.searchGen = 7; app.searchRunGen = app.searchOutGen = 7;
        app.searchOut.clear(); app.filterActive = true;
        app.CancelWork(); app.OnSearchDone();
        Check(app.fileRows == std::vector<uint32_t>{2} && !app.filterActive,
              "a search result queued before Escape cannot publish after cancellation");
        Finish(app);
    }
    {
        auto model = Fixture(L"mask.bin"); std::vector<uint32_t> files{2}; std::vector<uint64_t> masks;
        std::atomic<uint64_t> generation{2};
        Check(!BuildMasks(*model, files, masks, &generation, 1), "obsolete filename-mask generation stops before publication");
        std::atomic<bool> cancel{true};
        Check(!BuildMasks(*model, files, masks, nullptr, 0, &cancel), "cancelled background filename-mask work stops");
        masks.assign(3, 0);
        Check(!BuildMasks(*model, files, masks, nullptr, 0, &cancel) && masks.empty(),
              "cancelled mask output cannot masquerade as a complete cache on the next search");
        std::vector<uint32_t> manyFiles(1000000, 2); std::atomic<bool> entered{false}; cancel = false;
        auto maskWork = std::async(std::launch::async, [&] { entered = true; return BuildMasks(*model, manyFiles, masks, nullptr, 0, &cancel); });
        while (!entered.load()) std::this_thread::yield(); Sleep(1); cancel = true;
        const bool completeMasks = maskWork.get();
        std::printf("mask_completion complete=%d entries=%zu\n", completeMasks ? 1 : 0, masks.size());
        std::vector<uint64_t> expectedMask; BuildMasks(*model, files, expectedMask);
        Check((!completeMasks && masks.empty()) || (completeMasks && masks.size() == manyFiles.size() &&
              std::all_of(masks.begin(), masks.end(), [&](uint64_t value) { return value == expectedMask[0]; })),
              "filename-mask completion is either fully valid or fully discarded after cancellation");
        VolScan scan; std::atomic<uint64_t> progress{0};
        Check(!ScanWalk(L"X:\\never-read", scan, &progress, 1, &cancel) && progress.load() == 0,
              "pre-cancelled folder walk stops without inspecting a filesystem path");
        std::wstring error;
        Check(!ScanVolumeMft(L'?', scan, &progress, error, &cancel) && progress.load() == 0,
              "pre-cancelled MFT scan stops before opening any volume");
    }
}
static void WalkCancellation() {
    const auto parent = std::filesystem::absolute(L"build/responsiveness-tests").lexically_normal();
    const auto root = parent / (L"walk-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    if (root.parent_path() != parent || !std::filesystem::create_directory(root)) {
        Check(false, "owned walk fixture has a new bounded directory"); return;
    }
    std::vector<std::wstring> createdFiles, createdDirs;
    bool created = true;
    for (unsigned d = 0; d < 512 && created; ++d) {
        auto dir = root / std::to_wstring(d);
        created = CreateDirectoryW(dir.c_str(), nullptr) != FALSE;
        if (!created) break;
        createdDirs.push_back(dir.wstring());
        for (unsigned f = 0; f < 2; ++f) {
            auto file = dir / (std::to_wstring(f) + L".bin");
            HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, 0, nullptr);
            if (handle == INVALID_HANDLE_VALUE) { created = false; break; }
            CloseHandle(handle); createdFiles.push_back(file.wstring());
        }
    }
    Check(created, "owned walk cancellation fixture contains generated empty files only");
    if (created) {
        std::atomic<bool> cancel{false}; std::atomic<uint64_t> progress{0}; VolScan scan;
        bool active = false, completeWalk = true;
        for (int attempt = 0; attempt < 20 && !active; ++attempt) {  // on a busy PC the short walk may end before the cancel arrives
        cancel = false; progress = 0; scan = VolScan{};
        auto walk = std::async(std::launch::async, [&] { return ScanWalk(root.wstring(), scan, &progress, 1, &cancel); });
        const double end = NowSec() + 5;
        while (progress.load() == 0 && walk.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && NowSec() < end) std::this_thread::yield();
        active = progress.load() > 0 && walk.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready;
        cancel = true;
        completeWalk = walk.get();
        if (completeWalk) active = false;
        }
        Check(active && !completeWalk && scan.nodes.empty(), "folder walk cancels after enumeration begins and publishes no partial scan");
        cancel = false; VolScan complete;
        Check(ScanWalk(root.wstring(), complete, &progress, 1, &cancel) && complete.nodes.size() == createdFiles.size() + createdDirs.size() + 1,
              "the same owned folder still scans completely after cancellation");
    }
    bool removed = true;
    for (const auto& file : createdFiles) removed = DeleteFileW(file.c_str()) != FALSE && removed;
    for (const auto& dir : createdDirs) removed = RemoveDirectoryW(dir.c_str()) != FALSE && removed;
    removed = RemoveDirectoryW(root.c_str()) != FALSE && removed;
    Check(removed, "cleanup removes only explicitly recorded generated fixture paths");
}
#endif
int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HWND foreground = GetForegroundWindow();
    BlockingContracts();
#ifndef WT_RESPONSE_BASELINE
    CancellationContracts();
    WalkCancellation();
#endif
    Check([] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }(), "hidden responsiveness tests preserve the foreground window");
    CoUninitialize(); std::printf("%d assertions, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
