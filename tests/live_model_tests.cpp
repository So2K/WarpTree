// Real filesystem notifications and App model application, on owned files only.
#define main SelectionFixtureMain
#include "selection_tests.cpp"
#undef main

static bool Until(App& app, const std::function<bool()>& ready) {
    const double end = NowSec() + 5;
    while (!ready() && NowSec() < end) { app.OnDiskRefresh(); Sleep(10); }
    return ready();
}
static bool WriteOwned(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const char bytes[] = "synthetic WarpTree live-refresh fixture"; DWORD written = 0;
    bool ok = WriteFile(file, bytes, sizeof(bytes), &written, nullptr) && written == sizeof(bytes);
    CloseHandle(file); return ok;
}
int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HWND foreground = GetForegroundWindow();
    wchar_t temporary[MAX_PATH]; GetTempPathW(MAX_PATH, temporary);
    const std::wstring root = std::wstring(temporary) + L"warptree-live-model-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const std::wstring first = root + L"\\deleted.bin", second = root + L"\\reborn.bin", third = root + L"\\deferred.bin", fourth = root + L"\\restart.bin", side = root + L"-other";
    if (!CreateDirectoryW(root.c_str(), nullptr) || !CreateDirectoryW(side.c_str(), nullptr) || !WriteOwned(first) || !WriteOwned(second) || !WriteOwned(third) || !WriteOwned(fourth)) return 2;
    {
        App app;
        app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"WarpTree live fixture", WS_OVERLAPPED, -32000, -32000, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        VolScan scan; scan.root = root;
        Check(ScanWalk(root, scan, nullptr, 1), "owned filesystem fixture scans completely");
        app.model = BuildModel({std::make_shared<VolScan>(std::move(scan))});
        app.expanded.assign(app.model->n.size(), 1); app.BuildRows();
        app.allFiles = SortedFiles(*app.model); app.fileRows = app.allFiles;
        const uint32_t a = app.FindByPath(first), b = app.FindByPath(second), c = app.FindByPath(third), d = app.FindByPath(fourth);
        app.sel = a;
        app.bub.Reset(app.model->vols[0].node); app.rcMap = RC(0, 0, 800, 600); app.bub.FitAll(app.rcMap, true);
        Drive drive{}; drive.letter = towupper(root[0]); drive.type = DRIVE_FIXED; drive.freeBytes = 1;
        app.drives.push_back(drive);
        const std::wstring volume = root.substr(0, 3);
        Check(app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {root}, {volume}), "actual directory notification and capacity workers start");
        Check(Until(app, [&] { return app.drives[0].freeBytes > 1; }), "actual capacity replaces the stale drive-card value");
        Check(app.model->vols[0].freeBytes == app.drives[0].freeBytes && app.model->vols[0].total == app.drives[0].total,
              "drive card and model volume use the same actual capacity snapshot");
        Sleep(80);
        const uint64_t before = app.model->liveNodes;
        Check(DeleteFileW(first.c_str()) != FALSE, "only the generated external-delete file is removed");
        Check(Until(app, [&] { return !app.model->Live(a); }), "external deletion reaches the actual App model without manual rescan");
        Check(app.RowOf(a) < 0 && (app.SyncFiles(), true) && std::find(app.fileRows.begin(), app.fileRows.end(), a) == app.fileRows.end() && app.sel != a,
              "deleted file disappears from tree, Files list and selection");
        Check(app.model->liveNodes + 1 == before, "live item count updates exactly once");
        app.bub.Frame(*app.model, app.rcMap, NONE, app.sel, 0);
        Check(std::none_of(app.bub.drawn.begin(), app.bub.drawn.end(), [&](auto& item) { return item.node == a; }),
              "deleted file is absent from the regenerated bubble map");
        Check(DeleteFileW(second.c_str()) && WriteOwned(second), "owned delete-and-recreate event is staged");
        app.diskChanges.changes.push_back(DiskChange{second}); app.OnDiskRefresh();
        Check(app.model->Live(b), "delayed removal notification does not erase a file that exists again");
        app.building = true;
        Check(DeleteFileW(third.c_str()) != FALSE, "owned deferred-delete fixture is removed");
        Check(Until(app, [&] { return std::any_of(app.diskChanges.changes.begin(), app.diskChanges.changes.end(), [&](auto& x) { return !x.exists && x.path == third; }); }) && app.model->Live(c),
              "filesystem removal is deferred while a builder reads the old model");
        app.building = false; app.OnDiskRefresh();
        Check(!app.model->Live(c), "deferred removal is applied after the model reader finishes");
        Check(app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {root, side}, {volume}), "changed watch-target fixture starts");
        Sleep(150); app.OnDiskRefresh();
        MSG message;
        while (PeekMessageW(&message, app.hwnd, WM_DISKREFRESH, WM_DISKREFRESH, PM_REMOVE)) {}
        Check(DeleteFileW(fourth.c_str()) != FALSE, "owned file deletion is queued before watch targets change");
        const double notificationEnd = NowSec() + 3;
        bool notified = false;
        while (!notified && NowSec() < notificationEnd) { notified = PeekMessageW(&message, app.hwnd, WM_DISKREFRESH, WM_DISKREFRESH, PM_REMOVE) != FALSE; Sleep(5); }
        Check(notified, "real deletion notification is waiting before refresh reconfiguration");
        app.RefreshDisks(); app.OnDiskRefresh();
        Check(!app.model->Live(d), "queued external deletion survives changed watch targets");
        auto bulk = std::make_shared<VolScan>(); bulk->root = root;
        auto add = [&](const std::wstring& name, uint32_t parent, bool directory) {
            Node node{}; node.parent = parent; node.flags = NF_LIVE | (directory ? NF_DIR | NF_VOLROOT : 0); node.ext = NONE;
            node.nameOff = (uint32_t)bulk->names.size(); node.nameLen = (uint16_t)name.size();
            bulk->names.insert(bulk->names.end(), name.begin(), name.end()); node.alloc = node.size = directory ? 0 : 4096;
            bulk->nodes.push_back(node);
        };
        add(root, NONE, true);
        std::vector<std::wstring> disappeared;
        for (unsigned i = 0; i < 256; ++i) { auto name = L"bulk-" + std::to_wstring(i) + L".bin"; add(name, 0, false); disappeared.push_back(root + L"\\" + name); }
        app.model = BuildModel({bulk}); app.expanded.assign(app.model->n.size(), 0); app.sel = NONE;
        app.allFiles.clear(); app.fileRows.clear(); app.BuildRows();
        const uint32_t oldFile = app.FindByPath(disappeared[0]);
        for (auto& p : disappeared) app.diskChanges.changes.push_back(DiskChange{p});
        for (int i = 0; i < 200 && !app.diskChanges.changes.empty(); ++i) app.OnDiskRefresh();
        Check(app.jobs.empty() && !app.model->Live(oldFile) && app.model->n[app.model->vols[0].node].files == 0,
              "a bulk disappearance is applied in place, without a rescan that would bring stale entries back");
        app.diskChanges.rescanRoots.push_back(root); app.OnDiskRefresh();
        Check(app.jobs.size() == 1, "lost notifications start one background rescan");
        app.CancelWork();
        for (auto& job : app.jobs) while (!job->done.load()) Sleep(1);
        app.OnScanDone();
        Check(app.jobs.empty(), "that rescan can be cancelled");
        app.diskChanges.rescanRoots.push_back(root); app.OnDiskRefresh();
        Check(app.jobs.empty() && app.diskChanges.rescanRoots.size() == 1, "automatic rescans never run back to back");
        app.diskChanges.rescanRoots.clear();
        app.diskRefresh.Stop(); KillTimer(app.hwnd, 3); DestroyWindow(app.hwnd);
    }
    const bool cleaned = DeleteFileW(second.c_str()) && RemoveDirectoryW(side.c_str()) && RemoveDirectoryW(root.c_str());
    Check(cleaned, "cleanup removes only the explicitly generated remaining file and directory");
    Check([] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }(), "live model verification leaves the foreground unchanged");
    CoUninitialize(); std::printf("%d checks, %d failures\n", checks, failures); return failures ? 1 : 0;
}
