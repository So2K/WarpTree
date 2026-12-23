#pragma once
#include "common.h"
#include <memory>

struct DiskSpace {
    std::wstring root;
    uint64_t total = 0, freeBytes = 0;
};

// What a changed path looks like on disk now (asked after the notification, on a worker thread).
struct DiskChange {
    std::wstring path;
    bool exists = false;
    bool listed = false;  // a folder whose contents follow: anything else known inside it is doubtful
    uint16_t flags = 0;  // NF_DIR, NF_HIDDEN...
    uint64_t size = 0, alloc = 0;
    uint32_t mtime = 0;
};
bool StatPath(const std::wstring& path, DiskChange& out);  // false: could not tell

struct DiskRefreshBatch {
    std::vector<DiskSpace> spaces;
    std::vector<DiskChange> changes;  // a folder always comes before its contents
    std::vector<std::wstring> rescanRoots;
};

struct DiskRefreshState;

class DiskRefresh {
public:
    DiskRefresh() = default;
    ~DiskRefresh();
    DiskRefresh(const DiskRefresh&) = delete;
    DiskRefresh& operator=(const DiskRefresh&) = delete;
    bool Start(HWND notify, UINT message, const std::vector<std::wstring>& watchRoots,
               const std::vector<std::wstring>& spaceRoots);
    void RequestSpace();
    bool AnyDead() const;  // a watch ended by itself; Start tries it again
    void Touch(const std::wstring& path, bool withContents);  // look at this path as if the disk had reported it
    DiskRefreshBatch Take();
    void Stop();
private:
    std::shared_ptr<DiskRefreshState> state;
};
