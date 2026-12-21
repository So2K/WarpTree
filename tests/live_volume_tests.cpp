// Needs administrator rights. The real App code on a whole real drive, hidden window; writes only its own temp folder.
// Usage: live_volume_tests.exe <drive letter> <seconds to watch> <result file>
#define main SelectionFixtureMain
#include "selection_tests.cpp"
#undef main

static FILE* out = nullptr;
static double worst = 0, spent = 0; static int ticks = 0;
static void Report(bool ok, const std::string& s) { Check(ok, s.c_str()); std::fprintf(out, "%s %s\n", ok ? "PASS" : "FAIL", s.c_str()); std::fflush(out); }
static void Pump(App& app) {
    const double t0 = NowSec();
    MSG m;
    while (PeekMessageW(&m, app.hwnd, 0, 0, PM_REMOVE)) {
        if (m.message == WM_DELDONE) app.OnDeleteDone((DelResult*)m.lParam);
        else if (m.message == WM_SCANDONE) app.OnScanDone();
        else if (m.message == WM_MODELREADY) app.OnModel((Model*)m.lParam);
        else if (m.message == WM_FILESREADY) app.OnFilesReady((std::pair<uint64_t, std::vector<uint32_t>>*)m.lParam);
        else if (m.message == WM_SEARCHDONE) app.OnSearchDone();
        else if (m.message == WM_DISKREFRESH) app.OnDiskRefresh();
        else if (m.message == WM_TIMER && m.wParam == 3) app.BackgroundTick();
        else if (m.message == WM_TIMER && m.wParam == 4) app.BumpMap(true);
    }
    app.SyncFilesSoon();
    const double t = NowSec() - t0;
    worst = std::max(worst, t); spent += t; ticks++;
    Sleep(5);
}
static bool Until(App& app, const std::function<bool()>& ready, double seconds) {
    const double end = NowSec() + seconds;
    while (!ready() && NowSec() < end) Pump(app);
    return ready();
}
int wmain(int argc, wchar_t** argv) {
    if (argc < 4 || _wfopen_s(&out, argv[3], L"w")) return 2;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    const std::wstring drive = std::wstring(1, argv[1][0]) + L":\\";
    wchar_t temp[MAX_PATH]; GetTempPathW(MAX_PATH, temp);
    const std::wstring dir = (towupper(temp[0]) == towupper(drive[0]) ? std::wstring(temp) : drive) + L"warptree-volume-" + std::to_wstring(GetTickCount64());
    char b[400];
    App app; g_app = &app;
    app.shotPath = L"no-settings";
    app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"WarpTree volume test", WS_OVERLAPPED, -32000, -32000, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Drive d{}; d.letter = towupper(drive[0]); d.type = DRIVE_FIXED; app.drives.push_back(d);
    app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {drive}, {drive});
    CreateDirectoryW(dir.c_str(), nullptr);
    auto put = [&](int i) { HANDLE f = CreateFileW((dir + L"\\v" + std::to_wstring(i) + L".bin").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr); if (f != INVALID_HANDLE_VALUE) { DWORD w; std::string x(5000, 'x'); WriteFile(f, x.data(), 5000, &w, nullptr); CloseHandle(f); } };
    for (int i = 0; i < 1000; i++) put(i);
    app.StartScan(drive);
    Report(Until(app, [&] { return app.model && !app.building && app.filesDone.load() && !app.allFiles.empty(); }, 60), "drive is scanned");
    if (!app.model) return 1;
    uint32_t n = app.FindExact(dir);
    std::snprintf(b, sizeof b, "first scan has the 1000 files made just before it: %u (MFT %d, %llu items)", n == NONE ? 0 : app.model->n[n].files, (int)app.model->vols[0].mft, app.model->liveNodes);
    Report(n != NONE && app.model->n[n].files == 1000, b);
    const uint64_t gen = app.modelGen;
    for (int i = 1000; i < 1500; i++) put(i);
    double t0 = NowSec();
    Report(Until(app, [&] { uint32_t k = app.FindExact(dir); return k != NONE && app.model->n[k].files == 1500; }, 10), "500 more files appear without a rescan");
    std::snprintf(b, sizeof b, "they took %.2f s to appear", NowSec() - t0); Report(NowSec() - t0 < 3, b);
    app.testRun = true; app.delTestRoot = dir;
    t0 = NowSec();
    app.Delete(app.FindExact(dir), true);
    Report(Until(app, [&] { return !app.pendingDeletes && app.FindExact(dir) == NONE; }, 10), "the folder with 1500 files is deleted");
    std::snprintf(b, sizeof b, "delete took %.2f s", NowSec() - t0); Report(true, b);
    app.testRun = false;
    app.leftTab = 1;  // the heavier case: the Files list follows too
    worst = spent = 0; ticks = 0; int updates = 0; uint64_t ver = app.modelVer;
    FILETIME c0, e0, k0, u0, k1, u1; GetProcessTimes(GetCurrentProcess(), &c0, &e0, &k0, &u0);
    const double watch = _wtof(argv[2]), w0 = NowSec();
    while (NowSec() - w0 < watch) { Pump(app); if (app.modelVer != ver) { ver = app.modelVer; updates++; } }
    GetProcessTimes(GetCurrentProcess(), &c0, &e0, &k1, &u1);
    auto secs = [](FILETIME f) { return (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7; };
    std::snprintf(b, sizeof b, "watched %.0f s: %d map updates, UI thread busy %.2f%%, longest pause %.0f ms, CPU %.1f%% of one core", watch, updates, spent / watch * 100, worst * 1000, (secs(k1) - secs(k0) + secs(u1) - secs(u0)) / watch * 100);
    Report(worst < 0.25, b);
    Report(app.FindExact(dir) == NONE && app.modelGen == gen, "deleted files did not come back and nothing was rescanned");
    // the live tree against a new scan of the same drive
    VolScan s; std::wstring err; std::atomic<uint64_t> p{0};
    auto fresh = std::make_shared<VolScan>(); fresh->root = drive;
    const bool ok = ScanVolumeMft(drive[0], *fresh, &p, err);
    Until(app, [&] { return false; }, 2);
    if (ok) {
        auto m = BuildModel({fresh});
        const Node &a = app.model->n[app.model->vols[0].node], &f = m->n[m->vols[0].node];
        std::snprintf(b, sizeof b, "live tree: %u files %.2f GB; new scan: %u files %.2f GB", a.files, a.alloc / 1073741824.0, f.files, f.alloc / 1073741824.0);
        Report(std::abs((double)a.files - f.files) < 2000, b);
    }
    app.StopSearch(); app.diskRefresh.Stop();
    if (app.filesThread.joinable()) app.filesThread.join();
    DestroyWindow(app.hwnd); g_app = nullptr;
    std::fprintf(out, "%d checks, %d failures\n", checks, failures); std::fclose(out);
    ExitProcess(failures ? 1 : 0);
}
