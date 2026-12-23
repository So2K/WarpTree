#include "disk_refresh.h"
#include <map>
#include <winternl.h>

namespace {
constexpr size_t MaxTouched = 200000;    // more than this in one go: a rescan is cheaper
constexpr DWORD SettleMs = 500;          // changes are collected this long and resolved together

struct PathLess {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.data(), (int)a.size(), b.data(), (int)b.size(), TRUE) == CSTR_LESS_THAN;
    }
};
struct Watcher {
    std::wstring root;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> dead{false};
    ~Watcher() { if (stop) CloseHandle(stop); }
    std::atomic<bool> worked{false}; bool again = false;
};
}

struct DiskRefreshState {
    HWND notify = nullptr;
    UINT message = 0;
    HANDLE stop = nullptr, wake = nullptr, dirty = nullptr;
    std::vector<std::shared_ptr<Watcher>> watchers;           // UI thread only
    std::mutex mutex;
    std::vector<std::wstring> spaceRoots;
    std::map<std::wstring, bool, PathLess> touched;           // path -> look inside too (new or renamed folder)
    DiskRefreshBatch pending;
    bool posted = false;
    ~DiskRefreshState() { for (HANDLE h : {stop, wake, dirty}) if (h) CloseHandle(h); }
};

namespace {
std::wstring NormalizeRoot(std::wstring root) {
    std::replace(root.begin(), root.end(), L'/', L'\\');
    while (root.size() > 3 && root.back() == L'\\') root.pop_back();
    if (root.size() == 2 && root[1] == L':') root += L'\\';
    return root;
}

bool SameRoot(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

std::wstring Long(const std::wstring& path) {
    if (path.size() < MAX_PATH - 12 || path.rfind(L"\\\\?\\", 0) == 0) return path;
    return path.rfind(L"\\\\", 0) == 0 ? L"\\\\?\\UNC\\" + path.substr(2) : L"\\\\?\\" + path;
}

bool Missing(const std::wstring& path) {
    if (GetFileAttributesW(Long(path).c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// "C:\\" of a path, "\\\\server\\share" of a network one
std::wstring DriveOf(const std::wstring& path) {
    if (path[0] != L'\\') return path.substr(0, 3);
    size_t end = path.find(L'\\', 2);
    if (end != std::wstring::npos) end = path.find(L'\\', end + 1);
    return path.substr(0, end);
}

bool Within(const std::wstring& path, const std::wstring& root) {
    return path.size() >= root.size() && _wcsnicmp(path.c_str(), root.c_str(), root.size()) == 0 &&
           (path.size() == root.size() || root.back() == L'\\' || path[root.size()] == L'\\');
}

std::vector<std::wstring> Roots(const std::vector<std::wstring>& input, bool recursive) {
    std::vector<std::wstring> roots;
    for (auto root : input) if (!(root = NormalizeRoot(std::move(root))).empty()) roots.push_back(std::move(root));
    std::sort(roots.begin(), roots.end(), [](const auto& a, const auto& b) {
        if (a.size() != b.size()) return a.size() < b.size();
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    });
    std::vector<std::wstring> result;
    for (auto& root : roots) {
        if (std::none_of(result.begin(), result.end(), [&](const auto& earlier) {
                return recursive ? Within(root, earlier) : SameRoot(root, earlier);
            })) result.push_back(std::move(root));
    }
    return result;
}

void Notify(const std::shared_ptr<DiskRefreshState>& state) {
    bool post = false;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (!state->posted) { state->posted = true; post = true; }
    }
    if (post && !PostMessageW(state->notify, state->message, 0, 0)) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->posted = false;
    }
}

void Rescan(const std::shared_ptr<DiskRefreshState>& state, const std::wstring& root) {
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        auto& roots = state->pending.rescanRoots;
        if (std::none_of(roots.begin(), roots.end(), [&](const auto& r) { return SameRoot(root, r); })) roots.push_back(root);
    }
    Notify(state);
}

void Touched(const std::shared_ptr<DiskRefreshState>& state, const std::wstring& root, std::wstring path, bool inside) {
    bool overflow = false;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (state->touched.size() < MaxTouched) state->touched[std::move(path)] |= inside;
        else { overflow = true; std::erase_if(state->touched, [&](const auto& t) { return Within(t.first, root); }); }
    }
    if (overflow) Rescan(state, root); else SetEvent(state->dirty);
}

void Notifications(const std::shared_ptr<DiskRefreshState>& state, const std::wstring& root, const BYTE* bytes, DWORD count) {
    size_t offset = 0;
    if (!count) { Rescan(state, root); return; }
    while (offset < count) {
        constexpr size_t header = offsetof(FILE_NOTIFY_INFORMATION, FileName);
        if (count - offset < header) { Rescan(state, root); return; }
        const auto* record = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(bytes + offset);
        if (record->FileNameLength % sizeof(wchar_t) || record->FileNameLength > count - offset - header) {
            Rescan(state, root); return;
        }
        std::wstring path = root;
        if (path.back() != L'\\') path += L'\\';
        path.append(record->FileName, record->FileNameLength / sizeof(wchar_t));
        Touched(state, root, std::move(path), record->Action == FILE_ACTION_ADDED || record->Action == FILE_ACTION_RENAMED_NEW_NAME);
        if (!record->NextEntryOffset) return;
        if (record->NextEntryOffset < header + record->FileNameLength || record->NextEntryOffset > count - offset) {
            Rescan(state, root); return;
        }
        offset += record->NextEntryOffset;
    }
}

// Everything inside a folder that appeared with its contents (moved or restored: the system reports only the folder).
bool Contents(const std::wstring& folder, std::vector<DiskChange>& out) {
    VolScan scan;
    std::atomic<uint64_t> seen{0};
    constexpr size_t most = 200000;  // beyond that it is cheaper to read the drive again than to tell about every file
    if (!ScanWalk(folder, scan, &seen, 2, nullptr, most)) return seen == 0 || Missing(folder);  // closed to us or gone again; otherwise too much for one go
    std::vector<std::vector<uint32_t>> kids(scan.nodes.size());
    for (uint32_t i = 0; i < scan.nodes.size(); ++i) if (i != scan.rootIdx && scan.nodes[i].parent < scan.nodes.size()) kids[scan.nodes[i].parent].push_back(i);
    std::vector<std::pair<uint32_t, std::wstring>> stack{{scan.rootIdx, folder}};
    while (!stack.empty()) {
        auto [at, base] = std::move(stack.back()); stack.pop_back();
        for (uint32_t k : kids[at]) {
            const Node& x = scan.nodes[k];
            DiskChange c;
            c.path = base; if (c.path.back() != L'\\') c.path += L'\\';
            c.path.append(scan.names.data() + x.nameOff, x.nameLen);
            c.exists = true; c.flags = x.flags & ~NF_LIVE; c.size = x.size; c.alloc = x.alloc; c.mtime = x.mtime;
            if (x.flags & NF_DIR) stack.push_back({k, c.path});
            out.push_back(std::move(c));
        }
    }
    return true;
}

// Junctions and symlinks lead elsewhere; cloud folders (OneDrive) are reparse points too but hold their own files.
bool LeadsElsewhere(const std::wstring& path) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(Long(path).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return true;
    FindClose(h);
    return (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0);
}

void Resolver(const std::shared_ptr<DiskRefreshState>& state) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HANDLE waits[] = {state->stop, state->dirty};
    while (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        if (WaitForSingleObject(state->stop, SettleMs) == WAIT_OBJECT_0) return;
        decltype(state->touched) touched;
        { std::lock_guard<std::mutex> lock(state->mutex); touched.swap(state->touched); }
        std::vector<DiskChange> changes;
        std::wstring gone, walked;  // the last vanished folder and the last one listed whole cover what is below them
        size_t step = 0;
        try {
        for (auto& [path, inside] : touched) {
            if ((++step & 63) == 0 && WaitForSingleObject(state->stop, 0) == WAIT_OBJECT_0) return;
            if (!gone.empty() && Within(path, gone)) continue;
            DiskChange c;
            if (!StatPath(path, c)) continue;
            if (c.exists && !walked.empty() && Within(path, walked)) continue;
            const bool walk = inside && c.exists && (c.flags & NF_DIR) && (!(c.flags & NF_REPARSE) || !LeadsElsewhere(path));
            if (!c.exists) gone = path;
            c.listed = walk;
            changes.push_back(std::move(c));
            if (walk) { if (!Contents(path, changes)) Rescan(state, path); walked = path; }
        }
        } catch (const std::bad_alloc&) {  // out of memory: what changed is lost, so the drives are read again
            std::vector<DiskChange>().swap(changes);
            std::wstring last;
            for (auto& [path, inside] : touched) if (last.empty() || !Within(path, last)) Rescan(state, last = DriveOf(path));
            continue;
        }
        if (changes.empty()) continue;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            auto& p = state->pending.changes;
            if (p.empty()) p = std::move(changes);
            else p.insert(p.end(), std::make_move_iterator(changes.begin()), std::make_move_iterator(changes.end()));
        }
        Notify(state);
    }
}

