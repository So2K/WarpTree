// Console benchmark: WarpTree.exe --bench D: [--walk] [--threads N] [--top 10]
#include "model.h"
#include <cstdio>
#include <psapi.h>
#include <winioctl.h>

static std::wstring g_outFile;
static void Out(const std::wstring& s) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    bool own = false;
    if (!g_outFile.empty()) { h = CreateFileW(g_outFile.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr); own = true; }
    if (!h || h == INVALID_HANDLE_VALUE) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
    DWORD w; WriteFile(h, u.data(), (DWORD)u.size(), &w, nullptr);
    if (own) CloseHandle(h);
}

std::shared_ptr<VolScan> ScanTarget(const std::wstring& target, bool forceWalk, std::atomic<uint64_t>* prog, std::wstring* note, unsigned threads = 0, const std::atomic<bool>* cancel = nullptr);

int RunBench(int argc, wchar_t** argv) {
    std::wstring target = L"C:";
    bool walk = false; int top = 10; unsigned threads = 0;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--bench" && i + 1 < argc) target = argv[++i];
        else if (a == L"--walk") walk = true;
        else if (a == L"--mftonly") {
            std::wstring t = argv[i + 1 < argc ? i + 1 : i];
            for (int k = 1; k < argc; k++) if (std::wstring(argv[k]) == L"--bench" && k + 1 < argc) t = argv[k + 1];
            VolScan vs; std::wstring err; std::atomic<uint64_t> pr{0};
            for (int k = 1; k < argc; k++) if (std::wstring(argv[k]) == L"--out" && k + 1 < argc) g_outFile = argv[k + 1];
            bool ok = ScanVolumeMft(t[0], vs, &pr, err);
            Out(std::wstring(L"mftonly ") + t + (ok ? L" ok " : L" FAIL ") + err + L" records " + std::to_wstring(vs.nodes.size()) + L"\n");
            return ok ? 0 : 2;
        }
        else if (a == L"--probe" && i + 1 < argc) {
            std::wstring t = argv[++i];
            for (int k = 1; k < argc; k++) if (std::wstring(argv[k]) == L"--out" && k + 1 < argc) g_outFile = argv[k + 1];
            wchar_t vp[] = L"\\\\.\\X:"; vp[4] = t[0];
            {
                HANDLE hv = CreateFileW(vp, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                uint8_t ex[1024]; DWORD cb = 0;
                if (DeviceIoControl(hv, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, ex, sizeof(ex), &cb, nullptr)) {
                    auto* de = (VOLUME_DISK_EXTENTS*)ex;
                    for (DWORD k = 0; k < de->NumberOfDiskExtents; k++) {
                        auto& e = de->Extents[k];
                        wchar_t b[256]; swprintf_s(b, L"extent disk %lu start %lld len %lld\n", e.DiskNumber, e.StartingOffset.QuadPart, e.ExtentLength.QuadPart); Out(b);
                        wchar_t pd[64]; swprintf_s(pd, L"\\\\.\\PhysicalDrive%lu", e.DiskNumber);
                        HANDLE hp = CreateFileW(pd, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, nullptr);
                        if (hp == INVALID_HANDLE_VALUE) { swprintf_s(b, L"physical open fail %lu\n", GetLastError()); Out(b); continue; }
                        uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                        uint64_t offs[2] = {(uint64_t)e.StartingOffset.QuadPart, (uint64_t)e.StartingOffset.QuadPart + 786432ull * 4096};
                        for (uint64_t off : offs) {
                            LARGE_INTEGER li; li.QuadPart = (LONGLONG)off;
                            SetFilePointerEx(hp, li, nullptr, FILE_BEGIN);
                            DWORD got = 0; BOOL ok = ReadFile(hp, buf, 4096, &got, nullptr);
                            swprintf_s(b, L"physical off %llu ok %d got %lu err %lu sig3 %.4S sig0 %.4S\n", off, ok, got, ok ? 0 : GetLastError(), (char*)buf + 3, (char*)buf);
                            Out(b);
                        }
                        VirtualFree(buf, 0, MEM_RELEASE);
                        CloseHandle(hp);
                    }
                } else { wchar_t b[64]; swprintf_s(b, L"extents fail %lu\n", GetLastError()); Out(b); }
                CloseHandle(hv);
            }
            DWORD modes[4] = {FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED, FILE_FLAG_NO_BUFFERING, 0, FILE_FLAG_OVERLAPPED};
            DWORD access[2] = {GENERIC_READ, FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE};
            for (DWORD acc : access)
                for (DWORD md : modes) {
                    HANDLE h = CreateFileW(vp, acc, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, md, nullptr);
                    wchar_t b[256];
                    if (h == INVALID_HANDLE_VALUE) { swprintf_s(b, L"acc %08lX mode %08lX open fail %lu\n", acc, md, GetLastError()); Out(b); continue; }
                    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, 65536, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
                    uint64_t offs[3] = {0, 4096, 786432ull * 4096};
                    for (uint64_t off : offs) {
                        OVERLAPPED ov{}; ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
                        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                        DWORD got = 0;
                        BOOL ok = ReadFile(h, buf, 4096, (md & FILE_FLAG_OVERLAPPED) ? nullptr : &got, &ov);
                        DWORD e = GetLastError();
                        if (!ok && e == ERROR_IO_PENDING) { ok = GetOverlappedResult(h, &ov, &got, TRUE); e = GetLastError(); }
                        swprintf_s(b, L"acc %08lX mode %08lX off %llu ok %d got %lu err %lu sig %.4S\n", acc, md, off, ok, got, ok ? 0 : e, (char*)buf + (off == 0 ? 3 : 0));
                        Out(b);
                        CloseHandle(ov.hEvent);
                    }
                    VirtualFree(buf, 0, MEM_RELEASE);
                    CloseHandle(h);
                }
            return 0;
        }
        else if (a == L"--out" && i + 1 < argc) g_outFile = argv[++i];
        else if (a == L"--top" && i + 1 < argc) top = _wtoi(argv[++i]);
        else if (a == L"--threads" && i + 1 < argc) threads = (unsigned)_wtoi(argv[++i]);
    }
    std::atomic<uint64_t> prog{0};
    std::wstring note;
    SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
    double t0 = NowSec();
    auto s = ScanTarget(target, walk, &prog, &note, threads);
    double t1 = NowSec();
    if (!s) { Out(L"scan failed: " + note + L"\n"); return 1; }
    auto m = BuildModel({s});
    double t2 = NowSec();
    wchar_t b[512];
    swprintf_s(b, L"target %s method %s%s %s\nscan %.3f s  build %.3f s  total %.3f s\nrecords %llu live %llu  mft read %.1f MB\n",
               target.c_str(), s->mft ? L"MFT" : L"walk", s->viaDisk ? L" (via physical disk)" : L"", note.c_str(), t1 - t0, t2 - t1, t2 - t0,
               (unsigned long long)s->nodes.size(), (unsigned long long)m->liveNodes, s->bytesRead / 1048576.0);
    Out(b);
    swprintf_s(b, L"mft phase wall %.3f s, threads %u, io wait sum %.2f s, parse sum %.2f s, hard links %zu, skipped %.0f MB\n", s->readWall, s->threads, s->ioSec, s->parseSec, s->links, s->skippedBytes / 1048576.0);
    Out(b);
    const Node& r = m->n[m->vols[0].node];
    swprintf_s(b, L"root size %llu (%s) alloc %llu (%s) files %u folders %u\nvolume total %s free %s used %s\n",
               (unsigned long long)r.size, FormatSize(r.size).c_str(), (unsigned long long)r.alloc, FormatSize(r.alloc).c_str(),
               r.files, r.folders, FormatSize(s->total).c_str(), FormatSize(s->freeBytes).c_str(), FormatSize(s->total - s->freeBytes).c_str());
    Out(b);
    const uint32_t* k = m->Kids(m->vols[0].node);
    for (uint32_t j = 0; j < r.count && (int)j < top; j++) {
        const Node& c = m->n[k[j]];
        swprintf_s(b, L"  %-40.*s %12s %12s files %u\n", (int)c.nameLen, m->names.data() + c.nameOff, FormatSize(c.size).c_str(),
                   FormatSize(c.alloc).c_str(), c.files);
        Out(b);
    }
    for (int j = 0; j < top && j < (int)m->exts.size(); j++) {
        auto& e = m->exts[j];
        swprintf_s(b, L"  .%-10s %12s %10u\n", e.name.c_str(), FormatSize(e.alloc).c_str(), e.files);
        Out(b);
    }
    PROCESS_MEMORY_COUNTERS_EX pm{};
    typedef BOOL(WINAPI * GPMI)(HANDLE, PROCESS_MEMORY_COUNTERS*, DWORD);
    if (auto f = (GPMI)GetProcAddress(LoadLibraryW(L"psapi.dll"), "GetProcessMemoryInfo"))
        if (f(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof(pm))) {
            swprintf_s(b, L"peak working set %.0f MB\n", pm.PeakWorkingSetSize / 1048576.0);
            Out(b);
        }
    return 0;
}
