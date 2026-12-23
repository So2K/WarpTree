// WarpTree: disk space analyser. Win32 + D3D11 (maps) + Direct2D/DirectWrite (UI).
#include "views.h"
#include "city.h"
#include "zoommap.h"
#include "fractal.h"
#include "disk_refresh.h"
#include <array>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <exdisp.h>
#include <shldisp.h>
#include <dwmapi.h>
#include <shlwapi.h>
#include <execution>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <deque>
#include <condition_variable>
#include <functional>
#include <utility>
#include <ctime>
#include <psapi.h>
#include <cstdio>

// UI language: Russian or English, chosen in the toolbar (default: the system UI language).
static std::atomic<bool> g_en{false};
static inline const wchar_t* T(const wchar_t* ru, const wchar_t* en) { return g_en ? en : ru; }
extern std::atomic<const wchar_t*> g_pcName;

std::shared_ptr<VolScan> ScanTarget(const std::wstring& target, bool forceWalk, std::atomic<uint64_t>* prog, std::wstring* note, unsigned threads = 0, const std::atomic<bool>* cancel = nullptr);
int RunBench(int argc, wchar_t** argv);
std::shared_ptr<VolScan> MakeDemoScan();
struct SearchQuery { std::vector<std::wstring> terms; uint32_t extId = NONE; bool hasExt = false; bool impossible = false; };
SearchQuery ParseQuery(const Model& m, const std::wstring& q);
bool QueryRefines(const std::wstring& nq, const std::wstring& oq, const Model& m);
bool RunSearch(const Model& m, const uint32_t* src, size_t n, const SearchQuery& q, const std::atomic<uint64_t>& gen, uint64_t myGen, std::vector<uint32_t>& out, const uint64_t* masks);
bool BuildMasks(const Model& m, const std::vector<uint32_t>& files, std::vector<uint64_t>& out, const std::atomic<uint64_t>* gen = nullptr, uint64_t myGen = 0, const std::atomic<bool>* cancel = nullptr);
void InstallCrashHandler();
uint64_t NameMask(const wchar_t* s, int n);
static std::wstring LongPath(const std::wstring& path);
static bool Gone(const std::wstring& path);

#define WM_SCANDONE (WM_APP + 1)
#define WM_MODELREADY (WM_APP + 2)
#define WM_DELDONE (WM_APP + 3)
#define WM_TYPENAME (WM_APP + 4)
#define WM_FILESREADY (WM_APP + 5)
#define WM_SEARCHDONE (WM_APP + 6)
#define WM_UPDATEINFO (WM_APP + 7)
#define WM_UPDATEREADY (WM_APP + 8)
#define WM_DISKREFRESH (WM_APP + 9)
#define WM_PATHCHECK (WM_APP + 10)
#define WM_DRIVES (WM_APP + 11)
struct PathCheck { std::wstring path; DWORD attributes; uint64_t generation; };
static LRESULT CALLBACK PathEditProc(HWND, UINT, WPARAM, LPARAM);

// ---------- theme ----------
static const uint32_t C_BG = 0x0C0E12, C_PANEL = 0x14171D, C_HDR = 0x14171D, C_LINE = 0x232933, C_TEXT = 0xE7EAF0,
                      C_DIM = 0x7B8594, C_ACC = 0x6C8CFF, C_SEL = 0x1F2D52, C_ALT = 0x14171D, C_BAR = 0x5B7BF0,
                      C_WARN = 0xF2B544, C_FOLDER = 0xF0C35C, C_HOVER = 0x1B2029, C_CHIP = 0x181C23, C_MAPBG = 0x101317;

static inline D2D1_RECT_F RC(float l, float t, float r, float b) { return D2D1::RectF(l, t, r, b); }
static inline bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// ---------- text layout cache ----------
struct TextCache {
    struct E { ComPtr<IDWriteTextLayout> l; };
    // Two generations: what was not asked for since the last turn-over is let go a few at a time. Freeing thousands
    // of layouts at once stopped the window for 60-90 ms, every few seconds of a zoom.
    std::unordered_map<uint64_t, E> map, old;
    std::vector<E> gone;
    void Clear() { map.clear(); old.clear(); gone.clear(); }
    void Sweep() { for (int i = 0; i < 60 && !gone.empty(); i++) gone.pop_back(); }  // once a frame
    IDWriteTextLayout* Get(IDWriteFactory* f, IDWriteTextFormat* fmt, const wchar_t* s, UINT32 len, float w, float h) {
        uint64_t k = 1469598103934665603ull;
        for (UINT32 i = 0; i < len; i++) k = (k ^ s[i]) * 1099511628211ull;
        k ^= (uint64_t)(uintptr_t)fmt * 0x9E3779B97F4A7C15ull;
        k ^= ((uint64_t)(uint32_t)(w * 4) << 20) ^ ((uint64_t)(uint32_t)(h * 4) << 42) ^ len;
        auto it = map.find(k);
        if (it != map.end()) return it->second.l.Get();
        if (auto was = old.find(k); was != old.end()) {
            ComPtr<IDWriteTextLayout> l = std::move(was->second.l);
            if (l) { auto* p = l.Get(); map.emplace(k, E{std::move(l)}); return p; }
        }
        if (map.size() > 3000 && gone.empty()) {
            gone.reserve(old.size());
            for (auto& [key, e] : old) if (e.l) gone.push_back(std::move(e));
            old = std::move(map); map = {}; map.reserve(4000);
        }
        ComPtr<IDWriteTextLayout> l;
        if (FAILED(f->CreateTextLayout(s, len, fmt, std::max(1.f, w), std::max(1.f, h), &l))) return nullptr;
        auto* p = l.Get();
        map.emplace(k, E{l});
        return p;
    }
};

struct Row { uint32_t node; uint16_t depth; };
struct Btn { D2D1_RECT_F r; int id; };

enum { B_SCAN_ALL = 1, B_FOLDER, B_RESCAN, B_ELEVATE, B_VIEW0, B_VIEW1, B_VIEW2, B_TAB_TREE, B_TAB_FILES, B_UP, B_FIT, B_VIEW3 = 60, B_VIEW4 = 61, B_VIEW5 = 62, B_VIEW6 = 63, B_LANG = 64, B_UPDATE = 65, B_STOP = 66, B_VIEW7 = 67, B_VIEW8 = 68, B_VIEW9 = 69, B_LEGEND = 70, B_PACE0 = 80, B_PACE1 = 81, B_PACE2 = 82, B_FUN = 83, B_SHAPE0 = 84, B_SHAPE1 = 85, B_SHAPE2 = 86, B_VIEW10 = 87, B_PATH = 88, B_PATHCOPY = 89, B_DRIVE = 100 };

struct Job {
    std::wstring target;
    std::atomic<uint64_t> prog{0};
    std::atomic<bool> done{false};
    std::atomic<bool> cancel{false};
    size_t liveCount = 0;
    std::shared_ptr<VolScan> res;
    std::wstring note;
    double t0 = 0;
    std::thread th;
};

struct Drive { wchar_t letter; std::wstring label, fs; uint64_t total = 0, freeBytes = 0; UINT type = 0; };

struct DelItem { uint32_t node; std::wstring path; uint64_t alloc = 0; bool ok = false; };
struct DelResult {
    uint64_t modelGen = 0;
    bool permanent = false;
    std::vector<DelItem> items;                       // what the user asked to delete
    std::vector<uint32_t> removedFiles, removedDirs;  // permanent mode, used when something inside survived
    size_t objects = 0, failed = 0;
    DWORD error = 0; std::wstring errorPath;          // the first thing that refused
    double seconds = 0;
};

class App {
public:
    HWND hwnd = nullptr;
    Gfx g;
    float S = 1;
    TextCache tc;
    ComPtr<IDWriteTextFormat> fL, fR, fC, fB, fSmall, fBig, fLab[4], fLabR[4];
    ComPtr<ID2D1PathGeometry> triOpen, triClosed;
    const wchar_t* uiFont = L"Segoe UI";
    int hoverRow = -1, hoverType = -1;
    void Card(D2D1_RECT_F r, bool fill = true);
    void MapFrame(D2D1_RECT_F r);
    void ViewIcon(int v, float cx, float cy, uint32_t col);
    void Ring(float cx, float cy, float r, double frac, uint32_t col);

    std::unique_ptr<Model> model;
    uint64_t modelGen = 0, modelVer = 0;
    std::vector<std::shared_ptr<VolScan>> pendingScans;   // finished scans waiting for the next model build
    std::vector<std::unique_ptr<Job>> jobs;
    bool building = false, pendingBuild = false;
    std::shared_ptr<std::atomic<bool>> buildCancel;
    std::unique_ptr<Model> pendingModel;
    std::vector<std::unique_ptr<DelResult>> pendingDeleteResults;
    DiskRefresh diskRefresh;
    DiskRefreshBatch diskChanges;                        // seen on disk, not in the model yet (it waits for scans and builds)
    std::unordered_map<std::wstring, double> autoScanAt; // last rescan the program started by itself, per root
    std::vector<uint32_t> filesAdded;                    // nodes that need a (new) place in allFiles
    bool filesDirty = false, filesBuilt = false, searchInterrupted = false;
    void MarkMoved(uint32_t node);
    double mapBumpAt = 0;
    std::wstring changeDir; uint32_t changeDirNode = NONE;  // parent of the last applied change
    std::unordered_map<std::wstring, uint32_t> changeKids; bool changeKidsReady = false;
    bool ApplyChange(const DiskChange& c);
    uint32_t ChangeChild(const std::wstring& name);
    uint32_t FindExact(const std::wstring& p) const;
    void BumpMap(bool now);
    void MoveSelection();
    void RefreshRows();
    void SyncFiles();
    void SyncFilesSoon();
    double filesSyncAt = 0;
    std::vector<Drive> drives;
    bool elevated = false;
    std::wstring lastStat;

    int view = 0;      // 0 classic, 1 bubbles, 2 tiles
    int leftTab = 0;   // 0 tree, 1 files
    std::vector<Row> rows;
    std::vector<uint8_t> expanded;
    uint32_t sel = NONE, hover = NONE;
    std::unordered_set<uint32_t> picked;
    uint32_t selectionAnchor = NONE;
    HWND pathEdit = nullptr;
    HFONT pathFont = nullptr;
    float pathFontScale = 0;
    WNDPROC oldPathProc = nullptr;
    std::wstring shownPath;
    uint64_t navigationGeneration = 0;
    std::deque<std::pair<std::vector<std::wstring>, bool>> deleteQueue;  // confirmed by the user, waiting for the index
    int treeTop = 0, typeTop = 0, fileTop = 0;
    int sortCol = 3; bool sortDesc = true;
    float colW[9] = {360, 96, 84, 84, 76, 76, 68, 132, 64};
    int typeSel = -1;
    uint32_t hiExt = NONE;

    std::vector<uint32_t> allFiles, fileRows;
    std::vector<uint64_t> allMask, pendingMask; std::vector<uint32_t> pendingRows;  // name signatures, same order as allFiles (built by the search worker)
    std::wstring filter;
    bool filterFocus = false;
    int fileSel = -1;

    Treemap tm;
    Bubbles bub;
    SliceView sv;   // sunburst (view 3) and flame (view 4)
    City city;      // 3D (view 5)
    LTree lt;       // L-tree (view 6)
    Galaxy gal;     // galaxy (view 7)
    Glass glass;    // stained glass (view 8)
    Graph graph;    // graph (view 9)
    Fractal fr;     // fractal (view 10)
    uint32_t autoSel = NONE;  // chosen by the program, not by the user
    // The treemap and the city are laid out beside the window; the last picture stays until the new one is whole.
    struct MapJob { std::thread th; std::atomic<bool> done{false}, quit{false}; int view = 0; uint64_t ver = 0; Treemap tm; City city; std::vector<int> order; } mapJob;
    bool mapNow = false; double mapBuiltAt = 0;
    void StartMap(uint32_t root);
    bool MapReady(uint32_t root);     // takes over what is ready; true: the picture on screen is good for now
    void HaltMaps();                  // the model is about to change: nobody may be reading it
    bool Sync() const { return uiTest || (perfMode && !liveRun) || fixedDt > 0 || !shotPath.empty() || !promoPath.empty(); }  // tests wait for the picture
    App() = default;
    ~App() { HaltMaps(); }
    ZoomMap* Zm() { return view == 6 ? (ZoomMap*)&lt : view == 7 ? (ZoomMap*)&gal : view == 8 ? (ZoomMap*)&glass : view == 9 ? (ZoomMap*)&graph : view == 10 ? (ZoomMap*)&fr : nullptr; }
    void DrawFaces();
    void DrawFace(int kind, float x, float y, float r, float a);
    bool MakeFaces(double budget = 1e9);  // false: not finished yet
    int faceNext = 0; double faceStep = 0; bool faceIdle = false, faceBad = false; ComPtr<ID2D1BitmapRenderTarget> faceRt;
    static constexpr int FACE_COLS = 6, FACE_SHEETS = 5;  // cells of 16 to 256 px
    ComPtr<ID2D1Bitmap> faceSheet[FACE_SHEETS]; ComPtr<IDWriteTextFormat> faceFmt; ID2D1DeviceContext* faceDc = nullptr; double faceMs = 0;
    D2D1_RECT_F LegendRect() const;
    std::vector<std::pair<D2D1_RECT_F, uint32_t>> foldRows;  // the list of folders of the fractal
    void DrawLegend();
    void DrawMapButtons();
    void DrawHoverCard();
    std::vector<std::pair<int, uint64_t>> legend; uint64_t legendVer = ~0ull; bool legendFun = false;
    float shotZoom = 0;               // --zoom: how far a test shot zooms in at the cursor
    float shotMx = -1, shotMy = -1;   // --mouse: where the cursor is on a test shot
    void ForgetMaps() { bub.packs.clear(); lt.ForgetAll(); gal.ForgetAll(); glass.ForgetAll(); graph.ForgetAll(); fr.ForgetAll(); }
    void ForgetMaps(uint32_t node) { bub.packs.erase(node); lt.Forget(node); gal.Forget(node); glass.Forget(node); graph.Forget(node); fr.Forget(node); }
    void DrawZoomLabels(ZoomMap& z);
    bool deleteStarted = false, bombShot = false, bombDone = false;
    double lastDragMove = 0; bool rightDown = false, midDown = false, spaceDown = false;
    void PanView(float dx, float dy);
    void SetView(int v);
    void KeyMenu();
    void FilterChanged();
    size_t filterCaret = 0; float filterShift = 0; std::wstring caretFor;
    int wheelRest = 0; float minWide = 800; bool closing = false; double watchTry = 0, closeAt = 0, lostAt = 0; uint64_t drivesAsked = 0; std::wstring missing;
    bool Revive();
    void DrivesLater();
    void PathBox(uint32_t node);      // keeps the hidden edit box of the path bar in step
    void DrawCrumb(uint32_t node);
    void ClosePath();
    bool pathEditing = false; D2D1_RECT_F rcPath{};
    // What the current map shows, tied to a folder: when sizes change everything is laid out anew, and the camera follows that folder.
    struct Look { uint32_t node = NONE; double x = 0, y = 0, r = 1; std::wstring path; };
    Look TakeLook();
    void KeepLook(Look look);
    std::vector<uint32_t> crumbChain;
    void CityKeys();
    void BombDelete(uint32_t node);
    void DrawCityLabels();
    std::vector<int> cityLabelOrder;
    bool Side() const { return view == 1 || view >= 3; }  // tree on the left, map on the right
    void FlyMap(uint32_t node) {
        if (!model || node == NONE) return;
        uint32_t d = model->IsDir(node) ? node : model->n[node].parent;
        if (view == 1) bub.FlyTo(*model, node, rcMap);
        else if (view == 5) city.FlyTo(*model, node);
        else if (auto* z = Zm()) { z->KeepFit(rcMap); z->FlyTo(*model, node, rcMap); }
        else if (view >= 3) sv.ZoomTo(*model, d);
    }
    void DrawTreemapLabels();
    void DrawSliceLabels();
    double lastFrame = 0;
    bool animating = false;

    float splitX = 0.64f, splitY = 0.60f, bubSplit = 0.36f;
    D2D1_RECT_F rcTool{}, rcLeft{}, rcTypes{}, rcMap{}, rcStatus{}, rcTabs{}, rcList{}, rcFilter{};
    std::vector<Btn> btns;
    int drag = 0; int dragCol = -1; float dragStart = 0, dragVal = 0;
    float mx = 0, my = 0, downX = 0, downY = 0;
    bool panMoved = false;
    int focusArea = 0;  // 0 tree/list, 1 types, 2 map

    std::mutex typeMu;
    std::unordered_map<std::wstring, std::wstring> typeNames;
    std::deque<std::wstring> typeQueue;
    std::condition_variable typeCv;
    std::unordered_set<std::wstring> typeAsked;
    std::thread typeThread; int typeTongue = 0;  // language of the names, counted under typeMu
    bool quitting = false;

    std::wstring shotPath, flyPath; int shotFrames = 0;
    bool perfMode = false, testRun = false, liveRun = false; double renderMs = 0, segWalk = 0, segUi = 0, segPresent = 0;
    void RunPerf();
    bool demoMode = false;
    std::wstring updVersion, updUrl, updSha; bool updBusy = false;
    void StartUpdateCheck();
    void InstallUpdate();
    std::wstring promoPath;
    void RunPromo();
    std::function<void()> beforePresent;
    double fixedDt = 0;
    std::wstring capTitle, capSub; float capAlpha = 0;
    ComPtr<IDWriteTextFormat> fCap, fCapSub;
    void RunUiTest();
    void RunDelTest();
    std::wstring delTestRoot;
    bool uiTest = false;
    double startTime = 0, firstModelTime = 0, allReady = 0;
    std::wstring status;
    uint32_t pendingDeletes = 0;
    IContextMenu2* cm2 = nullptr;
    IContextMenu3* cm3 = nullptr;
    HMENU shellSub = nullptr;               // the Explorer part of the open menu, filled when it is first opened
    std::function<void()> fillShellSub;

    // ---- lifecycle ----
    void CreateFonts();
    void LoadSettings();
    void SaveSettings();
    void EnumDrives();
    void StartScan(const std::wstring& target);
    void CancelWork();
    void BackgroundTick();
    void RefreshDisks();
    void OnDiskRefresh();
    void QueueRescan(const std::wstring& path);
    void OnScanDone();
    void RequestBuild();
    void OnModel(Model* m);
    void Layout();
    void Render();
    void Invalidate() { InvalidateRect(hwnd, nullptr, FALSE); }

    // ---- tree ----
    void SortedKids(uint32_t node, std::vector<uint32_t>& out);
    void AppendRows(uint32_t node, uint16_t depth, std::vector<Row>& out);
    void BuildRows();
    void Toggle(size_t row);
    void Reveal(uint32_t node, bool flyBubbles);
    int RowOf(uint32_t node) const;
    uint32_t FindByPath(const std::wstring& p) const;
    void SelectRow(int r);
    bool Selected(uint32_t node) const { return node == sel || picked.contains(node); }
    void SelectRange(int row, bool extend, bool toggle = false);
    std::vector<uint32_t> SelectionRoots() const;
    void DeleteSelection(bool permanent);
    void NextDelete();
    void DeletePaths(const std::vector<std::wstring>& paths, bool permanent);
    void StartDelete(const std::vector<std::wstring>& paths, bool permanent);
    void EditPath();
    void NavigatePath(std::wstring path);
    void OnPathCheck(PathCheck* result);
    void EnsureVisible(int r);
    int VisibleRows() const;
    uint32_t MapRoot() const;
    uint32_t BubbleRoot() const;

    // ---- files ----
    void BuildAllFiles();
    void PrepareFilesAsync();
    void OnFilesReady(std::pair<uint64_t, std::vector<uint32_t>>* p);
    std::thread filesThread;
    std::atomic<bool> filesDone{true}, filesCancel{false};
    uint64_t filesGeneration = 0, filesModelGeneration = 0;
    std::vector<uint32_t> readyFiles; uint64_t readyFilesGen = 0;
    void ApplyFilter();
    void ApplyFilterSync();
    void StopSearch();
    void OnSearchDone();
    bool filterActive = false;               // a search is running
    std::thread searchThread;
    std::atomic<uint64_t> searchGen{0};
    std::mutex searchMu;
    std::vector<uint32_t> searchOut, searchSrc;
    uint64_t searchOutGen = 0, searchRunGen = 0;
    std::wstring searchQueryRun, doneQuery;
    uint64_t doneModelGen = ~0ull;
    double searchMs = 0, searchT0 = 0; bool searchIncremental = false;

    // ---- actions ----
    void ContextMenu(uint32_t node, POINT screen);
    void Delete(uint32_t node, bool permanent);
    void OnDeleteDone(DelResult* r);
    void PruneFiles(bool now = true);
    void ShowInExplorer(uint32_t node);
    void OpenItem(uint32_t node);  // the file itself with its default program (folders: show in Explorer)
    void CopyPath(uint32_t node);
    void Elevate();
    void PickFolder();

    // ---- input ----
    void OnMouseDown(float x, float y, bool dbl);
    void OnMouseUp(float x, float y);
    void OnMouseMove(float x, float y);
    void OnWheel(float x, float y, int delta);
    void OnKey(WPARAM vk);
    void OnChar(wchar_t c);
    void OnRightClick(float x, float y);

    // ---- drawing ----
    void Text(const std::wstring_view& s, D2D1_RECT_F r, IDWriteTextFormat* f, uint32_t col, float a = 1.f);
    void DrawToolbar();
    void DrawTabs();
    void DrawTree(D2D1_RECT_F area);
    void DrawFiles(D2D1_RECT_F area);
    void DrawTypes(D2D1_RECT_F area);
    void DrawMap();
    void DrawStatus();
    void DrawScrollbar(D2D1_RECT_F area, int total, int top, int vis, int id);
    float RowH() const { return std::round(24 * S); }
    float HdrH() const { return std::round(28 * S); }
    std::wstring TypeName(const std::wstring& ext);
    void TypeWorker();
};

static App* g_app = nullptr;

// ================= setup =================
void App::CreateFonts() {
    {   // Windows 11 ships Segoe UI Variable; fall back to Segoe UI elsewhere
        ComPtr<IDWriteFontCollection> fc; g.dw()->GetSystemFontCollection(&fc);
        UINT32 idx = 0; BOOL ok = FALSE;
        if (fc) fc->FindFamilyName(L"Segoe UI Variable Text", &idx, &ok);
        uiFont = ok ? L"Segoe UI Variable Text" : L"Segoe UI";
    }
    auto mk = [&](float px, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT al, ComPtr<IDWriteTextFormat>& out) {
        out.Reset();
        g.dw()->CreateTextFormat(uiFont, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"ru-ru", &out);
        out->SetTextAlignment(al);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> sign;
        g.dw()->CreateEllipsisTrimmingSign(out.Get(), &sign);
        out->SetTrimming(&tr, sign.Get());
    };
    mk(12.5f * S, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, fL);
    mk(12.5f * S, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, fR);
    mk(12.5f * S, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, fC);
    mk(12.5f * S, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, fB);
    mk(11.f * S, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, fSmall);
    mk(15.f * S, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, fBig);
    mk(30.f * S, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, fCap);
    mk(17.f * S, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, fCapSub);
    float ls[4] = {11, 13, 16, 21};
    for (int i = 0; i < 4; i++) {
        mk(ls[i] * S, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, fLab[i]);
        mk(ls[i] * 0.85f * S, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, fLabR[i]);
    }
    tc.Clear();
    ComPtr<ID2D1Factory> fac; g.dc()->GetFactory(&fac);
    auto tri = [&](bool open, ComPtr<ID2D1PathGeometry>& out) {
        out.Reset();
        D2D1_POINT_2F p[3];
        if (open) { p[0] = {-4 * S, -2 * S}; p[1] = {4 * S, -2 * S}; p[2] = {0, 3 * S}; }
        else { p[0] = {-2 * S, -4 * S}; p[1] = {-2 * S, 4 * S}; p[2] = {3 * S, 0}; }
        if (FAILED(fac->CreatePathGeometry(&out))) return;
        ComPtr<ID2D1GeometrySink> sk; out->Open(&sk);
        sk->BeginFigure(p[0], D2D1_FIGURE_BEGIN_FILLED); sk->AddLines(p + 1, 2); sk->EndFigure(D2D1_FIGURE_END_CLOSED); sk->Close();
    };
    tri(true, triOpen); tri(false, triClosed);
}

static std::wstring IniPath() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring d = n ? std::wstring(buf) + L"\\WarpTree" : L".";
    CreateDirectoryW(d.c_str(), nullptr);
    return d + L"\\warptree.ini";
}

void App::LoadSettings() {
    std::wstring ini = IniPath();
    {
        int lang = GetPrivateProfileIntW(L"ui", L"lang", -1, ini.c_str());
        if (lang < 0) lang = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_RUSSIAN || PRIMARYLANGID(LANGIDFROMLCID(GetUserDefaultLCID())) == LANG_RUSSIAN) ? 0 : 1;
        g_en = lang == 1;
        g_pcName = T(L"Этот компьютер", L"This PC");
    }
    view = GetPrivateProfileIntW(L"ui", L"view", 0, ini.c_str());
    view = std::clamp(view, 0, 10);
    gal.pace = std::clamp((int)GetPrivateProfileIntW(L"ui", L"pace", 1, ini.c_str()), 0, 2);
    fr.shape = std::clamp((int)GetPrivateProfileIntW(L"ui", L"form", 1, ini.c_str()), 0, 2);
    graph.SetFun(GetPrivateProfileIntW(L"ui", L"emoji", 0, ini.c_str()) == 1);
    wchar_t b[64];
    GetPrivateProfileStringW(L"ui", L"splitX", L"0.64", b, 64, ini.c_str()); splitX = std::clamp((float)_wtof(b), 0.2f, 0.9f);
    GetPrivateProfileStringW(L"ui", L"splitY", L"0.60", b, 64, ini.c_str()); splitY = std::clamp((float)_wtof(b), 0.15f, 0.9f);
    GetPrivateProfileStringW(L"ui", L"bubSplit", L"0.36", b, 64, ini.c_str()); bubSplit = std::clamp((float)_wtof(b), 0.15f, 0.8f);
}

void App::SaveSettings() {
    if (!shotPath.empty() || perfMode || testRun || demoMode) return;  // test runs never touch the user's settings
    std::wstring ini = IniPath();
    wchar_t b[64];
    _snwprintf_s(b, _TRUNCATE, L"%d", view); WritePrivateProfileStringW(L"ui", L"view", b, ini.c_str());
    _snwprintf_s(b, _TRUNCATE, L"%d", gal.pace); WritePrivateProfileStringW(L"ui", L"pace", b, ini.c_str());
    WritePrivateProfileStringW(L"ui", L"emoji", graph.Fun() ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"ui", L"form", std::to_wstring(fr.shape).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"ui", L"lang", g_en ? L"1" : L"0", ini.c_str());
    _snwprintf_s(b, _TRUNCATE, L"%.3f", splitX); WritePrivateProfileStringW(L"ui", L"splitX", b, ini.c_str());
    _snwprintf_s(b, _TRUNCATE, L"%.3f", splitY); WritePrivateProfileStringW(L"ui", L"splitY", b, ini.c_str());
    _snwprintf_s(b, _TRUNCATE, L"%.3f", bubSplit); WritePrivateProfileStringW(L"ui", L"bubSplit", b, ini.c_str());
    std::wstring t;
    if (model) for (auto& v : model->vols) { if (!t.empty()) t += L";"; t += v.root; }
    if (!t.empty()) WritePrivateProfileStringW(L"scan", L"targets", t.c_str(), ini.c_str());
}

static std::vector<Drive> ReadDrives(bool remote) {
    std::vector<Drive> drives;
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        if (!(mask & (1u << i))) continue;
        Drive d; d.letter = (wchar_t)(L'A' + i);
        wchar_t root[] = {d.letter, L':', L'\\', 0};
        d.type = GetDriveTypeW(root);
        if (d.type != DRIVE_FIXED && d.type != DRIVE_REMOVABLE && !(remote && d.type == DRIVE_REMOTE)) continue;
        wchar_t vn[MAX_PATH + 1] = {}, fs[MAX_PATH + 1] = {};
        GetVolumeInformationW(root, vn, MAX_PATH, nullptr, nullptr, nullptr, fs, MAX_PATH);
        d.label = vn; d.fs = fs;
        ULARGE_INTEGER a{}, t{}, f{};
        if (GetDiskFreeSpaceExW(root, &a, &t, &f)) { d.total = t.QuadPart; d.freeBytes = f.QuadPart; }
        if (d.total == 0) continue;
        drives.push_back(d);
    }
    return drives;
}

// Local drives answer at once. A network drive whose server is gone can take half a minute: those are asked in the background.
void App::EnumDrives() { drives = ReadDrives(false); DrivesLater(); }

void App::DrivesLater() {
    if (demoMode) return;
    std::thread([h = hwnd, turn = ++drivesAsked] {
        SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr);
        try {
            auto found = std::make_unique<std::vector<Drive>>(ReadDrives(true));
            if (PostMessageW(h, WM_DRIVES, (WPARAM)turn, (LPARAM)found.get())) (void)found.release();
        } catch (...) {}  // out of memory: the known drives stay on show
    }).detach();
}

void App::CancelWork() {
    for (auto& j : jobs) {
        j->cancel = true;
        if (j->th.joinable()) CancelSynchronousIo(j->th.native_handle());
    }
    if (buildCancel) *buildCancel = true;
    pendingBuild = false;
    pendingScans.clear();
    ++navigationGeneration;
    deleteQueue.clear();
    filesCancel = true;
    ++filesGeneration;
    ++searchGen;
    searchRunGen = 0;
    filterActive = false;
    diskChanges.rescanRoots.clear();
    status = T(L"Операция прервана", L"Operation cancelled");
    SetTimer(hwnd, 3, 30, nullptr);
    Invalidate();
}

void App::RefreshDisks() {
    if (demoMode || (!liveRun && (testRun || perfMode)) || !shotPath.empty()) return;
    OnDiskRefresh();
    std::vector<std::wstring> roots, space;
    if (model) for (auto& v : model->vols) roots.push_back(v.root);
    for (auto& j : jobs) if (!j->cancel.load()) roots.push_back(j->target);  // from the start of a scan: nothing falls between scan and watch
    for (auto& d : drives) if (d.type == DRIVE_FIXED || d.type == DRIVE_REMOVABLE)
        space.push_back(std::wstring(1, d.letter) + L":\\");
    for (auto& root : roots) if (root.size() < 3 || root[1] != L':') space.push_back(root);
    diskRefresh.Start(hwnd, WM_DISKREFRESH, roots, space);
}

void App::QueueRescan(const std::wstring& path) {
    if (!model) return;
    for (const auto& volume : model->vols) {
        const auto& root = volume.root;
        if (root.empty() || path.size() < root.size() || _wcsnicmp(path.c_str(), root.c_str(), root.size()) != 0 ||
            (path.size() > root.size() && root.back() != L'\\' && path[root.size()] != L'\\')) continue;
        if (std::find(diskChanges.rescanRoots.begin(), diskChanges.rescanRoots.end(), root) == diskChanges.rescanRoots.end()) diskChanges.rescanRoots.push_back(root);
    }
}

static bool Under(const std::wstring& path, const std::wstring& root) {
    return !root.empty() && path.size() >= root.size() && _wcsnicmp(path.c_str(), root.c_str(), root.size()) == 0 &&
           (path.size() == root.size() || root.back() == L'\\' || path[root.size()] == L'\\');
}

static std::wstring LowerName(std::wstring s) { CharLowerBuffW(s.data(), (DWORD)s.size()); return s; }

uint32_t App::FindExact(const std::wstring& p) const {
    uint32_t i = FindByPath(p);
    return i != NONE && _wcsicmp(model->Path(i).c_str(), p.c_str()) == 0 ? i : NONE;
}

uint32_t App::ChangeChild(const std::wstring& name) {
    const uint32_t* k = model->Kids(changeDirNode);
    const uint32_t count = model->n[changeDirNode].count;
    if (count > 64 && !changeKidsReady) {  // big folders: one pass instead of one per change
        for (uint32_t c = 0; c < count; c++) if (model->Live(k[c])) changeKids[LowerName(std::wstring(model->Name(k[c])))] = k[c];
        changeKidsReady = true;
    }
    if (changeKidsReady) { auto it = changeKids.find(LowerName(name)); return it != changeKids.end() && model->Live(it->second) ? it->second : NONE; }
    for (uint32_t c = 0; c < count; c++) {
        auto nm = model->Name(k[c]);
        if (model->Live(k[c]) && nm.size() == name.size() && _wcsnicmp(nm.data(), name.data(), name.size()) == 0) return k[c];
    }
    return NONE;
}

// Brings one path of the model in line with the disk. True when something visible changed.
bool App::ApplyChange(const DiskChange& c) {
    const size_t cut = c.path.find_last_of(L'\\');
    if (cut == std::wstring::npos) return false;
    for (auto& v : model->vols) if (_wcsicmp(v.root.c_str(), c.path.c_str()) == 0) {  // the scanned folder itself
        if (c.exists && !model->Live(v.node)) QueueRescan(v.root);  // it came back
        if (c.exists || !model->Live(v.node) || !Gone(LongPath(c.path))) return false;
        model->Remove(v.node); ForgetMaps();
        return true;
    }
    std::wstring dir = c.path.substr(0, cut), name = c.path.substr(cut + 1);
    if (dir.size() == 2 && dir[1] == L':') dir += L'\\';
    if (name.empty()) return false;
    if (changeDirNode == NONE || !model->Live(changeDirNode) || _wcsicmp(dir.c_str(), changeDir.c_str()) != 0) {
        changeDir = dir; changeDirNode = FindExact(dir); changeKids.clear(); changeKidsReady = false;
    }
    if (changeDirNode == NONE) {
        // its folder is unknown too (it appeared unnoticed): ask for the folder with everything inside
        if (c.exists) for (auto& v : model->vols) if (Under(dir, v.root)) {
            if (model->Live(v.node)) diskRefresh.Touch(dir, true); else QueueRescan(v.root);
            break;
        }
        return false;
    }
    const uint32_t parent = changeDirNode;
    uint32_t i = ChangeChild(name);
    const bool dirNow = (c.flags & NF_DIR) != 0;
    int64_t delta = 0;
    bool changed = false;
    if (i != NONE && (!c.exists || model->IsDir(i) != dirNow)) {
        if (!c.exists && !Gone(LongPath(c.path))) return false;  // it is back: its own notification follows
        delta -= (int64_t)model->n[i].alloc;
        model->Remove(i);
        i = NONE; changed = true;
    }
    if (c.exists && i == NONE) {
        i = model->Add(parent, name, c.flags, c.size, c.alloc, c.mtime);
        if (i != NONE) {
            expanded.resize(model->n.size(), 0);
            if (changeKidsReady) changeKids[LowerName(name)] = i;
            delta += (int64_t)model->n[i].alloc; changed = true;
        }
    } else if (c.exists && !dirNow && (model->n[i].size != c.size || (model->n[i].alloc && model->n[i].alloc != c.alloc))) {
        // a big file with nothing allocated is an extra hard link: its space is counted under another name
        const uint64_t alloc = model->n[i].alloc == 0 && model->n[i].size > 4096 ? 0 : c.alloc;
        delta += (int64_t)alloc - (int64_t)model->n[i].alloc;
        model->Resize(i, c.size, alloc, c.mtime);
        changed = true;
    }
    else if (c.listed && i != NONE) {
        // The folder was replaced or not fully known: what it held before may be gone without a word.
        std::vector<uint32_t> known{i};
        for (size_t q = 0; q < known.size() && known.size() < 50000; q++) {
            const uint32_t* k = model->Kids(known[q]);
            if (model->IsDir(known[q])) for (uint32_t j = 0; j < model->n[known[q]].count; j++) if (model->Live(k[j])) known.push_back(k[j]);
        }
        if (known.size() >= 50000) QueueRescan(c.path);
        else for (size_t q = 1; q < known.size(); q++) diskRefresh.Touch(model->Path(known[q]), false);
    }
    if (changed) {
        MarkMoved(i != NONE ? i : parent);
        // repack only the bubbles this really moves, so a growing log file does not shake the whole map
        ForgetMaps(parent);
        const uint64_t d = (uint64_t)(delta < 0 ? -delta : delta);
        for (uint32_t p = model->n[parent].parent; p != NONE && d * 200 > model->n[p].alloc; p = model->n[p].parent) { ForgetMaps(p); if (p == 0) break; }
    }
    return changed;
}

// Its size changed, and so did every folder above it: all of them need a new place in the Files list.
void App::MarkMoved(uint32_t node) {
    for (uint32_t p = node; p != NONE && p != 0 && !(model->n[p].flags & NF_VOLROOT); p = model->n[p].parent)
        if (model->Live(p) && !(model->n[p].flags & NF_MOVED)) { WT_CHANGES_TREE; model->n[p].flags |= NF_MOVED; filesAdded.push_back(p); }
}

void App::BumpMap(bool now) {
    // the other maps are laid out as a whole: background changes redraw them at most every 1.5 s
    mapNow |= now;
    if (now || NowSec() - mapBumpAt >= 1.5) { modelVer++; mapBumpAt = NowSec(); KillTimer(hwnd, 4); }
    else SetTimer(hwnd, 4, 1500, nullptr);
}

// After something disappeared: keep the cursor in place, on the next item (or the previous one), like Explorer.
void App::MoveSelection() {
    if (!model || sel == NONE || sel == 0 || model->Live(sel)) return;
    uint32_t next = NONE;
    if (leftTab == 1 && fileSel >= 0 && fileSel < (int)fileRows.size()) {
        for (size_t i = fileSel; i < fileRows.size() && next == NONE; i++) if (model->Live(fileRows[i])) next = fileRows[i];
        for (int i = fileSel; i-- > 0 && next == NONE;) if (model->Live(fileRows[i])) next = fileRows[i];
    } else if (int r = RowOf(sel); r >= 0) {
        const int depth = rows[r].depth;
        for (size_t i = (size_t)r + 1; i < rows.size() && rows[i].depth >= depth && next == NONE; i++)
            if (rows[i].depth == depth && model->Live(rows[i].node)) next = rows[i].node;
        for (int i = r; i-- > 0 && rows[i].depth >= depth && next == NONE;)
            if (rows[i].depth == depth && model->Live(rows[i].node)) next = rows[i].node;
    }
    if (next == NONE) { next = sel; while (next != NONE && next != 0 && !model->Live(next)) next = model->n[next].parent; }
    sel = next; selectionAnchor = next;
}

void App::RefreshRows() {
    if (hover != NONE && (hover >= model->n.size() || !model->Live(hover))) hover = NONE;
    uint32_t top = NONE;  // keep the same line at the top of the list
    if (treeTop > 0) for (size_t i = treeTop; i < rows.size(); i++) if (model->Live(rows[i].node)) { top = rows[i].node; break; }
    BuildRows();
    if (top != NONE) if (int r = RowOf(top); r >= 0) treeTop = r;
}