void Watch(const std::shared_ptr<DiskRefreshState>& state, const std::shared_ptr<Watcher>& watcher) {
    const std::wstring& root = watcher->root;
    struct Finish { Watcher& w; ~Finish() { w.dead = true; } } finish{*watcher};
    HANDLE directory = CreateFileW(Long(root).c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (directory == INVALID_HANDLE_VALUE) { if (Missing(root)) Touched(state, root, root, false); return; }
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event) { CloseHandle(directory); return; }
    // Network shares refuse buffers over 64 KB; a big local one survives bursts such as unpacking an archive.
    const bool local = root.size() >= 3 && root[1] == L':' && GetDriveTypeW(root.substr(0, 3).c_str()) != DRIVE_REMOTE;
    std::vector<DWORD> bytes((local ? 1024 * 1024 : 64 * 1024) / sizeof(DWORD));
    HANDLE waits[] = {state->stop, watcher->stop, event};
    auto stopped = [&] { return WaitForMultipleObjects(2, waits, FALSE, 0) != WAIT_TIMEOUT; };
    while (!stopped()) {
        OVERLAPPED overlapped{};
        overlapped.hEvent = event;
        ResetEvent(event);
        BOOL ok = ReadDirectoryChangesW(directory, bytes.data(), (DWORD)(bytes.size() * sizeof(DWORD)), TRUE,
                                        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE,
                                        nullptr, &overlapped, nullptr);
        if (!ok && GetLastError() == ERROR_INVALID_PARAMETER && bytes.size() * sizeof(DWORD) > 64 * 1024) { bytes.resize(64 * 1024 / sizeof(DWORD)); continue; }
        if (!ok && GetLastError() != ERROR_IO_PENDING) break;
        watcher->worked = true;
        if (watcher->again) try { watcher->again = false; Rescan(state, root); } catch (...) { watcher->again = true; }  // the read below is under way: no leaving now
        auto gone = [&] { try { return Missing(root); } catch (...) { return false; } };  // no leaving while the system may write into the buffer
        DWORD wait;
        do {
            wait = WaitForMultipleObjects(3, waits, FALSE, 3000);
        } while (wait == WAIT_TIMEOUT && !gone());
        if (wait != WAIT_OBJECT_0 + 2) {
            CancelIoEx(directory, &overlapped);
            DWORD ignored = 0;
            GetOverlappedResult(directory, &overlapped, &ignored, TRUE);
            break;
        }
        DWORD count = 0;
        if (!GetOverlappedResult(directory, &overlapped, &count, FALSE)) {
            if (GetLastError() == ERROR_NOTIFY_ENUM_DIR) { Rescan(state, root); continue; }
            break;
        }
        Notifications(state, root, reinterpret_cast<const BYTE*>(bytes.data()), count);
    }
    CloseHandle(event);
    CloseHandle(directory);
    if (!stopped() && Missing(root)) Touched(state, root, root, false);
}

