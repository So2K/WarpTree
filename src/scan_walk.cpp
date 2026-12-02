// Parallel directory walker (no admin needed, any file system).
// Each worker enumerates whole directories with large FileFullDirectoryInfo batches.
#include "common.h"
#include <condition_variable>
#include <deque>
#include <chrono>

namespace {
struct Job { uint32_t gid; std::wstring path; };
}

bool ScanWalk(const std::wstring& rootIn, VolScan& out, std::atomic<uint64_t>* progress, unsigned threads, const std::atomic<bool>* cancel) {
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    if (cancelled()) return false;
    double t0 = NowSec();
    if (threads == 0) threads = std::min(32u, std::max(4u, std::thread::hardware_concurrency()));
    threads = std::min(threads, 32u);
    std::wstring root = rootIn;
    if (root.size() > 3 && root.back() == L'\\') root.pop_back();

    struct Local { std::vector<Node> nodes; std::vector<wchar_t> names; };
    std::vector<Local> loc(threads);
    auto gid = [](unsigned tid, size_t local) { return (uint32_t)((tid << 27) | (uint32_t)local); };

    // root node owned by thread 0
    {
        Node r{};
        r.parent = NONE; r.flags = NF_LIVE | NF_DIR | NF_VOLROOT; r.ext = NONE;
        r.nameOff = 0; r.nameLen = (uint16_t)root.size();
        loc[0].names.assign(root.begin(), root.end());
        loc[0].nodes.push_back(r);
    }

    std::mutex mu;
    std::condition_variable cv;
    std::deque<Job> q;
    size_t active = 0;
    bool done = false;
    q.push_back({gid(0, 0), root});

    std::atomic<unsigned> finished{0};
    auto worker = [&](unsigned tid) {
        const DWORD BUF = 256 * 1024;
        uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, BUF, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Local& L = loc[tid];
        std::vector<Job> newJobs;
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait_for(lk, std::chrono::milliseconds(30), [&] { return !q.empty() || done || cancelled(); });
                if (cancelled()) break;
                if (q.empty() && !done) continue;
                if (q.empty()) break;
                job = std::move(q.front()); q.pop_front();
                active++;
            }
            std::wstring lp = job.path;
            std::wstring open = (lp.size() >= 2 && lp[0] == L'\\' && lp[1] == L'\\') ? lp : L"\\\\?\\" + lp;
            if (open.size() == 6 && open[5] == L':') open += L'\\';  // "\\?\C:" -> "\\?\C:\"
            HANDLE h = CreateFileW(open.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            uint64_t cnt = 0;
            if (h != INVALID_HANDLE_VALUE) {
                bool first = true;
                for (;;) {
                    if (cancelled()) break;
                    BOOL ok = GetFileInformationByHandleEx(h, first ? FileFullDirectoryRestartInfo : FileFullDirectoryInfo, buf, BUF);
                    first = false;
                    if (!ok) break;
                    auto* e = (FILE_FULL_DIR_INFO*)buf;
                    for (;;) {
                        if (cancelled()) break;
                        uint32_t nl = e->FileNameLength / 2;
                        const wchar_t* nm = e->FileName;
                        bool dot = (nl == 1 && nm[0] == L'.') || (nl == 2 && nm[0] == L'.' && nm[1] == L'.');
                        if (!dot) {
                            Node n{};
                            n.parent = job.gid;
                            n.ext = NONE;
                            n.nameOff = (uint32_t)L.names.size();
                            n.nameLen = (uint16_t)std::min<uint32_t>(nl, 65535);
                            L.names.insert(L.names.end(), nm, nm + n.nameLen);
                            DWORD a = e->FileAttributes;
                            uint16_t f = NF_LIVE;
                            if (a & FILE_ATTRIBUTE_DIRECTORY) f |= NF_DIR;
                            if (a & FILE_ATTRIBUTE_HIDDEN) f |= NF_HIDDEN;
                            if (a & FILE_ATTRIBUTE_SYSTEM) f |= NF_SYSTEM;
                            if (a & FILE_ATTRIBUTE_READONLY) f |= NF_READONLY;
                            if (a & FILE_ATTRIBUTE_COMPRESSED) f |= NF_COMPRESSED;
                            if (a & FILE_ATTRIBUTE_SPARSE_FILE) f |= NF_SPARSE;
                            if (a & FILE_ATTRIBUTE_REPARSE_POINT) f |= NF_REPARSE;
                            n.flags = f;
                            n.mtime = FileTimeToUnix((uint64_t)e->LastWriteTime.QuadPart);
                            if (!(f & NF_DIR)) {
                                n.size = (uint64_t)e->EndOfFile.QuadPart;
                                n.alloc = (uint64_t)e->AllocationSize.QuadPart;
                            }
                            uint32_t me = gid(tid, L.nodes.size());
                            L.nodes.push_back(n);
                            // descend into cloud/placeholder reparse folders, never into junctions or symlinks
                            bool link = (f & NF_REPARSE) && (e->EaSize == IO_REPARSE_TAG_MOUNT_POINT || e->EaSize == IO_REPARSE_TAG_SYMLINK);
                            if ((f & NF_DIR) && !link) {
                                std::wstring cp = lp;
                                if (cp.back() != L'\\') cp += L'\\';
                                cp.append(nm, nl);
                                newJobs.push_back({me, std::move(cp)});
                            }
                            cnt++;
                        }
                        if (!e->NextEntryOffset) break;
                        e = (FILE_FULL_DIR_INFO*)((uint8_t*)e + e->NextEntryOffset);
                    }
                }
                CloseHandle(h);
            }
            if (progress) progress->fetch_add(cnt);
            {
                std::lock_guard<std::mutex> lk(mu);
                // depth-first-ish: newest jobs at the front keeps paths short-lived
                if (!cancelled()) for (auto it = newJobs.rbegin(); it != newJobs.rend(); ++it) q.push_front(std::move(*it));
                active--;
                if (q.empty() && active == 0) done = true;
            }
            if (!newJobs.empty() || done) cv.notify_all();
            newJobs.clear();
        }
        VirtualFree(buf, 0, MEM_RELEASE);
        ++finished;
    };
    std::vector<std::thread> ws;
    for (unsigned t = 0; t < threads; t++) ws.emplace_back(worker, t);
    while (finished.load() < threads) {
        if (cancelled()) {
            for (auto& w : ws) CancelSynchronousIo(w.native_handle());
            cv.notify_all();
        }
        Sleep(10);
    }
    for (auto& w : ws) w.join();
    if (cancelled()) return false;

    // Flatten thread-local arrays into one.
    std::vector<uint32_t> nodeOff(threads + 1, 0), nameOff(threads + 1, 0);
    for (unsigned t = 0; t < threads; t++) {
        nodeOff[t + 1] = nodeOff[t] + (uint32_t)loc[t].nodes.size();
        nameOff[t + 1] = nameOff[t] + (uint32_t)loc[t].names.size();
    }
    out.nodes.resize(nodeOff[threads]);
    out.names.resize(nameOff[threads]);
    ParallelFor(threads, [&](size_t t) {
        if (cancelled()) return;
        Node* dst = out.nodes.data() + nodeOff[t];
        auto& L = loc[t];
        for (size_t i = 0; i < L.nodes.size(); i++) {
            if ((i & 4095) == 0 && cancelled()) return;
            Node n = L.nodes[i];
            if (n.parent != NONE) n.parent = nodeOff[n.parent >> 27] + (n.parent & ((1u << 27) - 1));
            n.nameOff += nameOff[t];
            dst[i] = n;
        }
        if (!L.names.empty()) memcpy(out.names.data() + nameOff[t], L.names.data(), L.names.size() * 2);
        std::vector<Node>().swap(L.nodes);
        std::vector<wchar_t>().swap(L.names);
    });
    if (cancelled()) { out.nodes.clear(); out.names.clear(); return false; }
    out.rootIdx = 0;
    out.mft = false;
    out.seconds = NowSec() - t0;
    return true;
}
