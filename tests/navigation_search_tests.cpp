#include "../src/views.h"
static int confirmations = 0;
static int WINAPI ConfirmTest(HWND, LPCWSTR, LPCWSTR, UINT) { ++confirmations; return IDYES; }
#define MessageBoxW ConfirmTest
#define main InactiveSelectionTests
#include "selection_tests.cpp"
#undef main
#undef MessageBoxW

static LRESULT CALLBACK AddressFixtureProc(HWND h,UINT message,WPARAM w,LPARAM l) {
    if(message==WM_CTLCOLOREDIT)return WndProc(h,message,w,l);
    return DefWindowProcW(h,message,w,l);
}
static void NativeAddress() {
    wchar_t name[96];swprintf_s(name,L"WarpTreeAddress-%lu",GetCurrentProcessId());
    HDESK desktop=CreateDesktopW(name,nullptr,nullptr,0,GENERIC_ALL,nullptr);
    bool painted=false,privateOnly=false;
    App* original=g_app;
    std::thread worker([&]{
        HDESK prior=GetThreadDesktop(GetCurrentThreadId());
        if(!desktop || !SetThreadDesktop(desktop))return;
        App address;address.testRun=true;address.model=Fixture();address.rcMap=RC(0,0,700,100);g_app=&address;
        WNDCLASSW wc{};wc.lpfnWndProc=AddressFixtureProc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"WarpTreeAddressFixture";RegisterClassW(&wc);
        address.hwnd=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW,wc.lpszClassName,L"Private native address",WS_POPUP|WS_VISIBLE|WS_CLIPCHILDREN,0,0,700,100,nullptr,nullptr,wc.hInstance,nullptr);
        address.sel=address.FindByPath(L"X:\\ShowcaseTakes\\dou\\take.mp4");address.EditPath();
        RECT area{};GetClientRect(address.pathEdit,&area);
        BITMAPINFO bitmap{};bitmap.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bitmap.bmiHeader.biWidth=area.right;bitmap.bmiHeader.biHeight=-area.bottom;
        bitmap.bmiHeader.biPlanes=1;bitmap.bmiHeader.biBitCount=32;bitmap.bmiHeader.biCompression=BI_RGB;
        HDC memory=CreateCompatibleDC(nullptr);void* pixels=nullptr;HBITMAP image=CreateDIBSection(memory,&bitmap,DIB_RGB_COLORS,&pixels,nullptr,0);
        HGDIOBJ before=SelectObject(memory,image);
        SendMessageW(address.pathEdit,WM_PRINTCLIENT,(WPARAM)memory,PRF_CLIENT|PRF_ERASEBKGND);GdiFlush();
        size_t dark=0,light=0,total=(size_t)area.right*area.bottom;
        for(size_t i=0;i<total;++i){uint32_t c=((uint32_t*)pixels)[i]&0xFFFFFF;if(c==0x14171D)++dark;if(c==0xE7EAF0)++light;}
        painted=area.right>200 && area.bottom>=16 && dark>total/2 && light>0;
        privateOnly=GetThreadDesktop(GetCurrentThreadId())==desktop;
        std::printf("Private native address %ld x %ld, dark %zu, text pixels %zu\n",area.right,area.bottom,dark,light);
        SelectObject(memory,before);DeleteObject(image);DeleteDC(memory);
        DestroyWindow(address.hwnd);if(address.pathFont)DeleteObject(address.pathFont);
        UnregisterClassW(wc.lpszClassName,wc.hInstance);SetThreadDesktop(prior);
    });
    worker.join();g_app=original;if(desktop)CloseDesktop(desktop);
    Check(painted && privateOnly,"actual address control paints readable text in the dark palette on a private desktop without switching user input");
}

