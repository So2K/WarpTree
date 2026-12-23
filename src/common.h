#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <vector>
#include <string>
#include <atomic>
#include <thread>
#include <mutex>
#include <functional>
#include <algorithm>
#include <exception>

// Node flags
enum : uint16_t {
    NF_DIR = 1,
    NF_LIVE = 2,
    NF_DELETED = 4,
    NF_HIDDEN = 8,
    NF_SYSTEM = 16,
    NF_COMPRESSED = 32,
    NF_REPARSE = 64,
    NF_VOLROOT = 128,
    NF_READONLY = 256,
    NF_SPARSE = 512,
    NF_PENDING = 1024,   // being deleted
    NF_MOVED = 2048,     // size changed or just added: has to find its place in the Files list
};

static const uint32_t NONE = 0xFFFFFFFFu;

#define WT_VERSION "1.0.0"
#define WT_VERSION_W L"1.0.0"
#define WT_VERSION_RC 1,0,0,0

// 64-bit fields sit on 4-byte boundaries: copy them (+x.size) where a function would take a reference.
#pragma pack(push, 4)
struct Node {
    uint32_t parent;
    uint32_t first;    // index of first child in Model::kids
    uint32_t count;    // number of children
    uint32_t nameOff;  // offset into names pool (wchar_t)
    uint16_t nameLen;
    uint16_t flags;
    uint32_t ext;      // extension id (files), NONE for dirs
    uint64_t size;     // logical size (subtree for dirs)
    uint64_t alloc;    // allocated size (subtree for dirs)
    uint32_t mtime;    // unix seconds (max of subtree for dirs)
    uint32_t files;    // files in subtree (1 for a file)
    uint32_t folders;  // folders in subtree (excluding self)
};
#pragma pack(pop)
static_assert(sizeof(Node) == 52, "node size");

// Result of scanning one volume or folder.
struct VolScan {
    std::wstring root;        // "D:\" or "C:\Some\Folder"
    std::wstring label, fs;
    std::vector<Node> nodes;  // parent indices are local; children not built
    std::vector<wchar_t> names;
    uint32_t rootIdx = 0;
    bool mft = false;
    double seconds = 0;
    uint64_t total = 0, freeBytes = 0;
    uint64_t bytesRead = 0;
    double ioSec = 0, parseSec = 0, readWall = 0; unsigned threads = 0; size_t links = 0; bool viaDisk = false, flushed = false; double flushSec = 0; uint64_t skippedBytes = 0;
    std::wstring error;
};

inline uint32_t FileTimeToUnix(uint64_t ft) {
    if (ft < 116444736000000000ull) return 0;
    uint64_t s = (ft - 116444736000000000ull) / 10000000ull;
    return s > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)s;
}

inline double NowSec() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

// Run fn(i) for i in [0,n) across worker threads.
inline void ParallelFor(size_t n, const std::function<void(size_t)>& fn, unsigned threads = 0) {
    if (threads == 0) threads = std::max(1u, std::thread::hardware_concurrency());
#ifdef WT_ONE_THREAD  // fuzzing: thousands of runs a second, each the same every time
    threads = 1;
#endif
    if (n == 0) return;
    if (n == 1 || threads == 1) { for (size_t i = 0; i < n; i++) fn(i); return; }
    std::atomic<size_t> next{0};
    unsigned t = (unsigned)std::min<size_t>(threads, n);
    std::exception_ptr error;  // out of memory in a worker reaches the caller instead of ending the program
    std::mutex errorMu;
    auto work = [&] {
        try { size_t i; while ((i = next.fetch_add(1)) < n) fn(i); }
        catch (...) { next = n; std::lock_guard<std::mutex> lk(errorMu); if (!error) error = std::current_exception(); }
    };
    std::vector<std::thread> ws;
    ws.reserve(t);
    try { for (unsigned k = 1; k < t; k++) ws.emplace_back(work); } catch (...) {}  // fewer threads are fine too
    work();
    for (auto& w : ws) w.join();
    if (error) std::rethrow_exception(error);
}

struct UpdateInfo { std::wstring version, url, sha256; };
bool CheckForUpdate(UpdateInfo& info);
bool ParseRelease(const std::string& json, const char* current, UpdateInfo& info);
bool DownloadFile(const std::wstring& url, const std::wstring& path);
HANDLE OpenVerified(const std::wstring& path, const std::wstring& sha256);  // held open: nobody can change the file meanwhile

bool IsElevated();
bool ScanVolumeMft(wchar_t letter, VolScan& out, std::atomic<uint64_t>* progress, std::wstring& err, const std::atomic<bool>* cancel = nullptr);
bool ScanWalk(const std::wstring& root, VolScan& out, std::atomic<uint64_t>* progress, unsigned threads = 0, const std::atomic<bool>* cancel = nullptr, size_t limit = 0);  // limit: give up beyond so many items
std::wstring FormatSize(uint64_t v);
std::wstring FormatCount(uint64_t v);
