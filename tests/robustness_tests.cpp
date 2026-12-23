// Damaged NTFS tables, hard links, giant folders and the updater's checks. No real volume is opened:
// the MFT reader gets a made-up disk in memory, first a good one, then thousands of damaged copies.
#include "../src/common.h"
#include <winioctl.h>
#include <psapi.h>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <filesystem>
#include <fstream>

static std::vector<uint8_t> disk;
static constexpr uint32_t Clus = 4096, Rec = 1024, Records = 256;
static HANDLE FakeCreate(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) { return CreateEventW(nullptr, TRUE, TRUE, nullptr); }
static BOOL FakeControl(HANDLE, DWORD code, LPVOID, DWORD, LPVOID out, DWORD, LPDWORD got, LPOVERLAPPED) {
    if (code != FSCTL_GET_NTFS_VOLUME_DATA) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
    auto& v = *(NTFS_VOLUME_DATA_BUFFER*)out; v = {};
    v.BytesPerSector = 512; v.BytesPerCluster = Clus; v.BytesPerFileRecordSegment = Rec;
    v.MftStartLcn.QuadPart = 4; v.MftValidDataLength.QuadPart = Records * Rec;
    *got = sizeof(v); return TRUE;
}
static BOOL FakeRead(HANDLE, LPVOID buf, DWORD len, LPDWORD, LPOVERLAPPED ov) {
    const uint64_t at = ov->Offset | (uint64_t)ov->OffsetHigh << 32;
    if (at > disk.size() || len > disk.size() - at) { SetLastError(ERROR_HANDLE_EOF); return FALSE; }
    memcpy(buf, disk.data() + at, len); ov->InternalHigh = len; SetEvent(ov->hEvent); return TRUE;
}
static BOOL FakeResult(HANDLE, LPOVERLAPPED ov, LPDWORD got, BOOL) { *got = (DWORD)ov->InternalHigh; return TRUE; }
#undef CreateFileW
#define CreateFileW FakeCreate
#define DeviceIoControl FakeControl
#define ReadFile FakeRead
#define GetOverlappedResult FakeResult
#define VirtualAlloc(at, size, how, rights) calloc(1, size)  // ordinary memory: the address sanitizer sees its ends
#define VirtualFree(p, size, how) free(p)
#include "../src/scan_mft.cpp"
#undef CreateFileW
#undef DeviceIoControl
#undef ReadFile
#undef GetOverlappedResult
#undef VirtualAlloc
#undef VirtualFree
#include "../src/model.h"

static int checks = 0, failures = 0;
static void Check(bool good, const char* label) { ++checks; if (!good) ++failures; std::printf("%s %s\n", good ? "PASS" : "FAIL", label); std::fflush(stdout); }
template <class T> static void put(uint8_t* p, T v) { memcpy(p, &v, sizeof v); }

