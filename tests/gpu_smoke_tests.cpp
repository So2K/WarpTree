// Real hidden renderer and input handlers; synthetic drive, no host input.
#include "../src/views.h"
#include <cstdio>
#include <filesystem>
static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
static HWND captured = nullptr;
static HWND WINAPI TestCapture(HWND h) { HWND old = captured; captured = h; return old; }
static BOOL WINAPI TestRelease() {
    HWND old = captured; captured = nullptr;
    if (old) WndProc(old, WM_CAPTURECHANGED, 0, 0);
    return TRUE;
}
static SHORT WINAPI TestKey(int) { return 0; }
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

int main() {
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    SetProcessAffinityMask(GetCurrentProcess(), 15);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HWND foreground = GetForegroundWindow();
    const auto output = std::filesystem::absolute(L"build/gpu-smoke");
    std::filesystem::create_directories(output);
    int checks = 0, failures = 0;
    auto check = [&](bool ok, const char* label) { ++checks; if (!ok) ++failures; std::printf("%s %s\n", ok ? "PASS" : "FAIL", label); };
    App app;
    g_app = &app;
    app.testRun = app.demoMode = app.elevated = true;
    app.fixedDt = 1e-12;
    g_en = true; g_pcName = L"This PC";
    app.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"WarpTree synthetic GPU test", WS_POPUP, -32000, -32000, 1280, 800, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!app.hwnd || !app.g.Init(app.hwnd)) return 2;
    app.g.Resize(1280,800); app.CreateFonts();
    app.model = BuildModel({MakeDemoScan()});
    if (!app.model || app.model->vols.empty()) return 3;
    const uint32_t root = app.model->vols[0].node;
    app.expanded.assign(app.model->n.size(),0); app.expanded[root] = 1; app.BuildRows();
    app.bub.Reset(root); app.sv.Reset(root); app.lt.Reset(root); app.gal.Reset(root); app.glass.Reset(root); app.graph.Reset(root); app.fr.Reset(root);
    Drive drive{}; drive.letter=L'X'; drive.label=L"Synthetic demo"; drive.fs=L"NTFS"; drive.total=1600ull<<30; drive.freeBytes=240ull<<30; drive.type=DRIVE_FIXED;
    app.drives.push_back(drive);
    std::vector<uint8_t> pixels;
    std::wstring snapshot;
    bool readOk=false, snapshotOk=true;
    app.beforePresent = [&] { readOk=app.g.ReadPixels(pixels); if(!snapshot.empty()) snapshotOk=app.g.Snapshot(snapshot.c_str()); };
    auto render = [&](const wchar_t* name = nullptr) {
        snapshot = name ? (output/name).wstring() : L"";
        readOk=false; snapshotOk=true; app.Render();
        return readOk && snapshotOk && pixels.size()==1280*800*4;
    };
    for (int view=0; view<11; ++view) {
        app.view=view; app.Layout(); app.fixedDt = view == 9 ? 1 / 60.0 : 1e-12;
        for(int frame=0;frame<12;++frame) render();
        const std::wstring name=L"view-"+std::to_wstring(view)+L".png";
        const bool ok=render(name.c_str());
        std::unordered_set<uint32_t> colors;
        for(int y=(int)app.rcMap.top+5;y<(int)app.rcMap.bottom-5;y+=4)
            for(int x=(int)app.rcMap.left+5;x<(int)app.rcMap.right-5;x+=4) {
                uint32_t c;memcpy(&c,pixels.data()+((size_t)y*1280+x)*4,4);colors.insert(c);
            }
        const size_t instances=view==1?app.bub.inst.size():view==5?app.city.statics.size():view==6?app.lt.segs.size()+app.lt.circles.size():view==10?app.fr.tiles.size():view>=7?app.Zm()->circles.size()+app.Zm()->tris.size():view==3?app.sv.arcs.size():view==4?app.sv.rects.size():app.tm.inst.size();
        char label[128];sprintf_s(label,"actual GPU view %d renders nonempty geometry and pixel readback (%zu instances)",view,instances);
        check(ok && instances>0 && colors.size()>8,label);
    }
    app.fixedDt = 1e-12;
    app.view=1;app.sel=app.hover=NONE;app.leftTab=0;render();
    uint32_t bubbleTarget=NONE;float bubbleX=0,bubbleY=0;
    for(const auto& d:app.bub.drawn) {
        if(d.kind!=1 || d.r<8 || d.x<app.rcMap.left+5 || d.x>app.rcMap.right-5 || d.y<app.rcMap.top+5 || d.y>app.rcMap.bottom-5)continue;
        const int hit=app.bub.HitDrawn(d.x,d.y);
        if(hit>=0 && app.bub.drawn[hit].node==d.node){bubbleTarget=d.node;bubbleX=d.x;bubbleY=d.y;break;}
    }
    check(bubbleTarget!=NONE,"actual GPU bubble geometry contains an unoccluded selectable file");
    if(bubbleTarget!=NONE) {
        app.OnMouseMove(bubbleX,bubbleY);app.OnMouseDown(bubbleX,bubbleY,false);render();
        app.OnMouseUp(bubbleX,bubbleY);render(L"bubble-single-click-selected.png");
        const int row=app.RowOf(bubbleTarget);
        check(app.sel==bubbleTarget && row>=app.treeTop && row<app.treeTop+app.VisibleRows(),"GPU bubble click survives synchronous capture-loss notification and reveals left tree file");
    }
    {   // zooming into a deep folder: the picture changes little by little, nothing blinks
        app.view=1; app.sel=app.hover=NONE; app.Layout(); app.bub.FitAll(app.rcMap,true); render();
        uint32_t deep=NONE; for(const auto& d:app.bub.drawn) if(d.depth>=5 && !app.model->IsDir(d.node)){deep=d.node;break;}
        double before=-1, jump=0, at=0; int frames=0;
        if(deep!=NONE) {
            app.bub.FlyTo(*app.model,deep,app.rcMap); const double end=app.bub.tS*40; double s=app.bub.camS;
            app.bub.camX=app.bub.tX; app.bub.camY=app.bub.tY;
            for(;s<end;s*=1.01,++frames) {
                app.bub.camS=app.bub.tS=s; if(!render(frames%100==60?(L"bubble-zoom-"+std::to_wstring(frames)+L".png").c_str():nullptr)) break;
                double sum=0; int n=0;
                for(int y=(int)app.rcMap.top+45;y<(int)app.rcMap.bottom-30;y+=6) for(int x=(int)app.rcMap.left+6;x<(int)app.rcMap.right-6;x+=6) { const uint8_t* q=pixels.data()+((size_t)y*1280+x)*4; sum+=q[0]+q[1]+q[2]; n+=3; }
                sum/=n; if(before>=0 && std::fabs(sum-before)>jump){jump=std::fabs(sum-before);at=s;} before=sum;
            }
        }
        std::printf("zoom into a bubble: %d frames, biggest change of brightness %.2f of 255 at scale %.0f\n",frames,jump,at);
        check(deep!=NONE && frames>300 && jump<1.5,"zooming into nested bubbles never blinks");
        app.bub.FitAll(app.rcMap,true); render();
    }
    app.view=5; app.sel=app.hover=NONE; render();
    float x=0,y=0; int picked=-1;
    const float centre=(app.rcMap.left+app.rcMap.right)/2;
    for(float py=app.rcMap.top+85;py<app.rcMap.bottom-85 && picked<0;py+=7)
        for(float px=app.rcMap.left+65;px<app.rcMap.right-65;px+=7) {
            if(std::abs(px-centre)<110)continue;
            const int p=app.city.Pick(px,py);
            if(p>=0 && !app.model->IsDir(app.city.boxes[p].node)){picked=p;x=px;y=py;break;}
        }
    check(picked>=0,"off-centre GPU city frame contains a selectable file building");
    if(picked>=0) {
        app.OnMouseMove(x,y); render(L"city-before-pivot.png");
        const auto before=pixels;
        float beforeMatrix[16];memcpy(beforeMatrix,app.city.viewProj,sizeof(beforeMatrix));
        double anchor[3]{}; const bool hit=app.city.HitPoint(x,y,anchor);
        float beforeX=0,beforeY=0;app.city.Project(anchor[0],anchor[1],anchor[2],beforeX,beforeY);
        const int beforePick=app.city.Pick(x,y);
        app.OnMouseDown(x,y,false); render(L"city-after-pivot.png");
        size_t pivotPixels=0;for(size_t i=0;i<pixels.size();i+=4)if(memcmp(pixels.data()+i,before.data()+i,4))++pivotPixels;
        std::printf("Pivot changed pixels %zu\n",pivotPixels);
        check(memcmp(beforeMatrix,app.city.viewProj,sizeof(beforeMatrix))==0 && pivotPixels<=2,
              "off-centre mouse-down keeps the exact camera matrix and rendered scene (at most two tie pixels)");
        float afterX=0,afterY=0;app.city.Project(anchor[0],anchor[1],anchor[2],afterX,afterY);
        check(hit && std::hypot(afterX-beforeX,afterY-beforeY)<0.15 && app.city.Pick(x,y)==beforePick,"rendered orbit start preserves cursor projection and selected building");
        app.OnMouseMove(x+35,y+18); render(L"city-after-orbit.png");
        app.city.Project(anchor[0],anchor[1],anchor[2],afterX,afterY);
        size_t changed=0;for(size_t i=0;i<pixels.size();i+=4)if(memcmp(pixels.data()+i,before.data()+i,4))++changed;
        std::printf("GPU orbit changed %zu pixels; anchor drift %.6f px\n",changed,std::hypot(afterX-beforeX,afterY-beforeY));
        check(changed>100 && std::isfinite(app.city.yaw) && std::isfinite(app.city.pitch) && std::hypot(afterX-beforeX,afterY-beforeY)<0.2,"actual GPU orbit changes scene while retaining stable cursor anchor");
        app.OnMouseUp(x+35,y+18);
    }
    check([] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }() && !IsWindowVisible(app.hwnd),"GPU verification remains hidden and never becomes the foreground program");
    app.beforePresent=nullptr;g_app=nullptr;DestroyWindow(app.hwnd);CoUninitialize();
    std::printf("%d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
