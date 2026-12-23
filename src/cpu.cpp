// Compiled without AVX2 (see build.bat) and run before everything else: the rest of the program needs these
// instructions, and without this check it would vanish silently on an old processor.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#pragma warning(disable : 4073)
#pragma init_seg(lib)
static struct CpuCheck {
    CpuCheck() {
        if (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) return;
        MessageBoxW(nullptr, L"WarpTree needs a processor with AVX2 (Intel 2013+, AMD 2015+).\n\n"
                             L"WarpTree \x043D\x0443\x0436\x0435\x043D \x043F\x0440\x043E\x0446\x0435\x0441\x0441\x043E\x0440 \x0441 AVX2.", L"WarpTree", MB_ICONERROR);
        ExitProcess(1);
    }
} cpuCheck;