struct Rb {  // one file record
    uint8_t b[Rec] = {}; uint32_t at = 0x38;
    Rb(uint16_t flags, uint64_t base = 0) { memcpy(b, "FILE", 4); put<uint16_t>(b + 4, 0x30); put<uint16_t>(b + 6, 3); put<uint16_t>(b + 0x14, 0x38); put(b + 0x16, flags); put(b + 0x20, base); }
    uint8_t* Attr(uint32_t type, uint32_t len, bool nonres) { uint8_t* a = b + at; len = (len + 7) & ~7u; put(a, type); put(a + 4, len); a[8] = nonres; at += len; return a; }
    void Std() { uint8_t* a = Attr(0x10, 24 + 48, false); put<uint32_t>(a + 16, 48); put<uint16_t>(a + 20, 24); put<uint64_t>(a + 32, 133000000000000000ull); }
    void Name(uint64_t parent, const std::wstring& n) {
        const uint32_t v = 66 + (uint32_t)n.size() * 2; uint8_t* a = Attr(0x30, 24 + v, false);
        put(a + 16, v); put<uint16_t>(a + 20, 24); put(a + 24, parent); a[24 + 64] = (uint8_t)n.size(); a[24 + 65] = 1; memcpy(a + 24 + 66, n.data(), n.size() * 2);
    }
    void Runs(uint32_t type, uint64_t size, std::initializer_list<uint8_t> runs) {
        uint8_t* a = Attr(type, 0x40 + (uint32_t)runs.size() + 1, true); put<uint16_t>(a + 32, 0x40); put(a + 40, (size + Clus - 1) / Clus * Clus); put(a + 48, size); put(a + 56, size);
        std::copy(runs.begin(), runs.end(), a + 0x40);
    }
    void Small(uint32_t type, const void* d, uint32_t n) { uint8_t* a = Attr(type, 24 + n, false); put(a + 16, n); put<uint16_t>(a + 20, 24); memcpy(a + 24, d, n); }
};
static size_t RecordAt(uint32_t r) { return r < 128 ? 4 * Clus + r * Rec : 60 * Clus + (r - 128) * Rec; }  // two pieces
static void Store(uint32_t r, Rb& x) {
    put<uint32_t>(x.b + x.at, 0xFFFFFFFF); put<uint32_t>(x.b + 0x18, x.at + 8);
    put<uint16_t>(x.b + 0x30, 7);
    for (int i = 0; i < 2; i++) { memcpy(x.b + 0x32 + i * 2, x.b + 510 + i * 512, 2); put<uint16_t>(x.b + 510 + i * 512, 7); }
    memcpy(disk.data() + RecordAt(r), x.b, Rec);
}
static void MakeDisk() {
    disk.assign(128 * Clus, 0);
    { Rb m(1); m.Std(); m.Name(5, L"$MFT"); 
      uint8_t list[64] = {}; put<uint32_t>(list, 0x80); put<uint16_t>(list + 4, 32); put<uint32_t>(list + 32, 0x80); put<uint16_t>(list + 36, 32); put<uint64_t>(list + 40, 32); put<uint64_t>(list + 48, 15);
      m.Small(0x20, list, 64); m.Runs(0x80, Records * Rec, {0x11, 32, 4});
      uint8_t bits[Records / 8]; memset(bits, 0xFF, sizeof bits); m.Small(0xB0, bits, sizeof bits); Store(0, m); }
    { Rb x(1, 0); put<uint64_t>(x.b + 0x20, 1ull << 48); uint8_t* a = x.b + x.at; x.Runs(0x80, 0, {0x11, 32, 60}); put<uint64_t>(a + 16, 32); Store(15, x); }
    { Rb r(3); r.Std(); r.Name(5, L"."); Store(5, r); }
    for (uint32_t i = 24; i < Records; i++) {
        const bool dir = i % 8 == 0; Rb f(dir ? 3 : 1); f.Std();
        f.Name(i < 40 ? 5 : (i / 8 - 1) / 2 * 8 >= 24 ? (i / 8 - 1) / 2 * 8 : 24, (dir ? L"folder " : L"file ") + std::to_wstring(i) + (dir ? L"" : L".bin"));
        if (i % 8 == 3) f.Name(24, L"second name of " + std::to_wstring(i));
        if (!dir) { if (i % 2) f.Runs(0x80, 100000 + i, {0x21, 25, 0x10, 0x02}); else f.Small(0x80, "hello", 5); }
        Store(i, f);
    }
}
static size_t Use(bool& ok) {  // read, build, then walk everything the program walks
    auto s = std::make_shared<VolScan>(); std::wstring err; std::atomic<uint64_t> p{0};
    ok = ScanVolumeMft(L'Z', *s, &p, err);
    if (!ok) return 0;
    s->root = L"Z:\\"; std::vector<std::shared_ptr<VolScan>> v{std::move(s)};
    auto m = BuildModel(std::move(v));
    size_t sum = 0;
    for (uint32_t i = 0; i < m->n.size(); i++) if (m->Live(i)) { sum += m->Path(i).size(); m->VolumeOf(i); m->Dominant(i); }
    auto again = ExtractScan(*m, 0);
    if (m->n.size() > 40) m->Remove(m->Kids(m->vols[0].node)[0]);
    return sum + (again ? again->nodes.size() : 0);
}
static std::atomic<double> beat{0};
static size_t Private() { PROCESS_MEMORY_COUNTERS_EX c{sizeof(c)}; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&c, sizeof(c)); return c.PrivateUsage; }

