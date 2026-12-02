#include "../src/model.h"
#include <cstdio>
#include <filesystem>

static std::atomic<uint64_t> fakeFree{16384};
static std::atomic<unsigned> fakeQueries{0};
static BOOL WINAPI QuerySpace(LPCWSTR root, PULARGE_INTEGER available, PULARGE_INTEGER total, PULARGE_INTEGER free) {
    if (_wcsicmp(root, L"X:\\fixture") != 0) return ::GetDiskFreeSpaceExW(root, available, total, free);
    ++fakeQueries;
    available->QuadPart = free->QuadPart = fakeFree;
    total->QuadPart = 1024 * 1024;
    return TRUE;
}

#define GetDiskFreeSpaceExW QuerySpace
#include "../src/disk_refresh.cpp"
#undef GetDiskFreeSpaceExW

static int failures = 0;
static void Check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    if (!ok) ++failures;
}

static bool Until(const std::function<bool()>& predicate, unsigned milliseconds = 4000) {
    const double end = NowSec() + milliseconds / 1000.0;
    do {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        if (predicate()) return true;
        Sleep(10);
    } while (NowSec() < end);
    return predicate();
}

static void WriteOwned(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, CREATE_NEW, 0, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        const DWORD content = 123;
        DWORD written = 0;
        WriteFile(file, &content, sizeof(content), &written, nullptr);
        CloseHandle(file);
    }
}

static std::unique_ptr<Model> Fixture() {
    auto scan = std::make_shared<VolScan>();
    scan->root = L"X:\\fixture";
    scan->total = 1024 * 1024;
    scan->freeBytes = 16384;
    const std::wstring names[] = {scan->root, L"folder", L"owned.bin"};
    for (size_t i = 0; i < 3; ++i) {
        Node node{};
        node.parent = i ? (uint32_t)i - 1 : NONE;
        node.flags = NF_LIVE | (i < 2 ? NF_DIR : 0) | (!i ? NF_VOLROOT : 0);
        node.ext = NONE;
        node.nameOff = (uint32_t)scan->names.size();
        node.nameLen = (uint16_t)names[i].size();
        scan->names.insert(scan->names.end(), names[i].begin(), names[i].end());
        if (i == 2) { node.size = 123; node.alloc = 4096; }
        scan->nodes.push_back(node);
    }
    return BuildModel({scan});
}