void App::OnDiskRefresh() {
    auto batch = diskRefresh.Take();
    for (auto& s : batch.spaces) {
        auto it = std::find_if(diskChanges.spaces.begin(), diskChanges.spaces.end(), [&](auto& p) { return _wcsicmp(p.root.c_str(), s.root.c_str()) == 0; });
        if (it == diskChanges.spaces.end()) diskChanges.spaces.push_back(s); else *it = s;
        for (auto& d : drives) if (s.root.size() >= 2 && towupper(s.root[0]) == d.letter && s.root[1] == L':') {
            d.total = s.total; d.freeBytes = s.freeBytes;
        }
    }
    auto& changes = diskChanges.changes;
    changes.insert(changes.end(), std::make_move_iterator(batch.changes.begin()), std::make_move_iterator(batch.changes.end()));
    if (model) for (auto& r : batch.rescanRoots) for (auto& v : model->vols) if (Under(v.root, r) || Under(r, v.root)) QueueRescan(v.root);
    auto later = [&](const std::wstring& r) { auto& q = diskChanges.rescanRoots; if (std::find(q.begin(), q.end(), r) == q.end()) q.push_back(r); };
    if (!model) for (auto& r : batch.rescanRoots) later(r);
    if (changes.size() > 400000) {
        if (model) for (auto& c : changes) QueueRescan(c.path);
        for (auto& j : jobs) later(j->target);
        changes.clear();
    }
    // While anything reads or replaces the model the changes wait; they are applied to the new one afterwards.
    const bool waiting = !changes.empty() || !diskChanges.rescanRoots.empty();
    // what is finished is collected here: in another view nobody else would, and the changes would wait for ever
    fr.Collect();
    if (mapJob.done && mapJob.th.joinable()) mapJob.th.join();
    if (building || !filesDone.load() || filterActive || fr.Busy() || mapJob.th.joinable()) { if (waiting || building) SetTimer(hwnd, 3, 60, nullptr); Invalidate(); return; }
    if (model) {
        for (auto& s : diskChanges.spaces) for (auto& v : model->vols) {
            if (_wcsicmp(v.root.c_str(), s.root.c_str()) == 0 || (s.root.size() == 3 && v.root.size() >= 3 && _wcsnicmp(v.root.c_str(), s.root.c_str(), 3) == 0)) {
                v.total = s.total; v.freeBytes = s.freeBytes;
            }
        }
        diskChanges.spaces.clear();
        if (!changes.empty() && jobs.empty()) {
            StopSearch(); HaltMaps();
            if (filesThread.joinable()) filesThread.join();
            bool changed = false;
            const Look look = TakeLook();
            size_t processed = 0;
            const double until = NowSec() + .020;
            changeDirNode = NONE; changeKids.clear(); changeKidsReady = false;
            for (; processed < changes.size(); ++processed) {
                if ((processed & 15) == 15 && NowSec() > until) break;
                changed |= ApplyChange(changes[processed]);
            }
            changes.erase(changes.begin(), changes.begin() + processed);
            if (changed) {
                KeepLook(look);
                BumpMap(false);
                MoveSelection();
                RefreshRows(); PruneFiles(false); SyncFilesSoon();
            }
        }
        if (jobs.empty()) {
            std::vector<std::wstring> postponed;
            for (auto& root : std::exchange(diskChanges.rescanRoots, {})) {
                if (std::none_of(model->vols.begin(), model->vols.end(), [&](auto& v) { return _wcsicmp(v.root.c_str(), root.c_str()) == 0; })) continue;
                auto it = autoScanAt.find(root);
                if (it != autoScanAt.end() && NowSec() - it->second < 20) { postponed.push_back(root); continue; }  // a busy disk must not rescan in a loop
                autoScanAt[root] = NowSec();
                std::erase_if(changes, [&](const DiskChange& c) { return Under(c.path, root); });
                StartScan(root);
            }
            for (auto& r : postponed) later(r);
        }
    }
    if (!changes.empty() || !diskChanges.rescanRoots.empty()) SetTimer(hwnd, 3, !changes.empty() && jobs.empty() ? 30 : 300, nullptr);
    Invalidate();
}

void App::BackgroundTick() {
    if (!filesDone.load()) return;
    if (pendingModel) OnModel(pendingModel.release());
    if (building || !filesDone.load()) return;
    auto deletes = std::move(pendingDeleteResults);
    pendingDeleteResults.clear();
    for (auto& r : deletes) OnDeleteDone(r.release());
    NextDelete();
    OnDiskRefresh();
    if (!pendingModel && pendingDeleteResults.empty() && !building && filesDone.load() && diskChanges.rescanRoots.empty() && diskChanges.changes.empty() && deleteQueue.empty()) KillTimer(hwnd, 3);
}

// ================= scanning =================
void App::StartScan(const std::wstring& targetIn) {
    if (demoMode) return;
    std::wstring target = targetIn;
    if (target.size() == 2 && target[1] == L':') target += L'\\';
    while (target.size() > 3 && target.back() == L'\\') target.pop_back();
    if (model) for (auto& v : model->vols) {  // inside a drive that is already here: show it there, not as a second copy
        if (_wcsicmp(v.root.c_str(), target.c_str()) == 0 || !Under(target, v.root) || !model->Live(v.node)) continue;
        if (const uint32_t at = FindExact(target); at != NONE) { flyPath.clear(); Reveal(at, true); return; }
        if (missing == target) {  // the drive was read again for it once already
            flyPath.clear(); missing.clear();
            status = T(L"Этой папки нет в индексе (ссылка или нет доступа): ", L"This folder is not in the index (a link or no access): ") + target;
            Invalidate(); return;
        }
        missing = target;
        if (flyPath.empty()) flyPath = target;
        target = v.root;
        break;
    }
    for (auto& j : jobs) if (!j->cancel.load() && _wcsicmp(j->target.c_str(), target.c_str()) == 0) return;
    auto j = std::make_unique<Job>();
    j->target = target;
    j->t0 = NowSec();
    Job* jp = j.get();
    HWND h = hwnd;
    j->th = std::thread([jp, h] {
        Sleep(20);  // the disk watch for this target starts first
        try { jp->res = ScanTarget(jp->target, false, &jp->prog, &jp->note, 0, &jp->cancel); } catch (...) { jp->res.reset(); }  // out of memory
        if (jp->res) for (auto& n : jp->res->nodes) {
            if (jp->cancel.load()) break;
            jp->liveCount += (n.flags & NF_LIVE) != 0;
        }
        jp->done = true;
        PostMessageW(h, WM_SCANDONE, 0, 0);
    });
    jobs.push_back(std::move(j));
    SetTimer(hwnd, 1, 60, nullptr);
    RefreshDisks();
    Invalidate();
}

void App::OnScanDone() {
    bool any = false;
    for (size_t i = 0; i < jobs.size();) {
        Job* j = jobs[i].get();
        if (!j->done) { i++; continue; }
        j->th.join();
        if (j->res && !j->cancel.load()) {
            auto& r = j->res;
            wchar_t b[256];
            _snwprintf_s(b, _TRUNCATE, T(L"%s %s объектов за %.2f с (%s)%s%s", L"%s %s items in %.2f s (%s)%s%s"), r->root.c_str(), FormatCount(j->liveCount).c_str(), r->seconds,
                       r->mft ? L"MFT" : T(L"обход папок", L"folder walk"), j->note.empty() ? L"" : L" · ", j->note.c_str());
            lastStat = b;
            bool replaced = false;
            for (auto& s : pendingScans) if (_wcsicmp(s->root.c_str(), r->root.c_str()) == 0) { s = r; replaced = true; }
            if (!replaced) pendingScans.push_back(r);
            any = true;
        } else if (!j->cancel.load()) status = T(L"Не удалось прочитать (нет доступа, диск отключён или мало памяти): ", L"Could not read (no access, drive gone or not enough memory): ") + j->target;
        jobs.erase(jobs.begin() + i);
    }
    if (jobs.empty()) KillTimer(hwnd, 1);
    if (any) RequestBuild();
    else RefreshDisks();
    Invalidate();
}

void App::RequestBuild() {
    if (building) { pendingBuild = true; return; }
    building = true;
    buildCancel = std::make_shared<std::atomic<bool>>(false);
    auto cancel = buildCancel;
    auto fresh = std::move(pendingScans);
    pendingScans.clear();
    const Model* old = model.get();  // read-only while building: the UI defers its own changes
    HWND h = hwnd;
    std::thread([fresh = std::move(fresh), old, h, cancel]() mutable { try {
        WT_READS_TREE;
        std::vector<std::shared_ptr<VolScan>> all;
        if (old)
            for (int v = 0; v < (int)old->vols.size(); v++) {
                if (cancel->load()) break;
                bool replaced = false;
                for (auto& f : fresh) if (Under(old->vols[v].root, f->root)) replaced = true;  // the same one, or a folder of a drive read whole now
                if (!replaced) { auto s = ExtractScan(*old, v, cancel.get()); if (s) all.push_back(std::move(s)); }
            }
        for (auto& f : fresh) all.push_back(std::move(f));
        fresh.clear();
        {   // a folder read together with its whole drive is already in it
            std::vector<std::shared_ptr<VolScan>> outer;
            for (auto& s : all) if (std::none_of(all.begin(), all.end(), [&](const auto& o) { return o != s && o->root.size() < s->root.size() && Under(s->root, o->root); })) outer.push_back(s);
            all = std::move(outer);
        }
        auto m = cancel->load() ? nullptr : BuildModel(std::move(all), cancel.get());
        PostMessageW(h, WM_MODELREADY, 0, (LPARAM)m.release());
    } catch (...) { PostMessageW(h, WM_MODELREADY, 1, 0); } }).detach();  // out of memory: the old index stays
}

uint32_t App::FindByPath(const std::wstring& p) const {
    if (!model || p.empty()) return NONE;
    for (auto it = model->vols.rbegin(); it != model->vols.rend(); ++it) {
        const auto& v = *it;
        const std::wstring& r = v.root;
        if (p.size() < r.size() && !(p.size() + 1 == r.size() && r.back() == L'\\')) continue;
        if (_wcsnicmp(p.c_str(), r.c_str(), std::min(p.size(), r.size() - (r.back() == L'\\' ? 1 : 0))) != 0) continue;
        size_t rl = r.size() - (r.back() == L'\\' ? 1 : 0);
        if (p.size() > rl && p[rl] != L'\\' && r.back() != L'\\') continue;  // "C:\Foo" must not match "C:\Foobar"
        uint32_t cur = v.node;
        size_t pos = r.size();
        if (pos > p.size()) return cur;
        while (pos < p.size()) {
            if (p[pos] == L'\\') { pos++; continue; }
            size_t e = p.find(L'\\', pos);
            if (e == std::wstring::npos) e = p.size();
            std::wstring_view part(p.data() + pos, e - pos);
            uint32_t found = NONE;
            const uint32_t* k = model->Kids(cur);
            for (uint32_t c = 0; c < model->n[cur].count; c++) {
                auto nm = model->Name(k[c]);
                if (model->Live(k[c]) && nm.size() == part.size() && _wcsnicmp(nm.data(), part.data(), part.size()) == 0) { found = k[c]; break; }
            }
            if (found == NONE) return cur;
            cur = found; pos = e;
        }
        return cur;
    }
    return NONE;
}

void App::OnModel(Model* nm) {
    std::unique_ptr<Model> incoming(nm);
    if (!nm || (buildCancel && buildCancel->load())) {
        building = false;
        pendingModel.reset();
        if (pendingBuild && (model || !pendingScans.empty())) { pendingBuild = false; RequestBuild(); }
        SetTimer(hwnd, 3, 30, nullptr);
        Invalidate();
        return;
    }
    if (!filesDone.load()) {
        filesCancel = true;
        searchGen++;
        pendingModel = std::move(incoming);
        SetTimer(hwnd, 3, 30, nullptr);
        return;
    }
    const bool automatic = sel != NONE && sel == autoSel;
    btns.clear(); crumbChain.clear();  // they name items of the old model
    std::wstring selPath = (model && sel != NONE) ? model->Path(sel) : L"";
    std::vector<std::wstring> expPaths;
    if (model && !(automatic && model->vols.size() == 1))  // the first drive was opened by the program: with the others it closes again
        for (uint32_t i = 1; i < expanded.size(); i++) if (expanded[i] && model->Live(i) && model->IsDir(i)) expPaths.push_back(model->Path(i));  // also those inside closed folders
    std::vector<std::wstring> pickedPaths;
    if (model && picked.size() <= 5000) for (uint32_t i : picked) if (model->Live(i)) pickedPaths.push_back(model->Path(i));
    const std::wstring topPath = model && treeTop > 0 && treeTop < (int)rows.size() ? model->Path(rows[treeTop].node) : L"";
    Look look = TakeLook();
    auto pathOf = [&](uint32_t i) { return model && i != NONE && i != 0 && i < model->n.size() ? model->Path(i) : std::wstring(); };
    const uint32_t rootWas = model ? BubbleRoot() : NONE;
    const std::wstring rootPath = pathOf(rootWas), cityPath = pathOf(city.root), starPath = pathOf(fr.top);
    if (filesThread.joinable()) filesThread.join();  // it reads the old model
    StopSearch(); HaltMaps(); mapJob.done = false;
    doneQuery.clear();
    {   // giving gigabytes back takes a while: not on the window thread
        std::shared_ptr<Model> old(std::move(model));
        if (old) try { std::thread([old]() mutable { old.reset(); }).detach(); } catch (const std::system_error&) {}
    }
    model = std::move(incoming);
    picked.clear(); selectionAnchor = NONE;
    modelGen++; modelVer++;
    expanded.assign(model->n.size(), 0);
    for (auto& p : expPaths) { uint32_t i = FindExact(p); if (i != NONE) expanded[i] = 1; }
    if (expPaths.empty() && model->vols.size() == 1) expanded[model->vols[0].node] = 1;
    filesAdded.clear(); filesDirty = false; filesBuilt = false; searchInterrupted = false;
    // until the user picks something, the whole computer is shown, not the drive that happened to be read first
    sel = automatic ? NONE : FindByPath(selPath);
    autoSel = NONE;
    if (sel == NONE && !model->vols.empty()) autoSel = sel = model->vols.size() > 1 ? 0 : model->vols[0].node;
    for (auto& p : pickedPaths) { uint32_t i = FindExact(p); if (i != NONE) picked.insert(i); }
    hover = NONE;
    BuildRows();
    if (uint32_t t = topPath.empty() ? NONE : FindExact(topPath); t != NONE) if (int r = RowOf(t); r >= 0) treeTop = r;
    allFiles.clear(); fileRows.clear(); allMask.clear();
    if ((testRun || perfMode) && !liveRun) { BuildAllFiles(); if (leftTab == 1) ApplyFilter(); }
    else PrepareFilesAsync();
    uint32_t br = BubbleRoot();
    if (bub.root != br) bub.Reset(br); else bub.packs.clear();
    sv.Reset(br);  // focus ids belong to the old model
    for (ZoomMap* z : {(ZoomMap*)&lt, (ZoomMap*)&gal, (ZoomMap*)&glass, (ZoomMap*)&graph, (ZoomMap*)&fr}) { if (z->root != br) z->Reset(br); else { z->ForgetAll(); z->focus = br; } }
    sv.arcs.clear(); sv.rects.clear(); sv.hits.clear(); sv.labels.clear();
    tm.builtVersion = ~0ull;
    tm.rects.clear(); tm.inst.clear(); tm.root = NONE;          // old indices must never be hit-tested
    bub.drawn.clear(); bub.labels.clear(); bub.inst.clear();
    lt.ClearFrame(); gal.ClearFrame(); glass.ClearFrame(); graph.ClearFrame(); fr.ClearFrame(); legendVer = ~0ull;
    city.bombs.clear(); city.debris.clear(); city.sinking.clear(); city.boxes.clear(); city.statics.clear();
    city.builtVersion = ~0ull; city.staticDirty = true; cityLabelOrder.clear();
    if (rootWas != NONE && (rootWas == 0) == (br == 0) && rootPath == pathOf(br)) {  // the same drives read again: everything stays where the user left it
        look.node = look.path.empty() ? NONE : FindByPath(look.path);
        if (look.node != NONE && look.node != br) {
            if (FindExact(look.path) == look.node) { if (view == 3 || view == 4) sv.ZoomTo(*model, look.node), sv.v0 = sv.t0, sv.v1 = sv.t1, sv.vd = sv.td; else KeepLook(look); }
            else FlyMap(look.node);
        }
        if (!starPath.empty()) if (const uint32_t t = FindExact(starPath); t != NONE) fr.top = t;
        if (!cityPath.empty()) if (const uint32_t t = FindExact(cityPath); t != NONE) city.root = t;
    }
    hiExt = NONE; typeSel = -1;
    if (firstModelTime == 0) firstModelTime = NowSec() - startTime;
    if (jobs.empty() && !pendingBuild && allReady == 0) allReady = NowSec() - startTime;
    if (perfMode && !testRun && jobs.empty() && !pendingBuild) { RunPerf(); return; }
    if (uiTest && jobs.empty() && !pendingBuild) { RunUiTest(); return; }
    if (!promoPath.empty() && jobs.empty() && !pendingBuild) { building = false; RunPromo(); return; }
    if (!delTestRoot.empty() && jobs.empty() && !pendingBuild) { RunDelTest(); return; }
    if (!flyPath.empty() && jobs.empty()) {
        uint32_t f = FindByPath(flyPath);
        if (f != NONE) { Layout(); if (!bub.fitted) bub.FitAll(rcMap, true); Reveal(f, true); if (auto* z = Zm()) z->Settle(); if (view >= 3) { sv.v0 = sv.t0; sv.v1 = sv.t1; sv.vd = sv.td; } }
        flyPath.clear();
    }
    building = false;
    if (pendingBuild) { pendingBuild = false; RequestBuild(); }
    SaveSettings();
    RefreshDisks();
    OnDiskRefresh();
    Invalidate();
}

uint32_t App::BubbleRoot() const {
    if (!model || model->vols.empty()) return NONE;
    return model->vols.size() > 1 ? 0 : model->vols[0].node;
}

uint32_t App::MapRoot() const {
    if (!model || model->vols.empty()) return NONE;
    if (sel != NONE) { int v = model->VolumeOf(sel); if (v >= 0) return model->vols[v].node; }
    if (model->vols.size() > 1) return 0;  // nothing chosen, or the whole computer: all the drives together
    for (auto& v : model->vols) if (model->Live(v.node)) return v.node;
    return model->vols[0].node;
}

// ================= tree rows =================
void App::SortedKids(uint32_t node, std::vector<uint32_t>& out) {
    out.clear();
    const Node& n = model->n[node];
    const uint32_t* k = model->Kids(node);
    for (uint32_t c = 0; c < n.count; c++) if (model->Live(k[c])) out.push_back(k[c]);
    if ((sortCol == 3 || sortCol == 1) && sortDesc) return;  // already sorted by allocated size
    const Model& m = *model;
    auto key = [&](uint32_t a, uint32_t b) -> bool {
        const Node &x = m.n[a], &y = m.n[b];
        switch (sortCol) {
        case 0: {
            bool dx = x.flags & NF_DIR, dy = y.flags & NF_DIR;
            if (dx != dy) return dx;
            auto na = m.Name(a), nb = m.Name(b);
            return CompareStringOrdinal(na.data(), (int)na.size(), nb.data(), (int)nb.size(), TRUE) == CSTR_LESS_THAN;
        }
        case 2: return x.size < y.size;
        case 1: case 3: return x.alloc < y.alloc;
        case 4: return (uint64_t)x.files + x.folders < (uint64_t)y.files + y.folders;
        case 5: return x.files < y.files;
        case 6: return x.folders < y.folders;
        case 7: return x.mtime < y.mtime;
        default: return x.flags < y.flags;
        }
    };
    if (sortDesc && sortCol != 0) std::stable_sort(out.begin(), out.end(), [&](uint32_t a, uint32_t b) { return key(b, a); });
    else if (!sortDesc && sortCol == 0) std::stable_sort(out.begin(), out.end(), [&](uint32_t a, uint32_t b) { return key(b, a); });
    else std::stable_sort(out.begin(), out.end(), key);
}

void App::AppendRows(uint32_t node, uint16_t depth, std::vector<Row>& out) {
    out.push_back({node, depth});
    if (!expanded[node] || !(model->n[node].flags & NF_DIR)) return;
    std::vector<uint32_t> ks;
    SortedKids(node, ks);
    for (uint32_t c : ks) AppendRows(c, depth + 1, out);
}

void App::BuildRows() {
    rows.clear();
    if (!model) return;
    for (auto& v : model->vols) if (model->Live(v.node)) AppendRows(v.node, 0, rows);
    treeTop = std::clamp(treeTop, 0, std::max(0, (int)rows.size() - 1));
}

void App::Toggle(size_t r) {
    if (r >= rows.size()) return;
    uint32_t node = rows[r].node;
    if (!(model->n[node].flags & NF_DIR)) return;
    uint16_t d = rows[r].depth;
    if (expanded[node]) {
        expanded[node] = 0;
        size_t e = r + 1;
        while (e < rows.size() && rows[e].depth > d) e++;
        rows.erase(rows.begin() + r + 1, rows.begin() + e);
    } else {
        expanded[node] = 1;
        std::vector<Row> add;
        AppendRows(node, d, add);
        rows.insert(rows.begin() + r + 1, add.begin() + 1, add.end());
    }
    Invalidate();
}

int App::RowOf(uint32_t node) const {
    for (size_t i = 0; i < rows.size(); i++) if (rows[i].node == node) return (int)i;
    return -1;
}

int App::VisibleRows() const {
    return std::max(1, (int)((rcList.bottom - rcList.top - HdrH()) / RowH()));
}

void App::EnsureVisible(int r) {
    int vis = VisibleRows();
    int& top = leftTab == 0 ? treeTop : fileTop;
    if (r < top) top = r;
    else if (r >= top + vis) top = r - vis + 1;
    if (top < 0) top = 0;
}

void App::Reveal(uint32_t node, bool fly) {
    if (!model || node == NONE) return;
    picked.clear(); selectionAnchor = node; status.clear();
    bool changed = false;
    for (uint32_t p = model->n[node].parent; p != NONE && p != 0; p = model->n[p].parent) {
        if (!expanded[p]) { expanded[p] = 1; changed = true; }
        if (model->n[p].flags & NF_VOLROOT) break;
    }
    if (changed) BuildRows();
    sel = node;
    if (leftTab == 1) {
        auto it = std::find(fileRows.begin(), fileRows.end(), node);
        if (it != fileRows.end()) {
            fileSel = (int)(it - fileRows.begin());
            EnsureVisible(fileSel);
        } else {
            leftTab = 0;
            filterFocus = false;
        }
    }
    if (leftTab == 0) {
        int r = RowOf(node);
        if (r >= 0) {
            int vis = VisibleRows();
            if (r < treeTop || r >= treeTop + vis) treeTop = std::max(0, r - vis / 3);
        }
    }
    if (fly) FlyMap(node);
    Invalidate();
}

void App::SelectRow(int r) {
    SelectRange(r, (GetKeyState(VK_SHIFT) & 0x8000) != 0, (GetKeyState(VK_CONTROL) & 0x8000) != 0);
}

void App::SelectRange(int r, bool extend, bool toggle) {
    const int count = leftTab == 0 ? (int)rows.size() : (int)fileRows.size();
    if (!count || !model) return;
    r = std::clamp(r, 0, count - 1); status.clear();
    auto nodeAt = [&](int i) { return leftTab == 0 ? rows[i].node : fileRows[i]; };
    const uint32_t target = nodeAt(r);
    if (extend) {
        int anchor = -1;
        for (int i = 0; i < count; ++i) if (nodeAt(i) == selectionAnchor) { anchor = i; break; }
        if (anchor < 0) { anchor = r; selectionAnchor = target; }
        if (!toggle) picked.clear();
        for (int i = std::min(anchor, r); i <= std::max(anchor, r); ++i) picked.insert(nodeAt(i));
    } else if (toggle) {
        if (picked.empty() && sel != NONE) picked.insert(sel);
        if (!picked.erase(target)) picked.insert(target);
        selectionAnchor = target;
    } else { picked.clear(); picked.insert(target); selectionAnchor = target; }
    sel = toggle && !extend && !picked.contains(target) ? (picked.empty() ? NONE : *picked.begin()) : target;
    if (leftTab == 1) fileSel = r;
    EnsureVisible(r);
    Invalidate();
}

std::vector<uint32_t> App::SelectionRoots() const {
    std::vector<uint32_t> roots;
    if (!model) return roots;
    const auto active = picked.empty() ? std::unordered_set<uint32_t>{sel} : picked;
    for (uint32_t i : active) {
        if (i == NONE || i == 0 || !model->Live(i) || (model->n[i].flags & NF_VOLROOT)) continue;
        bool covered = false;
        for (uint32_t p = model->n[i].parent; p != NONE && p != 0; p = model->n[p].parent)
            if (active.contains(p) && !(model->n[p].flags & NF_VOLROOT)) { covered = true; break; }
        if (!covered) roots.push_back(i);
    }
    return roots;
}

void App::DeleteSelection(bool permanent) {
    std::vector<std::wstring> paths;
    for (uint32_t i : SelectionRoots()) paths.push_back(model->Path(i));
    DeletePaths(paths, permanent);
}

void App::Delete(uint32_t node, bool permanent) {
    if (model && node != NONE && node != 0) DeletePaths({model->Path(node)}, permanent);
}

void App::NextDelete() {
    // one at a time: a folder and something inside it must never be deleted by two workers at once
    while (!deleteQueue.empty() && !pendingDeletes && model && !building && filesDone.load()) {
        auto request = std::move(deleteQueue.front()); deleteQueue.pop_front();
        StartDelete(request.first, request.second);
    }
}

// ================= files view =================
// Files and folders, biggest first. Sorting (key, index) pairs keeps comparisons in cache;
// 12 million files sort in a fraction of the time of an index-chasing comparator.
static std::vector<uint32_t> SortedFiles(const Model& m, const std::atomic<bool>* cancel = nullptr) {
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    if (cancelled()) return {};
    struct K { uint64_t alloc, size; uint32_t i; };
    size_t N = m.n.size();
    unsigned T = std::max(1u, std::min(32u, std::thread::hardware_concurrency()));
    std::vector<std::vector<K>> parts(T);
    size_t per = (N + T - 1) / T;
    ParallelFor(T, [&](size_t t) {
        size_t a = std::max<size_t>(1, t * per), e = std::min(N, (t + 1) * per);
        auto& v = parts[t];
        v.reserve((e > a ? e - a : 0) * 7 / 8);
        for (size_t i = a; i < e; i++) {
            if ((i & 4095) == 0 && cancelled()) return;
            const Node& x = m.n[i];
            if ((x.flags & (NF_LIVE | NF_DELETED | NF_VOLROOT)) == NF_LIVE && x.parent != NONE) v.push_back({x.alloc, x.size, (uint32_t)i});
        }
    }, T);
    if (cancelled()) return {};
    std::vector<K> all;
    size_t tot = 0; for (auto& p : parts) tot += p.size();
    all.reserve(tot);
    for (auto& p : parts) { all.insert(all.end(), p.begin(), p.end()); std::vector<K>().swap(p); }
    if (cancelled()) return {};
    std::sort(std::execution::par_unseq, all.begin(), all.end(), [](const K& a, const K& b) { return a.alloc != b.alloc ? a.alloc > b.alloc : a.size > b.size; });
    if (cancelled()) return {};
    std::vector<uint32_t> out(all.size());
    for (size_t i = 0; i < all.size(); i++) out[i] = all[i].i;
    return out;
}

void App::BuildAllFiles() {
    StopSearch();
    allMask.clear();
    if (!filesDone.load()) return;
    if (filesThread.joinable()) filesThread.join();
    if (!readyFiles.empty() && readyFilesGen == modelGen) { allFiles.swap(readyFiles); readyFiles.clear(); PruneFiles(); return; }
    allFiles.clear();
    if (!model) return;
    if ((testRun || perfMode) && !liveRun) allFiles = SortedFiles(*model);
    else PrepareFilesAsync();
}

void App::PrepareFilesAsync() {
    if (!filesDone.load()) return;
    if (filesThread.joinable()) filesThread.join();
    if (!model || (perfMode && !liveRun)) return;
    const Model* m = model.get();
    uint64_t gen = ++filesGeneration;
    filesModelGeneration = modelGen;
    HWND h = hwnd;
    filesDone = false; filesCancel = false;
    filesThread = std::thread([this, m, gen, h] {
        std::vector<uint32_t> v;
        try { WT_READS_TREE; v = SortedFiles(*m, &filesCancel); pendingRows = v; if (!filesCancel.load()) BuildMasks(*m, v, pendingMask, nullptr, 0, &filesCancel); }
        catch (...) { std::vector<uint64_t>().swap(pendingMask); }  // out of memory: the search does without
        auto* p = new (std::nothrow) std::pair<uint64_t, std::vector<uint32_t>>(gen, std::move(v));
        filesDone = true;
        if (p && !PostMessageW(h, WM_FILESREADY, 0, (LPARAM)p)) delete p;
    });
}

void App::OnFilesReady(std::pair<uint64_t, std::vector<uint32_t>>* p) {
    std::unique_ptr<std::pair<uint64_t, std::vector<uint32_t>>> hold(p);
    if (p->first != filesGeneration || filesModelGeneration != modelGen) return;
    if (filesThread.joinable()) filesThread.join();
    if (filesCancel.load()) return;
    filesBuilt = true;
    if (allFiles.empty()) { StopSearch(); allMask.clear(); allFiles.swap(p->second); if (pendingMask.size() == allFiles.size()) allMask.swap(pendingMask); searchInterrupted = false; if (filesDirty || !filesAdded.empty()) PruneFiles(); if (!filter.empty()) ApplyFilter(); else if (pendingRows.size() == allFiles.size()) fileRows.swap(pendingRows); else fileRows = allFiles; Invalidate(); }
    std::vector<uint32_t>().swap(pendingRows);
}

void App::HaltMaps() {
    fr.Halt();
    if (!mapJob.th.joinable()) return;
    mapJob.quit = true; mapJob.th.join(); mapJob.done = false;
}

void App::StartMap(uint32_t root) {
    MapJob& j = mapJob;
    j.quit = false; j.done = false; j.view = view; j.ver = modelVer;
    mapNow = false;
    auto run = [&j, m = model.get(), root, r = rcMap] {
        {
            WT_READS_TREE;
            j.tm.quit = &j.quit;
            if (j.view == 5) {
                j.city.Build(*m, root, &j.quit);
                j.order.clear();
                if (!j.quit) for (int i = 0; i < (int)j.city.boxes.size(); i++) j.order.push_back(i);
                auto area = [&](int i) { const BoxInst& b = j.city.boxes[i].b; return (b.x1 - b.x0) * (b.y1 - b.y0); };
                const size_t keep = std::min<size_t>(4000, j.order.size());
                std::partial_sort(j.order.begin(), j.order.begin() + keep, j.order.end(), [&](int a, int b) { return area(a) != area(b) ? area(a) > area(b) : a < b; });
                j.order.resize(keep);
            } else j.tm.Build(*m, root, r.left, r.top, r.right, r.bottom);
        }
        j.done = true;
    };
    if (Sync()) { run(); return; }
    try { j.th = std::thread(run); } catch (const std::system_error&) { run(); }
}

bool App::MapReady(uint32_t root) {
    MapJob& j = mapJob;
    const bool city3d = view == 5;
    auto wrong = [&] { return j.view != view || (city3d ? j.city.root != root : j.tm.root != root || j.tm.bx0 != rcMap.left || j.tm.by0 != rcMap.top || j.tm.bx1 != rcMap.right || j.tm.by1 != rcMap.bottom); };
    auto take = [&] {
        if (!j.done) return;
        if (j.th.joinable()) j.th.join();
        j.done = false;
        if (j.quit || wrong()) return;
        mapBuiltAt = NowSec();
        if (city3d) {
            const bool first = city.root != root;
            city.Take(j.city); city.builtVersion = j.ver;
            if (first) { city.ResetCamera(); city.yaw = city.gyaw; city.pitch = city.gpitch; city.dist = city.gdist; city.tx = city.gtx; city.ty = city.gty; city.tz = city.gtz; }
            cityLabelOrder.swap(j.order);
        } else {
            std::swap(tm.rects, j.tm.rects); std::swap(tm.inst, j.tm.inst);
            tm.root = j.tm.root; tm.bx0 = j.tm.bx0; tm.by0 = j.tm.by0; tm.bx1 = j.tm.bx1; tm.by1 = j.tm.by1; tm.buildMs = j.tm.buildMs; tm.builtVersion = j.ver;
        }
    };
    if (city3d && (!city.bombs.empty() || !city.debris.empty())) return true;  // not under a falling bomb
    take();
    const bool other = city3d ? city.root != root : tm.root != root || tm.bx0 != rcMap.left || tm.by0 != rcMap.top || tm.bx1 != rcMap.right || tm.by1 != rcMap.bottom;
    if (!other && (city3d ? city.builtVersion : tm.builtVersion) == modelVer) return true;
    if (j.th.joinable()) return false;
    // a busy disk: the bigger the map, the rarer it is laid out again for small changes, at most a tenth of the time
    const double wait = mapBuiltAt + (city3d ? city.buildMs : tm.buildMs) * 0.01 - NowSec();
    if (!other && !mapNow && wait > 0 && !Sync()) { SetTimer(hwnd, 5, (UINT)(wait * 1000) + 20, nullptr); return true; }
    StartMap(root);
    if (!j.th.joinable()) take();
    return !j.th.joinable();
}

void App::StopSearch() {
    if (filterActive) searchInterrupted = true;
    searchGen++;
    if (searchThread.joinable()) searchThread.join();
    {
        std::lock_guard<std::mutex> lk(searchMu);
        searchRunGen = 0; searchOutGen = 0; searchOut.clear();  // a posted result from before is now void
    }
    filterActive = false;
}

void App::ApplyFilter() {
    // Runs on a worker and never blocks typing: a new key cancels the running pass. When the new text
    // only narrows the previous one ("unr" -> "unre"), it searches inside the previous results.
    StopSearch();
    searchInterrupted = false;
    fileTop = 0; fileSel = -1;
    if (!model) return;
    if (filter.empty()) { fileRows = allFiles; doneQuery.clear(); return; }
    // narrowing inside the old results pays off only when they are few; otherwise the masked full pass is faster
    bool inc = !doneQuery.empty() && doneModelGen == modelGen && fileRows.size() * 8 < allFiles.size() && QueryRefines(filter, doneQuery, *model);
    searchIncremental = inc;
    if (inc) searchSrc = fileRows; else searchSrc.clear();
    uint64_t myGen = ++searchGen;
    searchRunGen = myGen;
    searchQueryRun = filter;
    filterActive = true;
    searchT0 = NowSec();
    SearchQuery q = ParseQuery(*model, filter);
    const Model* m = model.get();
    HWND h = hwnd;
    searchThread = std::thread([this, q = std::move(q), m, myGen, inc, h] {
        WT_READS_TREE;
        try {
        std::vector<uint32_t> res;
        const std::vector<uint32_t>& src = inc ? searchSrc : allFiles;
        const bool ok = (inc || allMask.size() == allFiles.size() || BuildMasks(*m, allFiles, allMask, &searchGen, myGen)) &&
                        RunSearch(*m, src.data(), src.size(), q, searchGen, myGen, res, inc ? nullptr : allMask.data());
        if (!ok) { if (searchGen.load() != myGen) return; res.clear(); }  // outrun by a newer search, or out of memory
        { std::lock_guard<std::mutex> lk(searchMu); searchOut.swap(res); searchOutGen = myGen; }
        PostMessageW(h, WM_SEARCHDONE, 0, 0);
        } catch (...) {  // out of memory: an empty answer instead of an endless search
            { std::lock_guard<std::mutex> lk(searchMu); searchOut.clear(); searchOutGen = myGen; }
            PostMessageW(h, WM_SEARCHDONE, 0, 0);
        }
    });
}

void App::ApplyFilterSync() {
    ApplyFilter();
    if (searchThread.joinable()) searchThread.join();
    OnSearchDone();
}

void App::OnSearchDone() {
    std::vector<uint32_t> res;
    {
        std::lock_guard<std::mutex> lk(searchMu);
        if (searchOutGen != searchRunGen || searchOutGen != searchGen.load() || searchOutGen == 0) return;
        res.swap(searchOut);
        searchOutGen = 0;
    }
    if (searchThread.joinable()) searchThread.join();
    fileRows.swap(res);
    doneQuery = searchQueryRun;
    doneModelGen = modelGen;
    filterActive = false;
    searchMs = (NowSec() - searchT0) * 1000;
    fileTop = 0; fileSel = -1;
    Invalidate();
}

static std::wstring LongPath(const std::wstring& p) {
    if (p.size() > 2 && p[0] == L'\\' && p[1] == L'\\') return L"\\\\?\\UNC\\" + p.substr(2);
    return L"\\\\?\\" + p;
}
static bool Gone(const std::wstring& lp) {
    if (GetFileAttributesW(lp.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    DWORD e = GetLastError();
    return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
}

// ================= shell actions =================
void App::ShowInExplorer(uint32_t node) {
    if (demoMode || testRun || !shotPath.empty() || perfMode) return;  // tests never open windows on the user's desktop
    std::wstring p = model->Path(node);
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, &pidl, 0, nullptr))) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        CoTaskMemFree(pidl);
    }
}

// Runs a file through the desktop Explorer, so it starts unelevated in the user's normal session
// (Raymond Chen's IShellDispatch2 technique). Store apps such as Photos refuse to start from an elevated process.
static bool ShellExecuteAsUser(const std::wstring& file, const std::wstring& dir) {
    ComPtr<IShellWindows> sw;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&sw)))) return false;
    VARIANT loc; VariantInit(&loc); loc.vt = VT_I4; loc.lVal = CSIDL_DESKTOP;
    VARIANT empty; VariantInit(&empty);
    long hw = 0;
    ComPtr<IDispatch> disp;
    if (sw->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hw, SWFO_NEEDDISPATCH, &disp) != S_OK || !disp) return false;
    ComPtr<IServiceProvider> sp; ComPtr<IShellBrowser> sb; ComPtr<IShellView> view; ComPtr<IDispatch> bg;
    ComPtr<IShellFolderViewDual> fv; ComPtr<IDispatch> appd; ComPtr<IShellDispatch2> sd;
    if (FAILED(disp.As(&sp)) || FAILED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&sb))) || FAILED(sb->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&bg))) || FAILED(bg.As(&fv)) || FAILED(fv->get_Application(&appd)) || FAILED(appd.As(&sd)))
        return false;
    BSTR bf = SysAllocString(file.c_str());
    VARIANT args; VariantInit(&args);
    VARIANT vdir; VariantInit(&vdir); vdir.vt = VT_BSTR; vdir.bstrVal = SysAllocString(dir.c_str());
    VARIANT op; VariantInit(&op);
    VARIANT show; VariantInit(&show); show.vt = VT_I4; show.lVal = SW_SHOWNORMAL;
    HRESULT hr = sd->ShellExecute(bf, args, vdir, op, show);
    SysFreeString(bf); VariantClear(&vdir);
    return SUCCEEDED(hr);
}

