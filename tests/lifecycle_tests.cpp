// Closing in the middle of a delete, network folders, drives that vanish, hundreds of rescans.
// Real files in an own folder, the real window procedure, a window that is never shown.
#include "../src/views.h"
#include "../src/city.h"
#include <shobjidl.h>
static int WINAPI AskTest(HWND, LPCWSTR text, LPCWSTR, UINT) { wprintf(L"FAIL unexpected question: %s\n", text); return IDNO; }
#define MessageBoxW AskTest
#define main SelectionFixtureMain
#include "selection_tests.cpp"
#undef main

static std::wstring base;
static void Put(const std::wstring& path, size_t bytes) {
    HANDLE f = CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    std::string d(bytes, 'x'); DWORD w = 0; if (f != INVALID_HANDLE_VALUE) { WriteFile(f, d.data(), (DWORD)bytes, &w, nullptr); CloseHandle(f); }
}
static bool quit = false;
static bool Until(const std::function<bool()>& ready, double seconds = 15) {
    const double end = NowSec() + seconds;
    while (!ready() && NowSec() < end) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { if (m.message == WM_QUIT) quit = true; else DispatchMessageW(&m); }
        if (g_app && !quit) g_app->BackgroundTick();
        Sleep(3);
    }
    return ready();
}
static void Open(App& app) {
    g_app = &app; app.testRun = true; quit = false;
    app.shotPath = L"no-settings";
    app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"WarpTreeLifecycle", L"WarpTree lifecycle fixture", WS_OVERLAPPED, -32000, -32000, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    app.rcMap = RC(400, 0, 800, 600); app.rcList = RC(0, 0, 400, 300);
}
static bool Ready(App& app) { return app.model && !app.building && app.jobs.empty() && app.filesDone.load(); }
static void Shut(App& app) {
    app.StopSearch(); app.diskRefresh.Stop(); app.filesCancel = true;
    if (app.filesThread.joinable()) app.filesThread.join();
    if (IsWindow(app.hwnd)) DestroyWindow(app.hwnd);
    MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {}
    g_app = nullptr;
}
static std::pair<size_t, DWORD> Held() {
    PROCESS_MEMORY_COUNTERS_EX c{sizeof(c)}; K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&c, sizeof(c));
    DWORD h = 0; GetProcessHandleCount(GetCurrentProcess(), &h); return {c.PrivateUsage, h};
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{}; wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"WarpTreeLifecycle"; RegisterClassW(&wc);
    wchar_t t[MAX_PATH], lt[MAX_PATH]; GetTempPathW(MAX_PATH, t); GetLongPathNameW(t, lt, MAX_PATH);
    base = std::wstring(lt) + L"warptree-lifecycle-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(base.c_str(), nullptr);
    std::wstring deep = base + L"\\net"; CreateDirectoryW(deep.c_str(), nullptr);
    for (int i = 0; i < 8; i++) { deep += L"\\" + std::wstring(50, wchar_t(L'a' + i)); CreateDirectoryW(LongPath(deep).c_str(), nullptr); }
    Put(deep + L"\\far.bin", 12345);
    for (int round = 0; round < 4; round++) {  // rounds 2 and 3: the recycle-free path while a scan is still running
        const std::wstring dir = base + L"\\del" + std::to_wstring(round);
        CreateDirectoryW(dir.c_str(), nullptr); CreateDirectoryW((dir + L"\\sub").c_str(), nullptr); CreateDirectoryW((dir + L"\\keep").c_str(), nullptr); Put(dir + L"\\keep\\k.bin", 10);
        for (int i = 0; i < 3000; i++) Put(dir + L"\\sub\\f" + std::to_wstring(i), 100);
        App app; Open(app); app.StartScan(dir);
        Until([&] { return Ready(app); });
        app.StartDelete({dir + L"\\sub"}, true);
        const bool pending = app.pendingDeletes > 0;
        if (round >= 2) app.StartScan(base);
        SendMessageW(app.hwnd, WM_CLOSE, 0, 0);
        const bool waits = IsWindow(app.hwnd) && !IsWindowVisible(app.hwnd);
        SendMessageW(app.hwnd, WM_CLOSE, 0, 0);  // an impatient second click
        const bool ended = Until([&] { return quit; });
        Check(pending && waits && ended && Gone(LongPath(dir + L"\\sub")) && !Gone(LongPath(dir + L"\\keep\\k.bin")),
              round < 2 ? "closing in the middle of a delete finishes it, then ends the program" : "the same while a scan is running");
        Shut(app);
    }
    {   // \\localhost\C$ is a network share to Windows; it needs an administrator
        const std::wstring share = L"\\\\localhost\\" + base.substr(0, 1) + L"$" + base.substr(2) + L"\\net";
        if (GetFileAttributesW(share.c_str()) == INVALID_FILE_ATTRIBUTES) printf("SKIP network folder: no access to the administrative share\n");
        else {
            App app; Open(app); app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {share}, {share}); app.StartScan(share);
            Until([&] { return Ready(app); });
            const auto& v = app.model->vols[0];
            Check(app.model->n[v.node].files == 1 && app.model->n[v.node].size == 12345 && v.total > 0, "a network folder is read down to paths longer than 260 letters, with the size of its disk");
            Put(base + L"\\net\\new.bin", 777); CreateDirectoryW((base + L"\\net\\later").c_str(), nullptr); Put(deep + L"\\far2.bin", 1);
            Check(Until([&] { return app.FindExact(share + L"\\new.bin") != NONE && app.FindExact(share + L"\\later") != NONE && app.model->n[v.node].files == 3; }), "changes on a network folder arrive by themselves");
            app.StartDelete({share + L"\\new.bin", share + deep.substr(base.size() + 4) + L"\\far2.bin"}, true);
            Check(Until([&] { return !app.pendingDeletes && app.model->n[v.node].files == 1; }) && Gone(LongPath(base + L"\\net\\new.bin")) && Gone(LongPath(deep + L"\\far2.bin")), "files on a network folder are deleted, long paths too");
            Shut(app);
        }
    }
    {   // a drive letter of our own that goes away like a pulled USB stick
        wchar_t letter = 0; const DWORD used = GetLogicalDrives();
        for (wchar_t c = L'Y'; c > L'G' && !letter; c--) if (!(used & 1u << (c - L'A'))) letter = c;
        const std::wstring dev = {letter, L':'}, rootDir = dev + L"\\", target = base + L"\\stick";
        CreateDirectoryW(target.c_str(), nullptr); for (int i = 0; i < 50; i++) Put(target + L"\\s" + std::to_wstring(i), 5000);
        if (letter && DefineDosDeviceW(0, dev.c_str(), target.c_str())) {
            App app; Open(app); app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {rootDir}, {rootDir}); app.StartScan(rootDir);
            Until([&] { return Ready(app); });
            const bool read = app.model->n[app.model->vols[0].node].files == 50;
            DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE, dev.c_str(), target.c_str());
            app.status.clear(); app.StartScan(rootDir);
            const bool told = Until([&] { return app.jobs.empty() && !app.building && !app.status.empty(); });
            Check(read && told && app.status.find(rootDir) != std::wstring::npos, "a drive that vanished is reported when it is read again, the program goes on");
            DefineDosDeviceW(0, dev.c_str(), target.c_str()); app.StartScan(rootDir);
            Check(Until([&] { return Ready(app) && app.model->Live(app.model->vols[0].node) && app.model->n[app.model->vols[0].node].files == 50; }), "plugged in again it is read again");
            DefineDosDeviceW(DDD_REMOVE_DEFINITION | DDD_EXACT_MATCH_ON_REMOVE, dev.c_str(), target.c_str());
            Shut(app);
        } else printf("SKIP vanishing drive: no free letter\n");
    }
    {   // hundreds of rescans, searches and cancelled scans
        App app; Open(app); std::pair<size_t, DWORD> early{};
        for (int i = 0; i < 400; i++) {
            app.StartScan(base);
            if (i % 5 == 4) { Sleep(i % 40); app.CancelWork(); }
            Until([&] { return app.jobs.empty() && !app.building; });
            app.filter = i % 2 ? L"s1" : L""; app.ApplyFilter();
            if (i == 100) early = Held();
        }
        app.StartScan(base); const bool alive = Until([&] { return Ready(app); }); app.StopSearch();
        const auto late = Held();
        printf("  after 100 rounds %zu KB, %lu handles; after 400 %zu KB, %lu handles\n", early.first >> 10, early.second, late.first >> 10, late.second);
        Check(alive && late.first < early.first + (6u << 20) && late.second < early.second + 25, "400 rescans, searches and cancellations leave no memory or handles behind");
        Shut(app);
    }
    std::error_code ec; std::filesystem::remove_all(L"\\\\?\\" + base, ec);
    Check(Gone(LongPath(base)), "the test's own folder is removed");
    CoUninitialize(); printf("%d checks, %d failures\n", checks, failures); fflush(stdout); _exit(failures ? 1 : 0);
}