void SpaceWorker(const std::shared_ptr<DiskRefreshState>& state) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HANDLE waits[] = {state->stop, state->wake};
    for (;;) {
        std::vector<std::wstring> roots;
        { std::lock_guard<std::mutex> lock(state->mutex); roots = state->spaceRoots; }
        for (const auto& root : roots) {
            if (WaitForSingleObject(state->stop, 0) == WAIT_OBJECT_0) return;
            ULARGE_INTEGER available{}, total{}, free{};
            if (!GetDiskFreeSpaceExW(root.c_str(), &available, &total, &free)) continue;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                auto& spaces = state->pending.spaces;
                auto found = std::find_if(spaces.begin(), spaces.end(), [&](const auto& s) { return SameRoot(root, s.root); });
                DiskSpace space{root, total.QuadPart, free.QuadPart};
                if (found == spaces.end()) spaces.push_back(std::move(space)); else *found = std::move(space);
            }
            Notify(state);
        }
        if (WaitForMultipleObjects(2, waits, FALSE, 3000) == WAIT_OBJECT_0) return;
    }
}
} // namespace

bool StatPath(const std::wstring& path, DiskChange& out) {
    // One attribute query: no handle stays open, so nobody's rename or delete can trip over us.
    struct NetworkOpen { LARGE_INTEGER creation, access, write, change, alloc, end; ULONG attributes; };
    typedef NTSTATUS(NTAPI * Query)(POBJECT_ATTRIBUTES, NetworkOpen*);
    static const Query query = (Query)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryFullAttributesFile");
    if (!query || path.size() < 3 || path.size() > 32000) return false;
    std::wstring nt = path[0] == L'\\' && path[1] == L'\\' ? L"\\??\\UNC" + path.substr(1) : L"\\??\\" + path;
    UNICODE_STRING name{(USHORT)(nt.size() * 2), (USHORT)(nt.size() * 2), nt.data()};
    OBJECT_ATTRIBUTES object{sizeof(object), nullptr, &name, 0x40 /* case-insensitive */, nullptr, nullptr};
    NetworkOpen info{};
    const auto status = (unsigned long)query(&object, &info);
    out = DiskChange{};
    out.path = path;
    // not found, path not found, delete pending
    if (status == 0xC0000034ul || status == 0xC000003Aul || status == 0xC0000056ul) return true;
    if (status) return false;
    out.exists = true;
    const ULONG a = info.attributes;
    if (a & FILE_ATTRIBUTE_DIRECTORY) out.flags |= NF_DIR;
    if (a & FILE_ATTRIBUTE_HIDDEN) out.flags |= NF_HIDDEN;
    if (a & FILE_ATTRIBUTE_SYSTEM) out.flags |= NF_SYSTEM;
    if (a & FILE_ATTRIBUTE_READONLY) out.flags |= NF_READONLY;
    if (a & FILE_ATTRIBUTE_COMPRESSED) out.flags |= NF_COMPRESSED;
    if (a & FILE_ATTRIBUTE_SPARSE_FILE) out.flags |= NF_SPARSE;
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) out.flags |= NF_REPARSE;
    if (!(out.flags & NF_DIR)) {
        out.size = (uint64_t)info.end.QuadPart;
        out.alloc = info.alloc.QuadPart & 511 ? 0 : (uint64_t)info.alloc.QuadPart;  // tiny files live inside the MFT record
    }
    out.mtime = FileTimeToUnix((uint64_t)info.write.QuadPart);
    return true;
}