void App::OpenItem(uint32_t node) {
    if (demoMode || testRun || !shotPath.empty() || perfMode || !model || node == NONE) return;
    if (model->IsDir(node)) { ShowInExplorer(node); return; }
    std::wstring p = model->Path(node);
    std::wstring dir = model->Path(model->n[node].parent);
    bool ok = elevated && ShellExecuteAsUser(p, dir);
    if (!ok) ok = (INT_PTR)ShellExecuteW(hwnd, nullptr, p.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL) > 32;
    if (!ok) { status = T(L"Не удалось открыть: ", L"Could not open: ") + p; Invalidate(); }
    else { status = T(L"Открыто: ", L"Opened: ") + p; Invalidate(); }
}

void App::CopyPath(uint32_t node) {
    std::wstring p = model->Path(node);
    if (picked.size() > 1) {
        p.clear();
        for (uint32_t i : SelectionRoots()) { if (!p.empty()) p += L"\r\n"; p += model->Path(i); }
        if (p.empty()) return;
    }
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (p.size() + 1) * 2);
    if (void* to = hg ? GlobalLock(hg) : nullptr) { memcpy(to, p.c_str(), (p.size() + 1) * 2); GlobalUnlock(hg); if (!SetClipboardData(CF_UNICODETEXT, hg)) GlobalFree(hg); }
    CloseClipboard();
    status = T(L"Путь скопирован: ", L"Path copied: ") + p;
    Invalidate();
}

void App::Elevate() {
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring args = L"--scan";
    if (model) for (auto& v : model->vols) args += L" \"" + (v.root.size() == 3 ? v.root.substr(0, 2) : v.root) + L"\"";
    if (!model || model->vols.empty()) args += L" C:";
    SHELLEXECUTEINFOW se{sizeof(se)};
    se.lpVerb = L"runas"; se.lpFile = exe; se.lpParameters = args.c_str(); se.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&se)) { SaveSettings(); PostMessageW(hwnd, WM_CLOSE, 0, 0); }
}

void App::PickFolder() {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    DWORD o; dlg->GetOptions(&o); dlg->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (FAILED(dlg->Show(hwnd))) return;
    ComPtr<IShellItem> it; dlg->GetResult(&it);
    PWSTR p = nullptr;
    if (it && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { StartScan(p); CoTaskMemFree(p); }
}

static void SetDarkMenus(HWND h) {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    typedef int(WINAPI * SetPreferredAppMode)(int);
    typedef void(WINAPI * Flush)();
    typedef bool(WINAPI * AllowWin)(HWND, bool);
    if (auto f = (SetPreferredAppMode)GetProcAddress(ux, MAKEINTRESOURCEA(135))) f(2);
    if (auto a = (AllowWin)GetProcAddress(ux, MAKEINTRESOURCEA(133))) a(h, true);
    if (auto fl = (Flush)GetProcAddress(ux, MAKEINTRESOURCEA(136))) fl();
}

void App::ContextMenu(uint32_t node, POINT pt) {
    if (!model || node == NONE || node == 0 || demoMode) return;
    std::wstring path = model->Path(node);
    HMENU menu = CreatePopupMenu();
    if (!model->IsDir(node)) AppendMenuW(menu, MF_STRING, 8, T(L"Открыть\tEnter", L"Open\tEnter"));
    AppendMenuW(menu, MF_STRING, 1, T(L"Показать в проводнике", L"Show in Explorer"));
    AppendMenuW(menu, MF_STRING, 2, T(L"Копировать путь\tCtrl+C", L"Copy path\tCtrl+C"));
    if (model->IsDir(node)) AppendMenuW(menu, MF_STRING, 3, T(L"Пузыри: перейти сюда", L"Bubbles: go here"));
    AppendMenuW(menu, MF_STRING, 6, T(L"Пересканировать диск\tF5", L"Rescan drive\tF5"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (view == 5) AppendMenuW(menu, MF_STRING, 7, T(L"💣 Взорвать (в корзину)\tB", L"💣 Blow up (to Recycle Bin)\tB"));
    AppendMenuW(menu, MF_STRING, 4, T(L"Удалить в корзину\tDel", L"Move to Recycle Bin\tDel"));
    AppendMenuW(menu, MF_STRING, 5, T(L"Удалить навсегда (быстро)\tShift+Del", L"Delete permanently (fast)\tShift+Del"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    // Explorer's own menu loads the shell extensions of other programs into this process: only when it is really opened.
    ComPtr<IContextMenu> cm;
    PIDLIST_ABSOLUTE pidl = nullptr;
    bool shell = false;
    shellSub = nullptr;
    if (!(model->n[node].flags & NF_VOLROOT)) {
        shellSub = CreatePopupMenu();
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)shellSub, T(L"Меню проводника", L"Explorer menu"));
        fillShellSub = [&, sub = shellSub] {
            ComPtr<IShellFolder> parent; PCUITEMID_CHILD child;
            if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr)) && SUCCEEDED(SHBindToParent(pidl, IID_PPV_ARGS(&parent), &child)) &&
                SUCCEEDED(parent->GetUIObjectOf(hwnd, 1, &child, IID_IContextMenu, nullptr, (void**)cm.GetAddressOf())) && SUCCEEDED(cm->QueryContextMenu(sub, 0, 100, 0x7FFF, CMF_NORMAL))) {
                shell = true;
                cm->QueryInterface(IID_PPV_ARGS(&cm2));
                cm->QueryInterface(IID_PPV_ARGS(&cm3));
            }
            if (GetMenuItemCount(sub) <= 0) AppendMenuW(sub, MF_STRING | MF_GRAYED, 0, T(L"Недоступно", L"Not available"));
        };
    }
    // The list may change while the menu is open: remember what was selected, not where the cursor is.
    std::vector<std::wstring> chosen;
    for (uint32_t i : SelectionRoots()) chosen.push_back(model->Path(i));
    uint64_t genBefore = modelGen;
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, nullptr);
    if (cmd >= 100 && shell) {
        wchar_t verb[64] = {};
        cm->GetCommandString(cmd - 100, GCS_VERBW, nullptr, (LPSTR)verb, 64);
        if (_wcsicmp(verb, L"delete") == 0) cmd = (GetKeyState(VK_SHIFT) & 0x8000) ? 5 : 4;
        else {
            CMINVOKECOMMANDINFOEX ci{sizeof(ci)};
            ci.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
            ci.hwnd = hwnd; ci.lpVerb = MAKEINTRESOURCEA(cmd - 100); ci.lpVerbW = MAKEINTRESOURCEW(cmd - 100);
            ci.nShow = SW_SHOWNORMAL; ci.ptInvoke = pt;
            cm->InvokeCommand((CMINVOKECOMMANDINFO*)&ci);
            cmd = 0;
        }
    }
    shellSub = nullptr; fillShellSub = nullptr;
    if (cm2) { cm2->Release(); cm2 = nullptr; }
    if (cm3) { cm3->Release(); cm3 = nullptr; }
    if (pidl) CoTaskMemFree(pidl);
    DestroyMenu(menu);
    if (modelGen != genBefore) {  // the index was rebuilt while the menu was open
        node = FindByPath(path);
        if (node == NONE || _wcsicmp(model->Path(node).c_str(), path.c_str()) != 0) return;
    }
    switch (cmd) {
    case 1: ShowInExplorer(node); break;
    case 2: CopyPath(node); break;
    case 3: if (view != 1) { view = 1; Layout(); } bub.FlyTo(*model, node, rcMap); Invalidate(); break;
    case 4: DeletePaths(chosen, false); break;
    case 5: DeletePaths(chosen, true); break;
    case 6: { int v = model->VolumeOf(node); if (v >= 0) StartScan(model->vols[v].root); } break;
    case 7: BombDelete(node); break;
    case 8: OpenItem(node); break;
    }
}

void App::DeletePaths(const std::vector<std::wstring>& wanted, bool permanent) {
    if (demoMode) { status = T(L"Демо-режим: удаление выключено", L"Demo mode: delete is disabled"); Invalidate(); return; }
    if (!model) return;
    std::vector<std::wstring> paths;
    uint64_t bytes = 0; uint32_t only = NONE;
    for (auto& p : wanted) {
        const uint32_t i = FindExact(p);
        if (i == NONE || i == 0 || !model->Live(i) || (model->n[i].flags & NF_VOLROOT)) continue;
        bool busy = false;
        for (uint32_t a = i; a != NONE && a != 0; a = model->n[a].parent) busy |= (model->n[a].flags & NF_PENDING) != 0;
        if (busy) { status = T(L"Уже удаляется: ", L"Already being deleted: ") + p; continue; }
        paths.push_back(p); bytes += model->n[i].alloc; only = i;
    }
    if (paths.empty()) { Invalidate(); return; }
    const wchar_t* ask = permanent ? T(L"Удалить НАВСЕГДА, без корзины?", L"Delete PERMANENTLY, bypassing the Recycle Bin?") : T(L"Переместить в корзину?", L"Move to the Recycle Bin?");
    std::wstring msg;
    if (paths.size() == 1) {
        const Node& n = model->n[only];
        msg = paths[0] + L"\n\n" + FormatSize(n.alloc);
        if (n.flags & NF_DIR) msg += L" · " + FormatCount(n.files) + T(L" файлов · ", L" files · ") + FormatCount(n.folders) + T(L" папок", L" folders");
    } else {
        msg = T(L"Выбрано объектов: ", L"Selected items: ") + FormatCount(paths.size()) + L" · " + FormatSize(bytes) + L"\n";
        for (size_t i = 0; i < paths.size() && i < 8; i++) msg += L"\n" + paths[i];
        if (paths.size() > 8) msg += T(L"\n… и ещё ", L"\n… and ") + FormatCount(paths.size() - 8) + T(L"", L" more");
    }
    msg += std::wstring(L"\n\n") + ask;
    bool autoYes = paths.size() == 1 && testRun && !delTestRoot.empty() && _wcsnicmp(paths[0].c_str(), delTestRoot.c_str(), delTestRoot.size()) == 0;
    if (!autoYes && MessageBoxW(hwnd, msg.c_str(), T(L"WarpTree: удаление", L"WarpTree: delete"), MB_YESNO | (permanent ? MB_ICONWARNING | MB_DEFBUTTON2 : MB_ICONQUESTION)) != IDYES) { deleteStarted = false; return; }  // an earlier delete may have begun behind the question
    deleteQueue.emplace_back(std::move(paths), permanent);
    if (building || !filesDone.load() || pendingDeletes) {
        status = pendingDeletes ? T(L"Удалю сразу после текущего удаления", L"Will delete right after the current one") : T(L"Удалю сразу, как достроится индекс", L"Will delete as soon as the index is ready");
        SetTimer(hwnd, 3, 30, nullptr); Invalidate();
    } else NextDelete();
}

static void NoteFailure(DelResult& r, const std::wstring& path, DWORD error) {
    r.failed++;
    if (r.errorPath.empty()) { r.errorPath = path; r.error = error; }
}

static bool IsLink(const WIN32_FIND_DATAW& fd) {
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);  // stands for another place; cloud folders do not
}

// Removes what is really inside a folder now, including things the index has not seen. Links are removed, never followed.
static void DeleteTree(const std::wstring& top, DelResult& r) {
    auto erase = [&](const std::wstring& p, bool folder, bool report) {
        auto once = [&] { return folder ? RemoveDirectoryW(p.c_str()) : DeleteFileW(p.c_str()); };
        if (once()) return;
        DWORD e = GetLastError();
        const DWORD a = GetFileAttributesW(p.c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) {
            SetFileAttributesW(p.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
            if (once()) return;
            e = GetLastError();
        }
        if (report && e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) NoteFailure(r, p, e);
    };
    std::vector<std::wstring> dirs{top};
    for (size_t at = 0; at < dirs.size(); at++) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileExW((dirs[at] + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring p = dirs[at] + L"\\" + fd.cFileName;
            const bool folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (folder && !IsLink(fd)) dirs.push_back(std::move(p));
            else erase(p, folder, true);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // parents were listed before their children; a folder that is merely not empty has its reason noted already
    for (size_t k = dirs.size(); k-- > 0;) erase(dirs[k], true, r.failed == 0);
}

static bool OddName(const std::wstring& path) {  // a part ending in a space or a dot
    for (size_t i = 1; i <= path.size(); i++) if ((i == path.size() || path[i] == L'\\') && (path[i - 1] == L' ' || path[i - 1] == L'.')) return true;
    return false;
}

void App::StartDelete(const std::vector<std::wstring>& paths, bool permanent) {
    auto res = std::make_unique<DelResult>();
    res->modelGen = modelGen; res->permanent = permanent;
    StopSearch(); HaltMaps();
    if (filesThread.joinable()) filesThread.join();
    for (auto& p : paths) {
        const uint32_t i = FindExact(p);
        if (i == NONE || i == 0 || (model->n[i].flags & (NF_VOLROOT | NF_PENDING))) continue;
        WT_CHANGES_TREE; model->n[i].flags |= NF_PENDING;
        res->items.push_back({i, p, model->n[i].alloc});
        res->objects += model->IsDir(i) ? (size_t)model->n[i].files + model->n[i].folders + 1 : 1;
    }
    if (searchInterrupted) ApplyFilter();
    if (res->items.empty()) { status = T(L"Объект уже исчез с диска", L"This item is already gone"); Invalidate(); return; }
    deleteStarted = true;
    pendingDeletes++;
    BumpMap(true);
    HWND h = hwnd;
    auto finish = [h](std::unique_ptr<DelResult> r, double t0) {
        try { for (auto& it : r->items) it.ok = Gone(LongPath(it.path)); } catch (...) {}  // out of memory: not told as deleted
        r->seconds = NowSec() - t0;
        auto* raw = r.release();
        if (!PostMessageW(h, WM_DELDONE, 0, (LPARAM)raw)) delete raw;
    };
    if (!permanent) {
        // one shell operation for the whole selection: one undo step and no pause between items
        std::thread([res = std::move(res), h, finish]() mutable {
            double t0 = NowSec();
            try {
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            {
                ComPtr<IFileOperation> op;
                if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op)))) {
                    op->SetOwnerWindow(h);
                    op->SetOperationFlags(FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOFX_RECYCLEONDELETE);
                    bool any = false;
                    for (auto& i : res->items) {
                        if (OddName(i.path)) continue;  // the shell would trim the name and could take its neighbour
                        ComPtr<IShellItem> it;
                        if (SUCCEEDED(SHCreateItemFromParsingName(i.path.c_str(), nullptr, IID_PPV_ARGS(&it))) && SUCCEEDED(op->DeleteItem(it.Get(), nullptr))) any = true;
                    }
                    if (any) op->PerformOperations();
                }
            }
            CoUninitialize();
            for (auto& i : res->items) {
                const std::wstring lp = LongPath(i.path);
                if (Gone(lp)) continue;
                DWORD e = i.path.size() >= MAX_PATH ? ERROR_FILENAME_EXCED_RANGE : OddName(i.path) ? ERROR_INVALID_NAME : ERROR_CANCELLED;
                HANDLE probe = CreateFileW(lp.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (probe == INVALID_HANDLE_VALUE) e = GetLastError(); else CloseHandle(probe);
                NoteFailure(*res, i.path, e);
            }
            } catch (...) { if (!res->error) res->error = ERROR_NOT_ENOUGH_MEMORY; res->failed++; }
            finish(std::move(res), t0);
        }).detach();
        Invalidate();
        return;
    }
    // Permanent: we already know every file under the nodes from the index, so delete them in parallel.
    struct Item { uint32_t node; uint16_t depth; std::wstring path; };
    std::vector<Item> files, dirs, st;
    for (auto& it : res->items) st.push_back({it.node, 0, LongPath(it.path)});
    while (!st.empty()) {
        Item c = std::move(st.back()); st.pop_back();
        if (!model->Live(c.node)) continue;
        if (model->n[c.node].flags & NF_DIR) {
            if (!(model->n[c.node].flags & NF_REPARSE)) {
                const uint32_t* k = model->Kids(c.node);
                for (uint32_t j = 0; j < model->n[c.node].count; j++) {
                    if (!model->Live(k[j])) continue;
                    auto nm = model->Name(k[j]);
                    std::wstring cp = c.path; cp += L'\\'; cp.append(nm.data(), nm.size());
                    st.push_back({k[j], (uint16_t)(c.depth + 1), std::move(cp)});
                }
            }
            dirs.push_back(std::move(c));
        } else files.push_back(std::move(c));
    }
    std::thread([res = std::move(res), finish, files = std::move(files), dirs = std::move(dirs)]() mutable {
        double t0 = NowSec();
        try {
        // The index may be older than the disk: a folder that has become a link since then leads somewhere else.
        // Nothing listed below it may be touched; the link itself is removed as a link.
        std::vector<uint8_t> link(dirs.size(), 0);
        ParallelFor(dirs.size(), [&](size_t i) {
            const DWORD a = GetFileAttributesW(dirs[i].path.c_str());
            if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT)) return;
            WIN32_FIND_DATAW fd{};
            HANDLE f = FindFirstFileW(dirs[i].path.c_str(), &fd);
            if (f != INVALID_HANDLE_VALUE) FindClose(f);
            link[i] = f == INVALID_HANDLE_VALUE || IsLink(fd);
        }, 16);
        std::vector<std::wstring> links;
        for (size_t i = 0; i < dirs.size(); i++) if (link[i]) links.push_back(dirs[i].path + L"\\");
        if (!links.empty()) {
            auto beyond = [&](const Item& x) { return std::any_of(links.begin(), links.end(), [&](const std::wstring& l) { return x.path.size() > l.size() && _wcsnicmp(x.path.c_str(), l.c_str(), l.size()) == 0; }); };
            std::erase_if(files, beyond); std::erase_if(dirs, beyond);
        }
        std::vector<uint8_t> okF(files.size(), 0), okD(dirs.size(), 0);
        std::vector<DWORD> err(files.size(), 0);
        ParallelFor(files.size(), [&](size_t i) {
            const wchar_t* p = files[i].path.c_str();
            if (DeleteFileW(p)) { okF[i] = 1; return; }
            err[i] = GetLastError();
            if (err[i] == ERROR_FILE_NOT_FOUND || err[i] == ERROR_PATH_NOT_FOUND) { okF[i] = 1; return; }
            DWORD a = GetFileAttributesW(p);
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY)) {
                SetFileAttributesW(p, a & ~FILE_ATTRIBUTE_READONLY);
                if (DeleteFileW(p)) okF[i] = 1; else err[i] = GetLastError();
            }
        }, 16);
        // directories deepest first, one depth level at a time
        std::vector<size_t> order(dirs.size());
        for (size_t i = 0; i < order.size(); i++) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return dirs[a].depth > dirs[b].depth; });
        size_t s = 0;
        while (s < order.size()) {
            size_t e = s; uint16_t d = dirs[order[s]].depth;
            while (e < order.size() && dirs[order[e]].depth == d) e++;
            ParallelFor(e - s, [&](size_t q) {
                size_t i = order[s + q];
                const wchar_t* p = dirs[i].path.c_str();
                if (RemoveDirectoryW(p)) { okD[i] = 1; return; }
                DWORD a = GetFileAttributesW(p);
                if (a == INVALID_FILE_ATTRIBUTES) { DWORD e = GetLastError(); if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) okD[i] = 1; return; }
                if (a & FILE_ATTRIBUTE_READONLY) { SetFileAttributesW(p, a & ~FILE_ATTRIBUTE_READONLY); if (RemoveDirectoryW(p)) okD[i] = 1; }
            }, 16);
            s = e;
        }
        for (size_t i = 0; i < files.size(); i++) if (okF[i]) res->removedFiles.push_back(files[i].node);
        for (size_t q = 0; q < order.size(); q++) if (okD[order[q]]) res->removedDirs.push_back(dirs[order[q]].node);
        // A folder that is still there holds files newer than the index, or something refused: finish from the disk itself.
        for (size_t i = 0; i < files.size(); i++) if (!okF[i] && files[i].depth == 0) NoteFailure(*res, files[i].path, err[i]);
        for (size_t i = 0; i < dirs.size(); i++) {
            if (okD[i] || dirs[i].depth != 0) continue;
            WIN32_FIND_DATAW fd{};
            HANDLE f = FindFirstFileW(dirs[i].path.c_str(), &fd);
            if (f == INVALID_HANDLE_VALUE) { NoteFailure(*res, dirs[i].path, GetLastError()); continue; }
            FindClose(f);
            if (IsLink(fd)) NoteFailure(*res, dirs[i].path, ERROR_ACCESS_DENIED);
            else DeleteTree(dirs[i].path, *res);
        }
        if (res->errorPath.rfind(L"\\\\?\\", 0) == 0) res->errorPath.erase(0, 4);
        } catch (...) { if (!res->error) res->error = ERROR_NOT_ENOUGH_MEMORY; res->failed++; }  // what is gone is still reported as gone
        finish(std::move(res), t0);
    }).detach();
    Invalidate();
}

// Background changes reach the (possibly huge) Files list only while it is shown, and not more often than the maps.
void App::SyncFilesSoon() {
    if (!filesDirty || leftTab != 1 || building || !filesDone.load() || filterActive) return;
    if (NowSec() - filesSyncAt >= 1.4) SyncFiles(); else SetTimer(hwnd, 4, 1500, nullptr);
}

// The Files list after live changes: dead rows out, new and resized ones to their place by size.
void App::SyncFiles() {
    if (building) { filesDirty = true; return; }  // the builder reads node flags; a new model is coming anyway
    if (filesDone.load() && filesThread.joinable()) filesThread.join();
    StopSearch(); HaltMaps();                     // a cancelled search may still be reading the lists
    filesDirty = false; filesSyncAt = NowSec();
    if (!model || (allFiles.empty() && !filesBuilt)) return;  // not built yet: filesAdded waits for the full pass
    const Model& m = *model;
    const bool masked = allMask.size() == allFiles.size();
    auto keep = [&](uint32_t i) { return (m.n[i].flags & (NF_LIVE | NF_DELETED | NF_MOVED)) == NF_LIVE; };
    auto compact = [&](std::vector<uint32_t>& list, std::vector<uint64_t>* mask) {
        const size_t B = 65536, blocks = (list.size() + B - 1) / B;
        std::vector<size_t> kept(blocks);
        ParallelFor(blocks, [&](size_t b) {
            size_t w = b * B;
            for (size_t r = b * B, e = std::min(list.size(), r + B); r < e; r++) if (keep(list[r])) { list[w] = list[r]; if (mask) (*mask)[w] = (*mask)[r]; w++; }
            kept[b] = w - b * B;
        });
        size_t w = 0;
        for (size_t b = 0; b < blocks; b++) {
            if (w != b * B) {
                std::memmove(list.data() + w, list.data() + b * B, kept[b] * sizeof(uint32_t));
                if (mask) std::memmove(mask->data() + w, mask->data() + b * B, kept[b] * sizeof(uint64_t));
            }
            w += kept[b];
        }
        list.resize(w); if (mask) mask->resize(w);
    };
    auto bigger = [&](uint32_t a, uint32_t b) { return m.n[a].alloc != m.n[b].alloc ? m.n[a].alloc > m.n[b].alloc : m.n[a].size > m.n[b].size; };
    auto insert = [&](std::vector<uint32_t>& list, std::vector<uint64_t>* mask, const std::vector<uint32_t>& add) {
        size_t from = list.size(), to = from + add.size();
        list.resize(to); if (mask) mask->resize(to);
        for (size_t k = add.size(); k-- > 0;) {
            const size_t at = std::upper_bound(list.begin(), list.begin() + from, add[k], bigger) - list.begin(), tail = from - at;
            to -= tail;
            std::memmove(list.data() + to, list.data() + at, tail * sizeof(uint32_t));
            if (mask) std::memmove(mask->data() + to, mask->data() + at, tail * sizeof(uint64_t));
            from = at; to--;
            list[to] = add[k];
            if (mask) (*mask)[to] = NameMask(m.names.data() + m.n[add[k]].nameOff, m.n[add[k]].nameLen);
        }
    };
    uint32_t top = NONE;
    if (fileTop > 0) for (size_t i = fileTop; i < fileRows.size(); i++) if (m.Live(fileRows[i])) { top = fileRows[i]; break; }
    const bool allRows = filter.empty() && (filesBuilt || !fileRows.empty());
    std::vector<uint32_t> add;
    for (uint32_t i : filesAdded) if (m.Live(i)) add.push_back(i);
    std::sort(add.begin(), add.end(), bigger);
    compact(allFiles, masked ? &allMask : nullptr);
    if (!allRows) compact(fileRows, nullptr);
    if (!filesAdded.empty()) WT_CHANGES_TREE;
    for (uint32_t i : filesAdded) model->n[i].flags &= ~NF_MOVED;
    filesAdded.clear();
    insert(allFiles, masked ? &allMask : nullptr, add);
    if (!masked) allMask.clear();
    if (allRows) fileRows = allFiles;
    else if (!filter.empty() && !add.empty() && doneQuery == filter) {
        std::vector<uint32_t> hits;
        if (RunSearch(m, add.data(), add.size(), ParseQuery(m, filter), searchGen, searchGen.load(), hits, nullptr)) insert(fileRows, nullptr, hits);
    }
    auto place = [&](uint32_t node) { auto it = std::find(fileRows.begin(), fileRows.end(), node); return it == fileRows.end() ? -1 : (int)(it - fileRows.begin()); };
    if (top != NONE) if (int r = place(top); r >= 0) fileTop = r;
    if (fileSel >= 0) fileSel = sel == NONE ? -1 : place(sel);
}

void App::PruneFiles(bool now) {
    if (!model) return;
    StopSearch();
    std::erase_if(picked, [&](uint32_t i) { return !model->Live(i); });
    filesDirty = true;
    if (now) SyncFiles();
    if (searchInterrupted) ApplyFilter();  // the search that was running starts over instead of silently ending
}

void App::CityKeys() {
    city.keyX = city.keyY = city.keyTurn = city.keyUp = 0;
    if (filterFocus || GetFocus() == pathEdit || GetForegroundWindow() != hwnd || testRun || perfMode || !shotPath.empty()) return;
    auto dn = [](int k) { return (GetAsyncKeyState(k) & 0x8000) != 0; };
    if (GetKeyState(VK_CONTROL) & 0x8000) return;
    double boost = dn(VK_SHIFT) ? 3.0 : 1.0;
    city.keyY = ((dn('W') ? 1 : 0) - (dn('S') ? 1 : 0)) * boost;
    city.keyX = ((dn('D') ? 1 : 0) - (dn('A') ? 1 : 0)) * boost;
    city.keyTurn = (dn('E') ? 1 : 0) - (dn('Q') ? 1 : 0);
    city.keyUp = (dn('R') ? 1 : 0) - (dn('F') ? 1 : 0);
}

void App::StartUpdateCheck() {
    if (demoMode || testRun || perfMode || !shotPath.empty() || !promoPath.empty()) return;
    {   // installers left over from earlier updates
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        WIN32_FIND_DATAW d; HANDLE dh = FindFirstFileW((std::wstring(tmp) + L"WarpTree-update*").c_str(), &d);
        if (dh != INVALID_HANDLE_VALUE) {
            do {
                if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
                const std::wstring dir = std::wstring(tmp) + d.cFileName;
                WIN32_FIND_DATAW fd; HANDLE fh = FindFirstFileW((dir + L"\\WarpTree-*-Setup-x64.exe").c_str(), &fd);
                if (fh != INVALID_HANDLE_VALUE) {
                    do DeleteFileW((dir + L"\\" + fd.cFileName).c_str()); while (FindNextFileW(fh, &fd));
                    FindClose(fh);
                }
                RemoveDirectoryW(dir.c_str());
            } while (FindNextFileW(dh, &d));
            FindClose(dh);
        }
    }
    std::wstring ini = IniPath();
    if (GetPrivateProfileIntW(L"update", L"enabled", 1, ini.c_str()) == 0) return;
    wchar_t b[32];
    GetPrivateProfileStringW(L"update", L"last", L"0", b, 32, ini.c_str());
    long long last = _wtoi64(b), now = (long long)time(nullptr);
    if (now - last < 20 * 3600) return;  // about once a day
    _snwprintf_s(b, _TRUNCATE, L"%lld", now);
    WritePrivateProfileStringW(L"update", L"last", b, ini.c_str());
    HWND h = hwnd;
    std::thread([h] {
        try {
            auto info = std::make_unique<UpdateInfo>();
            if (CheckForUpdate(*info) && PostMessageW(h, WM_UPDATEINFO, 0, (LPARAM)info.get())) (void)info.release();
        } catch (...) {}  // out of memory: asked again another day
    }).detach();
}

void App::InstallUpdate() {
    if (updBusy || updUrl.empty()) return;
    std::wstring q = std::wstring(T(L"Скачать и установить WarpTree ", L"Download and install WarpTree ")) + updVersion +
                     T(L"?\n\nПрограмма закроется и откроется снова уже новой версией.", L"?\n\nThe app will close and reopen as the new version.");
    if (MessageBoxW(hwnd, q.c_str(), L"WarpTree", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    updBusy = true;
    Invalidate();
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    // a folder nobody could prepare beforehand: this program may be running as administrator
    GUID id{}; wchar_t name[40] = {}; (void)CoCreateGuid(&id); StringFromGUID2(id, name, 40);
    std::wstring dir = std::wstring(tmp) + L"WarpTree-update-" + name;
    if (!CreateDirectoryW(dir.c_str(), nullptr)) { updBusy = false; status = T(L"Не удалось скачать обновление", L"Could not download the update"); Invalidate(); return; }
    std::wstring path = dir + L"\\WarpTree-" + updVersion + L"-Setup-x64.exe";
    std::wstring url = updUrl;
    HWND h = hwnd;
    std::thread([h, url, path] {
        bool ok = false;
        try { ok = DownloadFile(url, path); } catch (...) {}
        auto* at = new (std::nothrow) std::wstring(path);
        if (at && !PostMessageW(h, WM_UPDATEREADY, ok ? 1 : 0, (LPARAM)at)) delete at;
    }).detach();
}

void App::PanView(float dx, float dy) {
    switch (view) {
    case 1: bub.Pan(dx, dy); break;
    case 4: sv.PanPx(dx, rcMap); break;
    case 5: city.PanPx(dx, dy); break;
    case 6: case 7: case 8: case 9: case 10: Zm()->Pan(dx, dy); break;
    default: break;
    }
    Invalidate();
}

void App::PathBox(uint32_t node) {
    if (!pathEdit) {
        pathEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, 0, 100, 24, hwnd, (HMENU)3001, GetModuleHandleW(nullptr), nullptr);
        if (!pathEdit) return;
        SendMessageW(pathEdit, EM_LIMITTEXT, 32767, 0);
        oldPathProc = (WNDPROC)SetWindowLongPtrW(pathEdit, GWLP_WNDPROC, (LONG_PTR)PathEditProc);
    }
    if (pathFontScale != S) {
        HFONT font = CreateFontW(-(int)(13*S), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        SendMessageW(pathEdit, WM_SETFONT, (WPARAM)font, TRUE);
        if (pathFont) DeleteObject(pathFont);
        pathFont = font; pathFontScale = S;
        SendMessageW(pathEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    }
    rcPath = RC(rcMap.left + 8*S, rcMap.top + 6*S, rcMap.right - 8*S, rcMap.top + 32*S);
    const float high = 17*S, mid = (rcPath.top + rcPath.bottom) / 2;
    RECT desired{(LONG)(rcPath.left + 28*S), (LONG)(mid - high/2), (LONG)(rcPath.right - 32*S), (LONG)(mid + high/2)};
    RECT current{}; GetWindowRect(pathEdit, &current); MapWindowPoints(nullptr, hwnd, (POINT*)&current, 2);
    if (!EqualRect(&desired, &current)) MoveWindow(pathEdit, desired.left, desired.top, std::max(1L, desired.right-desired.left), std::max(1L, desired.bottom-desired.top), TRUE);
    if (!pathEditing) {
        std::wstring path = model && node != NONE && node != 0 && node < model->n.size() ? model->Path(node) : L"";
        if (shownPath != path) { shownPath = path; SetWindowTextW(pathEdit, path.c_str()); }
    }
}

// The path bar: every folder on the way is a button, a click beside them turns the bar into a text field.
void App::DrawCrumb(uint32_t node) {
    crumbChain.clear();
    PathBox(node);
    auto* dc = g.dc();
    if (!dc || rcPath.right - rcPath.left < 80 * S) return;
    const bool hot = In(rcPath, mx, my) && !drag;
    const D2D1_ROUNDED_RECT box{rcPath, 8 * S, 8 * S};
    dc->FillRoundedRectangle(box, g.Brush(C_PANEL, pathEditing ? 1.f : 0.94f));
    dc->DrawRoundedRectangle(box, g.Brush(pathEditing ? C_ACC : hot ? 0x3A4354 : C_LINE), pathEditing ? 1.5f * S : 1.f);
    const float mid = (rcPath.top + rcPath.bottom) / 2, ix = rcPath.left + 10 * S;
    const bool known = model && node != NONE && node != 0 && node < model->n.size();
    if (known && !model->IsDir(node)) dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{RC(ix + 1 * S, mid - 6 * S, ix + 10 * S, mid + 6 * S), 2 * S, 2 * S}, g.Brush(FileColor(*model, node)));
    else {
        dc->FillRectangle(RC(ix, mid - 5 * S, ix + 5 * S, mid - 3 * S), g.Brush(C_FOLDER));
        dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{RC(ix, mid - 4 * S, ix + 12 * S, mid + 5 * S), 1.5f * S, 1.5f * S}, g.Brush(C_FOLDER));
    }
    if (pathEditing) { btns.push_back({rcPath, B_PATH}); return; }  // nothing under the bar is clicked through it
    const float x0 = rcPath.left + 26 * S, x1 = rcPath.right - (known ? 34 : 8) * S;
    if (!known) { Text(g_pcName.load(), RC(x0 + 4 * S, rcPath.top, x1, rcPath.bottom), fL.Get(), C_DIM); btns.push_back({rcPath, B_PATH}); return; }
    // copy button
    const D2D1_RECT_F copy = RC(rcPath.right - 29 * S, rcPath.top + 3 * S, rcPath.right - 4 * S, rcPath.bottom - 3 * S);
    const bool copyHot = In(copy, mx, my) && !drag;
    if (copyHot) dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{copy, 6 * S, 6 * S}, g.Brush(0x262D3A));
    const float kx = (copy.left + copy.right) / 2;
    dc->DrawRoundedRectangle(D2D1_ROUNDED_RECT{RC(kx - 5 * S, mid - 6 * S, kx + 2 * S, mid + 3 * S), 1.5f * S, 1.5f * S}, g.Brush(copyHot ? C_TEXT : C_DIM), 1.2f * S);
    dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{RC(kx - 2 * S, mid - 3 * S, kx + 5 * S, mid + 6 * S), 1.5f * S, 1.5f * S}, g.Brush(copyHot ? 0x262D3A : C_PANEL));
    dc->DrawRoundedRectangle(D2D1_ROUNDED_RECT{RC(kx - 2 * S, mid - 3 * S, kx + 5 * S, mid + 6 * S), 1.5f * S, 1.5f * S}, g.Brush(copyHot ? C_TEXT : C_DIM), 1.2f * S);
    btns.push_back({copy, B_PATHCOPY});
    for (uint32_t p = node; p != NONE && p != 0; p = model->n[p].parent) { crumbChain.push_back(p); if (model->n[p].flags & NF_VOLROOT) break; }
    std::reverse(crumbChain.begin(), crumbChain.end());
    const size_t count = crumbChain.size();
    const float pad = 6 * S, sep = 12 * S;
    std::vector<float> wide(count);
    float total = 0;
    for (size_t i = 0; i < count; i++) {
        const auto name = model->Name(crumbChain[i]);
        DWRITE_TEXT_METRICS q{};
        if (auto* l = tc.Get(g.dw(), i + 1 == count ? fB.Get() : fL.Get(), name.data(), (UINT32)name.size(), 2000 * S, 20 * S)) l->GetMetrics(&q);
        wide[i] = std::ceil(q.widthIncludingTrailingWhitespace) + 2 * pad + 1;
        total += wide[i] + (i ? sep : 0);
    }
    // too long: folders in the middle give way to a single "…", the drive and the item itself stay
    size_t from = count, to = count;
    const float room = x1 - x0, dots = 14 * S + 2 * pad;
    if (total > room && count > 2) {
        from = to = 1; total += dots + sep;
        while (total > room && to + 1 < count) { total -= wide[to] + sep; to++; }
    }
    float x = x0;
    for (size_t i = 0; i < count; i++) {
        const bool gap = i == from && to > from;
        if (gap) i = to - 1;  // the dots lead to the last folder they hide
        const bool last = !gap && i + 1 == count;
        const float w = std::min(gap ? dots : wide[i], x1 - x);
        if (w < 10 * S) break;
        const D2D1_RECT_F r = RC(x, rcPath.top + 3 * S, x + w, rcPath.bottom - 3 * S);
        const bool on = In(r, mx, my) && !drag;
        if (on) dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{r, 6 * S, 6 * S}, g.Brush(0x262D3A));
        Text(gap ? std::wstring_view(L"…") : model->Name(crumbChain[i]), RC(x + pad, r.top, x + w - pad + 1, r.bottom), last ? fB.Get() : fL.Get(), last || on ? C_TEXT : 0xA3ADBC);
        btns.push_back({r, 1000 + (int)i});
        x += w;
        if (last) break;
        Text(L"›", RC(x + 3 * S, r.top - 1 * S, x + sep, r.bottom), fL.Get(), 0x566072);
        x += sep;
    }
    btns.push_back({rcPath, B_PATH});
}

void App::EditPath() {
    pathEditing = false;
    PathBox(sel != NONE ? sel : BubbleRoot());
    if (!pathEdit) return;
    ShowWindow(pathEdit, SW_SHOWNA);
    if (!testRun) SetFocus(pathEdit);  // may activate the window first, which hands the focus around: editing starts after that
    pathEditing = true;
    SendMessageW(pathEdit, EM_SETSEL, 0, -1);
    Invalidate();
}

void App::ClosePath() {
    if (!pathEditing) return;
    pathEditing = false;
    if (GetFocus() == pathEdit && !testRun) SetFocus(hwnd);
    ShowWindow(pathEdit, SW_HIDE);
    SetWindowTextW(pathEdit, shownPath.c_str());
    Invalidate();
}