int main() {
    auto model = Fixture();
    uint32_t file = NONE, folder = NONE;
    for (uint32_t i = 1; i < model->n.size(); ++i) {
        if (model->Name(i) == L"owned.bin") file = i;
        if (model->Name(i) == L"folder") folder = i;
    }
    Check(file != NONE && folder != NONE, "synthetic model contains the intended file and parent");
    const auto freeBefore = model->vols[0].freeBytes;
    model->Remove(file);
    Check(!model->Live(file) && model->n[folder].alloc == 0 && model->n[0].files == 0,
          "removing an indexed file updates tree totals and liveness");
    Check(model->vols[0].freeBytes == freeBefore,
          "removing an index entry cannot invent free disk space, including a recycle-bin move");
    model->Remove(file);
    Check(model->vols[0].freeBytes == freeBefore,
          "repeated index removal cannot change measured free space");

    auto roots = Roots({L"X:/fixture/", L"X:\\fixture\\child", L"x:\\fixture", L"X:\\fixture-other"}, true);
    Check(roots.size() == 2, "recursive watch roots deduplicate descendants without merging similar prefixes");

    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"WarpTreeRefreshTests";
    RegisterClassW(&windowClass);
    HWND window = CreateWindowExW(0, windowClass.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                   nullptr, windowClass.hInstance, nullptr);
    Check(window != nullptr, "notification target is an owned message-only window");

    DiskRefresh refresh;
    Check(refresh.Start(window, WM_APP + 42, {}, {L"X:\\fixture"}), "capacity worker starts without touching installed settings");
    bool initial = Until([&] {
        for (const auto& space : refresh.Take().spaces)
            if (space.root == L"X:\\fixture" && space.total == 1024 * 1024 && space.freeBytes == 16384) return true;
        return false;
    });
    Check(initial, "initial capacity is read by the background query");
    fakeFree = 65536;
    refresh.RequestSpace();
    Check(Until([&] {
        for (const auto& space : refresh.Take().spaces) if (space.freeBytes == 65536) return true;
        return false;
    }), "explicit refresh observes changed actual capacity rather than adding deleted allocation");
    fakeFree = 131072;
    Check(Until([&] {
        for (const auto& space : refresh.Take().spaces) if (space.freeBytes == 131072) return true;
        return false;
    }), "periodic capacity refresh observes changes made outside the application");

    auto queue = std::make_shared<DiskRefreshState>();
    queue->notify = window; queue->message = WM_APP + 42;
    for (size_t i = 0; i < MaxRemovedPaths + 5; ++i) Removed(queue, L"X:\\fixture", L"X:\\fixture\\" + std::to_wstring(i));
    Check(queue->pending.removedPaths.size() == MaxRemovedPaths && queue->pending.rescanRoots.size() == 1,
          "a full removal queue stays bounded and requests one rescan instead of silently losing changes");
    queue->pending = {};
    Notifications(queue, L"X:\\fixture", nullptr, 0);
    Check(queue->pending.rescanRoots == std::vector<std::wstring>{L"X:\\fixture"},
          "kernel notification overflow requests a rescan of the affected root");

    const auto owned = std::filesystem::absolute(L"build/tests-refresh/events-" + std::to_wstring(GetCurrentProcessId()));
    Check(std::filesystem::create_directories(owned), "real filesystem event fixture is a fresh owned directory");
    const std::wstring root = owned.wstring();
    Check(refresh.Start(window, WM_APP + 42, {root}, {root}), "real directory watcher starts on the owned fixture only");
    bool armed = false;
    for (int attempt = 0; attempt < 40 && !armed; ++attempt) {
        const std::wstring probe = root + L"\\probe-" + std::to_wstring(attempt);
        WriteOwned(probe); DeleteFileW(probe.c_str());
        armed = Until([&] {
            for (const auto& path : refresh.Take().removedPaths) if (path == probe) return true;
            return false;
        }, 100);
    }
    Check(armed, "watcher readiness is established by observing a real owned-file removal");
    const std::wstring oldFile = root + L"\\old.bin", newFile = root + L"\\new.bin";
    WriteOwned(oldFile);
    Check(MoveFileExW(oldFile.c_str(), newFile.c_str(), 0) != FALSE, "owned file is renamed without touching user files");
    Check(Until([&] {
        for (const auto& path : refresh.Take().removedPaths) if (path == oldFile) return true;
        return false;
    }), "external file rename reports the old indexed path");
    DeleteFileW(newFile.c_str());
    Check(Until([&] {
        for (const auto& path : refresh.Take().removedPaths) if (path == newFile) return true;
        return false;
    }), "external file deletion reaches the pending UI batch");
    const auto directory = root + L"\\folder", nested = directory + L"\\nested.bin";
    CreateDirectoryW(directory.c_str(), nullptr); WriteOwned(nested); DeleteFileW(nested.c_str());
    Check(Until([&] {
        for (const auto& path : refresh.Take().removedPaths) if (path == nested) return true;
        return false;
    }), "recursive watcher reports deletion inside a child directory");
    RemoveDirectoryW(directory.c_str());
    Check(Until([&] {
        for (const auto& path : refresh.Take().removedPaths) if (path == directory) return true;
        return false;
    }), "external folder deletion reaches the pending UI batch");
    const double stopAt = NowSec();
    refresh.Stop();
    Check(NowSec() - stopAt < .1, "stopping a pending overlapped watch does not wait on the UI caller");
    Check(refresh.Take().spaces.empty(), "stopped refresh cannot publish an obsolete capacity batch");
    Check(refresh.Start(window, WM_APP + 42, {root}, {}), "watcher can restart after asynchronous cancellation");
    armed = false;
    for (int attempt = 0; attempt < 40 && !armed; ++attempt) {
        const auto probe = root + L"\\restart-" + std::to_wstring(attempt);
        WriteOwned(probe); DeleteFileW(probe.c_str());
        armed = Until([&] {
            for (const auto& path : refresh.Take().removedPaths) if (path == probe) return true;
            return false;
        }, 100);
    }
    Check(armed, "restarted watcher observes actual owned-file deletion");
    const auto movedRoot = root + L"-moved";
    const bool moved = MoveFileExW(root.c_str(), movedRoot.c_str(), 0) != FALSE;
    Check(moved, "the scanned fixture root itself can be renamed externally");
    Check(Until([&] {
        for (const auto& path : refresh.Take().removedPaths) if (path == root) return true;
        return false;
    }), "moving the watched root itself reports its old indexed path");
    refresh.Stop();
    const auto cleanupRoot = moved ? movedRoot : root;
    Check(Until([&] { return RemoveDirectoryW(cleanupRoot.c_str()) || GetFileAttributesW(cleanupRoot.c_str()) == INVALID_FILE_ATTRIBUTES; }),
          "owned fixture cleanup succeeds after asynchronous watcher cancellation");
    DestroyWindow(window);
    return failures ? 1 : 0;
}