DiskRefresh::~DiskRefresh() { Stop(); }

bool DiskRefresh::Start(HWND notify, UINT message, const std::vector<std::wstring>& watchRoots,
                        const std::vector<std::wstring>& spaceRoots) {
    auto watches = Roots(watchRoots, true), spaces = Roots(spaceRoots, false);
    try {
        if (state && (state->notify != notify || state->message != message)) Stop();
        if (!state) {
            auto next = std::make_shared<DiskRefreshState>();
            next->notify = notify; next->message = message;
            next->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            next->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            next->dirty = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!next->stop || !next->wake || !next->dirty) return false;
            next->spaceRoots = std::move(spaces);
            state = next;
            // out of memory in one of them is no reason to end the program: it starts over a little later
            auto keep = [next](void (*work)(const std::shared_ptr<DiskRefreshState>&)) {
                std::thread([next, work] { for (;;) { try { work(next); return; } catch (...) { if (WaitForSingleObject(next->stop, 1000) == WAIT_OBJECT_0) return; } } }).detach();
            };
            keep(SpaceWorker); keep(Resolver);
        } else {
            { std::lock_guard<std::mutex> lock(state->mutex); state->spaceRoots = std::move(spaces); }
            RequestSpace();
        }
        // Watchers that stay wanted keep running, so a changed set of roots never opens a gap.
        std::vector<std::wstring> broken;  // these did work: what happened meanwhile is unknown, so they are read again
        for (auto& w : state->watchers) if (w->dead && w->worked) broken.push_back(w->root);
        std::erase_if(state->watchers, [&](const auto& w) {
            const bool keep = !w->dead && std::any_of(watches.begin(), watches.end(), [&](const auto& r) { return SameRoot(r, w->root); });
            if (!keep) SetEvent(w->stop);
            return !keep;
        });
        for (const auto& root : watches) {
            if (std::any_of(state->watchers.begin(), state->watchers.end(), [&](const auto& w) { return SameRoot(root, w->root); })) continue;
            auto w = std::make_shared<Watcher>();
            w->root = root;
            w->again = std::any_of(broken.begin(), broken.end(), [&](const auto& r) { return SameRoot(r, root); });
            if (w->again) w->worked = true;
            if (!w->stop) return false;
            state->watchers.push_back(w);
            std::thread([s = state, w] { try { Watch(s, w); } catch (...) {} }).detach();  // a dead watcher is started again
        }
    } catch (...) { Stop(); return false; }
    return true;
}

void DiskRefresh::Touch(const std::wstring& path, bool withContents) {
    if (!state) return;
    bool full;
    { std::lock_guard<std::mutex> lock(state->mutex); full = state->touched.size() >= MaxTouched; if (!full) state->touched[path] |= withContents; }
    if (full) Rescan(state, path); else SetEvent(state->dirty);
}

bool DiskRefresh::AnyDead() const { return state && std::any_of(state->watchers.begin(), state->watchers.end(), [](const auto& w) { return w->dead && w->worked; }); }

void DiskRefresh::RequestSpace() { if (state) SetEvent(state->wake); }

DiskRefreshBatch DiskRefresh::Take() {
    if (!state) return {};
    std::lock_guard<std::mutex> lock(state->mutex);
    DiskRefreshBatch result;
    std::swap(result, state->pending);
    state->posted = false;
    return result;
}

void DiskRefresh::Stop() {
    if (state) SetEvent(state->stop);
    state.reset();
}
