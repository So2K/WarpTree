// Writes a symbolised stack to crash.txt beside the program (or in %LOCALAPPDATA%\WarpTree) on an unhandled exception.
#include "common.h"
#include <dbghelp.h>
#include <cstdio>
#include <exception>

static LONG WINAPI OnCrash(EXCEPTION_POINTERS* ep) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p = path;
    p = p.substr(0, p.find_last_of(L'\\') + 1) + L"crash.txt";
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"w");
    if (!f) {  // the program folder may be closed for writing
        wchar_t local[MAX_PATH];
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return EXCEPTION_CONTINUE_SEARCH;
        p = std::wstring(local) + L"\\WarpTree"; CreateDirectoryW(p.c_str(), nullptr);
        _wfopen_s(&f, (p + L"\\crash.txt").c_str(), L"w");
    }
    if (!f) return EXCEPTION_CONTINUE_SEARCH;
    HANDLE proc = GetCurrentProcess(), th = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, nullptr, TRUE);
    fprintf(f, "WarpTree " WT_VERSION "\n");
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
        else {  // the shipped program has no symbols: module + offset finds the line in the kept .pdb
            HMODULE mod = nullptr; wchar_t file[MAX_PATH] = L"?";
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)sf.AddrPC.Offset, &mod)) GetModuleFileNameW(mod, file, MAX_PATH);
            const wchar_t* base = wcsrchr(file, L'\\');
            fprintf(f, "%2d %s  %ls+0x%llx\n", i, name, base ? base + 1 : file, (unsigned long long)(sf.AddrPC.Offset - (DWORD64)mod));
        }
    }
    fclose(f);
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashHandler() {
    SetUnhandledExceptionFilter(OnCrash);
    std::set_terminate([] { RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr); });  // also leaves a report
}
