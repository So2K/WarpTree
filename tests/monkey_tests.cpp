// A monkey at the controls: random clicks, drags, keys, wheel, sizes, views and texts through the real handlers,
// while files in the test's own folder come and go. args: events, seed. Meant for a sanitizer build (WT_ASAN_CL).
#include "../src/views.h"
#include "../src/city.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <random>
static std::wstring base; static std::mt19937 rng;
static int WINAPI MonkeyAsk(HWND, LPCWSTR, LPCWSTR, UINT);
static UINT WINAPI MonkeyMenu(HMENU, UINT, int, int, HWND, LPTPMPARAMS);
static BOOL WINAPI NoClipboard(HWND) { return FALSE; }
static BOOL WINAPI NoStart(SHELLEXECUTEINFOW*) { return FALSE; }
static HINSTANCE WINAPI NoOpen(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) { return nullptr; }
static HRESULT WINAPI SafeCreate(REFCLSID c, LPUNKNOWN o, DWORD x, REFIID i, void** p) { if (c == CLSID_FileOpenDialog || c == CLSID_FileOperation) { *p = nullptr; return E_FAIL; } return CoCreateInstance(c, o, x, i, p); }
#define MessageBoxW MonkeyAsk
#define TrackPopupMenuEx MonkeyMenu
#define OpenClipboard NoClipboard
#define ShellExecuteExW NoStart
#define ShellExecuteW NoOpen
#define CoCreateInstance SafeCreate
#define main SelectionFixtureMain
#include "selection_tests.cpp"
#undef main
#undef MessageBoxW
static bool Own() { if (!g_app->model) return false; for (auto& v : g_app->model->vols) if (v.root.rfind(base, 0) != 0) return false; return !base.empty(); }
// only a permanent delete inside the test's own folder is ever agreed to
static int WINAPI MonkeyAsk(HWND, LPCWSTR, LPCWSTR, UINT flags) { return (flags & MB_ICONWARNING) && Own() ? IDYES : IDNO; }

