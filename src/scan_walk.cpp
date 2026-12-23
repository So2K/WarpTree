// Parallel directory walker (no admin needed, any file system).
// Each worker enumerates whole directories with large FileFullDirectoryInfo batches.
#include "common.h"
#include <condition_variable>
#include <deque>
#include <chrono>

namespace {
struct Job { uint32_t gid; std::wstring path; };
}

bool ScanWalk(const std::wstring& rootIn, VolScan& out, std::atomic<uint64_t>* progress, unsigned threads, const std::atomic<bool>* cancel, size_t limit) {
    std::atomic<bool> stop{false}, noRoot{false};
    std::atomic<size_t> seen{0};
    auto cancelled = [&] { return stop.load(std::memory_order_relaxed) || (cancel && cancel->load(std::memory_order_relaxed)); };
    if (cancelled()) return false;
    double t0 = NowSec();
    if (threads == 0) threads = std::min(32u, std::max(4u, std::thread::hardware_concurrency()));
    threads = std::min(threads, 32u);
    std::wstring root = rootIn;
    if (root.size() > 3 && root.back() == L'\\') root.pop_back();

    // NTFS tells the file number too: two names of one file (hard links) take their space once.
    bool useIds = false;
    if (root.size() >= 3 && root[1] == L':' && GetDriveTypeW(root.substr(0, 3).c_str()) != DRIVE_REMOTE) {
        wchar_t fs[MAX_PATH + 1] = {};
        useIds = GetVolumeInformationW(root.substr(0, 3).c_str(), nullptr, 0, nullptr, nullptr, nullptr, fs, MAX_PATH) && wcscmp(fs, L"NTFS") == 0;
    }
    struct Local { std::vector<Node> nodes; std::vector<wchar_t> names; std::vector<std::pair<uint64_t, uint32_t>> ids; };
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
        if (!buf) stop = true;
        try { for (;;) {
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
            std::wstring open = lp.rfind(L"\\\\?\\", 0) == 0 ? lp : lp.rfind(L"\\\\", 0) == 0 ? L"\\\\?\\UNC\\" + lp.substr(2) : L"\\\\?\\" + lp;
            if (open.size() == 6 && open[5] == L':') open += L'\\';  // "\\?\C:" -> "\\?\C:\"
            HANDLE h = CreateFileW(open.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            uint64_t cnt = 0;
            if (h != INVALID_HANDLE_VALUE) {
                bool first = true, ids = useIds;
                for (;;) {
                    if (cancelled()) break;
                    BOOL ok = GetFileInformationByHandleEx(h, ids ? (first ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo) : first ? FileFullDirectoryRestartInfo : FileFullDirectoryInfo, buf, BUF);
                    if (!ok && first && ids) {  // another file system mounted into a folder
                        const DWORD e = GetLastError();
                        if (e == ERROR_INVALID_PARAMETER || e == ERROR_NOT_SUPPORTED || e == ERROR_INVALID_LEVEL || e == ERROR_INVALID_FUNCTION) { ids = false; continue; }
                    }
                    first = false;
                    if (!ok) break;
                    auto* e = (FILE_FULL_DIR_INFO*)buf;
                    for (;;) {
                        if (cancelled()) break;
                        uint32_t nl = e->FileNameLength / 2;
                        // both records begin alike; only the place of the name differs
                        const auto* full = (const FILE_ID_BOTH_DIR_INFO*)e;
                        const wchar_t* nm = ids ? full->FileName : e->FileName;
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
                            if (ids && n.alloc && full->FileId.QuadPart) L.ids.push_back({(uint64_t)full->FileId.QuadPart, me});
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
            } else if (job.gid == 0) noRoot = true;
            if (limit && seen.fetch_add(cnt) + cnt > limit) stop = true;
            if (progress) progress->fetch_add(cnt);
            bool last;
            {
                std::lock_guard<std::mutex> lk(mu);
                // depth-first-ish: newest jobs at the front keeps paths short-lived
                if (!cancelled()) for (auto it = newJobs.rbegin(); it != newJobs.rend(); ++it) q.push_front(std::move(*it));
                active--;
                if (q.empty() && active == 0) done = true;
                last = done;
            }
            if (!newJobs.empty() || last) cv.notify_all();
            newJobs.clear();
        } } catch (...) { stop = true; }  // out of memory
        if (buf) VirtualFree(buf, 0, MEM_RELEASE);
        ++finished;
    };
    std::vector<std::thread> ws;
    try { for (unsigned t = 0; t < threads; t++) ws.emplace_back(worker, t); } catch (...) {}  // fewer threads are fine too
    if (ws.empty()) return false;
    while (finished.load() < ws.size()) {
        if (cancelled()) {
            for (auto& w : ws) CancelSynchronousIo(w.native_handle());
            cv.notify_all();
        }
        Sleep(10);
    }
    for (auto& w : ws) w.join();
    if (cancelled() || noRoot) return false;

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
    if (useIds) {
        std::vector<std::vector<std::pair<uint64_t, uint32_t>>> by(64);
        ParallelFor(by.size(), [&](size_t b) {
            auto& v = by[b];
            for (unsigned t = 0; t < threads; t++) for (auto& [id, me] : loc[t].ids)
                if ((id & 63) == b) v.push_back({id, nodeOff[me >> 27] + (me & ((1u << 27) - 1))});
            std::sort(v.begin(), v.end());
            for (size_t i = 1; i < v.size(); i++) if (v[i].first == v[i - 1].first) out.nodes[v[i].second].alloc = 0;
        });
    }
    out.rootIdx = 0;
    out.mft = false;
    out.seconds = NowSec() - t0;
    return true;
}