// ================= keeping the view in place =================
App::Look App::TakeLook() {
    Look k;
    if (!model || rcMap.right <= rcMap.left) return k;
    const Model& m = *model;
    const double side = std::min(rcMap.right - rcMap.left, rcMap.bottom - rcMap.top);
    const float mxx = (rcMap.left + rcMap.right) / 2, myy = (rcMap.top + rcMap.bottom) / 2;
    if (view == 3 || view == 4) {
        double a, b; int d;
        if (sv.focus == NONE || sv.focus == sv.root || !sv.Slice(m, sv.focus, a, b, d) || b - a < 1e-15) return k;
        k.node = sv.focus; k.x = a; k.r = b - a;
    } else {
        ZoomMap* z = view >= 6 && view <= 8 ? Zm() : nullptr;
        if (view != 1 && !z) return k;
        if (z ? z->AllInView() : bub.whole) return k;  // everything is in view and stays so, also when one more drive comes
        const uint32_t root = z ? z->root : bub.root;
        const double scale = z ? z->camS : bub.camS;
        uint32_t c = NONE;
        if (z) c = z->Pick(mxx, myy); else if (int h = bub.HitDrawn(mxx, myy); h >= 0) c = bub.drawn[h].node;
        if (c == NONE || c >= m.n.size()) c = z ? z->focus : bub.focus;
        for (; c != NONE && c != root && c < m.n.size(); c = m.n[c].parent) {
            if (!m.IsDir(c) || !m.Live(c)) continue;
            double x, y, r;
            if ((z ? z->WorldOf(m, c, x, y, r) : bub.WorldOf(m, c, x, y, r)) && r * scale > side * 0.3) { k.node = c; k.x = x; k.y = y; k.r = r; break; }
        }
    }
    if (k.node != NONE) k.path = m.Path(k.node);
    return k;
}

void App::KeepLook(Look k) {
    if (!model || k.node == NONE) return;
    const Model& m = *model;
    if (k.node >= m.n.size() || !m.Live(k.node)) {  // the folder itself is gone: show the one it was in
        uint32_t c = k.node < m.n.size() ? k.node : NONE;
        while (c != NONE && c != 0 && !m.Live(c)) c = m.n[c].parent;
        if (c == NONE) c = BubbleRoot();
        if (view == 3 || view == 4) { sv.focus = NONE; sv.ZoomTo(m, c); } else FlyMap(c);
        return;
    }
    if (view == 3 || view == 4) {
        double a, b; int d;
        if (!sv.Slice(m, k.node, a, b, d) || b - a < 1e-15) return;
        const double f = (b - a) / k.r;
        for (double* v : {&sv.v0, &sv.v1, &sv.t0, &sv.t1}) *v = std::clamp(a + (*v - k.x) * f, 0.0, 1.0);
        return;
    }
    ZoomMap* z = view == 1 ? nullptr : Zm();
    double x, y, r;
    if (!(z ? z->WorldOf(m, k.node, x, y, r) : bub.WorldOf(m, k.node, x, y, r)) || r <= 0) return;
    const double f = r / k.r;
    auto move = [&](double& cx, double& cy, double& cs) { cx = x + (cx - k.x) * f; cy = y + (cy - k.y) * f; cs /= f; };
    if (z) { move(z->camX, z->camY, z->camS); move(z->tX, z->tY, z->tS); }
    else { move(bub.camX, bub.camY, bub.camS); move(bub.tX, bub.tY, bub.tS); }
}

void App::NavigatePath(std::wstring path) {
    const size_t first = path.find_first_not_of(L" \t\r\n\"");
    if (first == std::wstring::npos) return;
    path = path.substr(first, path.find_last_not_of(L" \t\r\n\"") - first + 1);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (path.size() > 3 && path.back() == L'\\') path.pop_back();
    if (path.size() == 2 && path[1] == L':') path += L'\\';
    const uint64_t generation = ++navigationGeneration;
    uint32_t found = FindByPath(path);
    if (found != NONE && _wcsicmp(model->Path(found).c_str(), path.c_str()) == 0) {
        Reveal(found, true); status = path; Invalidate(); return;
    }
    const HWND h = hwnd;
    status = T(L"Проверяю путь…", L"Checking path…");
    std::thread([h, path = std::move(path), generation] {
        try {
            const DWORD attributes = GetFileAttributesW(LongPath(path).c_str());
            auto result = std::make_unique<PathCheck>(PathCheck{path, attributes, generation});
            if (PostMessageW(h, WM_PATHCHECK, 0, (LPARAM)result.get())) (void)result.release();
        } catch (...) {}
    }).detach();
}

void App::OnPathCheck(PathCheck* raw) {
    std::unique_ptr<PathCheck> result(raw);
    if (result->generation != navigationGeneration) return;
    if (result->attributes == INVALID_FILE_ATTRIBUTES) {
        status = T(L"Путь не найден или недоступен: ", L"Path not found or inaccessible: ") + result->path;
    } else {
        flyPath = result->path;
        auto root = result->path;
        if (!(result->attributes & FILE_ATTRIBUTE_DIRECTORY)) root = root.substr(0, root.find_last_of(L'\\'));
        StartScan(root);
    }
    Invalidate();
}

static LRESULT CALLBACK PathEditProc(HWND h, UINT message, WPARAM w, LPARAM l) {
    App* app = g_app;
    if (!app || !app->oldPathProc) return DefWindowProcW(h, message, w, l);
    if (message == WM_GETDLGCODE) return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if (message == WM_CHAR && (w == 13 || w == 27 || w == 1)) return 0;
    if (message == WM_KEYDOWN) {
        if (w == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) { SendMessageW(h, EM_SETSEL, 0, -1); return 0; }
        if (w == VK_RETURN) {
            const int length = GetWindowTextLengthW(h);
            std::wstring path(length + 1, L'\0'); GetWindowTextW(h, path.data(), length + 1); path.resize(length);
            app->NavigatePath(std::move(path));
            app->ClosePath();
            return 0;
        }
        if (w == VK_ESCAPE) { app->ClosePath(); return 0; }
    }
    return CallWindowProcW(app->oldPathProc, h, message, w, l);
}

void App::BombDelete(uint32_t node) {
    if (!model || node == NONE) return;
    std::wstring path = model->Path(node);
    deleteStarted = false;
    Delete(node, false);  // same confirmation as Del; the bomb only falls once the user said yes
    if (!deleteStarted || !model) return;
    uint32_t again = FindByPath(path);
    int box = again != NONE ? city.ExactBox(again) : -1;  // its own building only, never the whole folder terrace
    if (box >= 0 && !(city.boxes[box].b.flags & 64)) { city.DropBomb(box); Invalidate(); }
}

void App::OnDeleteDone(DelResult* raw) {
    std::unique_ptr<DelResult> r(raw);
    diskRefresh.RequestSpace();
    if (building || !filesDone.load()) {  // the index is being read: apply it right after
        pendingDeleteResults.push_back(std::move(r));
        SetTimer(hwnd, 3, 30, nullptr);
        return;
    }
    if (pendingDeletes) pendingDeletes--;
    if (!model) return;
    StopSearch(); HaltMaps();
    if (filesThread.joinable()) filesThread.join();
    const bool same = r->modelGen == modelGen;
    const Look look = TakeLook();
    uint64_t freed = 0; size_t done = 0;
    for (auto& it : r->items) {
        const uint32_t i = same ? it.node : FindExact(it.path);
        if (it.ok) { done++; freed += it.alloc; }
        if (i == NONE) continue;
        WT_CHANGES_TREE; model->n[i].flags &= ~NF_PENDING;
        if (it.ok && Gone(LongPath(it.path))) { model->Remove(i); MarkMoved(model->n[i].parent); }
        else diskRefresh.Touch(it.path, !(same && r->permanent));  // what went away for good is known file by file
    }
    if (same && done < r->items.size()) {
        for (uint32_t f : r->removedFiles) model->Remove(f, false);
        for (uint32_t d : r->removedDirs) model->Remove(d, false);
        for (auto& it : r->items) {
            if (it.ok) continue;
            freed += it.alloc - std::min(it.alloc, +model->n[it.node].alloc);
        }
        std::unordered_set<uint32_t> shrunk;
        for (auto* list : {&r->removedFiles, &r->removedDirs}) for (uint32_t i : *list) if (model->Live(model->n[i].parent)) shrunk.insert(model->n[i].parent);
        for (uint32_t i : shrunk) { model->Reposition(i); MarkMoved(i); }
    }
    const std::wstring what = r->items.size() == 1 ? r->items[0].path : FormatCount(done) + T(L" из ", L" of ") + FormatCount(r->items.size());
    wchar_t b[1024];
    if (done == r->items.size()) {
        _snwprintf_s(b, _TRUNCATE, r->permanent ? T(L"Удалено навсегда: %s, %s объектов, %s за %.2f с", L"Deleted permanently: %s, %s items, %s in %.2f s") : T(L"В корзину: %s, %s объектов, %s за %.2f с", L"Recycled: %s, %s items, %s in %.2f s"),
                     what.c_str(), FormatCount(r->objects).c_str(), FormatSize(freed).c_str(), r->seconds);
    } else {
        const wchar_t* why = r->error == ERROR_SHARING_VIOLATION || r->error == ERROR_LOCK_VIOLATION || r->error == ERROR_USER_MAPPED_FILE ? T(L"занято другой программой", L"in use by another program")
                           : r->error == ERROR_ACCESS_DENIED ? T(L"нет доступа или файл запущен", L"access denied or the file is running")
                           : r->error == ERROR_FILENAME_EXCED_RANGE ? T(L"путь слишком длинный для корзины, поможет Shift+Del", L"path too long for the Recycle Bin, use Shift+Del")
                           : r->error == ERROR_INVALID_NAME ? T(L"корзина не понимает такое имя, поможет Shift+Del", L"the Recycle Bin cannot take this name, use Shift+Del")
                           : r->error == ERROR_CANCELLED ? T(L"отменено", L"cancelled") : T(L"ошибка", L"error");
        _snwprintf_s(b, _TRUNCATE, T(L"Удалено не всё (%s, осталось %s). %s: %s", L"Not everything was deleted (%s, %s left). %s: %s"), FormatSize(freed).c_str(),
                     FormatCount(std::max<size_t>(1, r->failed)).c_str(), why, (r->errorPath.empty() ? what : r->errorPath).c_str());
    }
    status = b;
    BumpMap(true);
    ForgetMaps();
    KeepLook(look);
    MoveSelection();
    RefreshRows();
    PruneFiles();
    NextDelete();
    Invalidate();
}

// ================= type names =================
std::wstring App::TypeName(const std::wstring& ext) {
    std::lock_guard<std::mutex> lk(typeMu);
    auto it = typeNames.find(ext);
    if (it != typeNames.end()) return it->second;
    if (typeAsked.insert(ext).second) { typeQueue.push_back(ext); typeCv.notify_one(); }
    return L"";
}

void App::TypeWorker() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) try {
        std::wstring ext; int tongue;
        {
            std::unique_lock<std::mutex> lk(typeMu);
            typeCv.wait(lk, [&] { return quitting || !typeQueue.empty(); });
            if (quitting) break;
            ext = typeQueue.front(); typeQueue.pop_front(); tongue = typeTongue;
        }
        std::wstring q = L"." + ext;
        std::wstring name;
        wchar_t buf[256]; DWORD cch = 256;
        if (!ext.empty() && SUCCEEDED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN | ASSOCF_NOTRUNCATE, ASSOCSTR_FRIENDLYDOCNAME, q.c_str(), nullptr, buf, &cch))) name = buf;
        if (name.empty() && !ext.empty()) { std::wstring up = ext; CharUpperBuffW(up.data(), (DWORD)up.size()); name = T(L"Файл ", L"File ") + up; }
        if (ext.empty()) name = T(L"(без расширения)", L"(no extension)");
        {
            std::lock_guard<std::mutex> lk(typeMu);
            if (tongue != typeTongue) continue;  // the language was switched meanwhile: asked again
            typeNames[ext] = name;
        }
        PostMessageW(hwnd, WM_TYPENAME, 0, 0);
    } catch (...) { Sleep(200); }  // out of memory: that type stays without a name
    CoUninitialize();
}

// ================= layout =================
void App::Layout() {
    float W = (float)g.width, H = (float)g.height;
    float tb = std::round(56 * S), sb = std::round(30 * S), G = std::round(8 * S);
    rcTool = RC(0, 0, W, tb);
    rcStatus = RC(0, H - sb, W, H);
    float top = tb, bot = H - sb;
    float tabs = std::round(40 * S);
    if (view == 0) {
        float sy = std::round(top + (bot - top) * splitY);
        float sx = std::round(W * splitX);
        rcLeft = RC(G, top, sx - G / 2, sy - G / 2);
        rcTypes = RC(sx + G / 2, top, W - G, sy - G / 2);
        rcMap = RC(G, sy + G / 2, W - G, bot);
    } else if (Side()) {
        float sx = std::round(W * bubSplit);
        rcLeft = RC(G, top, sx - G / 2, bot);
        rcTypes = RC(0, 0, 0, 0);
        rcMap = RC(sx + G / 2, top, W - G, bot);
    } else {
        rcLeft = RC(0, 0, 0, 0);
        rcTypes = RC(0, 0, 0, 0);
        rcMap = RC(G, top, W - G, bot);
    }
    rcTabs = RC(rcLeft.left, rcLeft.top, rcLeft.right, rcLeft.top + tabs);
    rcList = RC(rcLeft.left + 2 * S, rcLeft.top + tabs, rcLeft.right - 2 * S, rcLeft.bottom - 4 * S);
    if (leftTab == 1) {
        rcFilter = RC(rcList.left + 8 * S, rcList.top + 2 * S, rcList.right - 8 * S, rcList.top + 32 * S);
        rcList.top += 38 * S;
    } else rcFilter = RC(0, 0, 0, 0);
}

void App::Card(D2D1_RECT_F r, bool fill) {
    if (r.right - r.left < 2) return;
    D2D1_ROUNDED_RECT rr{r, 10 * S, 10 * S};
    if (fill) g.dc()->FillRoundedRectangle(rr, g.Brush(C_PANEL));
    g.dc()->DrawRoundedRectangle(rr, g.Brush(C_LINE), 1.f);
}

void App::MapFrame(D2D1_RECT_F r) {
    // the map is drawn by D3D into a plain rectangle: round its corners by painting them with the background
    if (r.right - r.left < 30) return;
    ComPtr<ID2D1Factory> fac; g.dc()->GetFactory(&fac);
    float rad = 10 * S;
    D2D1_POINT_2F cs[4] = {{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};
    float sxs[4] = {1, -1, -1, 1}, sys[4] = {1, 1, -1, -1};
    for (int i = 0; i < 4; i++) {
        ComPtr<ID2D1PathGeometry> pg;
        if (FAILED(fac->CreatePathGeometry(&pg))) return;
        ComPtr<ID2D1GeometrySink> sk; pg->Open(&sk);
        D2D1_POINT_2F c = cs[i];
        sk->BeginFigure(c, D2D1_FIGURE_BEGIN_FILLED);
        sk->AddLine(D2D1::Point2F(c.x + sxs[i] * rad, c.y));
        D2D1_ARC_SEGMENT arc{D2D1::Point2F(c.x, c.y + sys[i] * rad), D2D1::SizeF(rad, rad), 0,
                             (sxs[i] * sys[i] > 0) ? D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE : D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL};
        sk->AddArc(arc);
        sk->EndFigure(D2D1_FIGURE_END_CLOSED);
        sk->Close();
        g.dc()->FillGeometry(pg.Get(), g.Brush(C_BG));
    }
    Card(r, false);
}

void App::Ring(float cx, float cy, float r, double frac, uint32_t col) {
    auto* dc = g.dc();
    dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), g.Brush(0x2A303B), 3.2f * S);
    frac = std::clamp(frac, 0.0, 0.9999);
    if (frac <= 0.001) return;
    ComPtr<ID2D1Factory> fac; dc->GetFactory(&fac);
    ComPtr<ID2D1PathGeometry> pg;
    if (FAILED(fac->CreatePathGeometry(&pg))) return;
    ComPtr<ID2D1GeometrySink> sk; pg->Open(&sk);
    double a = frac * 6.283185307;
    sk->BeginFigure(D2D1::Point2F(cx, cy - r), D2D1_FIGURE_BEGIN_HOLLOW);
    D2D1_ARC_SEGMENT arc{D2D1::Point2F(cx + (float)std::sin(a) * r, cy - (float)std::cos(a) * r), D2D1::SizeF(r, r), 0,
                         D2D1_SWEEP_DIRECTION_CLOCKWISE, frac > 0.5 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL};
    sk->AddArc(arc);
    sk->EndFigure(D2D1_FIGURE_END_OPEN);
    sk->Close();
    ComPtr<ID2D1StrokeStyle> ss;
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
    fac->CreateStrokeStyle(sp, nullptr, 0, &ss);
    dc->DrawGeometry(pg.Get(), g.Brush(col), 3.2f * S, ss.Get());
}

void App::ViewIcon(int v, float x, float y, uint32_t col) {
    // tiny line icons for the view switcher, 14 px box centred on (x, y)
    auto* dc = g.dc();
    auto* b = g.Brush(col);
    float u = S;
    switch (v) {
    case 0:  // classic: list + tiles
        for (int i = 0; i < 3; i++) dc->FillRectangle(RC(x - 7 * u, y - 5 * u + i * 4 * u, x - 1 * u, y - 4 * u + i * 4 * u), b);
        dc->FillRectangle(RC(x + 1 * u, y - 6 * u, x + 7 * u, y + 6 * u), b);
        break;
    case 1:  // bubbles
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 7 * u, 7 * u), b, 1.4f * u);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x - 2 * u, y + 1 * u), 3 * u, 3 * u), b);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 3 * u, y - 2 * u), 1.8f * u, 1.8f * u), b);
        break;
    case 2:  // tiles
        dc->FillRectangle(RC(x - 7 * u, y - 7 * u, x + 1 * u, y + 7 * u), b);
        dc->FillRectangle(RC(x + 2 * u, y - 7 * u, x + 7 * u, y - 1 * u), b);
        dc->FillRectangle(RC(x + 2 * u, y, x + 7 * u, y + 7 * u), b);
        break;
    case 3:  // sunburst
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 7 * u, 7 * u), b, 2.2f * u);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 2.5f * u, 2.5f * u), b);
        break;
    case 4:  // flame
        dc->FillRectangle(RC(x - 7 * u, y - 7 * u, x + 7 * u, y - 4 * u), b);
        dc->FillRectangle(RC(x - 7 * u, y - 2.5f * u, x + 2 * u, y + 0.5f * u), b);
        dc->FillRectangle(RC(x - 7 * u, y + 2 * u, x - 2 * u, y + 5 * u), b);
        break;
    case 5:  // city
        dc->FillRectangle(RC(x - 7 * u, y - 1 * u, x - 3 * u, y + 7 * u), b);
        dc->FillRectangle(RC(x - 2 * u, y - 7 * u, x + 2 * u, y + 7 * u), b);
        dc->FillRectangle(RC(x + 3 * u, y - 3 * u, x + 7 * u, y + 7 * u), b);
        break;
    case 6:  // tree
        dc->DrawLine(D2D1::Point2F(x, y + 7 * u), D2D1::Point2F(x, y), b, 1.6f * u);
        dc->DrawLine(D2D1::Point2F(x, y), D2D1::Point2F(x - 5 * u, y - 6 * u), b, 1.4f * u);
        dc->DrawLine(D2D1::Point2F(x, y), D2D1::Point2F(x + 5 * u, y - 6 * u), b, 1.4f * u);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 5 * u, y - 6 * u), 1.8f * u, 1.8f * u), b);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x - 5 * u, y - 6 * u), 1.8f * u, 1.8f * u), b);
        break;
    case 7:  // galaxy
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 2.4f * u, 2.4f * u), b);
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 6.5f * u, 6.5f * u), b, 1.1f * u);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 4.6f * u, y - 4.6f * u), 2.1f * u, 2.1f * u), b);
        break;
    case 8: {  // glass
        const D2D1_POINT_2F o = D2D1::Point2F(x - 1 * u, y + 1 * u);
        dc->DrawRectangle(RC(x - 7 * u, y - 7 * u, x + 7 * u, y + 7 * u), b, 1.3f * u);
        for (auto p : {D2D1::Point2F(x - 3 * u, y - 7 * u), D2D1::Point2F(x + 7 * u, y - 2 * u), D2D1::Point2F(x - 7 * u, y + 4 * u), D2D1::Point2F(x + 3 * u, y + 7 * u)}) dc->DrawLine(o, p, b, 1.3f * u);
        break;
    }
    case 10:  // fractal: a ball with balls on it
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 4.2f * u, 4.2f * u), b, 1.4f * u);
        for (int i = 0; i < 6; i++) { const float a = i * 1.0472f + 0.52f; dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + 6.1f * u * std::cos(a), y + 6.1f * u * std::sin(a)), 1.7f * u, 1.7f * u), b); }
        break;
    case 9: {  // graph
        const D2D1_POINT_2F o = D2D1::Point2F(x - 1 * u, y);
        const struct { float x, y, r; } q[] = {{-6, -5, 1.9f}, {5.5f, -5.5f, 2.2f}, {6, 4, 1.7f}, {-4, 6, 2.1f}};
        for (auto& d : q) { dc->DrawLine(o, D2D1::Point2F(x + d.x * u, y + d.y * u), b, 1.1f * u); dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + d.x * u, y + d.y * u), d.r * u, d.r * u), b); }
        dc->FillEllipse(D2D1::Ellipse(o, 3 * u, 3 * u), b);
        break;
    }
    }
}

// ================= drawing =================
void App::Text(const std::wstring_view& s, D2D1_RECT_F r, IDWriteTextFormat* f, uint32_t col, float a) {
    if (s.empty() || r.right - r.left < 2) return;
    IDWriteTextLayout* l = tc.Get(g.dw(), f, s.data(), (UINT32)s.size(), r.right - r.left, r.bottom - r.top);
    if (l) g.dc()->DrawTextLayout(D2D1::Point2F(r.left, r.top), l, g.Brush(col, a), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

static std::wstring FmtDate(uint32_t t) {
    if (!t) return L"";
    uint64_t ft = (uint64_t)t * 10000000ull + 116444736000000000ull;
    FILETIME f{(DWORD)ft, (DWORD)(ft >> 32)}, lf;
    FileTimeToLocalFileTime(&f, &lf);
    SYSTEMTIME st; FileTimeToSystemTime(&lf, &st);
    wchar_t b[40]; _snwprintf_s(b, _TRUNCATE, L"%02d.%02d.%04d %02d:%02d", st.wDay, st.wMonth, st.wYear, st.wHour, st.wMinute);
    return b;
}

void App::DrawToolbar() {
    auto* dc = g.dc();
    float y0 = 10 * S, y1 = rcTool.bottom - 8 * S, h = y1 - y0;
    float x = 14 * S;
    // One row for everything. When the window is too narrow for it the words go first; below minWide it cannot be made.
    const float total = rcTool.right - rcTool.left;
    const int extras = (elevated ? 0 : 1) + (updVersion.empty() ? 0 : 1);
    auto need = [&](bool tight) { return ((tight ? 46 : 138) + 52.f * drives.size() + (tight ? 158 : 274) + 11 * (tight ? 28 : 34) + 22 + 50 + (tight ? 42.f * extras : (elevated ? 0 : 96) + (updVersion.empty() ? 0 : 130)) + 24) * S; };
    const bool tight = total < need(false);
    minWide = need(true) + 20 * S;
    // logo: three nested circles and the name
    {
        float cx = x + 12 * S, cy = (y0 + y1) / 2;
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 12 * S, 12 * S), g.Brush(0x24345E));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 3 * S, cy + 3 * S), 6.5f * S, 6.5f * S), g.Brush(0x41C9B4));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 5 * S, cy - 4 * S), 3.6f * S, 3.6f * S), g.Brush(0xF29D38));
        if (!tight) Text(L"WarpTree", RC(cx + 18 * S, y0 - 2 * S, cx + 120 * S, cy + 6 * S), fBig.Get(), C_TEXT);
        if (!tight) Text(WT_VERSION_W, RC(cx + 18 * S, cy + 3 * S, cx + 120 * S, y1 + 2 * S), fSmall.Get(), C_DIM);
        x = cx + (tight ? 20 : 112) * S;
    }
    auto pill = [&](const std::wstring& label, int id, float w, uint32_t fillCol, uint32_t textCol, bool ghost) {
        D2D1_RECT_F r = RC(x, y0 + 2 * S, x + w, y1 - 2 * S);
        bool hot = In(r, mx, my);
        D2D1_ROUNDED_RECT rr{r, 8 * S, 8 * S};
        if (ghost) { if (hot) dc->FillRoundedRectangle(rr, g.Brush(C_HOVER)); }
        else dc->FillRoundedRectangle(rr, g.Brush(fillCol, hot ? 1.f : 0.88f));
        Text(label, RC(r.left + 6 * S, r.top, r.right - 6 * S, r.bottom), fC.Get(), textCol);
        btns.push_back({r, id});
        x += w + 6 * S;
    };
    // space budget for one row
    const float extra = 50 * S + (elevated ? 0 : (tight ? 42 : 96) * S) + (updVersion.empty() ? 0 : (tight ? 42 : 130) * S) + 18 * S;
    const float minSeg = (tight ? 28 : 34) * S;
    float rightFixed = 11 * minSeg + 22 * S + extra + 6 * S;
    float leftButtons = (tight ? 158 : 274) * S;
    float chipRoom = total - x - rightFixed - leftButtons;
    float chipW = std::clamp(chipRoom / std::max<size_t>(1, drives.size()) - 6 * S, 46 * S, 150 * S);
    const size_t chips = std::min(drives.size(), (size_t)std::max(1.f, chipRoom / (chipW + 6 * S) + 0.01f));  // never over the buttons
    for (size_t i = 0; i < chips; i++) {
        auto& d = drives[i];
        D2D1_RECT_F r = RC(x, y0, x + chipW, y1);
        bool hot = In(r, mx, my);
        bool scanned = false, scanning = false;
        if (model) for (auto& v : model->vols) if (v.root.size() == 3 && towupper(v.root[0]) == d.letter) scanned = true;
        uint64_t prog = 0;
        for (auto& j : jobs) if (j->target.size() == 3 && towupper(j->target[0]) == d.letter) { scanning = true; prog = j->prog; }
        bool selDrive = false;
        if (model && sel != NONE) { int v = model->VolumeOf(sel); if (v >= 0 && model->vols[v].root.size() == 3 && towupper(model->vols[v].root[0]) == d.letter) selDrive = true; }
        D2D1_ROUNDED_RECT rr{r, 9 * S, 9 * S};
        dc->FillRoundedRectangle(rr, g.Brush(hot ? C_HOVER : C_CHIP));
        dc->DrawRoundedRectangle(rr, g.Brush(selDrive ? C_ACC : C_LINE), selDrive ? 1.6f * S : 1.f);
        double used = d.total ? 1.0 - (double)d.freeBytes / d.total : 0;
        uint32_t rc = used > 0.95 ? 0xF06464 : (used > 0.85 ? C_WARN : C_ACC);
        float rcx = r.left + 19 * S, rcy = (r.top + r.bottom) / 2;
        Ring(rcx, rcy, 10 * S, scanning ? std::fmod(NowSec() * 0.8, 1.0) : used, scanning ? C_WARN : rc);
        wchar_t letter[4] = {d.letter, 0};
        Text(letter, RC(rcx - 10 * S, rcy - 10 * S, rcx + 10 * S, rcy + 10 * S), fC.Get(), scanned ? C_TEXT : C_DIM);
        if (chipW > 80 * S) {
            wchar_t l1[64], l2[64];
            _snwprintf_s(l1, _TRUNCATE, L"%c:\\ %s", d.letter, d.label.c_str());
            if (scanning) _snwprintf_s(l2, _TRUNCATE, T(L"%s объектов…", L"%s items…"), FormatCount(prog).c_str());
            else _snwprintf_s(l2, _TRUNCATE, T(L"%s свободно", L"%s free"), FormatSize(d.freeBytes).c_str());
            Text(l1, RC(r.left + 36 * S, r.top + 2 * S, r.right - 6 * S, rcy + 2 * S), fB.Get(), scanned ? C_TEXT : C_DIM);
            Text(l2, RC(r.left + 36 * S, rcy - 1 * S, r.right - 6 * S, r.bottom - 2 * S), fSmall.Get(), scanning ? C_WARN : C_DIM);
        }
        btns.push_back({r, B_DRIVE + (int)i});
        x += chipW + 6 * S;
    }
    x += 4 * S;
    pill(tight ? T(L"Все", L"All") : T(L"Все диски", L"All drives"), B_SCAN_ALL, (tight ? 42 : 88) * S, 0, C_TEXT, true);
    pill(tight ? T(L"Папка", L"Folder") : T(L"Папка…", L"Folder…"), B_FOLDER, (tight ? 54 : 78) * S, 0, C_TEXT, true);
    bool busy = building || !jobs.empty() || !filesDone.load() || filterActive;
    pill(tight ? (busy ? L"✕" : L"⟳") : busy ? T(L"Прервать", L"Stop") : T(L"Обновить", L"Refresh"), busy ? B_STOP : B_RESCAN, (tight ? 34 : 86) * S, 0, busy ? C_WARN : C_TEXT, true);
    float leftEnd = x;
    // right side: segmented view switcher, then language / boost / update before it
    const wchar_t* names[11] = {T(L"Классика", L"Classic"), T(L"Пузыри", L"Bubbles"), T(L"Плитки", L"Tiles"), T(L"Солнце", L"Sunburst"),
                               T(L"Пламя", L"Flame"), T(L"Город 3D", L"3D City"), T(L"L-дерево", L"L-Tree"), T(L"Галактика", L"Galaxy"), T(L"Витраж", L"Glass"), T(L"Граф", L"Graph"), T(L"Фрактал", L"Fractal")};
    int ids[11] = {B_VIEW0, B_VIEW1, B_VIEW2, B_VIEW3, B_VIEW4, B_VIEW5, B_VIEW6, B_VIEW7, B_VIEW8, B_VIEW9, B_VIEW10};
    float segRoom = rcTool.right - 14 * S - leftEnd - extra;
    float segW = std::clamp(segRoom / 11, minSeg, 104 * S);
    bool labels = segW >= 78 * S;
    float segTotal = segW * 11 + 8 * S;
    float sx0 = rcTool.right - 14 * S - segTotal;
    x = std::max(leftEnd + 6 * S, sx0 - extra + 12 * S);
    if (!updVersion.empty())
        pill(tight ? (updBusy ? L"…" : L"⬆") : updBusy ? T(L"Скачиваю…", L"Downloading…") : (std::wstring(L"⬆ ") + updVersion).c_str(), B_UPDATE, (tight ? 36 : 124) * S, 0x2FAE6A, 0xFFFFFF, false);
    if (!elevated) pill(tight ? L"⚡" : L"⚡ MFT", B_ELEVATE, (tight ? 36 : 90) * S, 0xC48A1E, 0xFFFFFF, false);
    pill(g_en ? L"EN" : L"RU", B_LANG, 44 * S, 0, C_DIM, true);
    D2D1_RECT_F seg = RC(sx0, y0, sx0 + segTotal, y1);
    D2D1_ROUNDED_RECT sr{seg, 10 * S, 10 * S};
    dc->FillRoundedRectangle(sr, g.Brush(C_CHIP));
    dc->DrawRoundedRectangle(sr, g.Brush(C_LINE), 1.f);
    float sxp = seg.left + 4 * S;
    for (int i = 0; i < 11; i++) {
        D2D1_RECT_F r = RC(sxp, seg.top + 4 * S, sxp + segW, seg.bottom - 4 * S);
        bool act = view == i, hot = In(r, mx, my);
        D2D1_ROUNDED_RECT rr{r, 7 * S, 7 * S};
        if (act) {
            D2D1_ROUNDED_RECT glow{RC(r.left - 1, r.top - 1, r.right + 1, r.bottom + 1), 8 * S, 8 * S};
            dc->FillRoundedRectangle(glow, g.Brush(C_ACC, 0.25f));
            dc->FillRoundedRectangle(rr, g.Brush(C_ACC));
        } else if (hot) dc->FillRoundedRectangle(rr, g.Brush(C_HOVER));
        uint32_t tc2 = act ? 0xFFFFFF : (hot ? C_TEXT : C_DIM);
        float iconX = labels ? r.left + 14 * S : (r.left + r.right) / 2;
        ViewIcon(i, iconX, (r.top + r.bottom) / 2, tc2);
        if (labels) Text(names[i], RC(r.left + 25 * S, r.top, r.right, r.bottom), fL.Get(), tc2);
        btns.push_back({r, ids[i]});
        sxp += segW;
    }
}

void App::DrawTabs() {
    auto* dc = g.dc();
    Card(rcLeft);
    float x = rcTabs.left + 10 * S;
    const wchar_t* names[2] = {T(L"Дерево", L"Tree"), T(L"Поиск", L"Search")};
    D2D1_RECT_F box = RC(x, rcTabs.top + 8 * S, x + std::min(172 * S, std::max(60 * S, rcLeft.right - rcLeft.left - 20 * S)), rcTabs.bottom - 4 * S);
    const float half = (box.right - box.left - 6 * S) / 2;
    D2D1_ROUNDED_RECT br{box, 8 * S, 8 * S};
    dc->FillRoundedRectangle(br, g.Brush(C_BG));
    for (int i = 0; i < 2; i++) {
        D2D1_RECT_F r = RC(box.left + 3 * S + i * half, box.top + 3 * S, box.left + 3 * S + (i + 1) * half, box.bottom - 3 * S);
        bool act = leftTab == i;
        D2D1_ROUNDED_RECT rr{r, 6 * S, 6 * S};
        if (act) dc->FillRoundedRectangle(rr, g.Brush(0x262D3A));
        Text(names[i], r, fC.Get(), act ? C_TEXT : C_DIM);
        btns.push_back({r, B_TAB_TREE + i});
    }
    x = box.right;
    if (leftTab == 1) {
        wchar_t b[128];
        if (filterActive) _snwprintf_s(b, _TRUNCATE, T(L"%s объектов, ищу…", L"%s items, searching…"), FormatCount(fileRows.size()).c_str());
        else if (!filter.empty()) _snwprintf_s(b, _TRUNCATE, T(L"%s объектов · %.1f мс%s", L"%s items · %.1f ms%s"), FormatCount(fileRows.size()).c_str(), searchMs, searchIncremental ? T(L" (уточнение)", L" (narrowed)") : L"");
        else _snwprintf_s(b, _TRUNCATE, T(L"%s объектов", L"%s items"), FormatCount(fileRows.size()).c_str());
        Text(b, RC(x + 10 * S, rcTabs.top + 4 * S, rcTabs.right - 12 * S, rcTabs.bottom), fR.Get(), C_DIM);
    } else if (model && !model->vols.empty()) {
        wchar_t b[128]; _snwprintf_s(b, _TRUNCATE, T(L"%s объектов в индексе", L"%s items indexed"), FormatCount(model->liveNodes - 1).c_str());
        Text(b, RC(x + 10 * S, rcTabs.top + 4 * S, rcTabs.right - 12 * S, rcTabs.bottom), fR.Get(), C_DIM);
    }
}

void App::DrawScrollbar(D2D1_RECT_F a, int total, int top, int vis, int id) {
    if (total <= vis) return;
    float w = 9 * S;
    D2D1_RECT_F tr = RC(a.right - w, a.top + 2 * S, a.right - 1 * S, a.bottom - 6 * S);
    float h = tr.bottom - tr.top;
    float th = std::max(24 * S, h * vis / total);
    float ty = tr.top + (h - th) * top / std::max(1, total - vis);
    D2D1_ROUNDED_RECT rr{RC(tr.left + 2 * S, ty, tr.right - 2 * S, ty + th), 3 * S, 3 * S};
    g.dc()->FillRoundedRectangle(rr, g.Brush(drag == id ? 0x5C6678 : 0x343B47));
}

static void Attrs(uint16_t f, wchar_t* b) {
    int k = 0;
    if (f & NF_READONLY) b[k++] = L'R';
    if (f & NF_HIDDEN) b[k++] = L'H';
    if (f & NF_SYSTEM) b[k++] = L'S';
    if (f & NF_COMPRESSED) b[k++] = L'C';
    if (f & NF_SPARSE) b[k++] = L'P';
    if (f & NF_REPARSE) b[k++] = L'L';
    b[k] = 0;
}