// Now and then the Explorer part is opened: it loads the shell extensions of other programs (WT_NO_SHELL: never).
static UINT WINAPI MonkeyMenu(HMENU menu, UINT, int, int, HWND h, LPTPMPARAMS) {
    if (g_app->shellSub && rng() % 4 == 0 && !getenv("WT_NO_SHELL")) SendMessageW(h, WM_INITMENUPOPUP, (WPARAM)g_app->shellSub, 0);
    static const UINT harmless[] = {0, 0, 2, 3, 4, 5, 6, 7}; return GetMenuItemCount(menu) > 0 ? harmless[rng() % std::size(harmless)] : 0;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    const int events = argc > 1 ? atoi(argv[1]) : 6000; const unsigned seed = argc > 2 ? atoi(argv[2]) : 1; rng.seed(seed);
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto R = [&](int n) { return (int)(rng() % (unsigned)n); };
    wchar_t t[MAX_PATH], lt[MAX_PATH]; GetTempPathW(MAX_PATH, t); GetLongPathNameW(t, lt, MAX_PATH);
    base = std::wstring(lt) + L"warptree-monkey-" + std::to_wstring(GetCurrentProcessId()); namespace fs = std::filesystem;
    static const wchar_t* ext[] = {L"jpg", L"mp4", L"txt", L"dll", L"zip", L"", L"mp3", L"cpp"};
    auto where = [&] { return base + L"\\d" + std::to_wstring(R(12)) + (R(2) ? L"\\s" + std::to_wstring(R(6)) : L""); };
    auto grow = [&] { std::error_code ec; const auto d = where(); fs::create_directories(d, ec); HANDLE f = CreateFileW((d + L"\\f" + std::to_wstring(R(400)) + L"." + ext[R(8)]).c_str(), GENERIC_WRITE, 7, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) { SetFilePointer(f, R(3) ? R(90000) : 0, nullptr, FILE_BEGIN); SetEndOfFile(f); CloseHandle(f); } };
    for (int i = 0; i < 900; i++) grow();
    WNDCLASSW wc{}; wc.lpfnWndProc = WndProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"WarpTreeMonkey"; RegisterClassW(&wc);
    App app; g_app = &app; app.testRun = true; app.elevated = true; app.fixedDt = 1 / 60.0; g_pcName = L"This PC";
    app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"WarpTreeMonkey", L"WarpTree monkey", WS_POPUP, -32000, -32000, 1280, 800, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!app.hwnd || !app.g.Init(app.hwnd)) { printf("FAIL no device\n"); return 2; }
    app.g.Resize(1280, 800); app.CreateFonts(); app.Layout();
    app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {base}, {base}); app.StartScan(base);
    auto pump = [&] { MSG m; for (int i = 0; i < 200 && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); i++) if (m.message != WM_QUIT) DispatchMessageW(&m); app.BackgroundTick(); };
    const double until = NowSec() + 60; while ((!app.model || app.building) && NowSec() < until) { pump(); Sleep(5); }
    if (!app.model) { printf("FAIL no model\n"); return 2; }
    std::string trail; float w = 1280, h = 800, x = 0, y = 0; int rendered = 0, scans = 0; double slow = 0;
    static const WPARAM keys[] = {VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_HOME, VK_END, VK_PRIOR, VK_NEXT, VK_RETURN, VK_BACK, VK_ESCAPE, VK_DELETE, VK_SPACE, VK_TAB, VK_F5, VK_F2, 'A', 'B', 'C', 'E', 'F', 'L', 'M', 'P', 'W', 'S', 'D', 'Q', 'R', '1', '5', '9', '0', VK_ADD, VK_SUBTRACT, VK_APPS, VK_F10};
    for (int e = 0; e < events; e++) {
        const double began = NowSec(); const int what = R(100); testShift = R(6) == 0; testControl = R(4) == 0;
        if (R(3)) { x = (float)R((int)w + 40) - 20; y = (float)R((int)h + 40) - 20; } else { x += R(81) - 40; y += R(81) - 40; }
        if (what < 24) { const bool twice = R(3) == 0; if (twice && R(4)) { app.OnMouseDown(x, y, false); app.OnMouseUp(x, y); } app.OnMouseDown(x, y, twice); if (R(4)) { for (int k = R(6); k--;) { x += R(161) - 80; y += R(121) - 60; app.OnMouseMove(x, y); if (R(3) == 0) app.Render(); } app.OnMouseUp(x, y); } }
        else if (what < 38) app.OnMouseMove(x, y);
        else if (what < 41) app.OnMouseUp(x, y);
        else if (what < 52) app.OnWheel(x, y, (R(2) ? 120 : -120) * (1 + R(12)));
        else if (what < 55) { app.OnRightClick(x, y); }
        else if (what < 73) app.OnKey(keys[R((int)std::size(keys))]);
        else if (what < 80) { static const wchar_t some[] = L"aft.*01 \"?\x43F\xD83D\xDE00\x08\x01\x1B\r\\"; app.OnChar(some[R((int)std::size(some) - 1)]); }
        else if (what < 85) app.SetView(R(11));
        else if (what < 87) { const int W = 320 + R(1700), H = 240 + R(1000); w = (float)W; h = (float)H; app.g.Resize(W, H); app.Layout(); }
        else if (what < 95) { if (R(3)) grow(); else { std::error_code ec; R(6) ? (void)fs::remove(where() + L"\\f" + std::to_wstring(R(400)) + L"." + ext[R(8)], ec) : (void)fs::remove_all(where(), ec); } }
        else if (what < 96) { if (app.jobs.empty()) { scans++; app.StartScan(base); } if (R(3) == 0) app.CancelWork(); }
        else if (what < 97) { if (R(6) == 0) app.g.lost = true; }
        else if (what < 98) { app.EditPath(); if (R(2)) app.ClosePath(); }
        else SendMessageW(app.hwnd, R(2) ? WM_CAPTURECHANGED : WM_KILLFOCUS, 0, 0);
        for (auto& j : app.jobs) if (j->target.rfind(base, 0) != 0) { app.CancelWork(); break; }  // drives of the PC are not read here
        const double handled = NowSec(); pump(); const double pumped = NowSec(); app.Layout(); app.Render(); rendered++;
        const double now = NowSec();
        if (now - began > 1.5) printf("  slow: event %d kind %d view %d, handler %.1f s, messages %.1f s, frame %.1f s\n", e, what, app.view, handled - began, pumped - handled, now - pumped);
        slow = std::max(slow, now - began);
        if (e % 1000 == 999) printf("  %d events, view %d, %zu items\n", e + 1, app.view, app.model ? app.model->n.size() : 0);
    }
    printf("seed %u: %d events, %d frames, %d rescans, slowest %.0f ms\n", seed, events, rendered, scans, slow * 1000);
    const double end = NowSec() + 40; while ((app.building || !app.jobs.empty() || app.pendingDeletes) && NowSec() < end) { pump(); Sleep(5); }
    const bool calm = !app.building && app.jobs.empty() && !app.pendingDeletes;
    printf("%s the program is calm again after the monkey\n", calm ? "PASS" : "FAIL");
    app.StopSearch(); app.diskRefresh.Stop(); app.filesCancel = true; if (app.filesThread.joinable()) app.filesThread.join();
    std::error_code ec; fs::remove_all(L"\\\\?\\" + base, ec); fflush(stdout); _exit(calm ? 0 : 1);
}
