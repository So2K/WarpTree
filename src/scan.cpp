// Picks the fastest scanner for a target and fills volume info.
#include "common.h"
#include <memory>

std::shared_ptr<VolScan> ScanTarget(const std::wstring& targetIn, bool forceWalk, std::atomic<uint64_t>* prog, std::wstring* note, unsigned threads, const std::atomic<bool>* cancel) {
    if (cancel && cancel->load()) return nullptr;
    auto s = std::make_shared<VolScan>();
    std::wstring t = targetIn;
    if (t.size() == 2 && t[1] == L':') t += L'\\';
    bool isDrive = t.size() == 3 && t[1] == L':' && t[2] == L'\\';
    if (isDrive) t[0] = (wchar_t)towupper(t[0]);
    s->root = t;
    wchar_t volName[MAX_PATH + 1] = {}, fsName[MAX_PATH + 1] = {};
    std::wstring volRoot = isDrive ? t : t.substr(0, 3);
    if (!isDrive) {  // a network folder, or a drive mounted into a folder
        std::vector<wchar_t> at(t.size() + 3);
        if (GetVolumePathNameW(t.c_str(), at.data(), (DWORD)at.size())) volRoot = at.data();
    }
    if (GetVolumeInformationW(volRoot.c_str(), volName, MAX_PATH, nullptr, nullptr, nullptr, fsName, MAX_PATH)) {
        s->label = volName; s->fs = fsName;
    }
    ULARGE_INTEGER fa{}, tot{}, fr{};
    if (GetDiskFreeSpaceExW(volRoot.c_str(), &fa, &tot, &fr)) { s->total = tot.QuadPart; s->freeBytes = fr.QuadPart; }
    double t0 = NowSec();
    if (isDrive && !forceWalk && s->fs == L"NTFS") {
        if (IsElevated()) {
            std::wstring err;
            if (ScanVolumeMft(t[0], *s, prog, err, cancel)) { s->root = t; return s; }
            if (cancel && cancel->load()) return nullptr;
            if (note) *note = L"MFT failed (" + err + L"), walking";
        } else if (note) *note = L"no admin: walking";
    }
    s->nodes.clear(); s->names.clear();
    if (prog) prog->store(0);
    if (!ScanWalk(t, *s, prog, threads, cancel)) return nullptr;
    if (cancel && cancel->load()) return nullptr;
    s->seconds = NowSec() - t0;
    return s;
}