static void LargeSearch() {
    auto scan=std::make_shared<VolScan>();scan->root=L"X:\\";
    const unsigned count=1000000;
    scan->nodes.reserve(count+1);scan->names.reserve(count*18);
    auto add=[&](std::wstring name,bool directory,uint32_t parent) {
        Node n{};n.parent=parent;n.ext=NONE;n.flags=NF_LIVE|(directory?NF_DIR:0);
        n.nameOff=(uint32_t)scan->names.size();n.nameLen=(uint16_t)name.size();
        scan->names.insert(scan->names.end(),name.begin(),name.end());
        n.size=n.alloc=directory?0:4096;scan->nodes.push_back(n);
    };
    add(L"X:",true,NONE);scan->nodes[0].flags|=NF_VOLROOT;
    for(unsigned i=0;i<count;++i)add((i%10000==0?L"target_folder_":L"file_")+std::to_wstring(i),i%10000==0,0);
    auto model=BuildModel({scan});auto items=SortedFiles(*model);std::vector<uint64_t> masks;
    BuildMasks(*model,items,masks);std::atomic<uint64_t> generation{1};std::vector<uint32_t> results;
    auto query=ParseQuery(*model,L"TARGET FOLDER");
    double elapsed=0;
    for(int run=0;run<5;++run){const double start=NowSec();RunSearch(*model,items.data(),items.size(),query,generation,1,results,masks.data());elapsed+=NowSec()-start;}
    Check(items.size()==count && results.size()==100 && std::all_of(results.begin(),results.end(),[&](uint32_t i){return model->IsDir(i);}),
          "mixed million-entry index finds all exact folder matches case-insensitively");
    std::printf("Search benchmark: %zu indexed items, 5 warm searches, mean %.3f ms (synthetic in-memory fixture)\n",items.size(),elapsed*200);
}