void App::DrawTree(D2D1_RECT_F a) {
    auto* dc = g.dc();
    dc->FillRectangle(a, g.Brush(C_PANEL));
    float rh = RowH(), hh = HdrH();
    const wchar_t* hdr[9] = {T(L"Папка", L"Folder"), T(L"% от родителя", L"% of parent"), T(L"Размер", L"Size"), T(L"На диске", L"Allocated"), T(L"Объектов", L"Items"), T(L"Файлов", L"Files"), T(L"Папок", L"Folders"), T(L"Изменён", L"Modified"), T(L"Атриб.", L"Attr.")};
    dc->PushAxisAlignedClip(a, D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillRectangle(RC(a.left, a.top, a.right, a.top + hh), g.Brush(C_HDR));
    dc->FillRectangle(RC(a.left + 8 * S, a.top + hh - 1, a.right - 8 * S, a.top + hh), g.Brush(C_LINE));
    float x = a.left;
    float cx[10];
    for (int c = 0; c < 9; c++) {
        cx[c] = x;
        float w = colW[c] * S;
        D2D1_RECT_F r = RC(x + 6 * S, a.top, x + w - 6 * S, a.top + hh);
        std::wstring h = hdr[c];
        if (c == sortCol) h += sortDesc ? L" ▾" : L" ▴";
        Text(h, r, fB.Get(), c == sortCol ? C_TEXT : C_DIM);
        dc->FillRectangle(RC(x + w - 1, a.top + 4 * S, x + w, a.top + hh - 4 * S), g.Brush(C_LINE));
        x += w;
    }
    cx[9] = x;
    if (!model) {
        Text(jobs.empty() ? T(L"Выберите диск сверху", L"Pick a drive above") : T(L"Индексирую…", L"Indexing…"), RC(a.left + 16 * S, a.top + hh + 10 * S, a.right, a.top + hh + 40 * S), fL.Get(), C_DIM);
        dc->PopAxisAlignedClip();
        return;
    }
    int vis = VisibleRows() + 1;
    treeTop = std::clamp(treeTop, 0, std::max(0, (int)rows.size() - VisibleRows()));
    const Model& m = *model;
    wchar_t b[64];
    for (int r = 0; r < vis && treeTop + r < (int)rows.size(); r++) {
        const Row& row = rows[treeTop + r];
        const Node& n = m.n[row.node];
        float y = a.top + hh + r * rh;
        D2D1_RECT_F rr = RC(a.left, y, a.right, y + rh);
        bool isSel = Selected(row.node);
        D2D1_ROUNDED_RECT rrr{RC(rr.left + 4 * S, rr.top + 1, rr.right - 12 * S, rr.bottom - 1), 6 * S, 6 * S};
        if (isSel) {
            dc->FillRoundedRectangle(rrr, g.Brush(C_SEL));
            dc->FillRectangle(RC(rr.left + 4 * S, rr.top + 4 * S, rr.left + 7 * S, rr.bottom - 4 * S), g.Brush(C_ACC));
        } else if (treeTop + r == hoverRow) dc->FillRoundedRectangle(rrr, g.Brush(C_HOVER));
        bool pend = n.flags & NF_PENDING;
        uint32_t tcol = pend ? 0x5A6068 : C_TEXT;
        bool dir = n.flags & NF_DIR;
        float ix = cx[0] + 6 * S + row.depth * 16 * S;
        // expander
        if (dir && n.files + n.folders > 0) {
            float ex = ix + 5 * S, ey = y + rh / 2;
            bool open = expanded[row.node];
            ID2D1PathGeometry* geo = open ? triOpen.Get() : triClosed.Get();
            if (geo) {
                dc->SetTransform(D2D1::Matrix3x2F::Translation(ex, ey));
                dc->FillGeometry(geo, g.Brush(C_DIM));
                dc->SetTransform(D2D1::Matrix3x2F::Identity());
            }
        }
        ix += 14 * S;
        // icon
        if (dir) {
            uint32_t fc = (n.flags & NF_VOLROOT) ? 0x9AA4B0 : C_FOLDER;
            dc->FillRectangle(RC(ix, y + rh * 0.30f, ix + 5 * S, y + rh * 0.38f), g.Brush(fc));
            dc->FillRectangle(RC(ix, y + rh * 0.36f, ix + 13 * S, y + rh * 0.74f), g.Brush(fc));
        } else {
            uint32_t ec = n.ext < m.exts.size() ? m.exts[n.ext].color : 0x808080;
            dc->FillRectangle(RC(ix + 2 * S, y + rh * 0.24f, ix + 11 * S, y + rh * 0.78f), g.Brush(ec));
        }
        ix += 18 * S;
        std::wstring_view name = m.Name(row.node);
        std::wstring nameS;
        if (n.flags & NF_VOLROOT) {
            int v = m.VolumeOf(row.node);
            nameS = std::wstring(name);
            if (v >= 0 && !m.vols[v].label.empty()) nameS += L"  " + m.vols[v].label;
            name = nameS;
        }
        Text(name, RC(ix, y, cx[1] - 4 * S, y + rh), (n.flags & NF_VOLROOT) ? fB.Get() : fL.Get(), tcol);
        // percent of parent
        uint32_t par = n.parent;
        double pct = 100;
        if (par != NONE && par != 0 && m.n[par].alloc) pct = 100.0 * n.alloc / m.n[par].alloc;
        else if (n.flags & NF_VOLROOT) { int v = m.VolumeOf(row.node); if (v >= 0 && m.vols[v].total) pct = 100.0 * n.alloc / m.vols[v].total; }
        D2D1_RECT_F pr = RC(cx[1] + 4 * S, y + 4 * S, cx[2] - 4 * S, y + rh - 4 * S);
        D2D1_ROUNDED_RECT prr{pr, 4 * S, 4 * S};
        dc->FillRoundedRectangle(prr, g.Brush(0x1E2430));
        float pw = (float)((pr.right - pr.left) * std::min(1.0, pct / 100));
        if (pw > 1) {
            D2D1_ROUNDED_RECT fr{RC(pr.left, pr.top, pr.left + std::max(pw, 6 * S), pr.bottom), 4 * S, 4 * S};
            dc->FillRoundedRectangle(fr, g.Brush(pct > 50 ? 0x6C8CFF : (pct > 10 ? 0x5B7BF0 : 0x4A63C4), isSel ? 1.f : 0.9f));
        }
        _snwprintf_s(b, _TRUNCATE, L"%.1f %%", pct);
        Text(b, RC(pr.left + 2 * S, y, pr.right - 3 * S, y + rh), fR.Get(), 0xFFFFFF, 0.9f);
        Text(FormatSize(n.size), RC(cx[2], y, cx[3] - 6 * S, y + rh), fR.Get(), tcol);
        Text(FormatSize(n.alloc), RC(cx[3], y, cx[4] - 6 * S, y + rh), fR.Get(), tcol);
        if (dir) {
            Text(FormatCount((uint64_t)n.files + n.folders), RC(cx[4], y, cx[5] - 6 * S, y + rh), fR.Get(), tcol);
            Text(FormatCount(n.files), RC(cx[5], y, cx[6] - 6 * S, y + rh), fR.Get(), tcol);
            Text(FormatCount(n.folders), RC(cx[6], y, cx[7] - 6 * S, y + rh), fR.Get(), tcol);
        }
        Text(FmtDate(n.mtime), RC(cx[7] + 6 * S, y, cx[8] - 4 * S, y + rh), fL.Get(), C_DIM);
        wchar_t at[8]; Attrs(n.flags, at);
        Text(at, RC(cx[8] + 6 * S, y, cx[9] - 4 * S, y + rh), fL.Get(), C_DIM);
    }
    dc->PopAxisAlignedClip();
    DrawScrollbar(RC(a.left, a.top + hh, a.right, a.bottom), (int)rows.size(), treeTop, VisibleRows(), 4);
}

void App::DrawFiles(D2D1_RECT_F a) {
    auto* dc = g.dc();
    dc->FillRectangle(RC(a.left, rcTabs.bottom, a.right, a.bottom), g.Brush(C_PANEL));
    // filter box
    D2D1_ROUNDED_RECT fr{rcFilter, 4 * S, 4 * S};
    dc->FillRoundedRectangle(fr, g.Brush(C_BG));
    dc->DrawRoundedRectangle(fr, g.Brush(filterFocus ? C_ACC : C_LINE), 1.f * S);
    D2D1_RECT_F ft = RC(rcFilter.left + 8 * S, rcFilter.top, rcFilter.right - 8 * S, rcFilter.bottom);
    if (filter.empty() && !filterFocus) Text(T(L"Найти файл или папку  (Ctrl+F)", L"Find a file or folder  (Ctrl+F)"), ft, fL.Get(), 0x5C636D);
    else {
        if (caretFor != filter) { filterCaret = filter.size(); caretFor = filter; }
        float at = 0;
        if (IDWriteTextLayout* l = filter.empty() ? nullptr : tc.Get(g.dw(), fL.Get(), filter.data(), (UINT32)filter.size(), 100000, ft.bottom - ft.top)) {
            float py = 0; DWRITE_HIT_TEST_METRICS q{};
            l->HitTestTextPosition((UINT32)std::min(filterCaret, filter.size() - 1), filterCaret >= filter.size(), &at, &py, &q);
        }
        const float wide = ft.right - ft.left - 2 * S;
        filterShift = filterFocus ? std::clamp(filterShift, std::max(0.f, at - wide), at) : 0;
        dc->PushAxisAlignedClip(ft, D2D1_ANTIALIAS_MODE_ALIASED);
        Text(filter, RC(ft.left - filterShift, ft.top, filterFocus ? ft.left + 100000 - filterShift : ft.right, ft.bottom), fL.Get(), C_TEXT);
        if (filterFocus && ((GetTickCount64() / 530) & 1) == 0) dc->FillRectangle(RC(ft.left + at - filterShift, ft.top + 7 * S, ft.left + at - filterShift + std::max(1.f, S), ft.bottom - 7 * S), g.Brush(C_TEXT));
        dc->PopAxisAlignedClip();
    }
    float rh = RowH(), hh = HdrH();
    dc->PushAxisAlignedClip(a, D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillRectangle(RC(a.left, a.top, a.right, a.top + hh), g.Brush(C_HDR));
    float W = a.right - a.left;
    float c0 = a.left, c1 = a.left + W * 0.34f;
    // a narrow panel drops the date first, then the size, and never lets columns run over each other
    const float dateW = W < 580 * S ? 10 * S : 130 * S, sizeW = W < 400 * S ? 0 : 90 * S;
    float c4 = a.right - dateW, c3 = c4 - 80 * S, c2 = std::max(c1, c3 - sizeW);
    Text(T(L"Имя", L"Name"), RC(c0 + 8 * S, a.top, c1, a.top + hh), fB.Get(), C_DIM);
    Text(T(L"Папка", L"Folder"), RC(c1 + 6 * S, a.top, c2, a.top + hh), fB.Get(), C_DIM);
    Text(T(L"Размер", L"Size"), RC(c2, a.top, c3 - 6 * S, a.top + hh), fR.Get(), C_DIM);
    Text(T(L"На диске", L"Allocated"), RC(c3, a.top, c4 - 6 * S, a.top + hh), fR.Get(), C_DIM);
    Text(T(L"Изменён", L"Modified"), RC(c4 + 6 * S, a.top, a.right - 10 * S, a.top + hh), fB.Get(), C_DIM);
    if (model) {
        int vis = VisibleRows() + 1;
        fileTop = std::clamp(fileTop, 0, std::max(0, (int)fileRows.size() - VisibleRows()));
        const Model& m = *model;
        for (int r = 0; r < vis && fileTop + r < (int)fileRows.size(); r++) {
            uint32_t i = fileRows[fileTop + r];
            const Node& n = m.n[i];
            float y = a.top + hh + r * rh;
            D2D1_RECT_F rr = RC(a.left, y, a.right, y + rh);
            D2D1_ROUNDED_RECT rrr{RC(rr.left + 4 * S, rr.top + 1, rr.right - 12 * S, rr.bottom - 1), 6 * S, 6 * S};
            if (Selected(i)) { dc->FillRoundedRectangle(rrr, g.Brush(C_SEL)); dc->FillRectangle(RC(rr.left + 4 * S, rr.top + 4 * S, rr.left + 7 * S, rr.bottom - 4 * S), g.Brush(C_ACC)); }
            else if (fileTop + r == hoverRow) dc->FillRoundedRectangle(rrr, g.Brush(C_HOVER));
            uint32_t ec = (n.flags & NF_DIR) ? C_FOLDER : (n.ext < m.exts.size() ? m.exts[n.ext].color : 0x808080);
            dc->FillRectangle(RC(c0 + 8 * S, y + rh * 0.24f, c0 + 17 * S, y + rh * 0.78f), g.Brush(ec));
            uint32_t tcol = (n.flags & NF_PENDING) ? 0x5A6068 : C_TEXT;
            Text(m.Name(i), RC(c0 + 24 * S, y, c1 - 4 * S, y + rh), fL.Get(), tcol);
            Text(m.Path(n.parent), RC(c1 + 6 * S, y, c2 - 4 * S, y + rh), fL.Get(), C_DIM);
            Text(FormatSize(n.size), RC(c2, y, c3 - 6 * S, y + rh), fR.Get(), tcol);
            Text(FormatSize(n.alloc), RC(c3, y, c4 - 6 * S, y + rh), fR.Get(), tcol);
            Text(FmtDate(n.mtime), RC(c4 + 6 * S, y, a.right - 10 * S, y + rh), fL.Get(), C_DIM);
        }
    }
    dc->PopAxisAlignedClip();
    DrawScrollbar(RC(a.left, a.top + hh, a.right, a.bottom), (int)fileRows.size(), fileTop, VisibleRows(), 7);
}

void App::DrawTypes(D2D1_RECT_F a) {
    auto* dc = g.dc();
    Card(a);
    a = RC(a.left + 2 * S, a.top + 6 * S, a.right - 2 * S, a.bottom - 4 * S);
    float rh = RowH(), hh = HdrH();
    dc->PushAxisAlignedClip(a, D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillRectangle(RC(a.left + 8 * S, a.top + hh - 1, a.right - 8 * S, a.top + hh), g.Brush(C_LINE));
    float W = a.right - a.left;
    float c0 = a.left, c1 = a.left + 96 * S;
    // a narrow table drops the size (the space on disk stays), then the type name, then the number of files
    float c5 = a.right - (W < 330 * S ? 10 : 70) * S, c4 = c5 - 84 * S, c3 = c4 - (W < 470 * S ? 0 : 84) * S, c2 = std::max(c1, c3 - 64 * S);
    if (c2 < c1 + 56 * S) c1 = std::max(c0 + 60 * S, c2 - 4 * S);
    Text(T(L"Расширение", L"Extension"), RC(c0 + 8 * S, a.top, c1, a.top + hh), fB.Get(), C_DIM);
    Text(T(L"Тип файла", L"File type"), RC(c1 + 4 * S, a.top, c2, a.top + hh), fB.Get(), C_DIM);
    Text(L"%", RC(c2, a.top, c3 - 6 * S, a.top + hh), fR.Get(), C_DIM);
    Text(T(L"Размер", L"Size"), RC(c3, a.top, c4 - 6 * S, a.top + hh), fR.Get(), C_DIM);
    Text(T(L"На диске", L"Allocated"), RC(c4, a.top, c5 - 6 * S, a.top + hh), fR.Get(), C_DIM);
    Text(T(L"Файлов", L"Files"), RC(c5, a.top, a.right - 10 * S, a.top + hh), fR.Get(), C_DIM);
    if (model) {
        const Model& m = *model;
        uint64_t tot = 0;
        for (auto& v : m.vols) tot += m.n[v.node].alloc;
        int vis = (int)((a.bottom - a.top - hh) / rh) + 1;
        typeTop = std::clamp(typeTop, 0, std::max(0, (int)m.exts.size() - (vis - 1)));
        wchar_t b[64];
        for (int r = 0; r < vis && typeTop + r < (int)m.exts.size(); r++) {
            int e = typeTop + r;
            const ExtInfo& x = m.exts[e];
            float y = a.top + hh + r * rh;
            D2D1_RECT_F rr = RC(a.left, y, a.right, y + rh);
            D2D1_ROUNDED_RECT rrr{RC(rr.left + 4 * S, rr.top + 1, rr.right - 12 * S, rr.bottom - 1), 6 * S, 6 * S};
            if (e == typeSel) { dc->FillRoundedRectangle(rrr, g.Brush(C_SEL)); dc->FillRectangle(RC(rr.left + 4 * S, rr.top + 4 * S, rr.left + 7 * S, rr.bottom - 4 * S), g.Brush(C_ACC)); }
            else if (e == hoverType) dc->FillRoundedRectangle(rrr, g.Brush(C_HOVER));
            dc->FillRectangle(RC(c0 + 8 * S, y + 4 * S, c0 + 20 * S, y + rh - 4 * S), g.Brush(x.color));
            std::wstring en = x.name.empty() ? T(L"(нет)", L"(none)") : L"." + x.name;
            Text(en, RC(c0 + 26 * S, y, c1, y + rh), fL.Get(), C_TEXT);
            Text(TypeName(x.name), RC(c1 + 4 * S, y, c2 - 4 * S, y + rh), fL.Get(), C_DIM);
            double pct = tot ? 100.0 * x.alloc / tot : 0;
            _snwprintf_s(b, _TRUNCATE, L"%.1f %%", pct);
            Text(b, RC(c2, y, c3 - 6 * S, y + rh), fR.Get(), C_TEXT);
            Text(FormatSize(x.size), RC(c3, y, c4 - 6 * S, y + rh), fR.Get(), C_TEXT);
            Text(FormatSize(x.alloc), RC(c4, y, c5 - 6 * S, y + rh), fR.Get(), C_TEXT);
            Text(FormatCount(x.files), RC(c5, y, a.right - 10 * S, y + rh), fR.Get(), C_TEXT);
        }
        dc->PopAxisAlignedClip();
        DrawScrollbar(RC(a.left, a.top + hh, a.right, a.bottom), (int)m.exts.size(), typeTop, vis - 1, 6);
        return;
    }
    dc->PopAxisAlignedClip();
}

void App::DrawMap() {
    auto* dc = g.dc();
    if (!model || model->vols.empty()) return;
    const Model& m = *model;
    if (view == 1) {
        // labels
        dc->PushAxisAlignedClip(rcMap, D2D1_ANTIALIAS_MODE_ALIASED);
        int drawnLabels = 0;
        std::vector<D2D1_RECT_F> placed;
        for (auto& L : bub.labels) {
            if (drawnLabels > 260) break;
            const Node& n = m.n[L.node];
            float r = L.r;
            int fi = r > 260 ? 3 : (r > 120 ? 2 : (r > 55 ? 1 : 0));
            float fh = (11 + fi * 3.5f) * S;
            std::wstring_view nm = m.Name(L.node);
            float w = std::max(40 * S, std::floor(std::min(r * 1.7f, 420 * S) / (20 * S)) * 20 * S);  // bucketed: text layouts stay cached while zooming
            float cy = L.dir ? (r > 70 * S ? L.y - r + 20 * S + fh : L.y) : L.y;
            if (L.dir && r > 70 * S) cy = L.y - r * 0.80f;
            float tw = std::min(w, (float)std::max<size_t>(nm.size(), r > 42 * S ? 8 : 0) * fh * 0.58f + 6 * S);
            auto boxAt = [&](float y) { return RC(L.x - tw / 2, y - fh * 0.95f, L.x + tw / 2, y + (r > 42 * S ? fh * 1.3f : fh * 0.25f)); };
            D2D1_RECT_F box = boxAt(cy);
            // a name that would lie on a bigger one goes under it while there is room in the circle, or is left out
            bool clash = true;
            for (int k = 0; k < 4 && clash; k++) {
                clash = false;
                for (auto& p : placed) if (box.left < p.right && box.right > p.left && box.top < p.bottom && box.bottom > p.top) {
                    clash = true;
                    const float y = p.bottom + fh * 0.95f + 2 * S;
                    if (!L.dir || r <= 70 * S || y > L.y - r * 0.5f) { k = 4; break; }
                    cy = y; box = boxAt(cy);
                    break;
                }
            }
            D2D1_RECT_F tr = RC(L.x - w / 2, cy - fh, L.x + w / 2, cy + fh * 0.2f);
            if (tr.bottom < rcMap.top || tr.top > rcMap.bottom || tr.right < rcMap.left || tr.left > rcMap.right) continue;
            if (r < 24 * S && !L.dir) continue;
            // drop labels that would overlap a bigger one already placed
            if (clash) continue;
            placed.push_back(box);
            // shadow + text
            D2D1_RECT_F sh = tr; sh.left += 1; sh.top += 1; sh.right += 1; sh.bottom += 1;
            Text(nm, sh, fLab[fi].Get(), 0x000000, 0.75f);
            Text(nm, tr, fLab[fi].Get(), L.dir ? 0xF2F5F8 : 0xFFFFFF);
            if (r > 42 * S) {
                D2D1_RECT_F sr = RC(tr.left, tr.bottom, tr.right, tr.bottom + fh * 1.0f);
                std::wstring sz = FormatSize(n.alloc);
                D2D1_RECT_F ss = sr; ss.left += 1; ss.top += 1; ss.right += 1; ss.bottom += 1;
                Text(sz, ss, fLabR[fi].Get(), 0x000000, 0.7f);
                Text(sz, sr, fLabR[fi].Get(), 0xD8DEE6);
            }
            drawnLabels++;
        }
        dc->PopAxisAlignedClip();
        // breadcrumb / hint
        D2D1_RECT_F hint = RC(rcMap.left + 10 * S, rcMap.top + 8 * S, rcMap.right - 10 * S, rcMap.top + 28 * S);
        (void)hint;
        DrawCrumb(sel != NONE ? sel : bub.focus);
        Text(T(L"колесо: зум · тащить, пробел+тащить или средняя кнопка: двигать · двойной клик: внутрь / открыть файл · Esc: всё", L"wheel: zoom · drag, Space+drag or middle button: move · double-click: dive in / open file · Esc: all"), RC(rcMap.left + 10 * S, rcMap.bottom - 24 * S, rcMap.right - 10 * S, rcMap.bottom - 4 * S), fSmall.Get(), C_DIM, 0.8f);
        return;
    }
    if (view == 5) { DrawCityLabels(); return; }
    if (auto* z = Zm()) { DrawZoomLabels(*z); return; }
    if (view >= 3) { DrawSliceLabels(); return; }
    DrawTreemapLabels();
    if (pathEditing) DrawCrumb(sel != NONE ? sel : BubbleRoot());
    // treemap overlays: selection and hover outlines
    auto outline = [&](uint32_t node, uint32_t col, float w) {
        int ri = tm.Find(m, node);
        if (ri < 0) return;
        const TmRect& r = tm.rects[ri];
        D2D1_RECT_F rr = RC(r.x0 + w / 2, r.y0 + w / 2, r.x1 - w / 2, r.y1 - w / 2);
        dc->DrawRectangle(rr, g.Brush(0x000000, 0.8f), w + 2);
        dc->DrawRectangle(rr, g.Brush(col), w);
    };
    dc->PushAxisAlignedClip(rcMap, D2D1_ANTIALIAS_MODE_ALIASED);
    if (hover != NONE && hover != sel) outline(hover, 0xFFF4C0, 1.f * S);
    if (sel != NONE) outline(sel, 0xFFFFFF, 2.f * S);
    dc->PopAxisAlignedClip();
}

void App::DrawZoomLabels(ZoomMap& z) {
    const Model& m = *model;
    auto* dc = g.dc();
    dc->PushAxisAlignedClip(rcMap, D2D1_ANTIALIAS_MODE_ALIASED);
    std::vector<D2D1_RECT_F> placed;
    placed.push_back(RC(rcMap.left, rcMap.top, rcMap.right, rcMap.top + 34 * S));         // the path bar
    placed.push_back(RC(rcMap.left, rcMap.bottom - 26 * S, rcMap.right, rcMap.bottom));   // the hint line
    if (view == 7 || view >= 9) { placed.push_back(LegendRect()); placed.push_back(RC(rcMap.right - 300 * S, rcMap.top, rcMap.right, rcMap.top + 68 * S)); }
    if (view == 9 && graph.Fun()) DrawFaces();
    int cnt = 0;
    for (auto& L : z.labels) {
        if (cnt >= 160) break;
        if (!m.Live(L.node) && L.node != 0) continue;
        const bool under = L.room > 0;  // hangs below its dot
        std::wstring nm(m.Name(L.node)), sz = FormatSize(m.n[L.node].alloc);
        uint32_t own = NONE;            // a large folder of the fractal: its name wears its colour
        if (view == 10) for (auto& q : fr.groups) if (q.node == L.node) own = q.color;
        const int fi = own != NONE && L.tag ? 1 : under ? (L.big > 30 * S ? 2 : L.big > 14 * S ? 1 : 0) : L.tag ? 0 : L.r > 260 ? 3 : L.r > 120 ? 2 : L.r > 55 ? 1 : 0;
        const float fh = (11 + fi * 3.5f) * S;
        // bucketed: text layouts stay cached while zooming
        float room = under ? std::floor(L.room / (20 * S)) * 20 * S : L.tag ? 240 * S : std::max(36 * S, std::floor(std::min(L.r * 1.7f, 420 * S) / (20 * S)) * 20 * S);
        const bool two = under ? L.big > 12 * S || L.node == hover : L.tag || L.r > 40 * S;
        auto wide = [&](const std::wstring& s, IDWriteTextFormat* f) {
            DWRITE_TEXT_METRICS tm{};
            if (auto* l = tc.Get(g.dw(), f, s.data(), (UINT32)s.size(), room, fh * 1.6f)) l->GetMetrics(&tm);
            return std::min(room, tm.widthIncludingTrailingWhitespace);
        };
        float w = std::max(wide(nm, fLab[fi].Get()), two ? wide(sz, fLabR[fi].Get()) : 0.f), h = fh * (two ? 2.5f : 1.4f);
        const float ly = under ? L.y + h / 2 : L.y;
        D2D1_RECT_F box = RC(L.x - w / 2 - 5 * S, ly - h / 2, L.x + w / 2 + 5 * S, ly + h / 2);
        if (box.bottom < rcMap.top || box.top > rcMap.bottom || box.right < rcMap.left || box.left > rcMap.right) continue;
        bool clash = false;
        for (auto& p : placed) if (box.left < p.right && box.right > p.left && box.top < p.bottom && box.bottom > p.top) { clash = true; break; }
        if (clash) continue;
        placed.push_back(box); cnt++;
        if (L.tag) dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{box, 5 * S, 5 * S}, g.Brush(0x0A0C10, own != NONE ? 0.82f : 0.66f));
        if (L.tag && own != NONE) dc->DrawRoundedRectangle(D2D1_ROUNDED_RECT{box, 5 * S, 5 * S}, g.Brush(own), 1.6f * S);
        for (int k = 0; k < 2; k++) {
            const float o = k == 0 ? 1.f : 0.f, al = (k == 0 ? 0.8f : 1.f) * L.a;
            const float top = box.top + 1 * S;
            Text(nm, RC(L.x - room / 2 + o, top + o, L.x + room / 2 + o, top + fh * 1.25f + o), fLab[fi].Get(), k == 0 ? 0x000000 : 0xFFFFFF, al);
            if (two) Text(sz, RC(L.x - room / 2 + o, top + fh * 1.12f + o, L.x + room / 2 + o, top + fh * 2.4f + o), fLabR[fi].Get(), k == 0 ? 0x000000 : 0xD8DEE6, al);
        }
    }
    DrawCrumb(sel != NONE ? sel : z.root);
    const wchar_t* hint = view == 6 ? T(L"ветки: папки, толщина по размеру · листья: файлы, цвет по типу · колесо: зум · тащить: двигать · двойной клик: внутрь / открыть файл · Esc: всё",
                                        L"branches: folders, thickness = size · leaves: files, colour = type · wheel: zoom · drag: move · double-click: dive in / open file · Esc: all")
                        : view == 7 ? T(L"звёзды: папки · планеты: файлы, цвет по типу, размер по весу · наведи: замрёт · колесо: зум · двойной клик: внутрь / открыть файл · Esc: всё",
                                        L"stars: folders · planets: files, colour = type, size = size on disk · hover: stop · wheel: zoom · double-click: dive in / open file · Esc: all")
                        : view == 10 ? T(L"одна деталь = один файл, площадь = вес · цвет: папка · тащи: крутить · колесо: зум · двойной клик: папка на весь фрактал / открыть файл · M: форма · Backspace: вверх · Esc: всё",
                                         L"one piece = one file, area = size · colour: folder · drag: turn · wheel: zoom · double-click: folder over the whole fractal / open file · M: shape · Backspace: up · Esc: all")
                        : view == 9 ? T(L"все файлы на экране, мелкие видны ближе · тащи узлы · двойной клик: раскрыть или закрыть папку, открыть файл · колесо: зум · наведи: путь до корня · E: эмодзи · Esc: всё",
                                        L"every file is on screen, small ones show up closer · drag dots · double-click: open or close a folder, open a file · wheel: zoom · hover: the way to the root · E: emoji · Esc: all")
                                    : T(L"площадь: размер · рамки: папки · стёкла: файлы, цвет по типу · колесо: зум · двойной клик: внутрь / открыть файл · Esc: всё",
                                        L"area = size · frames: folders · panes: files, colour = type · wheel: zoom · double-click: dive in / open file · Esc: all");
    dc->FillRectangle(RC(rcMap.left, rcMap.bottom - 26 * S, rcMap.right, rcMap.bottom), g.Brush(0x0F1318, 0.72f));  // bright glass runs under it
    Text(hint, RC(rcMap.left + 10 * S, rcMap.bottom - 24 * S, rcMap.right - 10 * S, rcMap.bottom - 4 * S), fSmall.Get(), C_DIM, 0.85f);
    if (view == 7 || view >= 9) { DrawLegend(); DrawMapButtons(); }
    DrawHoverCard();
    dc->PopAxisAlignedClip();
}

// ---- emoji: the colour font holds them as vector outlines. Small ones are stamped from sheets drawn in advance,
// always from a sheet at least as large as the picture on screen; bigger ones are drawn as outlines, sharp at any zoom.
bool App::MakeFaces(double budget) {
    auto* dc = g.dc();
    if (faceDc != dc) { faceDc = dc; faceFmt.Reset(); faceRt.Reset(); faceNext = 0; faceBad = false; faceMs = 0; for (auto& b : faceSheet) b.Reset(); }
    if (faceBad) return false;
    const int count = FaceCount();
    if (faceNext >= FACE_SHEETS * count) return true;
    const double t0 = NowSec();
    faceBad = true;  // until this step has gone well
    const int rows = (FaceCount() + FACE_COLS - 1) / FACE_COLS;
    auto& f = faceFmt;
    if (!f && FAILED(g.dw()->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 70.f, L"", &f))) return false;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER); f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    while (faceNext < FACE_SHEETS * count) {
        const int q = faceNext / count, px = 16 << q;
        if (!faceRt) {
            if (FAILED(dc->CreateCompatibleRenderTarget(D2D1::SizeF((float)(FACE_COLS * px), (float)(rows * px)), D2D1::SizeU(FACE_COLS * px, rows * px), &faceRt))) return false;
            faceRt->BeginDraw(); faceRt->Clear(D2D1::ColorF(0, 0.f));
        } else faceRt->BeginDraw();
        ComPtr<ID2D1SolidColorBrush> white;
        if (FAILED(faceRt->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFF), &white))) { faceRt->EndDraw(); return false; }
        do {
            const int i = faceNext % count;
            faceRt->SetTransform(D2D1::Matrix3x2F(px / 100.f, 0, 0, px / 100.f, (float)(i % FACE_COLS * px), (float)(i / FACE_COLS * px)));
            faceRt->DrawText(FaceGlyph(i), (UINT32)wcslen(FaceGlyph(i)), f.Get(), D2D1::RectF(0, 0, 100, 100), white.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            faceNext++;
        } while (faceNext % count && (budget > 1e8 || faceNext % 2));
        if (FAILED(faceRt->EndDraw())) return false;
        if (faceNext % count == 0) { if (FAILED(faceRt->GetBitmap(&faceSheet[q]))) return false; faceRt.Reset(); }
        if (NowSec() - t0 > budget) break;
    }
    faceBad = false;
    const double took = (NowSec() - t0) * 1000;
    faceMs += took; faceStep = std::max(faceStep, took);
    return faceNext >= FACE_SHEETS * count;
}

void App::DrawFace(int kind, float x, float y, float r, float a) {
    if (!MakeFaces()) return;
    auto* dc = g.dc();
    const float R = r * 1.14f;  // the glyph fills most of its cell
    if (x + R < rcMap.left || x - R > rcMap.right || y + R < rcMap.top || y - R > rcMap.bottom) return;
    int q = 0;
    while (q < FACE_SHEETS && (16 << q) < R * 2) q++;
    if (q == FACE_SHEETS && R > 4000 * S) q--;  // far inside one picture: a patch of colour, no outlines needed
    if (q == FACE_SHEETS) {
        const bool layer = a < 0.99f;
        if (layer) dc->PushLayer(D2D1::LayerParameters(RC(x - R, y - R, x + R, y + R), nullptr, D2D1_ANTIALIAS_MODE_ALIASED, D2D1::IdentityMatrix(), a), nullptr);
        dc->SetTransform(D2D1::Matrix3x2F(R / 50, 0, 0, R / 50, x - R, y - R));
        dc->DrawText(FaceGlyph(kind), (UINT32)wcslen(FaceGlyph(kind)), faceFmt.Get(), D2D1::RectF(0, 0, 100, 100), g.Brush(0xFFFFFF), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        dc->SetTransform(D2D1::Matrix3x2F::Identity());
        if (layer) dc->PopLayer();
        return;
    }
    const float px = (float)(16 << q), u = kind % FACE_COLS * px, v = kind / FACE_COLS * px;
    dc->DrawBitmap(faceSheet[q].Get(), RC(x - R, y - R, x + R, y + R), a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, D2D1::RectF(u, v, u + px, v + px));
}

void App::DrawFaces() {
    for (auto& f : graph.faces) DrawFace(f.kind, f.x, f.y, f.r, hiExt != NONE && f.ext != hiExt ? f.a * 0.15f : f.a);
}

// ---- what the colours (or the food) mean, biggest first; a click on a type lights it up
D2D1_RECT_F App::LegendRect() const {
    if (rcMap.right - rcMap.left < 460 * S || rcMap.bottom - rcMap.top < 360 * S) return RC(0, 0, 0, 0);
    const bool fun = view == 9 && graph.Fun();
    const bool folders = view == 10;
    const float h = (fun || folders ? 9 * 20 : 7 * 19) * S + 14 * S;
    return RC(rcMap.left + 10 * S, rcMap.bottom - 34 * S - h, rcMap.left + (fun ? 262 : folders ? 250 : 172) * S, rcMap.bottom - 34 * S);
}

void App::DrawLegend() {
    foldRows.clear();
    const D2D1_RECT_F r = LegendRect();
    if (r.right <= r.left) return;
    const Model& m = *model;
    if (view == 10) {
        // the folders that have a colour of their own; pointing at one lights it up on the fractal
        auto* dc = g.dc();
        dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{r, 8 * S, 8 * S}, g.Brush(0x0D1015, 0.80f));
        const float rh = 20 * S; float y = r.top + 7 * S;
        const double all = fr.top != NONE && fr.top < m.n.size() ? (double)m.n[fr.top].alloc : 0;
        Text(T(L"цвет: папка · клик: повернуть к ней", L"colour: folder · click: turn to it"), RC(r.left + 10 * S, y, r.right - 8 * S, y + rh), fSmall.Get(), C_DIM);
        for (size_t i = 0; i < fr.groups.size() && i < 8; i++) {
            y += rh;
            const auto& q = fr.groups[i];
            if (!m.Live(q.node)) continue;
            const D2D1_RECT_F row = RC(r.left + 4 * S, y, r.right - 4 * S, y + rh);
            if (In(row, mx, my)) dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{row, 5 * S, 5 * S}, g.Brush(C_HOVER));
            dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{RC(r.left + 10 * S, y + 4 * S, r.left + 22 * S, y + 16 * S), 3 * S, 3 * S}, g.Brush(q.color));
            Text(m.Name(q.node), RC(r.left + 30 * S, y, r.right - 62 * S, y + rh), fSmall.Get(), C_TEXT);
            const double pct = all > 0 ? 100.0 * m.n[q.node].alloc / all : 0.0;
            wchar_t b[32]; _snwprintf_s(b, _TRUNCATE, pct > 0 && pct < 0.05 ? L"<0.1 %%" : L"%.1f %%", pct);
            Text(b, RC(r.right - 62 * S, y, r.right - 10 * S, y + rh), fR.Get(), C_DIM);
            btns.push_back({row, B_LEGEND + (int)i}); foldRows.push_back({row, q.node});
        }
        return;
    }
    const bool fun = view == 9 && graph.Fun();
    if (legendVer != modelVer || legendFun != fun) {
        legendVer = modelVer; legendFun = fun; legend.clear();
        if (fun) for (int i = 0; i < FaceCount(); i++) legend.push_back({i, 0});
        for (size_t e = 0; e < m.exts.size(); e++) {
            if (fun) legend[FaceOf(m.exts[e].name)].second += m.exts[e].alloc;
            else if (m.exts[e].alloc) legend.push_back({(int)e, m.exts[e].alloc});
        }
        std::stable_sort(legend.begin(), legend.end(), [](auto& a, auto& b) { return a.second > b.second; });
        legend.resize(std::min<size_t>(legend.size(), fun ? 8 : 6));
    }
    auto* dc = g.dc();
    dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{r, 8 * S, 8 * S}, g.Brush(0x0D1015, view == 9 ? 0.62f : 0.80f));
    double tot = 0;
    for (auto& v : m.vols) tot += (double)m.n[v.node].alloc;
    const float rh = (fun ? 20 : 19) * S;
    float y = r.top + 7 * S;
    Text(fun ? T(L"кто есть кто", L"who is who") : T(L"цвет: тип файла", L"colour: file type"), RC(r.left + 10 * S, y, r.right - 8 * S, y + rh), fSmall.Get(), C_DIM);
    y += rh;
    for (size_t i = 0; i < legend.size(); i++, y += rh) {
        const auto [id, bytes] = legend[i];
        if (!bytes) break;
        const D2D1_RECT_F row = RC(r.left + 4 * S, y, r.right - 4 * S, y + rh);
        if (fun) {
            DrawFace(id, r.left + 19 * S, y + rh / 2, 8.5f * S, 1);
            Text(FaceName(id, g_en), RC(r.left + 34 * S, y, r.right - 74 * S, y + rh), fSmall.Get(), C_TEXT);
            Text(FormatSize(bytes), RC(r.right - 78 * S, y, r.right - 9 * S, y + rh), fR.Get(), C_DIM);
            continue;
        }
        if (id == typeSel || In(row, mx, my)) dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{row, 5 * S, 5 * S}, g.Brush(id == typeSel ? C_SEL : C_HOVER));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(r.left + 16 * S, y + rh / 2), 5 * S, 5 * S), g.Brush(m.exts[id].color));
        Text(m.exts[id].name.empty() ? T(L"(нет)", L"(none)") : L"." + m.exts[id].name, RC(r.left + 28 * S, y, r.right - 58 * S, y + rh), fSmall.Get(), C_TEXT);
        wchar_t b[32]; _snwprintf_s(b, _TRUNCATE, L"%.1f %%", tot > 0 ? 100.0 * bytes / tot : 0.0);
        Text(b, RC(r.right - 66 * S, y, r.right - 10 * S, y + rh), fR.Get(), C_DIM);
        btns.push_back({row, B_LEGEND + (int)i});
    }
}

void App::DrawMapButtons() {
    auto* dc = g.dc();
    float x = rcMap.right - 10 * S;
    const float y0 = rcMap.top + 38 * S, y1 = y0 + 24 * S;
    auto chip = [&](const wchar_t* t, int id, float w, bool on) {
        const D2D1_RECT_F r = RC(x - w, y0, x, y1);
        const bool hot = In(r, mx, my);
        dc->FillRoundedRectangle(D2D1_ROUNDED_RECT{r, 7 * S, 7 * S}, g.Brush(on ? C_ACC : hot ? C_HOVER : C_CHIP, on ? 1.f : 0.92f));
        Text(t, r, fC.Get(), on ? 0xFFFFFF : hot ? C_TEXT : C_DIM);
        btns.push_back({r, id});
        x -= w + 4 * S;
    };
    if (view == 9) { chip(T(L"Эмодзи", L"Emoji"), B_FUN, 78 * S, graph.Fun()); return; }
    if (view == 10) {
        chip(T(L"коралл", L"coral"), B_SHAPE2, 62 * S, fr.shape == 2);
        chip(T(L"мандельбульб", L"Mandelbulb"), B_SHAPE1, 100 * S, fr.shape == 1);
        chip(T(L"звезда смерти", L"Death Star"), B_SHAPE0, 106 * S, fr.shape == 0);
        return;
    }
    chip(T(L"быстрее", L"faster"), B_PACE2, 72 * S, gal.pace == 2);
    chip(T(L"тихо", L"slow"), B_PACE1, 56 * S, gal.pace == 1);
    chip(T(L"стоп", L"stop"), B_PACE0, 56 * S, gal.pace == 0);
}

