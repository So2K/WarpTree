// Real map/list handlers, synthetic model and a hidden window. No host input.
#include "../src/views.h"
#include <cstdio>
#include <cmath>
#include <filesystem>

static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
static HWND captured = nullptr;
static HWND WINAPI TestCapture(HWND h) { HWND old = captured; captured = h; return old; }
static BOOL WINAPI TestRelease() {
    HWND old = captured; captured = nullptr;
    if (old) WndProc(old, WM_CAPTURECHANGED, 0, 0);
    return TRUE;
}
static bool testShift = false, testControl = false;
static SHORT WINAPI TestKey(int key) { return ((key == VK_SHIFT && testShift) || (key == VK_CONTROL && testControl)) ? (SHORT)0x8000 : 0; }
static HCURSOR WINAPI TestCursor(HCURSOR) { return nullptr; }
#define SetCapture TestCapture
#define ReleaseCapture TestRelease
#define GetKeyState TestKey
#define SetCursor TestCursor
#define wWinMain InactiveAppEntry
#include "../src/app.cpp"
#undef wWinMain
#undef SetCursor
#undef GetKeyState
#undef ReleaseCapture
#undef SetCapture

static int checks = 0, failures = 0;
static void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
}
static std::unique_ptr<Model> Fixture() {
    auto scan = std::make_shared<VolScan>();
    scan->root = L"X:\\";
    auto add = [&](const std::wstring& name, uint32_t parent, bool dir, uint64_t size) {
        Node node{};
        node.parent = parent; node.ext = NONE;
        node.flags = NF_LIVE | (dir ? NF_DIR : 0);
        node.nameOff = (uint32_t)scan->names.size(); node.nameLen = (uint16_t)name.size();
        scan->names.insert(scan->names.end(), name.begin(), name.end());
        node.alloc = node.size = size;
        scan->nodes.push_back(node);
        return (uint32_t)scan->nodes.size() - 1;
    };
    add(L"X:", NONE, true, 0);
    scan->nodes[0].flags |= NF_VOLROOT;
    const uint32_t folder = add(L"ShowcaseTakes", 0, true, 0);
    for (unsigned i = 0; i < 45; ++i) add(L"other" + std::to_wstring(i) + L".bin", folder, false, 8000 + i);
    const uint32_t sub = add(L"dou", folder, true, 0);
    add(L"take.mp4", sub, false, 4000);
    add(L"sheet.jpg", sub, false, 2000);
    return BuildModel({scan});
}

