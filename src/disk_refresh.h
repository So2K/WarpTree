#pragma once
#include "common.h"
#include <memory>

struct DiskSpace {
    std::wstring root;
    uint64_t total = 0, freeBytes = 0;
};

struct DiskRefreshBatch {
    std::vector<DiskSpace> spaces;
    std::vector<std::wstring> removedPaths, rescanRoots;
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
    DiskRefreshBatch Take();
    void Stop();
private:
    std::shared_ptr<DiskRefreshState> state;
};