int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const int rounds = argc > 1 ? _wtoi(argv[1]) : 6000;
    beat = NowSec();
    std::thread([] { for (;;) { Sleep(500); if (NowSec() - beat > 30) { std::printf("FAIL a damaged disk made the reader hang\n"); std::fflush(stdout); TerminateProcess(GetCurrentProcess(), 3); } } }).detach();
    _putenv("WT_MFT_THREADS=2");
    bool ok = false;
    MakeDisk();
    { VolScan s; std::wstring err; std::atomic<uint64_t> p{0}; const bool good = ScanVolumeMft(L'Z', s, &p, err);
      size_t live = 0; for (auto& n : s.nodes) live += (n.flags & NF_LIVE) != 0;
      std::printf("live %zu links %zu %ls\n", live, s.links, err.c_str());
      Check(good && s.links == 29 && live == (Records - 24) + 29 + 2, "the made-up disk is read whole, both pieces of its table and every hard link"); }
    Check(Use(ok) > 1000 && ok, "its tree is built");
    {   // two folders inside each other
        auto s = std::make_shared<VolScan>(); s->root = L"Z:\\"; s->names.assign(8, L'a');
        for (uint32_t parent : {NONE, 2u, 1u, 0u}) { Node n{}; n.parent = parent; n.nameLen = 1; n.flags = NF_LIVE | NF_DIR; s->nodes.push_back(n); }
        auto m = BuildModel({s}); size_t live = 0;
        for (uint32_t i = 0; i < m->n.size(); i++) if (m->Live(i)) { live++; m->Path(i); }
        Check(live == 3 && m->liveNodes == 3, "folders that only lead to each other are left out instead of hanging the program");
    }
    std::mt19937 rng(argc > 2 ? _wtoi(argv[2]) : 12345); int read = 0, refused = 0; size_t held = 0;
    static const uint64_t nasty[] = {0, 1, 0x7F, 0x80, 0xFF, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFF0, 0xFFFFFFFF, ~0ull, 1ull << 40, 1ull << 63};
    for (int r = 0; r < rounds; r++) {
        beat = NowSec(); MakeDisk();
        for (int k = 1 + rng() % (r % 3 == 0 ? 400 : 12); k--;) {
            const uint32_t rec = rng() % 4 == 0 ? (rng() % 2 ? 0 : 15) : rng() % Records;
            const size_t base = RecordAt(rec), at = base + (rng() % 8 == 0 ? rng() % (Rec - 8) : 0x10 + rng() % 0x1D0);
            const int n = 1 << rng() % 4; const uint64_t v = rng() % 2 ? nasty[rng() % std::size(nasty)] : ((uint64_t)rng() << 32 | rng());
            memcpy(disk.data() + at, &v, n);
        }
        Use(ok); (ok ? read : refused)++;
        if (r == 200) held = Private(); else if (r == rounds - 1) std::printf("private memory after 200 rounds %zu MB, at the end %zu MB\n", held >> 20, Private() >> 20);
    }
    std::printf("%d damaged disks: %d read, %d refused\n", rounds, read, refused);
    Check(read > rounds / 4 && refused > 0, "thousands of damaged disks neither crash nor hang the program");

    // real files in an own temporary folder
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / (L"warptree-robust-" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(dir / L"a"); fs::create_directories(dir / L"b");
    std::ofstream(dir / L"a" / L"one.bin", std::ios::binary) << std::string(300000, 'x');
    const bool linked = CreateHardLinkW((dir / L"b" / L"two.bin").c_str(), (dir / L"a" / L"one.bin").c_str(), nullptr) != FALSE;
    { VolScan s; const bool walked = ScanWalk(dir.wstring(), s, nullptr, 3); uint64_t size = 0, alloc = 0; size_t names = 0;
      for (auto& n : s.nodes) if (!(n.flags & NF_DIR)) { size += n.size; alloc += n.alloc; names++; }
      Check(linked && walked && names == 2 && size == 600000 && alloc >= 300000 && alloc < 330000, "without administrator rights a hard link shows its size but takes its space once"); }
    for (int i = 0; i < 300; i++) std::ofstream(dir / L"b" / std::to_wstring(i));
    { VolScan s; std::atomic<uint64_t> seen{0};
      Check(!ScanWalk(dir.wstring(), s, &seen, 2, nullptr, 100) && seen > 100 && s.nodes.empty(), "a folder with too many files is given up early");
      Check(ScanWalk(dir.wstring(), s, nullptr, 2, nullptr, 10000) && s.nodes.size() == 305, "a folder within the limit is read whole");
      VolScan none; Check(!ScanWalk((dir / L"missing").wstring(), none, nullptr, 2), "a folder that cannot be opened is reported instead of shown as empty"); }

    // updater
    const std::string sha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    auto json = [&](const std::string& tag, const std::string& digest) {
        return "{\"tag_name\":\"" + tag + "\",\"assets\":[{\"name\":\"z.zip\",\"digest\":\"sha256:" + std::string(64, '1') + "\",\"browser_download_url\":\"https://github.com/x/z.zip\"},"
               "{\"name\":\"s\",\"digest\":" + digest + ",\"browser_download_url\":\"https://github.com/x/W-Setup-x64.exe\"}]}"; };
    UpdateInfo u;
    Check(ParseRelease(json("v1.2.0", "\"sha256:" + sha + "\""), "1.1.9", u) && u.version == L"1.2.0" && u.url.ends_with(L"-Setup-x64.exe") && u.sha256 == std::wstring(sha.begin(), sha.end()), "a newer release gives the installer and its own hash");
    Check(!ParseRelease(json("v1.2.0", "\"sha256:" + sha + "\""), "1.2.0", u) && !ParseRelease(json("v1.2.0", "\"sha256:" + sha + "\""), "1.10.0", u), "the same or an older release is no update");
    Check(!ParseRelease(json("v1.2.0", "null"), "1.0.0", u), "a release without a hash is refused, the hash of another file is not taken");
    Check(!ParseRelease(json("v9..\\\\..\\\\x", "\"sha256:" + sha + "\""), "1.0.0", u) && !ParseRelease("", "1.0.0", u) && !ParseRelease("{\"tag_name\":", "1.0.0", u), "broken answers are refused");
    { std::ofstream(dir / L"abc", std::ios::binary) << "abc"; const std::wstring p = (dir / L"abc").wstring();
      HANDLE h = OpenVerified(p, std::wstring(sha.begin(), sha.end()));
      const bool held = h != INVALID_HANDLE_VALUE, locked = !DeleteFileW(p.c_str()) && CreateFileW(p.c_str(), GENERIC_WRITE, 7, nullptr, OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE;
      if (held) CloseHandle(h);
      Check(held && locked, "the right file passes and cannot be swapped while the installer starts");
      Check(OpenVerified(p, std::wstring(64, L'0')) == INVALID_HANDLE_VALUE, "a file with another hash is refused"); }
    std::error_code ec; fs::remove_all(dir, ec);
    std::printf("%d checks, %d failures\n", checks, failures); std::fflush(stdout);
    _exit(failures ? 1 : 0);
}