// Everything about the thing under the cursor, next to the cursor.
void App::DrawHoverCard() {
    if (hover == NONE || hover == 0 || !model || hover >= model->n.size() || !model->Live(hover) || drag || !In(rcMap, mx, my)) return;
    for (auto& b : btns) if (In(b.r, mx, my)) return;
    const Model& m = *model;
    const Node& n = m.n[hover];
    const bool dir = m.IsDir(hover);
    std::wstring name(m.Name(hover)), l1 = FormatSize(n.alloc), l2;
    if (n.parent != NONE && n.parent < m.n.size() && m.n[n.parent].alloc && !(n.flags & NF_VOLROOT)) {
        wchar_t b[64]; _snwprintf_s(b, _TRUNCATE, T(L"   ·   %.1f %% папки ", L"   ·   %.1f %% of "), 100.0 * n.alloc / m.n[n.parent].alloc);
        l1 += b; l1 += std::wstring(m.Name(n.parent)).substr(0, 24);
    }
    if (dir) l2 = T(L"файлов: ", L"files: ") + FormatCount(n.files) + T(L"   ·   папок: ", L"   ·   folders: ") + FormatCount(n.folders);
    else {
        const std::wstring e = n.ext < m.exts.size() ? m.exts[n.ext].name : L"";
        l2 = view == 9 && graph.Fun() ? std::wstring(FaceName(FaceOf(e), g_en)) : TypeName(e);
        if (n.mtime) l2 += (l2.empty() ? L"" : L"   ·   ") + FmtDate(n.mtime);
    }
    const float most = 380 * S;
    auto wide = [&](const std::wstring& t, IDWriteTextFormat* f) { DWRITE_TEXT_METRICS q{}; if (auto* l = tc.Get(g.dw(), f, t.data(), (UINT32)t.size(), most, 20 * S)) l->GetMetrics(&q); return std::min(most, q.widthIncludingTrailingWhitespace); };
    const float w = std::max({wide(name, fB.Get()), wide(l1, fL.Get()), wide(l2, fL.Get())}) + 24 * S, h = 68 * S;
    float x = mx + 18 * S, y = my + 20 * S;
    if (x + w > rcMap.right - 6 * S) x = std::max(rcMap.left + 6 * S, mx - w - 12 * S);
    if (y + h > rcMap.bottom - 30 * S) y = my - h - 12 * S;
    auto* dc = g.dc();
    const D2D1_ROUNDED_RECT rr{RC(x, y, x + w, y + h), 9 * S, 9 * S};
    dc->FillRoundedRectangle(rr, g.Brush(0x0B0E13, 0.94f));
    dc->DrawRoundedRectangle(rr, g.Brush(dir ? 0x4A5870 : FileColor(m, hover), 0.9f), 1.2f * S);
    Text(name, RC(x + 12 * S, y + 6 * S, x + w - 8 * S, y + 25 * S), fB.Get(), 0xFFFFFF);
    Text(l1, RC(x + 12 * S, y + 25 * S, x + w - 8 * S, y + 44 * S), fL.Get(), C_TEXT);
    Text(l2, RC(x + 12 * S, y + 43 * S, x + w - 8 * S, y + 62 * S), fL.Get(), C_DIM);
}

void App::DrawTreemapLabels() {
    // Names on the treemap: biggest blocks first, a dark band behind folder names, nothing that overlaps.
    if (!model || tm.rects.empty()) return;
    auto* dc = g.dc();
    const Model& m = *model;
    struct C { int i; float area; };
    std::vector<C> cand;
    float minW = 64 * S, minH = 17 * S;
    for (int i = 1; i < (int)tm.rects.size(); i++) {
        const TmRect& r = tm.rects[i];
        float w = r.x1 - r.x0, h = r.y1 - r.y0;
        if (w >= minW && h >= minH) cand.push_back({i, w * h});
    }
    std::sort(cand.begin(), cand.end(), [](const C& a, const C& b) { return a.area > b.area; });
    std::vector<D2D1_RECT_F> placed;
    dc->PushAxisAlignedClip(rcMap, D2D1_ANTIALIAS_MODE_ALIASED);
    int count = 0;
    for (auto& c : cand) {
        if (count >= 320) break;
        const TmRect& r = tm.rects[c.i];
        const Node& n = m.n[r.node];
        bool dir = n.flags & NF_DIR;
        float w = r.x1 - r.x0, h = r.y1 - r.y0;
        std::wstring_view nm = m.Name(r.node);
        std::wstring txt(nm);
        txt += L"  " + FormatSize(n.alloc);
        float band = std::round(16 * S);
        D2D1_RECT_F box;
        if (dir) box = RC(r.x0 + 1, r.y0 + 1, r.x1 - 1, r.y0 + 1 + band);
        else {
            if (h < 30 * S) box = RC(r.x0 + 1, r.y0 + (h - band) / 2, r.x1 - 1, r.y0 + (h + band) / 2);
            else box = RC(r.x0 + 1, r.y0 + h / 2 - band, r.x1 - 1, r.y0 + h / 2 + band);
        }
        float tw = std::min(box.right - box.left, (float)txt.size() * 6.6f * S + 10 * S);
        D2D1_RECT_F tight = dir ? RC(box.left, box.top, box.left + tw, box.bottom) : RC(r.x0 + (w - tw) / 2, box.top, r.x0 + (w + tw) / 2, box.bottom);
        bool clash = false;
        for (auto& p : placed) if (tight.left < p.right && tight.right > p.left && tight.top < p.bottom && tight.bottom > p.top) { clash = true; break; }
        if (clash) continue;
        placed.push_back(tight);
        count++;
        if (dir) {
            dc->FillRectangle(tight, g.Brush(0x000000, 0.55f));
            Text(txt, RC(tight.left + 4 * S, tight.top, tight.right - 2 * S, tight.bottom), fSmall.Get(), 0xF0F2F5);
        } else if (h < 30 * S) {
            D2D1_RECT_F sh = tight; sh.left += 1; sh.top += 1; sh.right += 1; sh.bottom += 1;
            Text(txt, sh, fLab[0].Get(), 0x000000, 0.8f);
            Text(txt, tight, fLab[0].Get(), 0xFFFFFF);
        } else {
            D2D1_RECT_F t1 = RC(tight.left, tight.top, tight.right, tight.top + band), t2 = RC(tight.left, tight.top + band, tight.right, tight.bottom);
            std::wstring sz = FormatSize(n.alloc);
            for (int k = 0; k < 2; k++) {
                float o = k == 0 ? 1.f : 0.f; uint32_t cc = k == 0 ? 0x000000 : 0xFFFFFF; float al = k == 0 ? 0.8f : 1.f;
                Text(nm, RC(t1.left + o, t1.top + o, t1.right + o, t1.bottom + o), fLab[1].Get(), cc, al);
                Text(sz, RC(t2.left + o, t2.top + o, t2.right + o, t2.bottom + o), fLabR[1].Get(), k == 0 ? 0x000000 : 0xE0E6EE, al);
            }
        }
    }
    dc->PopAxisAlignedClip();
}

void App::DrawCityLabels() {
    if (!model) return;
    auto* dc = g.dc();
    const Model& m = *model;
    if (city.flash > 0) dc->FillRectangle(rcMap, g.Brush(0xFFE0A0, (float)(city.flash * 0.22)));
    dc->PushAxisAlignedClip(rcMap, D2D1_ANTIALIAS_MODE_ALIASED);
    std::vector<D2D1_RECT_F> placed;
    int count = 0;
    for (int bi : cityLabelOrder) {
        if (count >= 140) break;
        if (bi >= (int)city.boxes.size()) continue;
        const BoxInst& b = city.boxes[bi].b;
        uint32_t node = city.boxes[bi].node;
        if (!m.Live(node)) continue;
        float ax, ay, bx, by, cx, cy;
        double zc = b.z1;
        if (!city.Project((b.x0 + b.x1) / 2.0, (b.y0 + b.y1) / 2.0, zc, cx, cy)) continue;
        if (!city.Project(b.x0, b.y0, zc, ax, ay) || !city.Project(b.x1, b.y1, zc, bx, by)) continue;
        float span = std::hypot(bx - ax, by - ay) * 0.7f;
        bool dir = (b.flags & 64) != 0;
        if (span < (dir ? 90 : 70) * S) continue;
        if (!In(rcMap, cx, cy)) continue;
        std::wstring nm(m.Name(node));
        std::wstring sz = FormatSize(m.n[node].alloc);
        float tw = std::min(span, std::max((float)nm.size(), 8.f) * 7.2f * S + 12 * S);
        float ly = dir ? std::min(ay, by) : cy;  // terraces: label at their far edge, buildings on the roof
        D2D1_RECT_F box = RC(cx - tw / 2, ly - 30 * S, cx + tw / 2, ly);
        bool clash = false;
        for (auto& p : placed) if (box.left < p.right && box.right > p.left && box.top < p.bottom && box.bottom > p.top) { clash = true; break; }
        if (clash) continue;
        placed.push_back(box);
        count++;
        D2D1_ROUNDED_RECT rr{box, 4 * S, 4 * S};
        dc->FillRoundedRectangle(rr, g.Brush(0x0A0C10, 0.62f));
        Text(nm, RC(box.left + 4 * S, box.top + 1 * S, box.right - 4 * S, box.top + 16 * S), fLab[0].Get(), dir ? 0xCFE3FF : 0xFFFFFF);
        Text(sz, RC(box.left + 4 * S, box.top + 15 * S, box.right - 4 * S, box.bottom - 1 * S), fLabR[0].Get(), 0xC8D0DA);
    }
    DrawCrumb(sel != NONE ? sel : city.root);
    Text(T(L"тащить: вращать вокруг точки под курсором · пробел+тащить, правая/средняя кнопка: двигать · колесо: зум в точку · WASD/QE/RF: полёт · двойной клик: подлететь · B: 💣 · Esc: обзор", L"drag: orbit around the point under the cursor · Space+drag, right/middle button: pan · wheel: zoom to the point · WASD/QE/RF: fly · double-click: fly to · B: 💣 · Esc: overview"),
         RC(rcMap.left + 10 * S, rcMap.bottom - 24 * S, rcMap.right - 10 * S, rcMap.bottom - 4 * S), fSmall.Get(), C_DIM, 0.85f);
    dc->PopAxisAlignedClip();
}

void App::DrawSliceLabels() {
    if (!model) return;
    auto* dc = g.dc();
    const Model& m = *model;
    dc->PushAxisAlignedClip(rcMap, D2D1_ANTIALIAS_MODE_ALIASED);
    int count = 0;
    if (sv.flame) {
        for (auto& L : sv.labels) {
            if (count++ > 500) break;
            float w = L.c - L.a;
            std::wstring txt(m.Name(L.node));
            if (w > 110 * S) txt += L"  " + FormatSize(m.n[L.node].alloc);
            Text(txt, RC(L.a + 4 * S, L.b, L.c - 3 * S, L.d), fSmall.Get(), 0x1A1008);
        }
        // selection outline
        for (auto& h : sv.hits) if (h.node == sel) { dc->DrawRectangle(RC(h.a + 0.5f, h.b + 0.5f, h.c - 0.5f, h.d - 0.5f), g.Brush(0xFFFFFF), 2 * S); break; }
        for (auto& h : sv.hits) if (h.node == hover && hover != sel) { dc->DrawRectangle(RC(h.a + 0.5f, h.b + 0.5f, h.c - 0.5f, h.d - 0.5f), g.Brush(0xFFF4C0), 1 * S); break; }
        DrawCrumb(sel != NONE ? sel : sv.focus);
        Text(T(L"клик: раскрыть папку · клик по верхней полосе: наверх · колесо: зум · тащить: двигать · Esc: всё", L"click: open folder · click the top bar: up · wheel: zoom · drag: move · Esc: all"),
             RC(rcMap.left + 10 * S, rcMap.bottom - 24 * S, rcMap.right - 10 * S, rcMap.bottom - 4 * S), fSmall.Get(), C_DIM, 0.8f);
    } else {
        std::stable_sort(sv.labels.begin(), sv.labels.end(), [](const auto& a, const auto& b) { return (a.d - a.c) * (a.a + a.b) > (b.d - b.c) * (b.a + b.b); });  // the widest first
        for (auto& L : sv.labels) {
            if (count++ > (animating ? 110 : 260)) break;  // turned letters are drawn anew every frame
            const Node& n = m.n[L.node];
            if (L.a < 1) {  // centre disc: focus name and size
                float r = L.b;
                std::wstring nm(L.node == 0 ? std::wstring_view(T(L"Этот компьютер", L"This PC")) : m.Name(L.node));
                Text(nm, RC(sv.cx - r * 0.9f, sv.cy - 22 * S, sv.cx + r * 0.9f, sv.cy), fLab[2].Get(), 0xFFFFFF);
                Text(FormatSize(n.alloc), RC(sv.cx - r * 0.9f, sv.cy, sv.cx + r * 0.9f, sv.cy + 20 * S), fLabR[2].Get(), 0xD8DEE6);
                continue;
            }
            float mid = (L.c + L.d) / 2;  // screen angle, 0 at top, clockwise
            float r0 = L.a, r1 = L.b;
            float arc = (L.d - L.c) * (r0 + r1) / 2;
            bool radial = arc < (r1 - r0) * 1.4f;  // thin wedge: text along the radius
            float deg = mid * 57.29578f;
            if (radial) {
                bool left = mid > 3.14159265f;
                float rot = left ? deg + 90 : deg - 90;
                dc->SetTransform(D2D1::Matrix3x2F::Rotation(rot, D2D1::Point2F(sv.cx, sv.cy)));
                float hgt = std::floor(std::min(arc, 18 * S) / (2 * S)) * 2 * S;
                D2D1_RECT_F tr = left ? RC(sv.cx - r1 + 4 * S, sv.cy - hgt / 2, sv.cx - r0 - 3 * S, sv.cy + hgt / 2)
                                      : RC(sv.cx + r0 + 4 * S, sv.cy - hgt / 2, sv.cx + r1 - 3 * S, sv.cy + hgt / 2);
                if (hgt >= 9 * S) Text(m.Name(L.node), tr, fSmall.Get(), 0xFFFFFF, 0.95f);
            } else {
                // wide segment: text across it, kept upright
                float rm = (r0 + r1) / 2;
                float rot = (mid > 1.5707963f && mid < 4.712389f) ? deg + 180 : deg;
                dc->SetTransform(D2D1::Matrix3x2F::Rotation(rot, D2D1::Point2F(sv.cx, sv.cy)));
                bool flip = mid > 1.5707963f && mid < 4.712389f;
                float y = flip ? sv.cy + rm : sv.cy - rm;
                float w = std::floor(std::min(arc * 0.9f, 260 * S) / (16 * S)) * 16 * S;
                if (w < 24 * S) { dc->SetTransform(D2D1::Matrix3x2F::Identity()); continue; }
                std::wstring txt(m.Name(L.node));
                if (r1 - r0 > 30 * S) {
                    Text(txt, RC(sv.cx - w / 2, y - 16 * S, sv.cx + w / 2, y + 1 * S), fLab[0].Get(), 0xFFFFFF);
                    Text(FormatSize(n.alloc), RC(sv.cx - w / 2, y, sv.cx + w / 2, y + 14 * S), fLabR[0].Get(), 0xE6EAF0);
                } else Text(txt, RC(sv.cx - w / 2, y - 9 * S, sv.cx + w / 2, y + 9 * S), fSmall.Get(), 0xFFFFFF);
            }
            dc->SetTransform(D2D1::Matrix3x2F::Identity());
        }
        DrawCrumb(sel != NONE ? sel : sv.focus);
        Text(T(L"клик: внутрь · клик в центр или Backspace: наверх · колесо: вглубь / наружу · Esc: всё", L"click: dive in · click the centre or Backspace: up · wheel: in / out · Esc: all"),
             RC(rcMap.left + 10 * S, rcMap.bottom - 24 * S, rcMap.right - 10 * S, rcMap.bottom - 4 * S), fSmall.Get(), C_DIM, 0.8f);
    }
    dc->PopAxisAlignedClip();
}

void App::DrawStatus() {
    auto* dc = g.dc();

    std::wstring left;
    uint32_t show = hover != NONE ? hover : sel;
    if (model && show != NONE && show < model->n.size()) {
        const Node& n = model->n[show];
        left = model->Path(show) + L"   ·   " + FormatSize(n.alloc);
        if (n.flags & NF_DIR) left += L"   ·   " + FormatCount(n.files) + T(L" файлов", L" files");
    }
    if (!status.empty() && hover == NONE) left = status;
    std::wstring right = lastStat;
    if (!jobs.empty()) {
        right.clear();
        for (auto& j : jobs) {
            wchar_t b[128];
            _snwprintf_s(b, _TRUNCATE, T(L"%s %s объектов %.1f с   ", L"%s %s items %.1f s   "), j->target.c_str(), FormatCount(j->prog).c_str(), NowSec() - j->t0);
            right += b;
        }
    } else if (building) right = T(L"Собираю дерево…", L"Building the tree…");
    if (pendingDeletes) right = T(L"Удаляю… ", L"Deleting… ") + right;
    float rw = std::min(560 * S, (rcStatus.right - rcStatus.left) * 0.45f);
    auto pillText = [&](const std::wstring& t, float x0, float x1, IDWriteTextFormat* f, uint32_t col, bool right) {
        if (t.empty() || x1 - x0 < 20) return;
        IDWriteTextLayout* l = tc.Get(g.dw(), f, t.data(), (UINT32)t.size(), x1 - x0 - 20 * S, 22 * S);
        DWRITE_TEXT_METRICS tm{}; if (l) l->GetMetrics(&tm);
        float w = std::min(x1 - x0, tm.widthIncludingTrailingWhitespace + 22 * S);
        float a = right ? x1 - w : x0;
        D2D1_ROUNDED_RECT rr{RC(a, rcStatus.top + 4 * S, a + w, rcStatus.bottom - 5 * S), 10 * S, 10 * S};
        dc->FillRoundedRectangle(rr, g.Brush(C_CHIP));
        Text(t, RC(a + 10 * S, rcStatus.top + 3 * S, a + w - 8 * S, rcStatus.bottom - 4 * S), right ? fR.Get() : f, col);
    };
    pillText(left, 8 * S, rcStatus.right - rw - 14 * S, fL.Get(), C_TEXT, false);
    pillText(right, rcStatus.right - rw, rcStatus.right - 8 * S, fR.Get(), C_DIM, true);
}

void App::Render() {
    SyncFilesSoon();
    double now = NowSec();
    struct RenderTimer { App* a; double t0; ~RenderTimer() { a->renderMs = (NowSec() - t0) * 1000; } } timer{this, now};
    double dt = fixedDt > 0 ? fixedDt : (lastFrame ? std::min(0.1, now - lastFrame) : 1 / 60.0);
    lastFrame = now;
    bub.bar = 36 * S;
    if (g.lost && !Revive()) { SetTimer(hwnd, 5, 500, nullptr); return; }
    Layout();
    btns.clear();
    tc.Sweep();
    g.BeginFrame(C_BG);
    // maps (GPU)
    animating = false; fr.aside = !Sync();
    if (rcMap.right > rcMap.left + 4) g.ClearRect(rcMap, C_MAPBG);
    g.GpuTimerBegin();
    if (model && !model->vols.empty() && rcMap.right > rcMap.left + 4) {
        if (!faceIdle) { faceIdle = true; g.WarmFractal(); SetTimer(hwnd, 6, 40, nullptr); }  // emoji and the fractal get ready before they are asked for
        if (view == 1) {
            bub.KeepFit(rcMap);
            animating = bub.Animate(dt);
            { double w0 = NowSec(); bub.Frame(*model, rcMap, hover, sel, hiExt); segWalk = (NowSec() - w0) * 1000; }
            g.DrawCircles(bub.inst.data(), bub.inst.size(), rcMap, hiExt);
            if (bub.needMore) animating = true;
        } else if (auto* z = Zm()) {
            z->KeepFit(rcMap);
            animating = z->Animate(dt);
            if (view == 10) { fr.point = NONE; for (auto& [row, node] : foldRows) if (In(row, mx, my)) fr.point = node; }
            // only the galaxy moves by itself, and only while the window is in use
            const bool orbits = view == 7 && gal.pace > 0 && (perfMode || uiTest || !promoPath.empty() || (shotPath.empty() && GetForegroundWindow() == hwnd && !IsIconic(hwnd)));
            if (drag != 16 && graph.Held()) graph.Drop();
            // the graph settles by itself and then rests; on test shots time runs at a fixed pace
            const double step = view == 9 ? (perfMode || !shotPath.empty() ? 1 / 60.0 : dt) : orbits ? dt : 0;
            { double w0 = NowSec(); z->Frame(*model, rcMap, hover, sel, S, step); segWalk = (NowSec() - w0) * 1000; }
            if (view == 10) {
                if (fr.newTiles) { g.SetFractal(fr.tiles.data(), fr.tiles.size(), fr.ids.data(), fr.colors.data(), Fractal::TW, Fractal::TH); fr.newTiles = false; }
                if (fr.close.fresh) { g.SetFractalNear(fr.close.tiles.data(), fr.close.tiles.size(), fr.close.ids.data(), Fractal::DW, Fractal::DH); fr.close.fresh = false; }
                if (!fr.tiles.empty() && g.DrawFractal(rcMap, fr.View(), C_MAPBG)) animating = true;
                if (fr.Stale()) SetTimer(hwnd, 5, 1000, nullptr);
            }
            g.DrawTris(z->tris.data(), z->tris.size(), rcMap, hiExt);
            g.DrawCircles(z->back.data(), z->back.size(), rcMap, NONE);
            g.DrawSegs(z->segs.data(), z->segs.size(), rcMap);
            g.DrawCircles(z->circles.data(), z->circles.size(), rcMap, hiExt);
            if (z->needMore) animating = true;
            if (orbits && gal.Turning() && !animating && !perfMode && !uiTest && promoPath.empty()) SetTimer(hwnd, 5, 15, nullptr);
        } else if (view == 5) {
            uint32_t root = MapRoot();
            if (!MapReady(root)) animating = true;
            if (bombShot && !bombDone && !city.boxes.empty() && jobs.empty() && !building) {
                // test: drop a bomb on the building in the middle and freeze the frame just after the blast
                int p = city.Pick((rcMap.left + rcMap.right) / 2, (rcMap.top + rcMap.bottom) / 2);
                if (p < 0 || (city.boxes[p].b.flags & 64)) {  // aim at the biggest building, not a terrace
                    float best = -1;
                    for (int q = 0; q < (int)city.boxes.size(); q++) { const BoxInst& b = city.boxes[q].b; float ar = (b.x1 - b.x0) * (b.y1 - b.y0); if (!(b.flags & 64) && ar > best) { best = ar; p = q; } }
                    city.FlyTo(*model, city.boxes[p].node); city.yaw = city.gyaw; city.pitch = city.gpitch; city.dist = city.gdist; city.tx = city.gtx; city.ty = city.gty; city.tz = city.gtz;
                    city.Frame(rcMap, hover, sel);
                }
                city.DropBomb(p);
                for (int f = 0; f < 600 && !city.bombs.empty(); f++) city.Animate(1 / 120.0);
                for (int f = 0; f < 20; f++) city.Animate(1 / 120.0);
                bombDone = true;
            }
            CityKeys();
            animating = city.Animate(bombShot ? 0 : dt);
            if (bombShot && bombDone) animating = false;
            { double w0 = NowSec(); city.Frame(rcMap, hover, sel); segWalk = (NowSec() - w0) * 1000; }
            if (city.staticDirty) { g.SetStaticBoxes(city.statics.data(), city.statics.size()); city.staticDirty = false; }
            for (auto& u : city.updates) g.UpdateStaticBox(u.first, u.second);
            g.DrawCity(rcMap, city.viewProj, city.eye, (float)city.dist * 1.2f, (float)city.dist * 5.5f, C_BG, city.selIdx, city.hoverIdx,
                       city.drawList.data(), city.drawList.size());
        } else if (view >= 3) {
            sv.flame = view == 4;
            animating = sv.Animate(dt);
            { double w0 = NowSec(); sv.Frame(*model, rcMap, hover, sel, S); segWalk = (NowSec() - w0) * 1000; }
            if (sv.flame) g.DrawRects(sv.rects.data(), sv.rects.size(), rcMap, NONE, 0);
            else g.DrawArcs(sv.arcs.data(), sv.arcs.size(), rcMap);
        } else {
            uint32_t root = MapRoot();
            if (!MapReady(root)) animating = true;
            g.DrawRects(tm.inst.data(), tm.inst.size(), rcMap, hiExt, 0.85f);
        }
    }
    g.GpuTimerEnd();
    double u0 = NowSec();
    g.BeginUI();
    auto* dc = g.dc();
    if (!model && rcMap.right > rcMap.left) {
        dc->FillRectangle(rcMap, g.Brush(0x131518));
        Text(jobs.empty() ? (elevated ? T(L"Нажмите на диск сверху", L"Click a drive above") : T(L"Нажмите на диск сверху. Для мгновенной индексации через MFT нажмите «⚡ MFT» (права администратора)", L"Click a drive above. For instant MFT indexing press “⚡ MFT” (administrator rights)")) : T(L"Индексирую…", L"Indexing…"), rcMap, fC.Get(), C_DIM);
    }
    DrawMap();
    MapFrame(rcMap);
    DrawToolbar();
    if (view != 2) {
        DrawTabs();
        if (leftTab == 0) DrawTree(rcList); else DrawFiles(rcList);
    }
    if (view == 0) DrawTypes(rcTypes);
    // splitter lines
    if (view == 0) {
        dc->FillRectangle(RC(rcLeft.right, rcLeft.top, rcTypes.left, rcLeft.bottom), g.Brush(C_BG));
        dc->FillRectangle(RC(0, rcLeft.bottom, (float)g.width, rcMap.top), g.Brush(C_BG));
    } else if (Side()) dc->FillRectangle(RC(rcLeft.right, rcLeft.top, rcMap.left, rcLeft.bottom), g.Brush(C_BG));
    DrawStatus();
    if (!capTitle.empty() && capAlpha > 0.01f) {
        float x0 = rcMap.left + 28 * S, y1 = rcMap.bottom - 44 * S;
        float w = std::min(rcMap.right - rcMap.left - 56 * S, 980 * S);
        D2D1_RECT_F box = RC(x0, y1 - 96 * S, x0 + w, y1);
        D2D1_ROUNDED_RECT rr{box, 12 * S, 12 * S};
        dc->FillRoundedRectangle(rr, g.Brush(0x07090C, 0.72f * capAlpha));
        dc->FillRectangle(RC(box.left, box.top + 14 * S, box.left + 5 * S, box.bottom - 14 * S), g.Brush(C_ACC, capAlpha));
        Text(capTitle, RC(box.left + 26 * S, box.top + 10 * S, box.right - 20 * S, box.top + 52 * S), fCap.Get(), 0xFFFFFF, capAlpha);
        Text(capSub, RC(box.left + 26 * S, box.top + 52 * S, box.right - 20 * S, box.bottom - 10 * S), fCapSub.Get(), 0xD6DEE8, capAlpha);
    }
    if (beforePresent) { g.EndUIOnly(); beforePresent(); g.EndFrame(false); return; }
    if (!shotPath.empty()) {
        shotFrames++;
        if (!jobs.empty() || building || !model) shotFrames = std::min(shotFrames, 3);  // counts from when the drive is read
        if (shotMx >= 0 && shotFrames > 2) OnMouseMove(rcMap.left + (rcMap.right - rcMap.left) * shotMx, rcMap.top + (rcMap.bottom - rcMap.top) * shotMy);
        bool typesDone;
        { std::lock_guard<std::mutex> lk(typeMu); typesDone = typeQueue.empty(); }
        if (shotZoom > 0 && shotFrames == 60 && Zm()) Zm()->ZoomAt(shotZoom, rcMap.left + (rcMap.right - rcMap.left) * shotMx, rcMap.top + (rcMap.bottom - rcMap.top) * shotMy, rcMap);
        bool stable = (shotMx < 0 || shotFrames > (shotZoom > 0 ? 160 : 40)) && jobs.empty() && !building && model && !animating && (typesDone || shotFrames > 200);
        if (stable || shotFrames > 400) {
            g.Snapshot(shotPath.c_str());
            g.EndFrame(false);
            shotPath.clear(); testRun = true;  // closing must not save test settings
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return;
        }
        g.EndFrame(false);
        Invalidate();
        return;
    }
    double p0 = NowSec();
    g.EndUIOnly();
    segUi = (p0 - u0) * 1000;
    g.EndFrame(!perfMode);
    segPresent = (NowSec() - p0) * 1000;
    if (animating || filterActive || g.lost) { if (g.occluded) SetTimer(hwnd, 5, 100, nullptr); else Invalidate(); }
    else if (filterFocus) SetTimer(hwnd, 7, 530 - GetTickCount64() % 530 + 5, nullptr);  // the caret blinks
}

// The graphics driver was updated, reset or crashed: everything on the card is gone and is made again.
bool App::Revive() {
    for (auto& b : faceSheet) b.Reset();
    faceRt.Reset(); faceFmt.Reset(); faceDc = nullptr; faceNext = 0; faceBad = faceIdle = false;
    tc.Clear();
    triOpen.Reset(); triClosed.Reset();
    g.Drop();
    g = Gfx{};
    if (!lostAt) lostAt = NowSec();
    if (!g.Init(hwnd, NowSec() - lostAt > 10)) { g.lost = true; return false; }  // the card needs a moment; without it for good the processor draws
    lostAt = 0;
    CreateFonts();
    city.staticDirty = true;
    fr.newTiles = !fr.tiles.empty(); fr.close.fresh = !fr.close.tiles.empty();
    return true;
}