int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HWND foreground = GetForegroundWindow();
    App app; app.testRun = true; app.demoMode = true; g_app = &app;
    app.hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"Navigation fixture", WS_OVERLAPPED,
                               -32000, -32000, 1100, 700, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    app.rcList = app.rcLeft = RC(0,0,420,300); app.rcMap = RC(430,0,1100,650);
    app.model = Fixture(); app.expanded.assign(app.model->n.size(), 1); app.BuildRows();
    const uint32_t first = app.rows[2].node, last = app.rows[5].node;
    app.SelectRange(2, false); app.SelectRange(5, true);
    Check(app.picked.size() == 4 && app.picked.contains(first) && app.picked.contains(last), "Shift extends a contiguous tree range from the original anchor");
    app.SelectRange(3, true); Check(app.picked.size() == 2 && app.selectionAnchor == first, "moving back shrinks the range without losing its anchor");
    app.SelectRange(3,false,true);Check(app.picked.size()==1 && !app.picked.contains(app.rows[3].node),"Ctrl click deselects an item without leaving a stale highlight");
    app.SelectRange(2,false);app.SelectRange(3,true);
    testShift = true; app.OnKey(VK_DOWN); testShift = false;
    Check(app.picked.size() == 3, "Shift plus Down extends selection through the real keyboard handler");
    app.SelectRange(2, false); testShift = true;
    const float y = app.rcList.top + app.HdrH() + (5-app.treeTop+.5f)*app.RowH();
    app.OnMouseDown(300, y, false); app.OnMouseUp(300,y); testShift = false;
    Check(app.picked.size() == 4, "Shift click uses the range selection through real mouse handlers and capture callback");
    auto roots = app.SelectionRoots(); Check(roots.size() == 4, "unrelated selected files remain separate operation targets");
    const uint32_t folder = app.FindByPath(L"X:\\ShowcaseTakes\\dou");
    const uint32_t file = app.FindByPath(L"X:\\ShowcaseTakes\\dou\\take.mp4");
    app.picked = {folder,file}; Check(app.SelectionRoots() == std::vector<uint32_t>{folder}, "selected parent covers its child only once");
    app.allFiles = SortedFiles(*app.model); app.leftTab = 1; app.filter = L"dou"; app.ApplyFilterSync();
    Check(app.fileRows == std::vector<uint32_t>{folder} && app.model->n[folder].alloc == 6000, "folder name search returns the folder with its precomputed weight");
    app.filter = L"*.mp4"; app.ApplyFilterSync();
    Check(app.fileRows == std::vector<uint32_t>{file} && app.model->n[file].alloc == 4000, "extension search returns the file and its size without touching disk");
    app.filter.clear(); app.ApplyFilterSync(); app.picked.clear();
    app.SelectRange(0,false); app.SelectRange(3,true); Check(app.picked.size() == 4, "Shift range also applies to mixed file and folder search results");
    app.NavigatePath(L"  \"X:/ShowcaseTakes/dou/take.mp4\"  ");
    Check(app.sel == file && app.picked.empty(), "quoted pasted path resolves the exact indexed file and clears the old range");
    app.DrawCrumb(file); wchar_t text[256]{}; GetWindowTextW(app.pathEdit,text,256);
    Check(std::wstring(text) == L"X:\\ShowcaseTakes\\dou\\take.mp4", "editable address control contains a complete copyable path");
    app.EditPath(); DWORD start=0,end=0; SendMessageW(app.pathEdit,EM_GETSEL,(WPARAM)&start,(LPARAM)&end);
    Check(start == 0 && end == wcslen(text), "address editing selects the whole path for replacement");
    const auto generation = app.navigationGeneration;
    app.OnPathCheck(new PathCheck{L"X:\\missing", FILE_ATTRIBUTE_DIRECTORY, generation-1});
    Check(app.jobs.empty() && app.sel == file, "stale asynchronous path validation cannot replace the current location");
    app.OnPathCheck(new PathCheck{L"X:\\missing", INVALID_FILE_ATTRIBUTES, generation});
    Check(app.jobs.empty() && app.sel == file, "invalid path preserves the current model and selection");

    wchar_t temporary[MAX_PATH]; GetTempPathW(MAX_PATH, temporary);
    const std::wstring directory = std::wstring(temporary)+L"warptree-batch-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
    CreateDirectoryW(directory.c_str(), nullptr);
    for(auto name : {L"one.bin",L"two.bin"}) { HANDLE h=CreateFileW((directory+L"\\"+name).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr); if(h==INVALID_HANDLE_VALUE)return 2; CloseHandle(h); }
    VolScan scan; scan.root=directory; ScanWalk(directory,scan,nullptr,1);
    app.StopSearch(); app.model=BuildModel({std::make_shared<VolScan>(std::move(scan))}); app.picked.clear();
    app.expanded.assign(app.model->n.size(),1); app.BuildRows(); app.leftTab=0;
    const uint32_t one=app.FindByPath(directory+L"\\one.bin"), two=app.FindByPath(directory+L"\\two.bin");
    app.picked={one,two};app.sel=one;app.demoMode=false;app.delTestRoot=directory;
    app.allFiles.clear();app.fileRows.clear();app.DeleteSelection(true);
    const double until=NowSec()+10;
    while((app.pendingDeletes || !app.deleteQueue.empty()) && NowSec()<until) {
        MSG msg;while(PeekMessageW(&msg,app.hwnd,WM_DELDONE,WM_DELDONE,PM_REMOVE))app.OnDeleteDone((DelResult*)msg.lParam);
        app.BackgroundTick();Sleep(1);
    }
    Check(confirmations == 1 && !app.pendingDeletes && app.deleteQueue.empty(), "a selected batch uses one confirmation and bounded sequential workers");
    Check(GetFileAttributesW((directory+L"\\one.bin").c_str())==INVALID_FILE_ATTRIBUTES && GetFileAttributesW((directory+L"\\two.bin").c_str())==INVALID_FILE_ATTRIBUTES,
          "the batch deletes only both explicitly selected generated files");
    Check(RemoveDirectoryW(directory.c_str()) != FALSE, "only the empty owned test directory remains for cleanup");
    KillTimer(app.hwnd,3);DestroyWindow(app.hwnd);if(app.pathFont)DeleteObject(app.pathFont);g_app=nullptr;
    NativeAddress();LargeSearch();
    Check([] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }(), "navigation/search/group and private-desktop tests leave user foreground unchanged");
    CoUninitialize();std::printf("%d checks, %d failures\n",checks,failures);return failures?1:0;
}
