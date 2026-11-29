// Writes a symbolised stack to %LOCALAPPDATA%\WarpTree\crash.txt on an unhandled exception.
#include "common.h"
#include <dbghelp.h>
#include <cstdio>

static LONG WINAPI OnCrash(EXCEPTION_POINTERS* ep) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p = path;
    p = p.substr(0, p.find_last_of(L'\\') + 1) + L"crash.txt";
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"w");
    if (!f) return EXCEPTION_CONTINUE_SEARCH;
    HANDLE proc = GetCurrentProcess(), th = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    fprintf(f, "exception 0x%08lX at %p\n", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = ctx.Rip; sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 40; i++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, th, &sf, &ctx, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) break;
        char buf[sizeof(SYMBOL_INFO) + 512] = {};
        auto* si = (SYMBOL_INFO*)buf; si->SizeOfStruct = sizeof(SYMBOL_INFO); si->MaxNameLen = 511;
        DWORD64 d = 0; DWORD d2 = 0;
        IMAGEHLP_LINE64 ln{sizeof(ln)};
        const char* name = SymFromAddr(proc, sf.AddrPC.Offset, &d, si) ? si->Name : "?";
        if (SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &d2, &ln)) fprintf(f, "%2d %s  %s:%lu\n", i, name, ln.FileName, ln.LineNumber);
        else fprintf(f, "%2d %s  %p\n", i, name, (void*)sf.AddrPC.Offset);
    }
    fclose(f);
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashHandler() { SetUnhandledExceptionFilter(OnCrash); }