void App::RunUiTest() {
    // Drives the real input handlers with synthetic coordinates; any crash lands in crash.txt.
    std::wstring log;
    int steps = 0;
    auto step = [&](const wchar_t* what) { Render(); steps++; log += what; log += L"\n"; };
    auto clickBtn = [&](int id, bool dbl = false) {
        for (auto& b : btns) if (b.id == id) { OnMouseDown((b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2, dbl); OnMouseUp((b.r.left + b.r.right) / 2, (b.r.top + b.r.bottom) / 2); return true; }
        return false;
    };
    for (int v : {0, 5, 10}) {
        view = v; Layout(); for (int i = 0; i < 40; i++) Render();
        const uint32_t before = g.width;
        std::vector<uint8_t> px;
        auto lit = [&] { beforePresent = [&] { g.ReadPixels(px); }; Render(); beforePresent = nullptr; size_t c = 0; for (size_t i = 0; i + 3 < px.size(); i += 4) c += px[i] + px[i + 1] + px[i + 2] > 120; return c; };
        const size_t was = lit(); g.lost = true; for (int i = 0; i < 60; i++) { Render(); if (v == 10) Sleep(20); }
        const size_t now = lit();
        wchar_t w[160]; _snwprintf_s(w, _TRUNCATE, L"%s graphics device lost and made again in view %d: %zu lit pixels, %zu after", was && now > was * 0.9 && now < was * 1.1 && before == g.width ? L"ok" : L"FAILED", v, was, now);
        step(w);
    }
    view = 0; leftTab = 0; Render();
    float rh = RowH();
    auto rowY = [&](int r) { return rcList.top + HdrH() + rh * r + rh / 2; };
    for (int r = 1; r < 8; r++) { OnMouseDown(rcList.left + 200 * S, rowY(r), false); OnMouseUp(rcList.left + 200 * S, rowY(r)); OnMouseDown(rcList.left + 200 * S, rowY(r), true); OnMouseUp(rcList.left + 200 * S, rowY(r)); }
    step(L"tree: click + double-click 7 rows");
    for (int k = 0; k < 40; k++) OnKey(VK_DOWN);
    OnKey(VK_RIGHT); OnKey(VK_RIGHT); OnKey(VK_LEFT); OnKey(VK_END); OnKey(VK_HOME); OnKey(VK_NEXT); OnKey(VK_PRIOR);
    step(L"tree: keyboard");
    for (int c = 0; c < 9; c++) {
        float x = rcList.left; for (int q = 0; q < c; q++) x += colW[q] * S;
        OnMouseDown(x + 20 * S, rcList.top + HdrH() / 2, false); OnMouseUp(x + 20 * S, rcList.top + HdrH() / 2);
        Render();
    }
    sortCol = 3; sortDesc = true; BuildRows();
    step(L"tree: sort by every column");
    for (int k = 0; k < 30; k++) OnWheel(rcList.left + 100 * S, rowY(5), -120 * 5);
    for (int k = 0; k < 30; k++) OnWheel(rcList.left + 100 * S, rowY(5), 120 * 5);
    step(L"tree: wheel");
    for (int k = 0; k < 50; k++) { float x = rcMap.left + (rcMap.right - rcMap.left) * (k % 10) / 10.f + 3, y = rcMap.top + (rcMap.bottom - rcMap.top) * (k / 10) / 5.f + 3; OnMouseMove(x, y); if (k % 7 == 0) { OnMouseDown(x, y, false); OnMouseUp(x, y); } Render(); }
    step(L"treemap: hover + click 50 points");
    for (int e = 0; e < 5; e++) { OnMouseDown(rcTypes.left + 100 * S, rcTypes.top + HdrH() + rh * e + rh / 2, false); OnMouseUp(rcTypes.left + 100 * S, rcTypes.top + HdrH() + rh * e + rh / 2); Render(); }
    OnMouseDown(rcTypes.left + 100 * S, rcTypes.top + HdrH() + rh * 2 + rh / 2, true);
    step(L"types: select + double-click -> files filter");
    clickBtn(B_TAB_FILES);
    for (wchar_t ch : std::wstring(L"Unreal")) OnChar(ch);
    Render();
    for (int k = 0; k < 6; k++) OnChar(8);
    for (wchar_t ch : std::wstring(L"*.png")) OnChar(ch);
    OnChar(13);
    for (int k = 0; k < 20; k++) OnKey(VK_DOWN);
    step(L"files: type filter, backspace, *.png, keys");
    clickBtn(B_TAB_TREE);
    clickBtn(B_VIEW1);
    Render();
    float cx = (rcMap.left + rcMap.right) / 2, cy = (rcMap.top + rcMap.bottom) / 2;
    for (int k = 0; k < 60; k++) { OnWheel(cx + 40, cy - 30, 120); bub.Animate(0.05); Render(); }
    for (int k = 0; k < 30; k++) { OnMouseMove(cx + k * 5, cy + k * 3); Render(); }
    OnMouseDown(cx, cy, false); for (int k = 0; k < 20; k++) OnMouseMove(cx + k * 8, cy + k * 4); OnMouseUp(cx + 160, cy + 80);
    step(L"bubbles: wheel zoom 60 ticks, hover, drag-pan");
    OnMouseDown(cx, cy, true); OnMouseUp(cx, cy);
    for (int k = 0; k < 40; k++) { bub.Animate(0.03); Render(); }
    OnKey(VK_BACK); for (int k = 0; k < 40; k++) { bub.Animate(0.03); Render(); }
    OnKey(VK_ESCAPE); for (int k = 0; k < 40; k++) { bub.Animate(0.03); Render(); }
    for (int k = 0; k < 60; k++) { OnWheel(cx, cy, -120); bub.Animate(0.05); Render(); }
    step(L"bubbles: double-click in, back, esc, zoom out");
    for (int r = 1; r < 6; r++) { OnMouseDown(rcList.left + 150 * S, rowY(r), false); OnMouseUp(rcList.left + 150 * S, rowY(r)); for (int k = 0; k < 10; k++) { bub.Animate(0.05); Render(); } }
    step(L"bubbles: tree rows fly the camera");
    clickBtn(B_VIEW2); Render();
    for (int k = 0; k < 20; k++) { OnMouseMove(rcMap.left + k * 40.f, rcMap.top + k * 20.f); Render(); }
    step(L"tiles: hover");
    {
        clickBtn(B_VIEW5); Render();
        float qx = (rcMap.left + rcMap.right) / 2, qy = (rcMap.top + rcMap.bottom) / 2;
        OnMouseDown(qx, qy, false); for (int k = 0; k < 20; k++) { OnMouseMove(qx + k * 12, qy + k * 3); Render(); } OnMouseUp(qx + 240, qy + 60);
        for (int k = 0; k < 15; k++) { OnWheel(qx, qy, 120); city.Animate(0.05); Render(); }
        for (int k = 0; k < 15; k++) { OnMouseMove(qx + k * 7, qy - k * 5); Render(); }
        OnMouseDown(qx, qy, true); OnMouseUp(qx, qy);
        int p = city.Pick(qx, qy);
        if (p >= 0) city.DropBomb(p);
        for (int f = 0; f < 120; f++) { city.Animate(1 / 60.0); Render(); }
        OnKey(VK_ESCAPE); for (int f = 0; f < 40; f++) { city.Animate(0.03); Render(); }
        step(L"city: orbit, zoom, hover, fly, bomb animation, reset");
    }
    for (int vv : {B_VIEW6, B_VIEW7, B_VIEW8, B_VIEW9, B_VIEW10}) {
        clickBtn(vv); Render();
        ZoomMap& z = *Zm();
        float qx = (rcMap.left + rcMap.right) / 2, qy = (rcMap.top + rcMap.bottom) / 2;
        for (int k = 0; k < 40; k++) { OnWheel(qx + 30, qy - 60, 120); z.Animate(0.05); Render(); }
        OnMouseDown(qx, qy, false); for (int k = 0; k < 15; k++) { OnMouseMove(qx + k * 9, qy + k * 4); Render(); } OnMouseUp(qx + 135, qy + 60);
        for (int k = 0; k < 20; k++) { OnMouseMove(qx + k * 11 - 100, qy - k * 9); Render(); }
        OnMouseDown(qx, qy, true); OnMouseUp(qx, qy); for (int f = 0; f < 30; f++) { z.Animate(0.03); Render(); }
        OnKey(VK_BACK); for (int f = 0; f < 30; f++) { z.Animate(0.03); Render(); }
        for (int r = 1; r < 6; r++) { OnMouseDown(rcList.left + 150 * S, rowY(r), false); OnMouseUp(rcList.left + 150 * S, rowY(r)); for (int f = 0; f < 10; f++) { z.Animate(0.05); Render(); } }
        OnKey(VK_ESCAPE); for (int f = 0; f < 30; f++) { z.Animate(0.03); Render(); }
        step(vv == B_VIEW6 ? L"ltree: zoom, pan, hover, fly, back, rows, esc" : vv == B_VIEW7 ? L"galaxy: same" : vv == B_VIEW8 ? L"glass: same" : vv == B_VIEW9 ? L"graph: same" : L"fractal: same");
        if (vv == B_VIEW10) {
            for (int id : {B_SHAPE0, B_SHAPE2, B_SHAPE1}) { clickBtn(id); for (int f = 0; f < 20; f++) { z.Animate(0.05); Render(); } }
            step(L"fractal: three shapes");
        }
    }
    {
        // the graph: every kind of dot is pulled about, opened and closed, with and without emoji
        for (int pass = 0; pass < 2; pass++) {
            for (int f = 0; f < 60; f++) Render();
            for (int k = 0; k < 12; k++) {
                std::vector<D2D1_POINT_2F> at;
                for (auto& c : graph.circles) if (In(RC(rcMap.left + 40, rcMap.top + 80 * S, rcMap.right - 40, rcMap.bottom - 40), c.cx, c.cy)) at.push_back({c.cx, c.cy});
                if (at.empty()) break;
                const auto q = at[(size_t)k * 7919 % at.size()];
                OnMouseMove(q.x, q.y); OnMouseDown(q.x, q.y, false);
                for (int i = 0; i < 12; i++) { OnMouseMove(q.x + i * 9, q.y - i * 6); Render(); }
                OnMouseUp(q.x + 99, q.y - 66);
                if (uint32_t n = graph.Pick(q.x + 99, q.y - 66); n != NONE && model->IsDir(n)) { OnMouseDown(q.x + 99, q.y - 66, true); OnMouseUp(q.x + 99, q.y - 66); }
                for (int i = 0; i < 8; i++) Render();
            }
            OnKey('E'); OnKey(VK_ESCAPE);
        }
        step(L"graph: drag dots, open and close folders, emoji");
    }
    for (int vv : {B_VIEW3, B_VIEW4}) {
        clickBtn(vv); Render();
        float qx = (rcMap.left + rcMap.right) / 2, qy = (rcMap.top + rcMap.bottom) / 2;
        for (int k = 0; k < 12; k++) {
            float x = qx + (k % 4 - 1.5f) * 90 * S, y = (vv == B_VIEW4) ? rcMap.top + (40 + k * 22) * S : qy + (k / 4 - 1) * 120 * S;
            OnMouseMove(x, y); OnMouseDown(x, y, false); OnMouseUp(x, y);
            for (int f = 0; f < 15; f++) { sv.Animate(0.03); Render(); }
        }
        for (int k = 0; k < 20; k++) { OnWheel(qx, qy, k < 10 ? 120 : -120); sv.Animate(0.05); Render(); }
        OnMouseDown(qx, qy, false); for (int k = 0; k < 15; k++) OnMouseMove(qx + k * 10, qy); OnMouseUp(qx + 150, qy);
        OnKey(VK_BACK); OnKey(VK_ESCAPE); for (int f = 0; f < 30; f++) { sv.Animate(0.03); Render(); }
        step(vv == B_VIEW3 ? L"sun: clicks, wheel, back, esc" : L"flame: clicks, wheel zoom, drag-pan, back, esc");
    }
    // splitters
    clickBtn(B_VIEW0); Render();
    OnMouseDown(rcLeft.right + 2 * S, (rcLeft.top + rcLeft.bottom) / 2, false); OnMouseMove(rcLeft.right - 200, (rcLeft.top + rcLeft.bottom) / 2); OnMouseUp(rcLeft.right - 200, (rcLeft.top + rcLeft.bottom) / 2);
    OnMouseDown(200, rcLeft.bottom + 2 * S, false); OnMouseMove(200, rcLeft.bottom + 120); OnMouseUp(200, rcLeft.bottom + 120);
    step(L"splitters");
    g.Resize(900, 600); Render(); g.Resize(2400, 1300); Render(); g.Resize(1900, 1100);
    step(L"resize");
    wchar_t b[128]; _snwprintf_s(b, _TRUNCATE, L"OK %d steps, rows %zu, sel %u\n", steps, rows.size(), sel); log += b;
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe; path = path.substr(0, path.find_last_of(L'\\') + 1) + L"uitest.txt";
    FILE* f = nullptr; _wfopen_s(&f, path.c_str(), L"w, ccs=UTF-8");
    if (f) { fputws(log.c_str(), f); fclose(f); }
    // WT_SOAK=n: the whole round n times; memory and handles must stop growing
    static int left = getenv("WT_SOAK") ? atoi(getenv("WT_SOAK")) : 0, round = 0;
    if (left > 0) {
        PROCESS_MEMORY_COUNTERS_EX pm{sizeof(pm)}; K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof(pm));
        DWORD handles = 0; GetProcessHandleCount(GetCurrentProcess(), &handles);
        std::wstring s = path.substr(0, path.find_last_of(L'\\') + 1) + L"soak.txt";
        _wfopen_s(&f, s.c_str(), round ? L"a" : L"w");
        if (f) { fprintf(f, "round %d private %zu MB handles %lu gdi %lu user %lu\n", ++round, pm.PrivateUsage >> 20, handles, GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS), GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS)); fclose(f); }
        if (--left) { RunUiTest(); return; }
    }
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void App::RunDelTest() {
    // Only ever touches the folder given with --deltest (confirmations are skipped just for it).
    std::wstring log;
    building = false;  // called from OnModel before it clears the flag
    uint32_t root = model->vols[0].node;
    uint32_t target = NONE;
    const uint32_t* k = model->Kids(root);
    for (uint32_t j = 0; j < model->n[root].count; j++) if (model->Name(k[j]) == L"victim") target = k[j];
    wchar_t b[512];
    _snwprintf_s(b, _TRUNCATE, L"before: root alloc %llu files %u; victim node %u files %u\n", (unsigned long long)model->n[root].alloc, model->n[root].files, target, target == NONE ? 0 : model->n[target].files);
    log += b;
    if (target != NONE) {
        double t0 = NowSec();
        Delete(target, true);
        MSG m;
        while (pendingDeletes && NowSec() - t0 < 60) { if (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } else Sleep(1); }
        _snwprintf_s(b, _TRUNCATE, L"after: root alloc %llu files %u; victim live %d; status: %s\n", (unsigned long long)model->n[root].alloc, model->n[root].files, (int)model->Live(target), status.c_str());
        log += b;
    }
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe; path = path.substr(0, path.find_last_of(L'\\') + 1) + L"deltest.txt";
    FILE* f = nullptr; _wfopen_s(&f, path.c_str(), L"w, ccs=UTF-8");
    if (f) { fputws(log.c_str(), f); fclose(f); }
    delTestRoot.clear();
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void App::RunPromo() {
    // Scripted tour rendered at a fixed 60 fps and piped straight into ffmpeg (no frames on disk).
    std::wstring cmd = L"ffmpeg -y -loglevel error -f rawvideo -pix_fmt bgra -s " + std::to_wstring(g.width) + L"x" + std::to_wstring(g.height) +
                       L" -r 60 -i - -c:v libx264 -preset slow -crf 17 -pix_fmt yuv420p -movflags +faststart \"" + promoPath + L"\"";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    CreatePipe(&rd, &wr, &sa, 64 << 20);
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof(si)}; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = rd;
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE); si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cl(cmd.begin(), cmd.end()); cl.push_back(0);
    if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0); return;
    }
    CloseHandle(rd);
    std::vector<uint8_t> px;
    beforePresent = [&] { if (g.ReadPixels(px)) { DWORD w; WriteFile(wr, px.data(), (DWORD)px.size(), &w, nullptr); } };
    fixedDt = 1 / 60.0;
    const Model& m = *model;
    auto find = [&](const wchar_t* p) { return FindByPath(p); };
    auto frames = [&](double sec, const std::function<void(int, int)>& f) {
        int n = (int)(sec * 60);
        for (int i = 0; i < n; i++) {
            float t = (float)i / n;
            capAlpha = std::clamp(std::min(t * 6.f, (1 - t) * 6.f), 0.f, 1.f);
            if (f) f(i, n);
            Render();
        }
    };
    auto cap = [&](const wchar_t* a, const wchar_t* b) { capTitle = a; capSub = b; };
    // 1. classic: walk down the tree, outlines jump around the treemap
    view = 0; leftTab = 0; Layout();
    uint32_t xr = m.vols[0].node;
    expanded[xr] = 1; BuildRows(); sel = xr;
    cap(L"WarpTree", L"Reads the NTFS file table directly. 1.27 million files in 0.48 s");
    frames(3.2, [&](int i, int) { if (i % 18 == 17 && treeTop + 1 < (int)rows.size()) { int r = RowOf(sel); SelectRow(r + 1); } });
    // 2. file types: light them up one by one
    cap(L"File types", L"Click a type to light up every file of it");
    frames(3.0, [&](int i, int) { int e = (i / 45) % 4; typeSel = e; hiExt = (uint32_t)e; });
    typeSel = -1; hiExt = NONE;
    // 3. bubbles
    view = 1; Layout(); bub.FitAll(rcMap, true);
    uint32_t games = find(L"X:\\Games\\SteamLibrary\\steamapps\\common"), star = find(L"X:\\Games\\SteamLibrary\\steamapps\\common\\Starfall Odyssey");
    cap(L"Bubbles", L"Folders inside folders, zoom as deep as you want");
    frames(4.6, [&](int i, int) {
        if (i == 30 && games != NONE) { bub.FlyTo(m, games, rcMap); sel = games; }
        if (i == 140 && star != NONE) { bub.FlyTo(m, star, rcMap); sel = star; }
    });
    // 4. sunburst
    view = 3; Layout(); sv.Reset(BubbleRoot()); sel = NONE;
    uint32_t users = find(L"X:\\Users\\Alex"), pics = find(L"X:\\Users\\Alex\\Pictures");
    cap(L"Sunburst", L"Click a ring to go inside");
    frames(4.0, [&](int i, int) {
        if (i == 35 && users != NONE) sv.ZoomTo(m, users);
        if (i == 120 && pics != NONE) sv.ZoomTo(m, pics);
        if (i == 200) sv.ZoomTo(m, sv.root);
    });
    // 5. flame
    view = 4; Layout(); sv.Reset(BubbleRoot());
    uint32_t proj = find(L"X:\\Projects");
    cap(L"Flame", L"The whole disk as a flame graph");
    frames(3.4, [&](int i, int) { if (i == 30 && proj != NONE) sv.ZoomTo(m, proj); if (i > 110) sv.ZoomAt(1.012, rcMap.left + (rcMap.right - rcMap.left) * 0.3f, rcMap); });
    // 6. L-tree
    view = 6; Layout(); lt.Reset(BubbleRoot()); lt.FitAll(rcMap, true);
    cap(L"L-Tree", L"Folders grow as branches, files are the leaves");
    frames(4.2, [&](int i, int) {
        if (i > 40) lt.ZoomAt(1.006, (rcMap.left + rcMap.right) / 2 + 60 * S, rcMap.top + (rcMap.bottom - rcMap.top) * 0.34f, rcMap);
    });
    // 7. city: orbit, fly to the biggest building, drop a bomb
    view = 5; Layout(); Render();
    city.ResetCamera(); city.yaw = city.gyaw; city.pitch = city.gpitch; city.dist = city.gdist; city.tx = city.gtx; city.ty = city.gty; city.tz = city.gtz;
    int big = -1; float best = -1;
    for (int q = 0; q < (int)city.boxes.size(); q++) { const BoxInst& bx = city.boxes[q].b; float ar = (bx.x1 - bx.x0) * (bx.y1 - bx.y0); if (!(bx.flags & 64) && ar > best) { best = ar; big = q; } }
    cap(L"3D City", L"Folders are terraces and files are buildings. Press B to blow one up, it goes to the Recycle Bin");
    frames(7.0, [&](int i, int) {
        city.gyaw += 0.0045;
        if (i == 150 && big >= 0) { city.FlyTo(m, city.boxes[big].node); city.gyaw = city.yaw + 0.3; }
        if (i == 250 && big >= 0) city.DropBomb(big);
    });
    // 8. search
    view = 0; leftTab = 1; Layout();
    if (allFiles.empty()) BuildAllFiles();
    filter.clear(); ApplyFilterSync(); filterFocus = true;
    cap(L"Search", L"Results while you type, even across 12 million names");
    std::wstring word = L"pakchunk win";
    frames(3.6, [&](int i, int) { int k = i / 7; if (k <= (int)word.size() && (int)filter.size() != k) { filter = word.substr(0, k); ApplyFilterSync(); } });
    filterFocus = false;
    // 9. end card over the bubbles
    leftTab = 0; view = 1; Layout(); bub.FitAll(rcMap, false);
    cap(L"WarpTree", L"Free and open source, for Windows");
    frames(3.0, [&](int, int n) { (void)n; });
    beforePresent = nullptr;
    CloseHandle(wr);
    WaitForSingleObject(pi.hProcess, 120000);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void App::RunPerf() {
    std::wstring out;
    wchar_t b[256];
    auto stats = [&](const wchar_t* name, std::vector<double>& v) {
        std::sort(v.begin(), v.end());
        double sum = 0; for (double x : v) sum += x;
        _snwprintf_s(b, _TRUNCATE, L"%-28s frames %zu  avg %.2f ms  p50 %.2f  p95 %.2f  max %.2f\n", name, v.size(), sum / v.size(), v[v.size() / 2], v[v.size() * 95 / 100], v.back());
        out += b;
    };
    std::vector<double> t, tw, tu, tp;
    view = 0; leftTab = 0; Layout();
    // expand the 3 biggest folders so the tree is long
    for (int k = 0; k < 6 && k < (int)rows.size(); k++) if (model->IsDir(rows[k].node) && !expanded[rows[k].node]) Toggle(k);
    Render();
    for (int i = 0; i < 300; i++) { treeTop = (i * 3) % std::max(1, (int)rows.size()); Render(); t.push_back(renderMs); }
    stats(L"classic: scroll tree", t); t.clear();
    for (int i = 0; i < 100; i++) { tm.builtVersion = ~0ull; Render(); t.push_back(tm.buildMs); }
    _snwprintf_s(b, _TRUNCATE, L"treemap layout: %zu tiles, %zu rects\n", tm.inst.size(), tm.rects.size()); out += b;
    stats(L"treemap full relayout", t); t.clear();
    view = 1; Layout(); bub.FitAll(rcMap, true);
    for (int i = 0; i < 400; i++) {
        bub.ZoomAt(1.025, (rcMap.left + rcMap.right) / 2 + 37, (rcMap.top + rcMap.bottom) / 2 + 21, rcMap);
        bub.camS = bub.tS; bub.camX = bub.tX; bub.camY = bub.tY;
        Render(); t.push_back(renderMs); tw.push_back(segWalk); tu.push_back(segUi); tp.push_back(segPresent);
    }
    stats(L"  walk+pack", tw); stats(L"  ui+labels (d2d)", tu); stats(L"  present", tp); tw.clear(); tu.clear(); tp.clear();
    _snwprintf_s(b, _TRUNCATE, L"bubbles: %zu circles last frame, %zu packs cached, zoom x%.0f\n", bub.inst.size(), bub.packs.size(), bub.camS / (0.47 * std::min(rcMap.right - rcMap.left, rcMap.bottom - rcMap.top))); out += b;
    stats(L"bubbles: continuous zoom", t); t.clear();
    bub.FitAll(rcMap, true);
    for (int i = 0; i < 200; i++) { bub.Pan(3, 1); Render(); t.push_back(renderMs); tw.push_back(segWalk); tu.push_back(segUi); tp.push_back(segPresent); }
    stats(L"  walk+pack", tw); stats(L"  ui+labels (d2d)", tu); stats(L"  present", tp);
    _snwprintf_s(b, _TRUNCATE, L"bubbles overview: %zu circles\n", bub.inst.size()); out += b;
    stats(L"bubbles: pan overview", t); t.clear();
    for (int vv : {6, 7, 8, 9, 10}) {
        view = vv; Layout();
        ZoomMap& z = *Zm();
        z.Reset(BubbleRoot()); z.FitAll(rcMap, true);
        const wchar_t* nm = vv == 6 ? L"ltree" : vv == 7 ? L"galaxy" : vv == 8 ? L"glass" : vv == 9 ? L"graph" : L"fractal";
        double w0 = NowSec(); int first = 0;
        do { Render(); first++; } while (z.needMore && first < 2000);
        _snwprintf_s(b, _TRUNCATE, L"%s: overview laid out in %.0f ms over %d frames, %zu folders, %zu shapes\n", nm, (NowSec() - w0) * 1000, first, z.Cached(), z.segs.size() + z.circles.size() + z.back.size() + z.tris.size()); out += b;
        t.clear();
        for (int i = 0; i < 200; i++) { Render(); t.push_back(renderMs); }
        stats((std::wstring(nm) + L": overview").c_str(), t); t.clear();
        for (int i = 0; i < 300; i++) { z.ZoomAt(i < 200 ? 1.03 : 0.95, (rcMap.left + rcMap.right) / 2 + 40, (rcMap.top + rcMap.bottom) / 2 - 60, rcMap); Render(); t.push_back(renderMs); }
        stats((std::wstring(nm) + L": continuous zoom").c_str(), t); t.clear();
        if (vv == 10) {
            _snwprintf_s(b, _TRUNCATE, L"fractal: %zu files laid out in %.0f ms, shader ready in %.0f ms, GPU %.2f ms, scale %.2f\n", fr.tiles.size(), fr.buildMs, g.fracCompileMs, g.gpuMs, g.fracScale); out += b;
            z.FitAll(rcMap, true);
            for (int i = 0; i < 200; i++) { z.Pan(3, 1); Render(); t.push_back(renderMs); }
            _snwprintf_s(b, _TRUNCATE, L"fractal: turning, GPU %.2f ms, scale %.2f\n", g.gpuMs, g.fracScale); out += b;
            stats(L"fractal: turning", t); t.clear();
        }
        if (vv != 9) continue;
        const bool was = graph.Fun();  // the same with emoji, right into the root and out again
        graph.SetFun(true); z.FitAll(rcMap, true); Render();
        _snwprintf_s(b, _TRUNCATE, L"emoji: all pictures ready in %.0f ms, first frame %.1f ms\n", faceMs, renderMs); out += b;
        double wx, wy, ws; z.WorldOf(*model, BubbleRoot(), wx, wy, ws);
        for (int i = 0; i < 400; i++) { z.ZoomAt(i < 200 ? 1.045 : 1 / 1.045, (float)((wx - z.camX) * z.camS + (rcMap.left + rcMap.right) / 2), (float)((wy - z.camY) * z.camS + (rcMap.top + rcMap.bottom) / 2), rcMap); Render(); t.push_back(renderMs); }
        stats(L"emoji: zoom in and out", t); t.clear();
        graph.SetFun(was);
    }
    view = 3; Layout(); sv.Reset(BubbleRoot());
    for (int i = 0; i < 200; i++) { if (i % 40 == 0 && !sv.hits.empty()) { sv.ZoomTo(*model, sv.hits[std::min<size_t>(sv.hits.size() - 1, 3)].node); } sv.Animate(1 / 60.0); Render(); t.push_back(renderMs); }
    _snwprintf_s(b, _TRUNCATE, L"sun: %zu segments last frame\n", sv.arcs.size()); out += b;
    stats(L"sun: animated zooms", t); t.clear();
    view = 4; Layout(); sv.Reset(BubbleRoot());
    for (int i = 0; i < 200; i++) { sv.ZoomAt(1.03, (rcMap.left + rcMap.right) / 2 + 40, rcMap); sv.v0 = sv.t0; sv.v1 = sv.t1; Render(); t.push_back(renderMs); }
    _snwprintf_s(b, _TRUNCATE, L"flame: %zu bars last frame\n", sv.rects.size()); out += b;
    stats(L"flame: continuous zoom", t); t.clear();
    view = 5; Layout(); Render();
    for (int i = 0; i < 300; i++) { city.Orbit(4, i < 150 ? 0.5f : -0.5f); city.yaw = city.gyaw; city.pitch = city.gpitch; if (i % 3 == 0) city.ZoomAt(0.995, (rcMap.left + rcMap.right) / 2, (rcMap.top + rcMap.bottom) / 2); Render(); t.push_back(renderMs); }
    _snwprintf_s(b, _TRUNCATE, L"city: %zu boxes, built in %.1f ms\n", city.boxes.size(), city.buildMs); out += b;
    g.readVisible = true; Render(); g.readVisible = false; Render(); Render(); Render(); Render();
    _snwprintf_s(b, _TRUNCATE, L"city: GPU culling kept %u of %zu boxes; GPU time of the map pass %.2f ms\n", g.lastVisible, city.boxes.size(), g.gpuMs); out += b;
    stats(L"city: orbit + zoom", t); t.clear();
    { double p0 = NowSec(); int hits = 0; for (int i = 0; i < 100; i++) hits += city.Pick(rcMap.left + i * 9.f, (rcMap.top + rcMap.bottom) / 2) >= 0; _snwprintf_s(b, _TRUNCATE, L"city: hover pick %.2f ms per mouse move (%d/100 hit)\n", (NowSec() - p0) * 10, hits); out += b; }
    leftTab = 1; Layout();
    double f0 = NowSec(); BuildAllFiles(); double f1 = NowSec();
    filter = L"a"; ApplyFilterSync(); double f2 = NowSec(); size_t na = fileRows.size();
    filter = L"*.png"; ApplyFilterSync(); double f3 = NowSec();
    {
        std::wstring word = L"texture";
        std::wstring acc;
        filter.clear(); ApplyFilterSync();
        for (wchar_t ch : word) {
            acc += ch; filter = acc;
            double k0 = NowSec(); ApplyFilterSync(); double k1 = NowSec();
            _snwprintf_s(b, _TRUNCATE, L"typing '%s' -> %zu files in %.2f ms%s\n", acc.c_str(), fileRows.size(), (k1 - k0) * 1000, searchIncremental ? L" (inside previous results)" : L"");
            out += b;
        }
        filter = L"tex png"; double k0 = NowSec(); ApplyFilterSync();
        _snwprintf_s(b, _TRUNCATE, L"two words 'tex png' -> %zu files in %.2f ms\n", fileRows.size(), (NowSec() - k0) * 1000); out += b;
    }
    _snwprintf_s(b, _TRUNCATE, L"files: sort all %zu files %.1f ms; filter 'a' -> %zu in %.1f ms; '*.png' -> %zu in %.1f ms\n", allFiles.size(), (f1 - f0) * 1000, na, (f2 - f1) * 1000, fileRows.size(), (f3 - f2) * 1000);
    out += b;
    _snwprintf_s(b, _TRUNCATE, L"start -> all drives indexed and built: %.2f s\n", allReady); out += b;
    _snwprintf_s(b, _TRUNCATE, L"start -> first model ready: %.2f s; model build %.3f s; nodes %llu\n", firstModelTime, model->buildSeconds, (unsigned long long)model->liveNodes);
    out += b;
    PROCESS_MEMORY_COUNTERS pm{sizeof(pm)};
    typedef BOOL(WINAPI * GPMI)(HANDLE, PROCESS_MEMORY_COUNTERS*, DWORD);
    if (auto f = (GPMI)GetProcAddress(LoadLibraryW(L"psapi.dll"), "GetProcessMemoryInfo"))
        if (f(GetCurrentProcess(), &pm, sizeof(pm))) { _snwprintf_s(b, _TRUNCATE, L"working set %.0f MB, peak %.0f MB\n", pm.WorkingSetSize / 1048576.0, pm.PeakWorkingSetSize / 1048576.0); out += b; }
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe; path = path.substr(0, path.find_last_of(L'\\') + 1) + L"perf.txt";
    FILE* f = nullptr; _wfopen_s(&f, path.c_str(), L"w, ccs=UTF-8");
    if (f) { fputws(out.c_str(), f); fclose(f); }
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

// ================= input =================
void App::SetView(int v) {
    ClosePath();
    view = v; filterFocus = false; hover = NONE;
    if (model) model->Warm();
    Layout();
    if ((v == 3 || v == 4) && sel != NONE && model) sv.ZoomTo(*model, model->IsDir(sel) ? sel : model->n[sel].parent);
    if (v == 1 && sel != NONE && model) bub.FitAll(rcMap, true);
    SaveSettings();
    Invalidate();
}

// The menu key and Shift+F10: the menu of the selected item, next to its row when it is on screen.
void App::KeyMenu() {
    if (!model || sel == NONE || sel == 0) return;
    float x = (rcMap.left + rcMap.right) / 2, y = (rcMap.top + rcMap.bottom) / 2;
    if (view != 2) {
        const int r = leftTab == 0 ? RowOf(sel) - treeTop : fileSel - fileTop;
        if (r >= 0 && r < VisibleRows()) { x = rcList.left + 60 * S; y = rcList.top + HdrH() + (r + 1) * RowH(); }
    }
    POINT pt{(LONG)x, (LONG)y};
    ClientToScreen(hwnd, &pt);
    ContextMenu(sel, pt);
    Invalidate();
}

void App::OnMouseDown(float x, float y, bool dbl) {
    ClosePath();
    downX = x; downY = y; panMoved = false;
    SetCapture(hwnd);
    for (auto& b : btns) {
        if (!In(b.r, x, y)) continue;
        if (b.id != B_TAB_FILES) filterFocus = false;
        if (b.id >= 1000) {
            size_t i = (size_t)(b.id - 1000);
            if (i < crumbChain.size() && model && crumbChain[i] < model->n.size() && model->Live(crumbChain[i])) Reveal(crumbChain[i], true);
        } else if (b.id >= B_DRIVE) {
            if (b.id - B_DRIVE >= (int)drives.size()) break;
            auto& d = drives[b.id - B_DRIVE];
            std::wstring root = std::wstring(1, d.letter) + L":\\";
            bool scanned = false;
            if (model) for (auto& v : model->vols) if (_wcsicmp(v.root.c_str(), root.c_str()) == 0) { scanned = true; Reveal(v.node, true); }
            if (!scanned || dbl) StartScan(root);
        } else switch (b.id) {
            case B_SCAN_ALL: for (auto& d : drives) if (d.type == DRIVE_FIXED) StartScan(std::wstring(1, d.letter) + L":\\"); break;
            case B_FOLDER: PickFolder(); break;
            case B_STOP: CancelWork(); break;
            case B_RESCAN:
                if (model && sel != NONE) { int v = model->VolumeOf(sel); if (v >= 0) StartScan(model->vols[v].root); }
                else if (model) for (auto& v : model->vols) StartScan(v.root);
                break;
            case B_ELEVATE: Elevate(); break;
            case B_UPDATE: InstallUpdate(); break;
            case B_PATH: EditPath(); break;
            case B_PATHCOPY: if (model && sel != NONE) CopyPath(sel); break;
            case B_LANG: {
                g_en = !g_en;
                g_pcName = T(L"Этот компьютер", L"This PC");
                tc.Clear();
                { std::lock_guard<std::mutex> lk(typeMu); typeNames.clear(); typeAsked.clear(); typeQueue.clear(); typeTongue++; }
                SetWindowTextW(hwnd, (std::wstring(L"WarpTree ") + WT_VERSION_W + (elevated ? T(L"  (администратор · MFT)", L"  (administrator · MFT)") : L"")).c_str());
                if (model || building) RequestBuild();  // renames the virtual root
                SaveSettings();
            } break;
            case B_PACE0: case B_PACE1: case B_PACE2: gal.pace = b.id - B_PACE0; SaveSettings(); break;
            case B_FUN: graph.SetFun(!graph.Fun()); SaveSettings(); break;
            case B_SHAPE0: case B_SHAPE1: case B_SHAPE2: fr.SetShape(b.id - B_SHAPE0); SaveSettings(); Invalidate(); break;
            case B_VIEW0: case B_VIEW1: case B_VIEW2: SetView(b.id - B_VIEW0); break;
            case B_VIEW3: SetView(3); break;
            case B_VIEW4: SetView(4); break;
            case B_VIEW5: SetView(5); break;
            case B_VIEW6: SetView(6); break;
            case B_VIEW7: SetView(7); break;
            case B_VIEW8: SetView(8); break;
            case B_VIEW9: SetView(9); break;
            case B_VIEW10: SetView(10); break;
            default:
                if (view == 10 && b.id >= B_LEGEND && b.id < B_LEGEND + 8) {
                    if (const size_t i = b.id - B_LEGEND; i < fr.groups.size()) FlyMap(fr.groups[i].node);
                } else if (b.id >= B_LEGEND && b.id < B_LEGEND + (int)legend.size()) {
                    const int e = legend[b.id - B_LEGEND].first;
                    if (typeSel == e) { typeSel = -1; hiExt = NONE; } else { typeSel = e; hiExt = (uint32_t)e; }
                }
                break;
            case B_TAB_TREE: leftTab = 0; filterFocus = false; break;
            case B_TAB_FILES:
                leftTab = 1;
                if (allFiles.empty() && model) { BuildAllFiles(); ApplyFilter(); }
                else if (fileRows.empty() && filter.empty()) fileRows = allFiles;
                break;
        }
        ReleaseCapture();
        Invalidate();
        return;
    }
    filterFocus = false;
    float splitHit = 5 * S;
    if (view == 0 && std::fabs(x - (rcLeft.right + 2 * S)) < splitHit && y > rcLeft.top && y < rcLeft.bottom) { drag = 1; return; }
    if (view == 0 && std::fabs(y - (rcLeft.bottom + 2 * S)) < splitHit) { drag = 2; return; }
    if (Side() && std::fabs(x - (rcLeft.right + 2 * S)) < splitHit) { drag = 3; return; }
    filterFocus = In(rcFilter, x, y);
    if (filterFocus) {  // the caret goes to the letter that was clicked
        filterCaret = filter.size(); caretFor = filter;
        if (IDWriteTextLayout* l = g.dw() && !filter.empty() ? tc.Get(g.dw(), fL.Get(), filter.data(), (UINT32)filter.size(), 100000, rcFilter.bottom - rcFilter.top) : nullptr) {
            BOOL after = FALSE, inside = FALSE; DWRITE_HIT_TEST_METRICS q{};
            if (SUCCEEDED(l->HitTestPoint(x - rcFilter.left - 8 * S + filterShift, 5, &after, &inside, &q))) filterCaret = std::min(filter.size(), (size_t)q.textPosition + (after ? q.length : 0));
        }
        Invalidate(); return;
    }
    // list header: sort or column resize
    if (view != 2 && In(rcList, x, y) && y < rcList.top + HdrH()) {
        if (leftTab == 0) {
            float cx = rcList.left;
            for (int c = 0; c < 9; c++) {
                float w = colW[c] * S;
                if (std::fabs(x - (cx + w)) < 4 * S) { drag = 10; dragCol = c; dragStart = x; dragVal = colW[c]; return; }
                if (x >= cx && x < cx + w) {
                    if (sortCol == c) sortDesc = !sortDesc; else { sortCol = c; sortDesc = c != 0; }
                    BuildRows(); Invalidate(); return;
                }
                cx += w;
            }
        }
        return;
    }
    // scrollbars
    if (view != 2 && In(rcList, x, y) && x > rcList.right - 10 * S && (int)(leftTab == 0 ? rows.size() : fileRows.size()) > VisibleRows()) { drag = leftTab == 0 ? 4 : 7; OnMouseMove(x, y); return; }
    if (view == 0 && model && In(rcTypes, x, y) && x > rcTypes.right - 10 * S && (float)model->exts.size() * RowH() > rcTypes.bottom - rcTypes.top - 6 * S - HdrH()) { drag = 6; OnMouseMove(x, y); return; }
    if (view != 2 && In(rcList, x, y)) {
        focusArea = 0;
        int r = (int)((y - rcList.top - HdrH()) / RowH());
        if (leftTab == 0) {
            int ri = treeTop + r;
            if (ri < 0 || ri >= (int)rows.size()) return;
            const Row& row = rows[ri];
            const uint32_t node = row.node;
            float ex = rcList.left + 6 * S + row.depth * 16 * S;
            if (x >= ex - 2 * S && x < ex + 14 * S) { Toggle(ri); picked.clear(); sel = selectionAnchor = node; return; }
            SelectRow(ri);
            if (dbl) { if (model->IsDir(node)) Toggle(ri); else if (sel == node) OpenItem(node); }  // Ctrl may have taken it off the selection
            if (Side() && !dbl) FlyMap(sel);
        } else {
            int ri = fileTop + r;
            if (ri < 0 || ri >= (int)fileRows.size()) return;
            const uint32_t node = fileRows[ri];
            SelectRow(ri);
            if (dbl && sel == node) { if (model->IsDir(node)) Reveal(node, true); else OpenItem(node); }  // Ctrl may have taken it off: then another file is the current one
            if (Side()) FlyMap(sel);
        }
        Invalidate();
        return;
    }
    if (view == 0 && In(rcTypes, x, y) && model) {
        focusArea = 1;
        int r = (int)((y - rcTypes.top - 6 * S - HdrH()) / RowH());
        if (r < 0) return;
        int e = typeTop + r;
        if (e >= 0 && e < (int)model->exts.size()) {
            if (typeSel == e && !dbl) { typeSel = -1; hiExt = NONE; } else { typeSel = e; hiExt = (uint32_t)e; }
            if (dbl) {
                leftTab = 1; filter = L"*." + model->exts[e].name;
                if (allFiles.empty()) BuildAllFiles();
                ApplyFilter(); Layout();
            }
        }
        Invalidate();
        return;
    }
    if (In(rcMap, x, y) && model) {
        focusArea = 2;
        if (spaceDown) { drag = 20; Invalidate(); return; }  // Figma: hold Space and drag to move the view
        if (view == 1) {
            drag = 5;  // pan or click
            if (dbl) {
                int h = bub.HitDrawn(x, y);
                if (h >= 0) {
                    uint32_t n = bub.drawn[h].node;
                    Reveal(n, false);
                    if (!model->IsDir(n)) OpenItem(n);  // a file: open it
                    else bub.FlyTo(*model, n, rcMap);
                }
                drag = 0;
            }
        } else if (auto* z = Zm()) {
            drag = 15;
            if (view == 9 && dbl && graph.Toggle(x, y)) { drag = 0; if (uint32_t n = hover; n != NONE) Reveal(n, false); }
            else if (view == 9 && !dbl && graph.Grab(x, y)) drag = 16;
            else if (dbl) { uint32_t n = z->Pick(x, y); if (n != NONE) { Reveal(n, false); if (view == 10 && fr.DiveTowards(*model, n)) {} else if (!model->IsDir(n)) OpenItem(n); else z->FlyTo(*model, n, rcMap); } drag = 0; }
        } else if (view == 5) {
            drag = (GetKeyState(VK_SHIFT) & 0x8000) ? 14 : 13;  // orbit, or pan with Shift
            if (drag == 13) { city.SetPivot(x, y); city.velYaw = city.velPitch = 0; city.dragging = true; lastDragMove = NowSec(); }
            if (dbl) { int p = city.Pick(x, y); if (p >= 0) { uint32_t n = city.boxes[p].node; Reveal(n, false); if (!model->IsDir(n)) OpenItem(n); else city.FlyTo(*model, n); } drag = 0; }
        } else if (view >= 3) {
            drag = view == 4 ? 11 : 12;  // flame pans horizontally; sunburst clicks
            if (dbl) { int hh = sv.Hit(x, y); if (hh >= 0 && !model->IsDir(sv.hits[hh].node)) { OpenItem(sv.hits[hh].node); drag = 0; } }
        } else {
            int h = tm.Hit(x, y);
            if (h >= 0) {
                uint32_t n = tm.rects[h].node;
                Reveal(n, false);
                if (dbl) OpenItem(n);
            }
        }
        Invalidate();
    }
}

void App::OnMouseUp(float x, float y) {
    if (drag == 5 && !panMoved && model) {
        int h = bub.HitDrawn(x, y);
        if (h >= 0) Reveal(bub.drawn[h].node, false);
    }
    city.dragging = false;
    if (drag == 16) graph.Drop();
    if ((drag == 15 || drag == 16) && !panMoved && model && Zm()) { uint32_t n = Zm()->Pick(x, y); if (n != NONE) Reveal(n, false); }
    if ((drag == 13 || drag == 14) && !panMoved && model) {
        int p = city.Pick(x, y);
        if (p >= 0) Reveal(city.boxes[p].node, false);
        city.velYaw = city.velPitch = 0;
    }
    if (drag == 13 && panMoved && NowSec() - lastDragMove > 0.08) city.velYaw = city.velPitch = 0;  // released after stopping: no fling
    if ((drag == 11 || drag == 12) && !panMoved && model) {
        int h = sv.Hit(x, y);
        if (h >= 0) {
            uint32_t n = sv.hits[h].node;
            if (n == sv.focus && n != sv.root) {          // clicking the centre / top bar goes one level up
                uint32_t p = model->n[n].parent;
                if (p != NONE) sv.ZoomTo(*model, p);
                Reveal(p, false);
            } else {
                Reveal(n, false);
                if (model->IsDir(n)) sv.ZoomTo(*model, n);
            }
        }
    }
    if (drag >= 1 && drag <= 3) SaveSettings();
    drag = 0;
    ReleaseCapture();
    Invalidate();
}

void App::OnMouseMove(float x, float y) {
    float px = mx, py = my;
    mx = x; my = y;
    float H = rcStatus.top - rcTool.bottom;
    switch (drag) {
    case 1: splitX = std::clamp(x / g.width, 0.2f, 0.9f); Invalidate(); return;
    case 2: splitY = std::clamp((y - rcTool.bottom) / H, 0.15f, 0.9f); Invalidate(); return;
    case 3: bubSplit = std::clamp(x / g.width, 0.15f, 0.8f); Invalidate(); return;
    case 4: case 7: {
        int total = drag == 4 ? (int)rows.size() : (int)fileRows.size();
        float t = (y - rcList.top - HdrH()) / std::max(1.f, rcList.bottom - rcList.top - HdrH());
        int top = (int)(std::clamp(t, 0.f, 1.f) * std::max(0, total - VisibleRows()));
        (drag == 4 ? treeTop : fileTop) = top;
        Invalidate(); return;
    }
    case 6: if (model) {
        float t = (y - rcTypes.top - HdrH()) / std::max(1.f, rcTypes.bottom - rcTypes.top - HdrH());
        typeTop = (int)(std::clamp(t, 0.f, 1.f) * (float)model->exts.size());
        Invalidate();
    } return;
    case 5:
        if (std::fabs(x - downX) + std::fabs(y - downY) > 3 * S) panMoved = true;
        if (panMoved) { bub.Pan(x - px, y - py); Invalidate(); }
        return;
    case 11:
        if (std::fabs(x - downX) + std::fabs(y - downY) > 3 * S) panMoved = true;
        if (panMoved) { sv.PanPx(x - px, rcMap); Invalidate(); }
        return;
    case 12:
        if (std::fabs(x - downX) + std::fabs(y - downY) > 3 * S) panMoved = true;
        return;
    case 15:
        if (std::fabs(x - downX) + std::fabs(y - downY) > 3 * S) panMoved = true;
        if (panMoved && Zm()) { Zm()->Pan(x - px, y - py); Invalidate(); }
        return;
    case 16:
        if (std::fabs(x - downX) + std::fabs(y - downY) > 3 * S) panMoved = true;
        if (panMoved) { graph.DragTo(x, y); SetCursor(LoadCursorW(nullptr, IDC_HAND)); Invalidate(); }
        return;
    case 20:
        panMoved = true;
        PanView(x - px, y - py);
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        return;
    case 13: case 14:
        if (std::fabs(x - downX) + std::fabs(y - downY) > 3 * S) panMoved = true;
        if (panMoved) {
            if (drag == 13) city.Orbit(x - px, y - py, NowSec() - lastDragMove);
            else city.PanPx(x - px, y - py);
            lastDragMove = NowSec();
            Invalidate();
        }
        return;
    case 10: colW[dragCol] = std::max(30.f, dragVal + (x - dragStart) / S); Invalidate(); return;
    }
    {
        int hr = -1, ht = -1;
        if (view != 2 && In(rcList, x, y) && y > rcList.top + HdrH()) hr = (leftTab == 0 ? treeTop : fileTop) + (int)((y - rcList.top - HdrH()) / RowH());
        if (view == 0 && In(rcTypes, x, y) && y > rcTypes.top + 6 * S + HdrH()) ht = typeTop + (int)((y - rcTypes.top - 6 * S - HdrH()) / RowH());
        if (hr != hoverRow || ht != hoverType) { hoverRow = hr; hoverType = ht; Invalidate(); }
    }
    uint32_t nh = NONE;
    const bool onPath = view != 0 && view != 2 && In(rcPath, x, y);
    if (onPath || (view != 0 && view != 2 && In(rcPath, px, py))) Invalidate();
    if (model && In(rcMap, x, y) && !onPath) {
        if (view == 1) { int h = bub.HitDrawn(x, y); if (h >= 0) nh = bub.drawn[h].node; }
        else if (view == 5) { int p = city.Pick(x, y); if (p >= 0) nh = city.boxes[p].node; }
        else if (auto* z = Zm()) nh = z->Pick(x, y);
        else if (view >= 3) { int h = sv.Hit(x, y); if (h >= 0) nh = sv.hits[h].node; }
        else { int h = tm.Hit(x, y); if (h >= 0) nh = tm.rects[h].node; }
    }
    bool overToolbar = In(rcTool, x, y);
    // the card at the cursor and the buttons on the map follow the mouse
    if (Zm() && model && In(rcMap, x, y) && (nh != NONE || view == 7 || view >= 9)) Invalidate();
    if (nh != hover || overToolbar) { hover = nh; if (nh != NONE) status.clear(); Invalidate(); }
    // cursor
    LPCWSTR cur = IDC_ARROW;
    if ((view == 0 && std::fabs(x - (rcLeft.right + 2 * S)) < 5 * S && y > rcLeft.top && y < rcLeft.bottom) || (Side() && std::fabs(x - (rcLeft.right + 2 * S)) < 5 * S)) cur = IDC_SIZEWE;
    else if (view == 0 && std::fabs(y - (rcLeft.bottom + 2 * S)) < 5 * S) cur = IDC_SIZENS;
    else if (view != 2 && leftTab == 0 && In(rcList, x, y) && y < rcList.top + HdrH()) {
        float cx = rcList.left;
        for (int c = 0; c < 9; c++) { cx += colW[c] * S; if (std::fabs(x - cx) < 4 * S) cur = IDC_SIZEWE; }
    } else if (In(rcFilter, x, y)) cur = IDC_IBEAM;
    if (onPath) { cur = IDC_ARROW; for (auto& b : btns) if (In(b.r, x, y)) { cur = b.id == B_PATH ? IDC_IBEAM : IDC_HAND; break; } }
    if (spaceDown && In(rcMap, x, y) && view != 0 && view != 2) cur = IDC_HAND;
    SetCursor(LoadCursorW(nullptr, cur));
}

void App::OnWheel(float x, float y, int delta) {
    // touchpads and fine wheels send many small steps: the rest is kept for the next one
    if ((delta > 0) != (wheelRest > 0)) wheelRest = 0;
    auto steps = [&](int unit) { wheelRest += delta; const int n = wheelRest / unit; wheelRest -= n * unit; return n; };
    if (view == 1 && In(rcMap, x, y)) {
        bub.ZoomAt(std::pow(1.0018, delta), x, y, rcMap);
        Invalidate();
        return;
    }
    if (Zm() && In(rcMap, x, y)) { Zm()->ZoomAt(std::pow(1.0018, delta), x, y, rcMap); Invalidate(); return; }
    if (view == 5 && In(rcMap, x, y)) { city.ZoomAt(std::pow(1.0016, -delta), x, y); Invalidate(); return; }
    if (view == 4 && In(rcMap, x, y)) { sv.ZoomAt(std::pow(1.0025, delta), x, rcMap); Invalidate(); return; }
    if (view == 3 && In(rcMap, x, y) && model) {
        // wheel up dives into the segment under the cursor, wheel down climbs out
        const int turn = steps(120);
        if (!turn) return;
        if (turn > 0) { int h = sv.Hit(x, y); if (h >= 0 && model->IsDir(sv.hits[h].node) && sv.hits[h].node != sv.focus) sv.ZoomTo(*model, sv.hits[h].node); }
        else if (sv.focus != sv.root && sv.focus != NONE) { uint32_t p = model->n[sv.focus].parent; if (p != NONE) sv.ZoomTo(*model, p); }
        Invalidate();
        return;
    }
    const int lines = -steps(40);
    if (view != 2 && (In(rcList, x, y) || In(rcLeft, x, y))) {
        if (leftTab == 0) treeTop = std::max(0, treeTop + lines); else fileTop = std::max(0, fileTop + lines);
    } else if (In(rcTypes, x, y)) typeTop = std::max(0, typeTop + lines);
    Invalidate();
}

void App::OnRightClick(float x, float y) {
    ClosePath();
    if (!model) return;
    uint32_t node = NONE;
    if (view != 2 && In(rcList, x, y) && y > rcList.top + HdrH()) {
        int r = (int)((y - rcList.top - HdrH()) / RowH());
        if (leftTab == 0) { int ri = treeTop + r; if (ri >= 0 && ri < (int)rows.size()) node = rows[ri].node; }
        else { int ri = fileTop + r; if (ri >= 0 && ri < (int)fileRows.size()) { node = fileRows[ri]; fileSel = ri; } }
    } else if (In(rcMap, x, y)) {
        if (view == 1) { int h = bub.HitDrawn(x, y); if (h >= 0) node = bub.drawn[h].node; }
        else if (view == 5) { int p = city.Pick(x, y); if (p >= 0) node = city.boxes[p].node; }
        else if (auto* z = Zm()) node = z->Pick(x, y);
        else if (view >= 3) { int h = sv.Hit(x, y); if (h >= 0) node = sv.hits[h].node; }
        else { int h = tm.Hit(x, y); if (h >= 0) node = tm.rects[h].node; }
    }
    if (node == NONE) return;
    if (!Selected(node)) { picked.clear(); selectionAnchor = node; }
    sel = node;
    Render();
    POINT pt{(LONG)x, (LONG)y};
    ClientToScreen(hwnd, &pt);
    ContextMenu(node, pt);
    Invalidate();
}

void App::FilterChanged() {
    caretFor = filter;
    if (model) { if (allFiles.empty()) BuildAllFiles(); ApplyFilter(); }
    Invalidate();
}

void App::OnChar(wchar_t c) {
    if (!filterFocus) return;
    if (caretFor != filter) { filterCaret = filter.size(); caretFor = filter; }
    auto put = [&](std::wstring_view s) { filter.insert(filterCaret, s); filterCaret += s.size(); };
    if (c == 8) {
        if (!filterCaret) return;
        const size_t n = filterCaret > 1 && IS_LOW_SURROGATE(filter[filterCaret - 1]) && IS_HIGH_SURROGATE(filter[filterCaret - 2]) ? 2 : 1;
        filterCaret -= n;
        filter.erase(filterCaret, n);
    }
    else if (c == 27 || c == 13) { filterFocus = false; Invalidate(); return; }
    else if (c == 1) { filter.clear(); filterCaret = 0; }  // Ctrl+A clears for quick retyping
    else if (c == 22) {  // Ctrl+V: the first line, without what cannot be seen
        std::wstring s;
        if (OpenClipboard(hwnd)) {
            if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
                if (auto* p = (wchar_t*)GlobalLock(h)) {
                    for (; *p && s.size() < 1000 && !((*p == L'\n' || *p == L'\r') && !s.empty()); p++) if (*p >= 32) s += *p;
                    GlobalUnlock(h);
                }
            }
            CloseClipboard();
        }
        if (s.empty()) return;
        put(s);
    } else if (c >= 32 && c != 127) put({&c, 1});
    else return;
    FilterChanged();
}

