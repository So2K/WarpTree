#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <thread>
#include <cstdio>

static bool releasing = false, notifiedDuringRelease = false;
static LRESULT CALLBACK CaptureProc(HWND h, UINT message, WPARAM w, LPARAM l) {
    if(message==WM_CAPTURECHANGED){notifiedDuringRelease=releasing;return 0;}
    return DefWindowProcW(h,message,w,l);
}
int main() {
    const HWND foreground=GetForegroundWindow();
    wchar_t name[96];swprintf_s(name,L"WarpTreeCaptureOrder-%lu",GetCurrentProcessId());
    HDESK desktop=CreateDesktopW(name,nullptr,nullptr,0,GENERIC_ALL,nullptr);
    if(!desktop){std::printf("FAIL private desktop creation error=%lu\n",GetLastError());return 2;}
    bool captured=false,released=false,hidden=false,threadReady=false;
    std::thread worker([&] {
        HDESK original=GetThreadDesktop(GetCurrentThreadId());
        if(!SetThreadDesktop(desktop))return;
        threadReady=true;
        WNDCLASSW wc{};wc.lpfnWndProc=CaptureProc;wc.hInstance=GetModuleHandleW(nullptr);wc.lpszClassName=L"WarpTreeCaptureOrderFixture";
        RegisterClassW(&wc);
        HWND window=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,wc.lpszClassName,L"Private capture contract",WS_POPUP,0,0,10,10,nullptr,nullptr,wc.hInstance,nullptr);
        if(window) {
            hidden=!IsWindowVisible(window);
            SetCapture(window);captured=GetCapture()==window;
            releasing=true;released=ReleaseCapture()!=FALSE;releasing=false;
            DestroyWindow(window);
        }
        UnregisterClassW(wc.lpszClassName,wc.hInstance);
        SetThreadDesktop(original);
    });
    worker.join();CloseDesktop(desktop);
    const bool focus=[] { DWORD p = 0; GetWindowThreadProcessId(GetForegroundWindow(), &p); return p != GetCurrentProcessId(); }();
    std::printf("%s native SetCapture on an unshown private-desktop window\n",threadReady&&captured&&hidden?"PASS":"FAIL");
    std::printf("%s ReleaseCapture synchronously dispatches WM_CAPTURECHANGED before returning\n",released&&notifiedDuringRelease?"PASS":"FAIL");
    std::printf("%s input desktop foreground remained unchanged without SwitchDesktop or generated input\n",focus?"PASS":"FAIL");
    return threadReady&&captured&&hidden&&released&&notifiedDuringRelease&&focus?0:1;
}