int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    App app;
    g_app = &app;
    app.testRun = true; app.demoMode = true;
    app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"WarpTree selection fixture", WS_OVERLAPPED, -32000, -32000, 1100, 700, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!app.hwnd) return 2;
    app.S = 1;
    app.rcList = RC(0, 0, 420, 200);
    app.rcLeft = app.rcList;
    app.rcMap = RC(430, 0, 1100, 650);
    app.rcTypes = RC(0, 400, 400, 600);
    app.model = Fixture();
    app.expanded.assign(app.model->n.size(), 0);
    const uint32_t root = app.model->vols[0].node;
    const uint32_t target = app.FindByPath(L"X:\\ShowcaseTakes\\dou\\take.mp4");
    const uint32_t parent = app.model->n[target].parent;
    const uint32_t sibling = app.FindByPath(L"X:\\ShowcaseTakes\\dou\\sheet.jpg");
    app.expanded[root] = 1;
    app.BuildRows();
    app.bub.Reset(root);
    app.bub.FitAll(app.rcMap, true);
    app.lt.Reset(root);
    app.lt.FitAll(app.rcMap, true);
    app.sv.Reset(root);
    Check(app.model->Name(target) == L"take.mp4", "synthetic file resolves exactly");

    app.view = 1;
    app.bub.drawn = {{target, 700, 250, 45, 1, 3}};
    app.OnMouseDown(700, 250, false);
    app.OnMouseUp(700, 250);
    int row = app.RowOf(target);
    Check(app.sel == target && row >= 0 && app.treeTop <= row && row < app.treeTop + app.VisibleRows(), "bubble single click expands and scrolls exact file into left tree");
    Check(app.bub.focus == root, "bubble single click keeps map camera focus");

    app.leftTab = 0;
    app.sel = sibling;
    app.OnMouseDown(700, 250, false);
    app.OnMouseMove(720, 250);
    app.OnMouseUp(720, 250);
    Check(app.sel == sibling, "bubble drag pans without selecting a different file");
    app.OnMouseDown(700,250,false);
    captured=nullptr;
    WndProc(app.hwnd,WM_CAPTURECHANGED,0,(LPARAM)reinterpret_cast<HWND>(1));
    app.OnMouseUp(700,250);
    Check(app.sel==sibling && app.drag==0,"unexpected capture loss still cancels a pending bubble click");

    app.leftTab = 0;
    app.Reveal(target, false);
    row = app.RowOf(target);
    const float y = app.rcList.top + app.HdrH() + (row - app.treeTop + 0.5f) * app.RowH();
    app.bub.focus = root;
    app.OnMouseDown(250, y, false);
    app.OnMouseUp(250, y);
    Check(app.sel == target && app.bub.focus == target, "single file click in left tree targets the exact bubble");
    app.bub.camX = app.bub.tX; app.bub.camY = app.bub.tY; app.bub.camS = app.bub.tS;
    app.bub.Frame(*app.model, app.rcMap, NONE, target, NONE);
    bool highlighted = false;
    for (const auto& circle : app.bub.inst) if (circle.kind & 16) highlighted = true;
    Check(highlighted, "selected file bubble is actually emitted with highlight after navigation");

    app.leftTab = 1;
    for (uint32_t i = 1; i < app.model->n.size(); ++i) if (!app.model->IsDir(i) && i != target) app.fileRows.push_back(i);
    app.fileRows.push_back(target);
    app.fileTop = app.fileSel = 0;
    app.bub.drawn = {{target, 700, 250, 45, 1, 3}};
    app.OnMouseDown(700, 250, false); app.OnMouseUp(700, 250);
    const int fileRow = (int)app.fileRows.size() - 1;
    Check(app.leftTab == 1 && app.fileSel == fileRow && app.fileTop <= fileRow && fileRow < app.fileTop + app.VisibleRows(), "map click synchronizes selected row and scroll in Files tab");
    app.fileRows = {sibling};
    app.filter = L"*.jpg";
    app.Reveal(target, false);
    row = app.RowOf(target);
    Check(app.leftTab == 0 && app.sel == target && app.filter == L"*.jpg" && row >= app.treeTop && row < app.treeTop + app.VisibleRows(), "filtered-out map file reveals in tree without deleting file filter");

    app.view = 0;
    app.sel = sibling;
    app.tm.rects = {{650, 210, 750, 290, target, 0, 3}};
    app.OnMouseDown(700, 250, false); app.OnMouseUp(700, 250);
    Check(app.sel == target && app.RowOf(target) >= 0, "classic treemap single click reveals exact tree file");

    app.view = 6;
    app.sel = sibling;
    app.lt.hits = {{target, 700, 250, 700, 250, 45, true}};
    app.OnMouseDown(700, 250, false); app.OnMouseUp(700, 250);
    Check(app.sel == target, "L-tree single click reveals exact tree file");
    app.sel = sibling;
    app.OnMouseDown(700, 250, false); app.OnMouseMove(720, 250); app.OnMouseUp(720, 250);
    Check(app.sel == sibling, "L-tree drag does not select hovered file");

    app.view = 4;
    app.sv.flame = true;
    app.sv.hits = {{target, 650, 210, 750, 290, 3}};
    app.sel = sibling;
    app.OnMouseDown(700, 250, false); app.OnMouseUp(700, 250);
    Check(app.sel == target, "flame single click reveals exact tree file");
    app.sel = sibling;
    app.OnMouseDown(700, 250, false); app.OnMouseMove(720, 250); app.OnMouseUp(720, 250);
    Check(app.sel == sibling, "flame drag does not select hovered file");

    app.view = 3;
    app.sv.flame = false;
    app.sv.cx = 700; app.sv.cy = 250;
    app.sv.hits = {{target, 40, 60, -0.01f, 0.01f, 3}};
    app.sel = sibling;
    app.OnMouseDown(700, 200, false); app.OnMouseUp(700, 200);
    Check(app.sel == target, "sunburst single click reveals exact tree file");

    app.view = 5;
    app.city.Build(*app.model, root);
    app.city.Frame(app.rcMap, NONE, NONE);
    int picked = -1; float cityX = 0, cityY = 0;
    for (float py = app.rcMap.top + 10; py < app.rcMap.bottom && picked < 0; py += 5)
        for (float px = app.rcMap.left + 10; px < app.rcMap.right; px += 5) {
            const int p = app.city.Pick(px, py);
            if (p >= 0 && !app.model->IsDir(app.city.boxes[p].node)) { picked = p; cityX = px; cityY = py; break; }
        }
    Check(picked >= 0, "city actual projection yields a selectable file building");
    if (picked >= 0) {
        const uint32_t cityFile = app.city.boxes[picked].node;
        app.sel = NONE;
        app.OnMouseDown(cityX, cityY, false);
        app.city.Frame(app.rcMap, NONE, NONE);
        app.OnMouseUp(cityX, cityY);
        row = app.RowOf(cityFile);
        Check(app.sel == cityFile && row >= app.treeTop && row < app.treeTop + app.VisibleRows(), "city single click reveals projected file in left tree");
        app.sel = NONE;
        app.OnMouseDown(cityX, cityY, false); app.OnMouseMove(cityX + 20, cityY); app.OnMouseUp(cityX + 20, cityY);
        Check(app.sel == NONE, "city orbit drag preserves selection");
    }

    app.view = 1;
    app.leftTab = 1;
    app.Reveal(parent, false);
    Check(app.leftTab == 0 && app.sel == parent, "map folder selection reveals folder in tree from Files tab");
    app.bub.drawn = {{parent, 700, 250, 45, 0, 2}};
    app.bub.focus = root;
    app.OnMouseDown(700, 250, true); app.OnMouseUp(700, 250);
    Check(app.sel == parent && app.bub.focus == parent, "folder double click retains existing map navigation");
    uint32_t anyFile = 1; while (app.model->IsDir(anyFile) || !app.model->Live(anyFile)) anyFile++;
    // found by the monkey: Ctrl with a double click takes the only selected file off, then nothing is selected
    app.view = 1; app.leftTab = 1; app.fileRows = {anyFile}; app.fileTop = 0; app.picked.clear(); app.sel = NONE;
    app.OnMouseDown(100, app.rcList.top + app.HdrH() + app.RowH() / 2, false); app.OnMouseUp(100, app.rcList.top + app.HdrH() + app.RowH() / 2);
    const bool chosen = app.sel == anyFile;
    testControl = true;
    app.OnMouseDown(100, app.rcList.top + app.HdrH() + app.RowH() / 2, true); app.OnMouseUp(100, app.rcList.top + app.HdrH() + app.RowH() / 2);
    testControl = false;
    Check(chosen && app.sel == NONE, "Ctrl with a double click on the only selected file is harmless");
    // with another item still selected, that one must not be opened instead (a folder would switch to the tree)
    app.fileRows = {anyFile, parent}; app.leftTab = 1; app.picked = {anyFile, parent}; app.sel = anyFile;
    testControl = true;
    app.OnMouseDown(100, app.rcList.top + app.HdrH() + app.RowH() / 2, true); app.OnMouseUp(100, app.rcList.top + app.HdrH() + app.RowH() / 2);
    testControl = false;
    Check(app.leftTab == 1 && app.sel == parent, "Ctrl with a double click never opens another selected item");
    Check([] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }(), "hidden synthetic handler test leaves foreground unchanged");
    g_app = nullptr;
    DestroyWindow(app.hwnd);
    CoUninitialize();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