void App::OnKey(WPARAM vk) {
    if (vk == 'L' && (GetKeyState(VK_CONTROL) & 0x8000)) { EditPath(); return; }
    if (vk == VK_ESCAPE && (building || !jobs.empty() || !filesDone.load() || filterActive)) { CancelWork(); return; }
    bool ctrl = GetKeyState(VK_CONTROL) & 0x8000, shift = GetKeyState(VK_SHIFT) & 0x8000;
    if (vk == 'F' && ctrl) {
        leftTab = 1; filterFocus = true;
        if (view == 2) view = 0;
        if (allFiles.empty() && model) { BuildAllFiles(); ApplyFilter(); }
        Invalidate(); return;
    }
    if (filterFocus) {
        if (caretFor != filter) { filterCaret = filter.size(); caretFor = filter; }
        const size_t n = filter.size();
        auto pair = [&](size_t at) { return at > 0 && at < n && IS_LOW_SURROGATE(filter[at]) && IS_HIGH_SURROGATE(filter[at - 1]); };
        switch (vk) {
        case VK_DOWN: filterFocus = false; SelectRange(0, false, false); break;
        case VK_LEFT: if (filterCaret) { filterCaret--; if (pair(filterCaret)) filterCaret--; } break;
        case VK_RIGHT: if (filterCaret < n) { filterCaret++; if (pair(filterCaret)) filterCaret++; } break;
        case VK_HOME: filterCaret = 0; break;
        case VK_END: filterCaret = n; break;
        case VK_DELETE: if (filterCaret < n) { filter.erase(filterCaret, pair(filterCaret + 1) ? 2 : 1); FilterChanged(); } break;
        }
        Invalidate();
        return;
    }
    if (vk == VK_F5) { if (model && sel != NONE) { int v = model->VolumeOf(sel); if (v >= 0) StartScan(model->vols[v].root); } else if (model) for (size_t v = 0; v < model->vols.size(); v++) StartScan(model->vols[v].root); return; }
    if (ctrl && vk >= '1' && vk <= '9') { SetView((int)(vk - '1')); return; }
    if (ctrl && vk == '0') { SetView(9); return; }
    if (ctrl && vk == VK_OEM_MINUS) { SetView(10); return; }
    if (vk == VK_APPS) { KeyMenu(); return; }
    if (!model) return;
    if (vk == 'A' && ctrl) {
        picked.clear();
        if (leftTab == 0) for (auto& row : rows) { if (!(model->n[row.node].flags & NF_VOLROOT)) picked.insert(row.node); }
        else for (uint32_t i : fileRows) picked.insert(i);
        if (!picked.empty()) { if (!picked.contains(sel)) sel = *picked.begin(); selectionAnchor = sel; }
        Invalidate(); return;
    }
    if (view == 7 && vk == 'P') { gal.pace = gal.pace ? 0 : 1; SaveSettings(); Invalidate(); return; }
    if (view == 10 && vk == 'M' && !ctrl) { fr.SetShape((fr.shape + 1) % 3); SaveSettings(); Invalidate(); return; }
    if (view == 9 && vk == 'E' && !ctrl) { graph.SetFun(!graph.Fun()); SaveSettings(); Invalidate(); return; }
    if (auto* z = Zm(); z && (vk == VK_BACK || vk == VK_ESCAPE)) {
        z->KeepFit(rcMap);
        uint32_t p = vk == VK_BACK && sel != NONE && sel != z->root ? model->n[sel].parent : NONE;
        if (p == NONE) z->FitAll(rcMap, false);
        else { z->FlyTo(*model, p, rcMap); if (p != 0) Reveal(p, false); }
        Invalidate(); return;
    }
    if (view == 5 && (vk == VK_BACK || vk == VK_ESCAPE)) {
        if (vk == VK_ESCAPE) city.ResetCamera();
        else if (sel != NONE) { uint32_t p = model->n[sel].parent; if (p != NONE && p != 0) { city.FlyTo(*model, p); Reveal(p, false); } }
        Invalidate(); return;
    }
    if (view == 5 && vk == 'B' && sel != NONE) { BombDelete(sel); return; }
    if (view >= 3 && (vk == VK_BACK || vk == VK_ESCAPE)) {
        if (vk == VK_ESCAPE) sv.ZoomTo(*model, sv.root);
        else if (sv.focus != sv.root && sv.focus != NONE) { uint32_t p = model->n[sv.focus].parent; if (p != NONE) sv.ZoomTo(*model, p); }
        Invalidate(); return;
    }
    if (view == 1 && (vk == VK_BACK || vk == VK_ESCAPE)) {
        if (vk == VK_ESCAPE) bub.FitAll(rcMap, false);
        else if (bub.focus != NONE && bub.focus != bub.root) {
            uint32_t p = model->n[bub.focus].parent;
            if (p == NONE) p = bub.root;
            if (p == 0 && bub.root != 0) p = bub.root;
            bub.FlyTo(*model, p, rcMap);
        }
        Invalidate(); return;
    }
    if ((view == 0 || view == 2) && vk == VK_BACK && sel != NONE && sel != 0) {  // the tiles: one folder up
        const uint32_t p = model->n[sel].parent;
        if (p != NONE && p != 0) Reveal(p, false);
        return;
    }
    if (sel != NONE && vk == VK_DELETE) { DeleteSelection(shift); return; }
    if (sel != NONE && vk == 'C' && ctrl) { CopyPath(sel); return; }
    int vis = VisibleRows();
    if (leftTab == 0) {
        int r = RowOf(sel);
        switch (vk) {
        case VK_DOWN: SelectRow(r + 1); break;
        case VK_UP: SelectRow(std::max(0, r - 1)); break;
        case VK_NEXT: SelectRow(r + vis); break;
        case VK_PRIOR: SelectRow(std::max(0, r - vis)); break;
        case VK_HOME: SelectRow(0); break;
        case VK_END: SelectRow((int)rows.size() - 1); break;
        case VK_RIGHT: if (r >= 0) { if (model->IsDir(sel) && !expanded[sel]) Toggle(r); else SelectRow(r + 1); } break;
        case VK_LEFT:
            if (r >= 0) {
                if (expanded[sel] && model->IsDir(sel)) Toggle(r);
                else { uint32_t p = model->n[sel].parent; int pr = RowOf(p); if (pr >= 0) SelectRow(pr); }
            }
            break;
        case VK_RETURN: if (sel != NONE) { if (!model->IsDir(sel)) OpenItem(sel); else if (Side()) FlyMap(sel); else ShowInExplorer(sel); } break;
        }
        if ((view == 1 || view == 5 || Zm()) && (vk == VK_DOWN || vk == VK_UP) && sel != NONE && model->IsDir(sel)) FlyMap(sel);  // sun/flame only highlight
    } else {
        int r = fileSel;
        switch (vk) {
        case VK_DOWN: SelectRow(r + 1); break;
        case VK_UP: SelectRow(std::max(0, r - 1)); break;
        case VK_NEXT: SelectRow(r + vis); break;
        case VK_PRIOR: SelectRow(std::max(0, r - vis)); break;
        case VK_HOME: SelectRow(0); break;
        case VK_END: SelectRow((int)fileRows.size() - 1); break;
        case VK_RETURN: if (sel != NONE) { if (model->IsDir(sel)) Reveal(sel, true); else OpenItem(sel); } break;
        }
    }
    Invalidate();
}

// ================= window =================
static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    App* a = g_app;
    if (a && msg == WM_INITMENUPOPUP && a->shellSub && (HMENU)wp == a->shellSub && a->fillShellSub) { auto fill = std::move(a->fillShellSub); a->fillShellSub = nullptr; fill(); }
    if (a && (a->cm3 || a->cm2) && (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM || msg == WM_MENUCHAR)) {
        LRESULT r = 0;
        if (a->cm3 && SUCCEEDED(a->cm3->HandleMenuMsg2(msg, wp, lp, &r))) return r;
        if (a->cm2 && SUCCEEDED(a->cm2->HandleMenuMsg(msg, wp, lp))) return 0;
    }
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps);
        if (a) a->Render();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLOREDIT:
        if (a && (HWND)lp == a->pathEdit) {
            SetTextColor((HDC)wp, RGB(231,234,240)); SetBkColor((HDC)wp, RGB(20,23,29));
            static HBRUSH background = CreateSolidBrush(RGB(20,23,29)); return (LRESULT)background;
        }
        break;
    case WM_DRIVES:
        if (a) { std::unique_ptr<std::vector<Drive>> d((std::vector<Drive>*)lp); if (wp != a->drivesAsked) return 0; a->drives = std::move(*d); a->btns.clear(); a->RefreshDisks(); a->Invalidate(); }
        return 0;
    case WM_DEVICECHANGE:  // a stick or a drive came or went
        if (a && (wp == 0x0007 || wp == 0x8000 || wp == 0x8004)) SetTimer(h, 8, 700, nullptr);
        return TRUE;
    case WM_CONTEXTMENU:
        if (a && (int)lp == -1) { a->KeyMenu(); return 0; }
        break;
    case WM_PATHCHECK: if (a) a->OnPathCheck((PathCheck*)lp); else delete (PathCheck*)lp; return 0;
    case WM_SIZE: if (a && wp != SIZE_MINIMIZED) { a->g.Resize(LOWORD(lp), HIWORD(lp)); a->Invalidate(); } return 0;
    case WM_DPICHANGED: {
        if (a) { a->S = HIWORD(wp) / 96.f; a->CreateFonts(); }
        RECT* r = (RECT*)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_LBUTTONDOWN: if (a) a->OnMouseDown((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp), false); return 0;
    case WM_LBUTTONDBLCLK: if (a) a->OnMouseDown((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp), true); return 0;
    case WM_LBUTTONUP: if (a) a->OnMouseUp((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp)); return 0;
    case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
        if (a && msg == WM_MBUTTONDOWN && In(a->rcMap, (float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp))) {
            a->downX = (float)GET_X_LPARAM(lp); a->downY = (float)GET_Y_LPARAM(lp); a->panMoved = false;
            a->mx = a->downX; a->my = a->downY;
            a->drag = 20; a->midDown = true; SetCapture(h);
            return 0;
        }
        if (a && a->view == 5 && In(a->rcMap, (float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp))) {
            a->downX = (float)GET_X_LPARAM(lp); a->downY = (float)GET_Y_LPARAM(lp); a->panMoved = false;
            a->mx = a->downX; a->my = a->downY;
            a->drag = 14; SetCapture(h);
            if (msg == WM_RBUTTONDOWN) a->rightDown = true; else a->midDown = true;
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (a && (HWND)lp != h) { if (a->drag) a->drag = 0; a->rightDown = a->midDown = false; a->city.dragging = false; }
        return 0;
    case WM_MBUTTONUP: if (a && a->midDown) { a->midDown = false; a->drag = 0; ReleaseCapture(); } return 0;
    case WM_RBUTTONUP:
        if (a) {
            bool panned = a->rightDown && a->panMoved;
            if (a->rightDown) { a->rightDown = false; a->drag = 0; ReleaseCapture(); }
            if (!panned) a->OnRightClick((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (a) a->OnMouseMove((float)GET_X_LPARAM(lp), (float)GET_Y_LPARAM(lp));
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0}; TrackMouseEvent(&t);
        return 0;
    }
    case WM_MOUSELEAVE: if (a) { a->hover = NONE; a->mx = a->my = -1000; a->Invalidate(); } return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) return TRUE; break;
    case WM_MOUSEWHEEL: if (a) { POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; ScreenToClient(h, &p); a->OnWheel((float)p.x, (float)p.y, GET_WHEEL_DELTA_WPARAM(wp)); } return 0;
    case WM_XBUTTONUP: if (a) { a->filterFocus = false; a->OnKey(VK_BACK); } return TRUE;
    case WM_KEYDOWN:
        if (a && wp == VK_SPACE && !a->filterFocus) {
            if (!a->spaceDown) { a->spaceDown = true; POINT pt; GetCursorPos(&pt); ScreenToClient(h, &pt); a->OnMouseMove((float)pt.x, (float)pt.y); }
            return 0;
        }
        if (a) a->OnKey(wp);
        return 0;
    case WM_KEYUP:
        if (a && wp == VK_SPACE) { a->spaceDown = false; if (a->drag == 20 && !a->midDown) { a->drag = 0; ReleaseCapture(); } a->Invalidate(); }
        return 0;
    case WM_KILLFOCUS: if (a) a->spaceDown = false; break;
    case WM_SETFOCUS: if (a && a->pathEditing && a->pathEdit) { SetFocus(a->pathEdit); return 0; } break;
    case WM_CHAR: if (a) a->OnChar((wchar_t)wp); return 0;
    case WM_TIMER: if (a) { if (wp == 8) { KillTimer(h, 8); a->DrivesLater(); } else if (wp == 9) { if (!a->pendingDeletes && a->deleteQueue.empty()) { KillTimer(h, 9); PostMessageW(h, WM_CLOSE, 0, 0); } else if (NowSec() - a->closeAt > 60 && !IsWindowVisible(h)) { a->status = T(L"Заканчиваю удаление, потом закроюсь", L"Finishing the delete, then closing"); ShowWindow(h, SW_SHOWNA); a->Invalidate(); } } else if (wp == 6) { if (!a->animating && !a->drag && (a->MakeFaces(0.004) || a->faceBad)) KillTimer(h, 6); } else if (wp == 2) a->Render(); else if (wp == 3) a->BackgroundTick(); else if (wp == 4) { a->BumpMap(true); a->Invalidate(); } else { if (wp == 5 || wp == 7) KillTimer(h, wp); a->Invalidate(); } } return 0;
    case WM_ACTIVATE: if (a && LOWORD(wp) != WA_INACTIVE) { if (a->model) a->model->Warm(); a->diskRefresh.RequestSpace(); if (a->view == 7) SetTimer(h, 5, 60, nullptr); } break;
    case WM_DISKREFRESH:
        if (a) {
            a->OnDiskRefresh();
            if (a->diskRefresh.AnyDead() && NowSec() - a->watchTry > 10) { a->watchTry = NowSec(); a->RefreshDisks(); }  // an unplugged disk or a dropped share may be back
        }
        return 0;
    case WM_SCANDONE: if (a) a->OnScanDone(); return 0;
    case WM_MODELREADY: if (a) { if (wp) a->status = T(L"Не хватило памяти для индекса", L"Not enough memory for the index"); a->OnModel((Model*)lp); } return 0;
    case WM_DELDONE: if (a) a->OnDeleteDone((DelResult*)lp); return 0;
    case WM_TYPENAME: if (a) a->Invalidate(); return 0;
    case WM_SEARCHDONE: if (a) a->OnSearchDone(); return 0;
    case WM_UPDATEINFO: if (a) { auto* p = (UpdateInfo*)lp; a->updVersion = p->version; a->updUrl = p->url; a->updSha = p->sha256; delete p; a->Invalidate(); } return 0;
    case WM_UPDATEREADY:
        if (a) {
            auto* p = (std::wstring*)lp;
            std::wstring setup = *p; delete p;
            a->updBusy = false;
            if (wp && a->pendingDeletes) { a->status = T(L"Сначала закончится удаление, потом нажмите обновление ещё раз", L"The delete has to finish first, then click the update again"); a->Invalidate(); return 0; }
            if (wp) {
                // run the installer silently; it relaunches WarpTree when it is done
                SHELLEXECUTEINFOW se{sizeof(se)};
                se.lpFile = setup.c_str(); se.lpParameters = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP-"; se.nShow = SW_SHOWNORMAL;
                HANDLE held = OpenVerified(setup, a->updSha);
                if (held == INVALID_HANDLE_VALUE) {
                    DeleteFileW(setup.c_str());
                    a->status = T(L"Обновление скачалось повреждённым и не установлено", L"The downloaded update is damaged and was not installed");
                    a->Invalidate(); return 0;
                }
                const bool started = ShellExecuteExW(&se) != FALSE;
                CloseHandle(held);
                if (started) { PostMessageW(h, WM_CLOSE, 0, 0); return 0; }
            }
            a->status = T(L"Не удалось скачать обновление", L"Could not download the update");
            a->Invalidate();
        }
        return 0;
    case WM_FILESREADY: if (a) a->OnFilesReady((std::pair<uint64_t, std::vector<uint32_t>>*)lp); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)lp)->ptMinTrackSize = {a && !a->demoMode ? (LONG)std::min((float)GetSystemMetrics(SM_CXSCREEN), a->minWide) : 800, 500}; return 0;
    case WM_CLOSE:
        if (a && (a->pendingDeletes || !a->deleteQueue.empty())) {  // what was confirmed is finished first, without the window
            if (!a->closing) {
                a->closing = true; a->closeAt = NowSec(); a->SaveSettings(); ShowWindow(h, SW_HIDE);
                auto queue = std::move(a->deleteQueue);
                a->CancelWork();  // a scan is of no use any more and must not hold the deletes up
                a->deleteQueue = std::move(queue);
                SetTimer(h, 9, 100, nullptr);
                return 0;
            }
            if (!IsWindowVisible(h)) return 0;  // closed again after it came back: the user does not want to wait
        }
        if (a) { a->diskRefresh.Stop(); a->CancelWork(); a->SaveSettings(); } DestroyWindow(h); return 0;
    case WM_ENDSESSION: if (a && wp) a->SaveSettings(); return 0;
    case WM_DESTROY: if (a && a->pathFont) { DeleteObject(a->pathFont); a->pathFont = nullptr; } PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// The program as it is used: the real messages, the wheel and the mouse at 60 a second, the disks changing behind it.
// Reports what held the window up, per view.
static void LiveRun(App& app, HWND h, int seconds) {
    static const wchar_t* names[] = {L"classic", L"bubbles", L"tiles", L"sun", L"flame", L"city", L"ltree", L"galaxy", L"glass", L"graph", L"fractal"};
    std::wstring out; wchar_t b[300]; MSG m; std::vector<std::array<double, 5>> slow;
    auto pump = [&](double until, std::unordered_map<uint32_t, std::vector<double>>* took, auto&& tick) {
        double next = NowSec();
        while (NowSec() < until) {
            if (NowSec() >= next) { tick(); next = std::max(next + 1 / 60.0, NowSec()); }
            if (!PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { Sleep(1); continue; }
            const uint32_t id = m.message == WM_TIMER ? 0x10000 + (uint32_t)m.wParam : m.message;
            const double t0 = NowSec();
            TranslateMessage(&m); DispatchMessageW(&m);
            if (!took) continue;
            const double ms = (NowSec() - t0) * 1000;
            (*took)[id].push_back(ms);
            if (id == 0x10002 || id == WM_PAINT) { slow.push_back({ms, app.segWalk, app.segUi, app.segPresent, NowSec()}); app.segWalk = app.segUi = app.segPresent = 0; }
        }
    };
    while (!(app.model && app.jobs.empty() && !app.building && app.filesDone.load())) pump(NowSec() + 0.2, nullptr, [] {});
    _snwprintf_s(b, _TRUNCATE, L"%llu items, window %u x %u\n", (unsigned long long)app.model->liveNodes, app.g.width, app.g.height); out += b;
    for (int v = 0; v < 11; v++) {
        app.view = v; app.model->Warm(); app.Layout(); app.Invalidate();
        const double s0 = NowSec();
        app.Render(); const double first = (NowSec() - s0) * 1000;
        std::unordered_map<uint32_t, std::vector<double>> took; int tick = 0; size_t builds = 0; uint64_t gen = app.modelGen;
        pump(NowSec() + seconds, &took, [&] {
            const auto& r = app.rcMap; const float x = (r.left + r.right) / 2 + 200 * std::sin(tick * 0.05f), y = (r.top + r.bottom) / 2 + 150 * std::cos(tick * 0.037f);
            app.OnMouseMove(x, y);
            if (tick == 240 && (v == 1 || v == 8 || v == 9 || v == 10)) app.QueueRescan(L"C:\\");  // a whole drive read again behind the view
            if (tick % 12 == 0) app.OnWheel(x, y, tick / 240 % 2 ? -120 : 120);
            if (app.modelGen != gen) { gen = app.modelGen; builds++; }
            tick++;
        });
        _snwprintf_s(b, _TRUNCATE, L"%-8s first %.0f ms, %d ticks of %d, new indexes %zu\n", names[v], first, tick, seconds * 60, builds); out += b;
        const double born = slow.empty() ? 0 : slow[0][4];
        std::sort(slow.begin(), slow.end(), [](auto& a, auto& b) { return a[0] > b[0]; });
        for (size_t i = 0; i < std::min<size_t>(4, slow.size()); i++) { _snwprintf_s(b, _TRUNCATE, L"    slowest %6.1f ms at %4.1f s: walk %.1f, interface %.1f, card %.1f\n", slow[i][0], slow[i][4] - born, slow[i][1], slow[i][2], slow[i][3]); out += b; }
        double w = 0, ui = 0, card = 0; for (auto& q : slow) { w += q[1]; ui += q[2]; card += q[3]; }
        _snwprintf_s(b, _TRUNCATE, L"    on average: walk %.2f, interface %.2f, card %.2f\n", w / slow.size(), ui / slow.size(), card / slow.size()); out += b; slow.clear();
        for (auto& [id, t] : took) {
            std::sort(t.begin(), t.end()); double sum = 0; for (double q : t) sum += q;
            if (sum < 20 && t.back() < 10) continue;
            const wchar_t* what = id == WM_PAINT ? L"frame" : id == WM_DISKREFRESH ? L"disk changes" : id == WM_MODELREADY ? L"new index" : id == WM_SCANDONE ? L"scan done" : id >= 0x10000 ? L"timer" : L"message";
            _snwprintf_s(b, _TRUNCATE, L"    %-13s %5u  x%-5zu total %6.0f ms  p50 %6.2f  p95 %6.2f  max %7.2f\n", what, id >= 0x10000 ? id - 0x10000 : id, t.size(), sum, t[t.size() / 2], t[t.size() * 95 / 100], t.back()); out += b;
        }
    }
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe; path = path.substr(0, path.find_last_of(L'\\') + 1) + L"live.txt";
    FILE* f = nullptr; _wfopen_s(&f, path.c_str(), L"w, ccs=UTF-8"); if (f) { fputws(out.c_str(), f); fclose(f); }
    (void)h;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) if (wcscmp(argv[i], L"--bench") == 0) return RunBench(argc, argv);
    for (int i = 1; i < argc; i++) if (wcscmp(argv[i], L"--check-update") == 0) {
        UpdateInfo u; bool newer = CheckForUpdate(u);
        wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring p = exe; p = p.substr(0, p.find_last_of(L'\\') + 1) + L"updcheck.txt";
        FILE* f = nullptr; _wfopen_s(&f, p.c_str(), L"w, ccs=UTF-8");
        if (f) { fwprintf(f, L"current %s newer %d version %s url %s sha256 %s\n", WT_VERSION_W, (int)newer, u.version.c_str(), u.url.c_str(), u.sha256.c_str()); fclose(f); }
        if (newer && i + 1 < argc && wcscmp(argv[i + 1], L"--download") == 0) {
            wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
            std::wstring d = std::wstring(tmp) + L"WarpTree-update-test.exe";
            bool ok = DownloadFile(u.url, d);
            HANDLE good = OpenVerified(d, u.sha256);
            if (good != INVALID_HANDLE_VALUE) CloseHandle(good);
            WIN32_FILE_ATTRIBUTE_DATA fa{}; GetFileAttributesExW(d.c_str(), GetFileExInfoStandard, &fa);
            _wfopen_s(&f, p.c_str(), L"a, ccs=UTF-8");
            if (f) { fwprintf(f, L"download %d bytes %lu hash %d\n", (int)ok, fa.nFileSizeLow, (int)(good != INVALID_HANDLE_VALUE)); fclose(f); }
            DeleteFileW(d.c_str());
        }
        return 0;
    }
    // --elevate (used by the Explorer context menu): ask for administrator rights once, like WizTree,
    // so a drive is indexed from the MFT; if the user declines, carry on with the folder walk.
    {
        bool want = false;
        std::wstring rest;
        for (int i = 1; i < argc; i++) {
            std::wstring a = argv[i];
            if (a == L"--elevate") { want = true; continue; }
            if (!rest.empty()) rest += L' ';
            rest += L'"';
            for (wchar_t c : a) { if (c == L'"') rest += L'\\'; rest += c; }
            if (!a.empty() && a.back() == L'\\') rest += L'\\';  // keep "D:\" from escaping the closing quote
            rest += L'"';
        }
        if (want && !IsElevated()) {
            wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
            SHELLEXECUTEINFOW se{sizeof(se)};
            se.lpVerb = L"runas"; se.lpFile = exe; se.lpParameters = rest.c_str(); se.nShow = SW_SHOWNORMAL;
            if (ShellExecuteExW(&se)) return 0;
        }
    }
    InstallCrashHandler();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    App app;
    g_app = &app;
    app.startTime = NowSec();
    app.elevated = IsElevated();
    app.LoadSettings();
    std::vector<std::wstring> targets;
    int W = 1600, H = 1000;
    bool hidden = false; int liveSec = 0;
    for (int i = 1; i < argc; i++) {
        std::wstring s = argv[i];
        if (s == L"--scan") {
            while (i + 1 < argc && argv[i + 1][0] != L'-') {
                std::wstring t = argv[++i];
                while (!t.empty() && (t.back() == L'"' || t.back() == L' ')) t.pop_back();  // "D:\" arrives as D:" from Explorer
                if (t.size() == 2 && t[1] == L':') t += L'\\';
                if (!t.empty()) targets.push_back(t);
            }
        }
        else if (s == L"--view" && i + 1 < argc) { std::wstring v = argv[++i]; app.view = v == L"bubbles" ? 1 : v == L"tiles" ? 2 : v == L"sun" ? 3 : v == L"flame" ? 4 : v == L"city" ? 5 : v == L"ltree" ? 6 : v == L"galaxy" ? 7 : v == L"glass" ? 8 : v == L"graph" ? 9 : v == L"emoji" ? 9 : v == L"fractal" ? 10 : 0; if (v == L"emoji") app.graph.SetFun(true); }
        else if (s == L"--mouse" && i + 1 < argc) { swscanf_s(argv[++i], L"%f,%f", &app.shotMx, &app.shotMy); }  // 0..1 of the map
        else if (s == L"--shape" && i + 1 < argc) app.fr.shape = std::clamp(_wtoi(argv[++i]), 0, 2);
        else if (s == L"--zoom" && i + 1 < argc) app.shotZoom = (float)_wtof(argv[++i]);
        else if (s == L"--shot" && i + 1 < argc) { app.shotPath = argv[++i]; hidden = true; }
        else if (s == L"--size" && i + 1 < argc) { swscanf_s(argv[++i], L"%dx%d", &W, &H); }
        else if (s == L"--files" ) app.leftTab = 1;
        else if (s == L"--fly" && i + 1 < argc) app.flyPath = argv[++i];
        else if (s == L"--bombshot") app.bombShot = true;
        else if (s == L"--demo") app.demoMode = true;
        else if (s == L"--promo" && i + 1 < argc) { app.promoPath = argv[++i]; app.demoMode = true; hidden = true; }
        else if (s == L"--lang" && i + 1 < argc) { g_en = std::wstring(argv[++i]) == L"en"; g_pcName = T(L"Этот компьютер", L"This PC"); }
        else if (s == L"--live" && i + 1 < argc) { liveSec = _wtoi(argv[++i]); app.liveRun = app.perfMode = app.testRun = hidden = true; }  // how smooth every view is while the disks change
        else if (s == L"--perf") { app.perfMode = true; hidden = true; }
        else if (s == L"--deltest" && i + 1 < argc) { app.delTestRoot = argv[++i]; app.testRun = true; hidden = true; targets.push_back(app.delTestRoot); }
        else if (s == L"--uitest") { app.uiTest = true; app.testRun = true; hidden = true; }
        else if (s == L"--filter" && i + 1 < argc) { app.leftTab = 1; app.filter = argv[++i]; }
    }
    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc; wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"WarpTreeMain";
    RegisterClassExW(&wc);
    DWORD ex = hidden ? (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) : 0;
    HWND h = CreateWindowExW(ex, wc.lpszClassName, app.elevated ? T(L"WarpTree " WT_VERSION_W L"  (администратор · MFT)", L"WarpTree " WT_VERSION_W L"  (administrator · MFT)") : L"WarpTree " WT_VERSION_W, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             hidden ? -32000 : CW_USEDEFAULT, hidden ? -32000 : CW_USEDEFAULT, W, H, nullptr, nullptr, inst, nullptr);
    app.hwnd = h;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20, &dark, sizeof(dark));
    SetDarkMenus(h);
    app.S = GetDpiForWindow(h) / 96.f;
    if (!hidden) {
        // size relative to the monitor work area on first start
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        int mw = mi.rcWork.right - mi.rcWork.left, mh = mi.rcWork.bottom - mi.rcWork.top;
        int w = (int)(mw * 0.82), hh = (int)(mh * 0.85);
        SetWindowPos(h, nullptr, mi.rcWork.left + (mw - w) / 2, mi.rcWork.top + (mh - hh) / 2, w, hh, SWP_NOZORDER);
    } else {
        RECT r{0, 0, W, H};  // --size is the client area (video frames need exact, even sizes)
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, ex, GetDpiForWindow(h));
        SetWindowPos(h, nullptr, -32000, -32000, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (!app.g.Init(h)) { MessageBoxW(h, T(L"Direct3D 11 недоступен", L"Direct3D 11 is not available"), L"WarpTree", MB_ICONERROR); return 1; }
    if (hidden) {
        RECT rc; GetClientRect(h, &rc);
        app.g.Resize(rc.right, rc.bottom);
    }
    app.CreateFonts();
    if (app.demoMode) {
        Drive d; d.letter = L'X'; d.label = L"Demo"; d.fs = L"NTFS"; d.type = DRIVE_FIXED; d.total = 1600ull << 30; d.freeBytes = 240ull << 30;
        app.drives.push_back(d);
        app.elevated = true;  // hides the elevation button in screenshots
        targets.clear();
    } else { app.EnumDrives(); app.RefreshDisks(); }
    app.typeThread = std::thread([&] { app.TypeWorker(); });
    if (targets.empty() && app.elevated) {
        // with MFT access a full index takes about a second per drive: restore the last set, or every NTFS drive
        wchar_t b[1024];
        GetPrivateProfileStringW(L"scan", L"targets", L"", b, 1024, IniPath().c_str());
        std::wstring t = b;
        size_t p = 0;
        while (p < t.size()) { size_t e = t.find(L';', p); if (e == std::wstring::npos) e = t.size(); if (e > p) targets.push_back(t.substr(p, e - p)); p = e + 1; }
        if (targets.empty()) for (auto& d : app.drives) if (d.type == DRIVE_FIXED && d.fs == L"NTFS") targets.push_back(std::wstring(1, d.letter) + L":");
    }
    for (auto& t : targets) app.StartScan(t);
    if (app.demoMode) { app.pendingScans.push_back(MakeDemoScan()); app.lastStat = T(L"X:\\ демо-диск", L"X:\\ demo drive"); app.RequestBuild(); }
    if (!hidden) { ShowWindow(h, show); UpdateWindow(h); app.StartUpdateCheck(); }
    else SetTimer(h, 2, 15, nullptr);
    MSG m;
    if (liveSec > 0) { LiveRun(app, h, liveSec); ExitProcess(0); }
    while (GetMessageW(&m, nullptr, 0, 0)) { TranslateMessage(&m); DispatchMessageW(&m); }
    {
        std::lock_guard<std::mutex> lk(app.typeMu);
        app.quitting = true;
    }
    app.typeCv.notify_all();
    app.typeThread.join();
    if (app.filesThread.joinable()) app.filesThread.detach();  // a long sort must not hold the closed program
    app.StopSearch();
    for (auto& j : app.jobs) if (j->th.joinable()) j->th.detach();
    g_app = nullptr;
    ExitProcess(0);
}
