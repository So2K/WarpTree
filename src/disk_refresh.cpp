#include "disk_refresh.h"
#include <array>

struct DiskRefreshState {
    HWND notify = nullptr;
    UINT message = 0;
    HANDLE stop = nullptr, wake = nullptr;
    std::vector<std::wstring> watchRoots, spaceRoots;
    std::mutex mutex;
    DiskRefreshBatch pending;
    bool posted = false;
    ~DiskRefreshState() { if (stop) CloseHandle(stop); if (wake) CloseHandle(wake); }
};

namespace {
constexpr size_t MaxRemovedPaths = 4096;

std::wstring NormalizeRoot(std::wstring root) {
    std::replace(root.begin(), root.end(), L'/', L'\\');
    while (root.size() > 3 && root.back() == L'\\') root.pop_back();
    if (root.size() == 2 && root[1] == L':') root += L'\\';
    return root;
}

bool SameRoot(const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; }

bool Missing(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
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

void Removed(const std::shared_ptr<DiskRefreshState>& state, const std::wstring& root, std::wstring path) {
    bool overflow = false;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        auto& paths = state->pending.removedPaths;
        if (paths.size() < MaxRemovedPaths) paths.push_back(std::move(path));
        else overflow = true;
    }
    if (overflow) Rescan(state, root); else Notify(state);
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
        if (record->Action == FILE_ACTION_REMOVED || record->Action == FILE_ACTION_RENAMED_OLD_NAME) {
            std::wstring path = root;
            if (path.back() != L'\\') path += L'\\';
            path.append(record->FileName, record->FileNameLength / sizeof(wchar_t));
            Removed(state, root, std::move(path));
        }
        if (!record->NextEntryOffset) return;
        if (record->NextEntryOffset < header + record->FileNameLength || record->NextEntryOffset > count - offset) {
            Rescan(state, root); return;
        }
        offset += record->NextEntryOffset;
    }
}

void Watch(const std::shared_ptr<DiskRefreshState>& state, std::wstring root) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HANDLE directory = CreateFileW(root.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (directory == INVALID_HANDLE_VALUE) { if (Missing(root)) Removed(state, root, root); return; }
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event) { CloseHandle(directory); return; }
    alignas(DWORD) std::array<BYTE, 64 * 1024> bytes{};
    HANDLE waits[] = {state->stop, event};
    while (WaitForSingleObject(state->stop, 0) != WAIT_OBJECT_0) {
        OVERLAPPED overlapped{};
        overlapped.hEvent = event;
        ResetEvent(event);
        BOOL ok = ReadDirectoryChangesW(directory, bytes.data(), (DWORD)bytes.size(), TRUE,
                                        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
                                        nullptr, &overlapped, nullptr);
        if (!ok && GetLastError() != ERROR_IO_PENDING) break;
        DWORD wait;
        do {
            wait = WaitForMultipleObjects(2, waits, FALSE, 3000);
        } while (wait == WAIT_TIMEOUT && !Missing(root));
        if (wait != WAIT_OBJECT_0 + 1) {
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
        Notifications(state, root, bytes.data(), count);
    }
    CloseHandle(event);
    CloseHandle(directory);
    if (WaitForSingleObject(state->stop, 0) != WAIT_OBJECT_0 && Missing(root)) Removed(state, root, root);
}

void SpaceWorker(const std::shared_ptr<DiskRefreshState>& state) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HANDLE waits[] = {state->stop, state->wake};
    for (;;) {
        for (const auto& root : state->spaceRoots) {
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

DiskRefresh::~DiskRefresh() { Stop(); }

bool DiskRefresh::Start(HWND notify, UINT message, const std::vector<std::wstring>& watchRoots,
                        const std::vector<std::wstring>& spaceRoots) {
    auto watches = Roots(watchRoots, true), spaces = Roots(spaceRoots, false);
    if (state && state->notify == notify && state->message == message && state->watchRoots == watches && state->spaceRoots == spaces) {
        RequestSpace(); return true;
    }
    Stop();
    auto next = std::make_shared<DiskRefreshState>();
    next->notify = notify; next->message = message;
    next->watchRoots = std::move(watches); next->spaceRoots = std::move(spaces);
    next->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    next->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!next->stop || !next->wake) return false;
    state = next;
    try {
        std::thread(SpaceWorker, next).detach();
        for (const auto& root : next->watchRoots) std::thread(Watch, next, root).detach();
    } catch (...) { Stop(); return false; }
    return true;
}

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
