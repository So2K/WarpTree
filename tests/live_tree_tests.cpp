#include "../src/views.h"
#include "../src/city.h"
#include <shobjidl.h>
static int asked = 0;
static int WINAPI AskTest(HWND, LPCWSTR text, LPCWSTR, UINT) { ++asked; wprintf(L"  unexpected question: %s\n", text); return IDNO; }
#define MessageBoxW AskTest  // a test never puts a dialog on the user's screen
// The tree must follow the disk by itself: real files in an owned folder, the real App code, a hidden window.
#define main SelectionFixtureMain
#include "selection_tests.cpp"
#undef main
#include <map>
#include <random>

static std::wstring root;
static bool Put(const std::wstring& path, size_t bytes) {
    HANDLE f = CreateFileW(LongPath(path).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::string data(bytes, 'x'); DWORD w = 0;
    const bool ok = WriteFile(f, data.data(), (DWORD)bytes, &w, nullptr) && w == bytes;
    CloseHandle(f); return ok;
}
static void Pump(App& app) {
    MSG m;
    while (PeekMessageW(&m, app.hwnd, 0, 0, PM_REMOVE)) {
        if (m.message == WM_DELDONE) app.OnDeleteDone((DelResult*)m.lParam);
        else if (m.message == WM_SCANDONE) app.OnScanDone();
        else if (m.message == WM_MODELREADY) app.OnModel((Model*)m.lParam);
        else if (m.message == WM_FILESREADY) app.OnFilesReady((std::pair<uint64_t, std::vector<uint32_t>>*)m.lParam);
        else if (m.message == WM_SEARCHDONE) app.OnSearchDone();
    }
    app.SyncFilesSoon();
    app.BackgroundTick(); app.OnDiskRefresh();
    Sleep(5);
}
static bool Until(App& app, const std::function<bool()>& ready, double seconds = 8) {
    const double end = NowSec() + seconds;
    while (!ready() && NowSec() < end) Pump(app);
    return ready();
}
struct Seen { bool dir; uint64_t size; bool operator==(const Seen&) const = default; };
static std::map<std::wstring, Seen> Listing(const Model& m) {
    std::map<std::wstring, Seen> out;
    for (uint32_t i = 1; i < m.n.size(); i++) if (m.Live(i)) out[m.Path(i)] = {m.IsDir(i), m.n[i].size};
    return out;
}
static std::map<std::wstring, Seen> Fresh() {
    auto s = std::make_shared<VolScan>(); s->root = root; ScanWalk(root, *s, nullptr, 1);
    return Listing(*BuildModel({s}));
}
// Every total, order and list must agree with the live nodes themselves.
static bool Consistent(const App& app) {
    const Model& m = *app.model;
    std::vector<uint64_t> size(m.n.size()), alloc(m.n.size()); std::vector<uint32_t> files(m.n.size()), folders(m.n.size());
    uint64_t live = 1;
    for (uint32_t i = 1; i < m.n.size(); i++) {
        if (!m.Live(i)) continue;
        live++;
        for (uint32_t p = m.n[i].parent; p != NONE; p = m.n[p].parent) {
            if (!m.IsDir(i)) { size[p] += m.n[i].size; alloc[p] += m.n[i].alloc; files[p]++; } else folders[p]++;
            if (p == 0) break;
        }
    }
    if (live != m.liveNodes) { printf("  live %llu model %llu\n", live, m.liveNodes); return false; }
    for (uint32_t i = 0; i < m.n.size(); i++) {
        if (!m.Live(i) || !m.IsDir(i)) continue;
        const Node& x = m.n[i];
        if (x.size != size[i] || x.alloc != alloc[i] || x.files != files[i] || x.folders != folders[i]) { printf("  totals of %ls\n", m.Path(i).c_str()); return false; }
        uint64_t last = ~0ull; const uint32_t* k = m.Kids(i);
        for (uint32_t c = 0; c < x.count; c++) if (m.Live(k[c])) { if (m.n[k[c]].alloc > last) { printf("  order in %ls\n", m.Path(i).c_str()); return false; } last = m.n[k[c]].alloc; }
    }
    std::unordered_set<uint32_t> listed(app.allFiles.begin(), app.allFiles.end());
    if (listed.size() != app.allFiles.size() || listed.size() != live - 1 - m.vols.size() || app.allMask.size() != app.allFiles.size()) { printf("  files list %zu unique %zu live %llu masks %zu\n", app.allFiles.size(), listed.size(), live, app.allMask.size()); return false; }
    for (size_t i = 1; i < app.allFiles.size(); i++) if (m.n[app.allFiles[i]].alloc > m.n[app.allFiles[i - 1]].alloc) { printf("  files order at %zu\n", i); return false; }
    for (size_t i = 0; i < app.allFiles.size(); i++) {
        const uint32_t f = app.allFiles[i]; const auto nm = m.Name(f);
        if (!m.Live(f) || app.allMask[i] != NameMask(nm.data(), (int)nm.size())) { printf("  stale files row\n"); return false; }
    }
    return true;
}
static bool Same(App& app) { return Until(app, [&] { return Listing(*app.model) == Fresh(); }) && (app.SyncFiles(), Consistent(app)); }
static uint32_t At(App& app, const std::wstring& name) { return app.FindExact(root + L"\\" + name); }

// Takes this test's own items back out of the Recycle Bin.
static int EmptyOwnRecycled(const std::wstring& original) {
    int removed = 0;
    const std::wstring bin = root.substr(0, 3) + L"$Recycle.Bin";
    std::error_code ec;
    for (auto& user : std::filesystem::directory_iterator(bin, std::filesystem::directory_options::skip_permission_denied, ec)) {
        std::error_code e2;
        for (auto& f : std::filesystem::directory_iterator(user.path(), std::filesystem::directory_options::skip_permission_denied, e2)) {
            const std::wstring name = f.path().filename().wstring();
            if (name.rfind(L"$I", 0) != 0) continue;
            FILE* h = nullptr; if (_wfopen_s(&h, f.path().c_str(), L"rb") || !h) continue;
            std::vector<uint8_t> d(4096); d.resize(fread(d.data(), 1, d.size(), h)); fclose(h);
            if (d.size() < 30) continue;
            const std::wstring from((const wchar_t*)(d.data() + 28), (d.size() - 28) / 2);
            if (_wcsnicmp(from.c_str(), original.c_str(), original.size()) != 0) continue;
            std::error_code e3;
            std::filesystem::remove_all(user.path() / (L"$R" + name.substr(2)), e3);
            std::filesystem::remove(f.path(), e3); removed++;
        }
    }
    return removed;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HWND foreground = GetForegroundWindow();
    wchar_t temporary[MAX_PATH]; GetTempPathW(MAX_PATH, temporary);
    wchar_t longTemp[MAX_PATH]; GetLongPathNameW(temporary, longTemp, MAX_PATH);
    root = std::wstring(longTemp) + L"warptree-live-tree-" + std::to_wstring(GetTickCount64());
    const std::wstring side = root + L"-side";
    CreateDirectoryW(root.c_str(), nullptr); CreateDirectoryW(side.c_str(), nullptr);
    for (int i = 0; i < 6; i++) Put(root + L"\\f" + std::to_wstring(i) + L".bin", 60000 - i * 8000);
    CreateDirectoryW((root + L"\\dir").c_str(), nullptr);
    for (int i = 0; i < 300; i++) Put(root + L"\\dir\\old" + std::to_wstring(i) + L".txt", 5000 + i);
    {
        App app; g_app = &app;
        app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"WarpTree live tree fixture", WS_OVERLAPPED, -32000, -32000, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        app.rcMap = RC(400, 0, 800, 600); app.rcList = RC(0, 0, 400, 300);
        app.shotPath = L"no-settings";  // keeps SaveSettings away from the user's file
        Drive d{}; d.letter = towupper(root[0]); d.type = DRIVE_FIXED; app.drives.push_back(d);
        // RefreshDisks is off in test modes, so the watch is started by hand exactly as it does it
        app.diskRefresh.Start(app.hwnd, WM_DISKREFRESH, {root}, {root.substr(0, 3)});
        app.StartScan(root);
        const double t0 = NowSec();
        Put(root + L"\\during.bin", 7000);  // appears while the first scan runs
        Check(Until(app, [&] { return app.model && !app.building && app.filesDone.load() && !app.allFiles.empty(); }), "first scan builds the tree and the Files list");
        Check(Until(app, [&] { return At(app, L"during.bin") != NONE; }), "a file created during the scan is in the tree after that one scan");
        uint64_t gen = app.modelGen;
        (void)t0;

        Put(root + L"\\new.bin", 100000);
        Check(Until(app, [&] { return At(app, L"new.bin") != NONE; }), "a new file appears by itself");
        app.SyncFiles();
        Check(app.rows.size() > 1 && std::any_of(app.rows.begin(), app.rows.end(), [&](auto& r) { return r.node == At(app, L"new.bin"); }), "the new file has a row in the tree");
        Put(root + L"\\new.bin", 250000);
        Check(Until(app, [&] { return app.model->n[At(app, L"new.bin")].size == 250000; }), "a growing file gets its new size");

        {   // a map was being laid out when the user went to another view: its thread is done, nobody has fetched the result
            const int was = app.view; bool ok = true;
            for (int v : {10, 2, 5}) {
                app.view = v;
                if (v == 10) { app.fr.aside = true; if (app.fr.root == NONE) app.fr.Reset(app.BubbleRoot()); app.fr.KeepFit(app.rcMap); app.fr.Frame(*app.model, app.rcMap, NONE, NONE, 1, 0); }
                else { const bool live = app.liveRun, ui = app.uiTest; const double dt = app.fixedDt; const std::wstring shot = app.shotPath; app.liveRun = true; app.uiTest = false; app.fixedDt = 0; app.shotPath.clear(); app.StartMap(app.MapRoot()); app.liveRun = live; app.uiTest = ui; app.fixedDt = dt; app.shotPath = shot; }
                const bool began = v == 10 ? app.fr.Busy() : app.mapJob.th.joinable(); ok &= began;
                app.view = 1;
                const std::wstring name = L"left" + std::to_wstring(v) + L".bin";
                Put(root + L"\\" + name, 5000);
                const bool seen = Until(app, [&] { return At(app, name) != NONE; }); ok &= seen; printf("  view %d: started %d, change seen %d\n", v, (int)began, (int)seen);
            }
            app.view = was;
            Check(ok, "leaving a map while it is laid out does not stop the changes of the disk");
        }

        CreateDirectoryW((side + L"\\pack").c_str(), nullptr); CreateDirectoryW((side + L"\\pack\\deep").c_str(), nullptr);
        for (int i = 0; i < 200; i++) Put(side + L"\\pack\\deep\\p" + std::to_wstring(i) + L".dat", 3000);
        MoveFileExW((side + L"\\pack").c_str(), (root + L"\\pack").c_str(), 0);
        Check(Until(app, [&] { uint32_t p = At(app, L"pack"); return p != NONE && app.model->n[p].files == 200; }), "a folder moved in arrives with its contents");
        Check(Same(app), "tree, totals, order and Files list match the disk");

        // a folder swapped for another one under the same name: the system says nothing about the old contents
        CreateDirectoryW((side + L"\\swap").c_str(), nullptr); Put(side + L"\\swap\\fresh.dat", 1234);
        MoveFileExW((root + L"\\pack").c_str(), (side + L"\\old pack").c_str(), 0);
        MoveFileExW((side + L"\\swap").c_str(), (root + L"\\pack").c_str(), 0);
        Check(Same(app) && At(app, L"pack\\fresh.dat") != NONE && At(app, L"pack\\deep") == NONE, "a folder replaced under the same name shows only its new contents");
        for (int i = 0; i < 200; i++) Put(root + L"\\pack\\p" + std::to_wstring(i) + L".dat", 3000);

        // selection
        app.leftTab = 0; app.testRun = true; app.delTestRoot = root;
        app.sel = At(app, L"f2.bin"); app.picked = {app.sel}; app.RefreshRows();
        const int row = app.RowOf(app.sel); const uint32_t after = app.rows[row + 1].node;
        app.DeleteSelection(true);
        Check(Until(app, [&] { return !app.pendingDeletes && At(app, L"f2.bin") == NONE; }), "Shift+Del removes the file");
        Check(app.sel == after && app.sel != app.model->vols[0].node, "the cursor moves to the next item, not to the parent folder");

        {   // open folders stay open and the maps keep looking at the same folder, whatever is deleted and however
            for (auto d : {L"\\keep", L"\\keep\\one", L"\\keep\\one\\two", L"\\keep\\other"}) CreateDirectoryW((root + d).c_str(), nullptr);
            for (int i = 0; i < 12; i++) { Put(root + L"\\keep\\one\\two\\a" + std::to_wstring(i), 30000 + i * 9000); Put(root + L"\\keep\\other\\b" + std::to_wstring(i), 20000 + i * 9000); }
            Check(Until(app, [&] { uint32_t q = At(app, L"keep"); return q != NONE && app.model->n[q].files == 24; }), "fixture with nested folders is in the tree");
            auto openNow = [&] { std::vector<std::wstring> v; for (auto& r : app.rows) if (app.expanded[r.node]) v.push_back(app.model->Path(r.node)); std::sort(v.begin(), v.end()); return v; };
            for (auto d : {L"keep", L"keep\\one", L"keep\\one\\two", L"keep\\other"}) app.expanded[At(app, d)] = 1;
            app.BuildRows();
            const auto opened = openNow();
            bool kept = opened.size() >= 5, still = true, mapped = true; int n = 11;
            const int viewWas = app.view;
            for (int v : {0, 1, 3, 4, 6, 7, 8, 9, 5}) {
                app.view = v;
                const uint32_t two = At(app, L"keep\\one\\two"), top = app.BubbleRoot();
                app.bub.root = top; app.sv.root = top; for (ZoomMap* z : {(ZoomMap*)&app.lt, (ZoomMap*)&app.gal, (ZoomMap*)&app.glass}) z->root = top;
                double x = 0, y = 0, r = 1, a = 0, b = 1; int d = 0;
                ZoomMap* z = v >= 6 && v <= 8 ? app.Zm() : nullptr;
                auto seen = [&](double (&o)[3]) {
                    if (v == 1) { if (!app.bub.WorldOf(*app.model, two, x, y, r)) return false; o[0] = (x - app.bub.camX) * app.bub.camS; o[1] = (y - app.bub.camY) * app.bub.camS; o[2] = r * app.bub.camS; }
                    else if (z) { if (!z->WorldOf(*app.model, two, x, y, r)) return false; o[0] = (x - z->camX) * z->camS; o[1] = (y - z->camY) * z->camS; o[2] = r * z->camS; }
                    else { if (!app.sv.Slice(*app.model, two, a, b, d)) return false; o[0] = (a - app.sv.v0) / (app.sv.v1 - app.sv.v0); o[1] = (b - app.sv.v0) / (app.sv.v1 - app.sv.v0); o[2] = 0; }
                    return true;
                };
                double was[3]{}, now[3]{};
                const bool look = v == 1 || z || v == 3 || v == 4;
                if (v == 1) { app.bub.FlyTo(*app.model, two, app.rcMap); app.bub.camX = app.bub.tX; app.bub.camY = app.bub.tY; app.bub.camS = app.bub.tS; }
                else if (z) { z->Frame(*app.model, app.rcMap, NONE, NONE, 1, 0); z->FlyTo(*app.model, two, app.rcMap); z->Settle(); z->ClearFrame(); }
                else if (look) { app.sv.focus = NONE; app.sv.ZoomTo(*app.model, two); app.sv.v0 = app.sv.t0; app.sv.v1 = app.sv.t1; app.sv.vd = app.sv.td; }
                if (look) mapped &= seen(was);
                const std::wstring name = L"keep\\one\\two\\a" + std::to_wstring(n--);
                app.sel = At(app, name); app.picked = {app.sel}; app.leftTab = v == 5 ? 1 : 0; app.RefreshRows();
                app.DeleteSelection(true);
                Until(app, [&] { return !app.pendingDeletes && At(app, name) == NONE; });
                const double until = NowSec() + 0.7; Until(app, [&] { return NowSec() > until; });
                kept &= openNow() == opened;
                if (look) { mapped &= seen(now); const double off = std::fabs(now[0] - was[0]) + std::fabs(now[1] - was[1]) + std::fabs(now[2] - was[2]); if (off > (v == 3 || v == 4 ? 1e-6 : 0.5)) { printf("  view %d moved by %.4f\n", v, off); still = false; } }
            }
            app.leftTab = 0; app.view = 1;
            const uint32_t two = At(app, L"keep\\one\\two");
            app.bub.FlyTo(*app.model, two, app.rcMap); app.bub.camX = app.bub.tX; app.bub.camY = app.bub.tY; app.bub.camS = app.bub.tS;
            Check(kept, "deleting files from any view leaves every open folder open");
            Check(still && mapped, "and the maps keep looking at the folder the user was in");
            const uint64_t before = app.modelGen; app.delTestRoot.clear(); app.testRun = false; app.StartScan(root);
            Check(Until(app, [&] { return app.modelGen != before && !app.building && app.filesDone.load(); }) && openNow() == opened, "reading the drive again leaves every open folder open");
            double x = 0, y = 0, r = 0; app.bub.WorldOf(*app.model, At(app, L"keep\\one\\two"), x, y, r);
            Check(std::hypot(x - app.bub.camX, y - app.bub.camY) * app.bub.camS < 1 && r * app.bub.camS > 60, "and the map in the same place");
            Until(app, [&] { return !app.allFiles.empty() && app.allMask.size() == app.allFiles.size(); });
            app.testRun = true; app.delTestRoot = root; app.view = viewWas;
            const size_t vols = app.model->vols.size(); const uint64_t same = app.modelGen;
            app.StartScan(root + L"\\keep\\one\\"); app.NavigatePath(root + L"\\keep\\one\\");
            Check(app.jobs.empty() && app.model->vols.size() == vols && app.modelGen == same && app.sel == At(app, L"keep\\one"), "a folder of a drive already read is shown there, not read as a second copy");
            app.Delete(At(app, L"keep"), true);
            Until(app, [&] { return !app.pendingDeletes && At(app, L"keep") == NONE; });
        }
        gen = app.modelGen;

        // folder holding files the index has not seen, a read-only file and a junction that must not be followed
        app.building = true;  // the index is frozen: nothing below reaches the tree before the delete
        Put(root + L"\\dir\\unseen.txt", 10); CreateDirectoryW((root + L"\\dir\\unseen dir").c_str(), nullptr);
        Put(root + L"\\dir\\unseen dir\\readonly.txt", 10); SetFileAttributesW((root + L"\\dir\\unseen dir\\readonly.txt").c_str(), FILE_ATTRIBUTE_READONLY);
        Put(side + L"\\precious.txt", 10);
        const std::wstring mk = L"/c mklink /J \"" + root + L"\\dir\\unseen dir\\link\" \"" + side + L"\" >nul";
        SHELLEXECUTEINFOW se{sizeof(se)}; se.fMask = SEE_MASK_NOCLOSEPROCESS; se.lpFile = L"cmd.exe"; se.lpParameters = mk.c_str(); se.nShow = SW_HIDE;
        if (ShellExecuteExW(&se) && se.hProcess) { WaitForSingleObject(se.hProcess, 5000); CloseHandle(se.hProcess); }
        const bool linked = GetFileAttributesW((root + L"\\dir\\unseen dir\\link").c_str()) != INVALID_FILE_ATTRIBUTES;
        app.Delete(At(app, L"dir"), true);
        Check(app.deleteQueue.size() == 1, "a delete confirmed while the index is busy waits for it instead of being refused");
        app.building = false;
        Check(Until(app, [&] { return !app.pendingDeletes && app.deleteQueue.empty() && GetFileAttributesW((root + L"\\dir").c_str()) == INVALID_FILE_ATTRIBUTES && At(app, L"dir") == NONE; }),
              "a folder goes away completely, with files the index never saw");
        Check(linked && GetFileAttributesW((side + L"\\precious.txt").c_str()) != INVALID_FILE_ATTRIBUTES, "deleting a junction leaves the files behind it alone");
        Check(app.modelGen == gen && app.jobs.empty(), "deleting 300 files started no rescan");
        Check(Same(app), "after the folder delete everything still matches the disk");

        // a locked file
        CreateDirectoryW((root + L"\\busy").c_str(), nullptr); Put(root + L"\\busy\\locked.bin", 9000); Put(root + L"\\busy\\free.bin", 9000);
        Check(Until(app, [&] { return At(app, L"busy\\locked.bin") != NONE && At(app, L"busy\\free.bin") != NONE; }), "fixture with a locked file is in the tree");
        HANDLE lock = CreateFileW((root + L"\\busy\\locked.bin").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        app.Delete(At(app, L"busy"), true);
        Check(Until(app, [&] { return !app.pendingDeletes; }) && At(app, L"busy\\locked.bin") != NONE && At(app, L"busy\\free.bin") == NONE, "a partly deleted folder keeps exactly what is still on disk");
        Check(app.status.find(L"locked.bin") != std::wstring::npos, "the status names the file that refused");
        Check(!(app.model->n[At(app, L"busy")].flags & NF_PENDING), "the folder is not stuck as being deleted");
        CloseHandle(lock);
        app.Delete(At(app, L"busy"), true);
        Check(Until(app, [&] { return !app.pendingDeletes && At(app, L"busy") == NONE; }), "it deletes once the lock is gone");

        // a folder of the index turned into a junction behind our back: what it points to must survive
        CreateDirectoryW((root + L"\\trap").c_str(), nullptr); CreateDirectoryW((root + L"\\trap\\in").c_str(), nullptr);
        Put(root + L"\\trap\\in\\keep.txt", 5000);
        CreateDirectoryW((side + L"\\target").c_str(), nullptr); Put(side + L"\\target\\keep.txt", 5000);
        Check(Until(app, [&] { return At(app, L"trap\\in\\keep.txt") != NONE; }), "trap fixture is in the tree");
        DeleteFileW((root + L"\\trap\\in\\keep.txt").c_str()); RemoveDirectoryW((root + L"\\trap\\in").c_str());
        const std::wstring mk2 = L"/c mklink /J \"" + root + L"\\trap\\in\" \"" + side + L"\\target\" >nul";
        se.lpParameters = mk2.c_str(); se.hProcess = nullptr;
        if (ShellExecuteExW(&se) && se.hProcess) { WaitForSingleObject(se.hProcess, 5000); CloseHandle(se.hProcess); }
        const bool trapped = GetFileAttributesW((root + L"\\trap\\in\\keep.txt").c_str()) != INVALID_FILE_ATTRIBUTES && At(app, L"trap\\in\\keep.txt") != NONE;
        app.Delete(At(app, L"trap"), true);
        Check(Until(app, [&] { return !app.pendingDeletes && At(app, L"trap") == NONE; }) && trapped, "a folder with a swapped-in junction is deleted from a stale index");
        Check(GetFileAttributesW((side + L"\\target\\keep.txt").c_str()) != INVALID_FILE_ATTRIBUTES, "the file behind the swapped-in junction is untouched");

        // a parent confirmed while its child is still being deleted
        CreateDirectoryW((root + L"\\outer").c_str(), nullptr); CreateDirectoryW((root + L"\\outer\\inner").c_str(), nullptr);
        for (int i = 0; i < 300; i++) Put(root + L"\\outer\\inner\\q" + std::to_wstring(i), 100);
        Check(Until(app, [&] { uint32_t q = At(app, L"outer\\inner"); return q != NONE && app.model->n[q].files == 300; }), "nested fixture is in the tree");
        app.Delete(At(app, L"outer\\inner"), true); app.Delete(At(app, L"outer"), true);
        Check(app.pendingDeletes == 1 && app.deleteQueue.size() == 1, "the parent waits for the child instead of racing it");
        Check(Until(app, [&] { return !app.pendingDeletes && app.deleteQueue.empty() && At(app, L"outer") == NONE; }) && Same(app), "then both are gone and the tree matches the disk");

        // Recycle Bin, one operation for several items
        app.StartDelete({root + L"\\f3.bin", root + L"\\f4.bin"}, false);
        Check(Until(app, [&] { return !app.pendingDeletes && At(app, L"f3.bin") == NONE && At(app, L"f4.bin") == NONE; }, 20), "several items go to the Recycle Bin in one operation");
        Check(EmptyOwnRecycled(root) == 2, "both are really in the Recycle Bin (and taken out again)");

        // search survives background changes
        app.leftTab = 1; app.filter = L"p1"; app.ApplyFilter();
        Put(root + L"\\p1-late.dat", 400000);
        Check(Until(app, [&] { return !app.filterActive && !app.fileRows.empty() && app.fileRows[0] == At(app, L"p1-late.dat"); }), "a running or finished search keeps its results and gains the new match");
        DeleteFileW((root + L"\\p1-late.dat").c_str());
        Check(Until(app, [&] { return At(app, L"p1-late.dat") == NONE && !app.filterActive; }) && app.fileRows.size() > 100, "a disk change does not empty the search results");
        app.filter = L"p"; app.ApplyFilter(); app.filesDirty = true; app.CancelWork(); app.filesSyncAt = 0; app.SyncFilesSoon();
        Check(!app.searchThread.joinable(), "a list update after Esc waits for the cancelled search to let go of the list");
        app.filter.clear(); app.ApplyFilter(); app.leftTab = 0;

        // storm
        std::mt19937 rng(7);
        std::vector<std::wstring> dirs{root}; std::vector<std::wstring> files;
        for (int step = 0; step < 4000; step++) {
            const int what = rng() % 10;
            const std::wstring base = dirs[rng() % dirs.size()], name = base + L"\\s" + std::to_wstring(step);
            if (what == 0 && dirs.size() < 40) { if (CreateDirectoryW(name.c_str(), nullptr)) dirs.push_back(name); }
            else if (what < 5) { if (Put(name + L".log", rng() % 20000)) files.push_back(name + L".log"); }
            else if (what < 7 && !files.empty()) Put(files[rng() % files.size()], rng() % 40000);
            else if (what == 7 && !files.empty()) { size_t k = rng() % files.size(); if (MoveFileExW(files[k].c_str(), (name + L".ren").c_str(), 0)) files[k] = name + L".ren"; }
            else if (!files.empty()) { size_t k = rng() % files.size(); if (DeleteFileW(files[k].c_str())) files.erase(files.begin() + k); }
            if (step % 50 == 0) Pump(app);
        }
        Check(Same(app), "after 4000 random creates, writes, renames and deletes the tree equals the disk");
        Check(app.modelGen == gen, "and all of it without a single rescan");

        // compacting a tree with live additions
        auto packed = ExtractScan(*app.model, 0);
        Check(packed && Listing(*BuildModel({packed})) == Listing(*app.model), "a rebuild keeps everything that was added live");
        // the scanned folder itself goes away and comes back
        MoveFileExW(root.c_str(), (side + L"\\parked").c_str(), 0);
        Check(Until(app, [&] { return !app.model->Live(app.model->vols[0].node); }), "the scanned folder disappearing empties the tree");
        CreateDirectoryW(root.c_str(), nullptr); CreateDirectoryW((root + L"\\again").c_str(), nullptr); Put(root + L"\\again\\a.bin", 100);
        app.diskChanges.changes.push_back(DiskChange{root + L"\\again\\a.bin", true, false, 0, 100, 0, 0});
        Check(Until(app, [&] { return !app.building && app.modelGen != gen && At(app, L"again\\a.bin") != NONE; }), "and coming back it is scanned once instead of being polled forever");
        app.StopSearch(); app.diskRefresh.Stop(); KillTimer(app.hwnd, 3); KillTimer(app.hwnd, 4);
        if (app.filesThread.joinable()) app.filesThread.join();
        DestroyWindow(app.hwnd); g_app = nullptr;
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec); std::filesystem::remove_all(side, ec);
    Check(!std::filesystem::exists(root) && !std::filesystem::exists(side), "owned folders are removed");
    Check([] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }(), "the test never becomes the foreground program");
    CoUninitialize(); std::printf("%d checks, %d failures\n", checks, failures); return failures ? 1 : 0;
}
