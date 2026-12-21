// Needs administrator rights (raw volume reads). Creates and deletes only its own folder.
// A scan must show files created a moment ago and must not show files deleted a moment ago.
// Usage: mft_fresh_tests.exe <folder on the drive to test> <result file>
#include "../src/common.h"
#include <cstdio>
#include <string_view>

static FILE* out = nullptr;
static int failures = 0;
static void Check(bool ok, const std::string& label) {
    std::fprintf(out, "%s %s\n", ok ? "PASS" : "FAIL", label.c_str());
    std::fflush(out);
    if (!ok) ++failures;
}
static int Seen(const VolScan& s, const std::wstring& prefix) {
    int count = 0;
    for (auto& n : s.nodes) {
        if ((n.flags & (NF_LIVE | NF_DIR)) != NF_LIVE || n.nameLen < prefix.size()) continue;
        if (std::wstring_view(s.names.data() + n.nameOff, prefix.size()) == prefix) count++;
    }
    return count;
}
int wmain(int argc, wchar_t** argv) {
    if (argc < 3 || _wfopen_s(&out, argv[2], L"w")) return 2;
    const std::wstring tag = L"wtfresh" + std::to_wstring(GetTickCount64()) + L"-";
    const std::wstring dir = std::wstring(argv[1]) + L"\\" + tag + L"dir";
    if (!CreateDirectoryW(dir.c_str(), nullptr)) { Check(false, "cannot create fixture folder"); std::fclose(out); return 2; }
    const int N = 3000;
    auto path = [&](int round, int i) { return dir + L"\\" + tag + std::to_wstring(round) + L"-" + std::to_wstring(i) + L".bin"; };
    for (int round = 0; round < 3; round++) {
        for (int i = 0; i < N; i++) {
            HANDLE f = CreateFileW(path(round, i).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        }
        for (int gone = 0; gone < 2; gone++) {
            if (gone) for (int i = 0; i < N; i++) DeleteFileW(path(round, i).c_str());
            VolScan s; std::wstring err; std::atomic<uint64_t> p{0};
            const double t0 = NowSec();
            const bool ok = ScanVolumeMft(argv[1][0], s, &p, err);
            const double t = NowSec() - t0;
            const int seen = ok ? Seen(s, tag) : -1;
            char b[200];
            std::snprintf(b, sizeof(b), "round %d, %s: first scan sees %d of %d files, %.2f s%s, flush %d %.3f s", round, gone ? "just deleted" : "just created", seen, gone ? 0 : N, t, s.viaDisk ? " (physical disk)" : "", (int)s.flushed, s.flushSec);
            Check(ok && seen == (gone ? 0 : N), b);
        }
    }
    Check(RemoveDirectoryW(dir.c_str()) != FALSE, "fixture folder removed");
    std::fclose(out);
    return failures ? 1 : 0;
}
