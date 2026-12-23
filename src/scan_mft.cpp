// Raw NTFS $MFT reader: reads the master file table straight from the volume
// with many overlapped requests in flight and parses records on the same threads.
#include "common.h"
#include <winioctl.h>
#include <cstdlib>

bool IsElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION e{}; DWORD cb = 0;
    bool r = GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &cb) && e.TokenIsElevated;
    CloseHandle(tok);
    return r;
}

namespace {

struct Extent { uint64_t vcn, lcn, len; };

template <class T> inline T rd(const uint8_t* p) { T v; memcpy(&v, p, sizeof(T)); return v; }

bool ApplyFixup(uint8_t* rec, uint32_t recSize) {
    uint16_t usaOff = rd<uint16_t>(rec + 4), usaCnt = rd<uint16_t>(rec + 6);
    if (usaCnt < 2 || usaOff + usaCnt * 2u > recSize) return false;
    uint16_t usn = rd<uint16_t>(rec + usaOff);
    for (uint32_t i = 1; i < usaCnt; i++) {
        uint32_t pos = i * 512 - 2;
        if (pos + 2 > recSize) break;
        if (rd<uint16_t>(rec + pos) != usn) return false;
        memcpy(rec + pos, rec + usaOff + i * 2, 2);
    }
    return true;
}

bool DecodeRuns(const uint8_t* p, const uint8_t* end, std::vector<Extent>& out, uint64_t startVcn = 0) {
    int64_t lcn = 0; uint64_t vcn = startVcn;
    while (p < end && *p) {
        uint8_t h = *p++;
        int lenB = h & 15, offB = h >> 4;
        if (lenB == 0 || lenB > 8 || offB > 8 || p + lenB + offB > end) return false;
        uint64_t len = 0;
        for (int i = 0; i < lenB; i++) len |= (uint64_t)p[i] << (8 * i);
        p += lenB;
        if (len == 0 || len > (1ull << 40) || vcn > (1ull << 40)) return false;  // no such volume: a damaged record
        if (offB == 0) { vcn += len; continue; }  // sparse run
        uint64_t uoff = 0;
        for (int i = 0; i < offB; i++) uoff |= (uint64_t)p[i] << (8 * i);
        if (offB < 8 && (p[offB - 1] & 0x80)) uoff |= ~0ull << (8 * offB);
        p += offB;
        lcn = (int64_t)((uint64_t)lcn + uoff);
        if (lcn < 0 || lcn > (1ll << 44)) return false;
        out.push_back({vcn, (uint64_t)lcn, len});
        vcn += len;
    }
    return true;
}

bool AwaitIo(HANDLE h, OVERLAPPED& ov, DWORD& got, const std::atomic<bool>* cancel) {
    while (WaitForSingleObject(ov.hEvent, 30) == WAIT_TIMEOUT) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            CancelIoEx(h, &ov);
            GetOverlappedResult(h, &ov, &got, TRUE);  // drain before the caller releases its buffer
            return false;
        }
    }
    return GetOverlappedResult(h, &ov, &got, FALSE) != FALSE;
}

bool ReadAt(HANDLE h, uint64_t off, void* buf, DWORD len, HANDLE ev, const std::atomic<bool>* cancel) {
    if (cancel && cancel->load(std::memory_order_relaxed)) return false;
    OVERLAPPED ov{};
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    ov.hEvent = ev;
    ResetEvent(ev);
    DWORD got = 0;
    if (!ReadFile(h, buf, len, nullptr, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING) return false;
    }
    if (!AwaitIo(h, ov, got, cancel)) return false;
    return got == len;
}

struct Chunk { uint64_t disk; uint32_t bytes; uint64_t firstRec; };

struct ExtContribution { uint32_t base; uint64_t size, alloc; };
struct ExtName { uint32_t base, parent; int prio; std::wstring name; };

}  // namespace

bool ScanVolumeMft(wchar_t letter, VolScan& out, std::atomic<uint64_t>* progress, std::wstring& err, const std::atomic<bool>* cancel) {
    auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    if (cancelled()) return false;
    double t0 = NowSec();
    wchar_t vpath[] = L"\\\\.\\X:";
    vpath[4] = letter;
    HANDLE h = CreateFileW(vpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) { err = L"open volume failed " + std::to_wstring(GetLastError()); return false; }

    NTFS_VOLUME_DATA_BUFFER vd{}; DWORD cb = 0;
    {
        OVERLAPPED ov{}; ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        BOOL ok = DeviceIoControl(h, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &vd, sizeof(vd), &cb, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) ok = AwaitIo(h, ov, cb, cancel);
        CloseHandle(ov.hEvent);
        if (!ok) { err = L"not NTFS"; CloseHandle(h); return false; }
    }
    const uint32_t recSize = vd.BytesPerFileRecordSegment;
    const uint32_t clus = vd.BytesPerCluster;
    const uint32_t sector = vd.BytesPerSector;
    const uint64_t nRec = (uint64_t)vd.MftValidDataLength.QuadPart / recSize;
    if (recSize < 256 || recSize > 65536 || clus < 512 || clus > (2u << 20) || sector < 512 || sector > 65536 || nRec < 16 || nRec > 0xFFFFFFF0ull) { err = L"bad mft geometry"; CloseHandle(h); return false; }

    HANDLE ev0 = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    uint32_t rd0 = std::max(recSize, sector);
    rd0 = std::max<uint32_t>(4096, (rd0 + sector - 1) / sector * sector);
    uint8_t* r0 = (uint8_t*)VirtualAlloc(nullptr, rd0, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    // Reads go to the volume, or, when the volume refuses raw reads (seen on some system
    // volumes: ERROR_NOT_SUPPORTED), to the same bytes on the physical disk at the partition offset.
    HANDLE rh = h, phys = INVALID_HANDLE_VALUE;
    uint64_t rbase = 0;
    if (!ReadAt(h, 0, r0, 4096, ev0, cancel) && !cancelled()) {
        uint8_t ex[1024]; DWORD cbx = 0;
        OVERLAPPED ov{}; ov.hEvent = ev0;
        ResetEvent(ev0);
        BOOL okx = DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, ex, sizeof(ex), &cbx, &ov);
        if (!okx && GetLastError() == ERROR_IO_PENDING) okx = AwaitIo(h, ov, cbx, cancel);
        auto* de = (VOLUME_DISK_EXTENTS*)ex;
        if (okx && de->NumberOfDiskExtents == 1) {
            wchar_t pd[64]; swprintf_s(pd, L"\\\\.\\PhysicalDrive%lu", de->Extents[0].DiskNumber);
            phys = CreateFileW(pd, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_OVERLAPPED, nullptr);
            if (phys != INVALID_HANDLE_VALUE && ReadAt(phys, (uint64_t)de->Extents[0].StartingOffset.QuadPart, r0, 4096, ev0, cancel) && memcmp(r0 + 3, "NTFS", 4) == 0) {
                rh = phys; rbase = (uint64_t)de->Extents[0].StartingOffset.QuadPart;
                out.viaDisk = true;
                // The physical disk bypasses NTFS: records changed in the last seconds may still sit in its cache.
                // Without this flush a first scan misses new files and lists deleted ones (a second scan "fixed" it).
                HANDLE wv = CreateFileW(vpath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (wv != INVALID_HANDLE_VALUE) {
                    const double tf = NowSec();
                    out.flushed = FlushFileBuffers(wv) != FALSE;
                    out.flushSec = NowSec() - tf;
                    CloseHandle(wv);
                }
            }
        }
    }
    bool okRead = ReadAt(rh, rbase + (uint64_t)vd.MftStartLcn.QuadPart * clus, r0, rd0, ev0, cancel);
    DWORD le = GetLastError();
    if (!okRead || rd<uint32_t>(r0) != 0x454C4946 || !ApplyFixup(r0, recSize)) {
        wchar_t eb[256];
        swprintf_s(eb, L"cannot read $MFT record: read=%d err=%lu sig=%08X rec=%u clus=%u sector=%u lcn=%lld", okRead, le, rd<uint32_t>(r0), recSize, clus, sector, vd.MftStartLcn.QuadPart);
        err = eb; CloseHandle(h); if (phys != INVALID_HANDLE_VALUE) CloseHandle(phys); CloseHandle(ev0); VirtualFree(r0, 0, MEM_RELEASE); return false;
    }
    // Find $DATA (runs) and $BITMAP of $MFT itself. A big or fragmented $MFT keeps them
    // (or further runs of $DATA) in extension records named by $ATTRIBUTE_LIST.
    std::vector<Extent> runs;
    std::vector<uint8_t> bitmap;
    auto readNonres = [&](const std::vector<Extent>& rl, uint64_t dsize, std::vector<uint8_t>& out) {
        uint64_t maxB = 0; for (auto& e : rl) maxB = std::max(maxB, (e.vcn + e.len) * clus);
        if (maxB == 0 || maxB > (1ull << 30)) return false;
        uint8_t* bb = (uint8_t*)VirtualAlloc(nullptr, (SIZE_T)maxB, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!bb) return false;
        bool ok = true;
        for (auto& e : rl) { if (!ReadAt(rh, rbase + e.lcn * clus, bb + e.vcn * clus, (DWORD)(e.len * clus), ev0, cancel)) { ok = false; break; } }
        if (ok) out.assign(bb, bb + std::min<uint64_t>(dsize, maxB));
        VirtualFree(bb, 0, MEM_RELEASE);
        return ok;
    };
    std::vector<uint8_t> attrList;
    std::vector<Extent> bitmapRuns; uint64_t bitmapSize = 0; bool bad = false;
    auto scanAttrs = [&](const uint8_t* rec, bool allowList) {
        uint32_t a = rd<uint16_t>(rec + 0x14);
        uint32_t used = std::min(rd<uint32_t>(rec + 0x18), recSize);
        while (a + 16 <= used) {
            uint32_t type = rd<uint32_t>(rec + a), len = rd<uint32_t>(rec + a + 4);
            if (type == 0xFFFFFFFF || len < 16 || len > used - a) break;
            uint8_t nonres = rec[a + 8], nameLen = rec[a + 9];
            if (len < (nonres ? 0x40u : 0x18u)) { a += len; continue; }
            if (type == 0x20 && allowList) {
                if (!nonres) {
                    uint32_t vl = rd<uint32_t>(rec + a + 16); uint16_t vo = rd<uint16_t>(rec + a + 20);
                    if ((uint64_t)vo + vl <= len) attrList.assign(rec + a + vo, rec + a + vo + vl);
                } else {
                    std::vector<Extent> lr;
                    if (DecodeRuns(rec + a + rd<uint16_t>(rec + a + 32), rec + a + len, lr)) readNonres(lr, rd<uint64_t>(rec + a + 48), attrList);
                }
            } else if (type == 0x80 && nameLen == 0 && nonres) {
                if (!DecodeRuns(rec + a + rd<uint16_t>(rec + a + 32), rec + a + len, runs, rd<uint64_t>(rec + a + 16))) bad = true;
            } else if (type == 0xB0 && nameLen == 0) {
                if (!nonres) {
                    uint32_t vl = rd<uint32_t>(rec + a + 16); uint16_t vo = rd<uint16_t>(rec + a + 20);
                    if ((uint64_t)vo + vl <= len) bitmap.assign(rec + a + vo, rec + a + vo + vl);
                } else {
                    if (rd<uint64_t>(rec + a + 16) == 0) bitmapSize = rd<uint64_t>(rec + a + 48);
                    if (!DecodeRuns(rec + a + rd<uint16_t>(rec + a + 32), rec + a + len, bitmapRuns, rd<uint64_t>(rec + a + 16))) bitmapSize = 0;
                }
            }
            a += len;
        }
    };
    scanAttrs(r0, true);
    if (!attrList.empty()) {
        // entries: type u32, length u16, nameLen u8, nameOff u8, startVcn u64, ref u64, id u16
        std::vector<std::pair<uint64_t, uint64_t>> refs;  // (startVcn, record)
        for (size_t p = 0; p + 26 <= attrList.size();) {
            uint32_t type = rd<uint32_t>(attrList.data() + p);
            uint16_t len = rd<uint16_t>(attrList.data() + p + 4);
            uint8_t nl = attrList[p + 6];
            uint64_t ref = rd<uint64_t>(attrList.data() + p + 16) & 0xFFFFFFFFFFFFull;
            if (len < 26) break;
            if ((type == 0x80 || type == 0xB0) && nl == 0 && ref != 0) refs.push_back({rd<uint64_t>(attrList.data() + p + 8), ref});
            p += len;
        }
        std::sort(refs.begin(), refs.end());
        refs.erase(std::unique(refs.begin(), refs.end(), [](auto& x, auto& y) { return x.second == y.second; }), refs.end());
        uint8_t* rx = (uint8_t*)VirtualAlloc(nullptr, std::max<uint32_t>(clus, rd0) * 2, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        std::vector<uint64_t> done;
        for (auto& [vcn0, rec] : refs) {
            if (std::find(done.begin(), done.end(), rec) != done.end()) continue;
            done.push_back(rec);
            if (rec >= nRec) continue;
            uint64_t byte = rec * recSize, vcn = byte / clus;
            const Extent* ex = nullptr;
            for (auto& e : runs) if (vcn >= e.vcn && vcn < e.vcn + e.len) { ex = &e; break; }
            if (!ex) continue;
            uint64_t disk = (ex->lcn + (vcn - ex->vcn)) * clus;
            uint32_t inCl = (uint32_t)(byte % clus);
            uint32_t rlen = std::max<uint32_t>(clus, rd0);
            if (!ReadAt(rh, rbase + disk, rx, rlen, ev0, cancel)) continue;
            uint8_t* r = rx + inCl;
            if (rd<uint32_t>(r) != 0x454C4946 || !ApplyFixup(r, recSize)) continue;
            scanAttrs(r, false);
        }
        VirtualFree(rx, 0, MEM_RELEASE);
        std::sort(runs.begin(), runs.end(), [](const Extent& x, const Extent& y) { return x.vcn < y.vcn; });
        runs.erase(std::unique(runs.begin(), runs.end(), [](const Extent& x, const Extent& y) { return x.vcn == y.vcn; }), runs.end());
    }
    if (bitmap.empty() && !bitmapRuns.empty()) readNonres(bitmapRuns, bitmapSize, bitmap);
    VirtualFree(r0, 0, MEM_RELEASE);
    CloseHandle(ev0);
    if (bitmap.size() < (nRec + 7) / 8) bitmap.clear();  // incomplete: every record is read instead of trusting it
    // A table known only in part must not pass for the whole drive: the caller reads the folders instead.
    std::vector<Extent> known = runs;
    std::sort(known.begin(), known.end(), [](const Extent& x, const Extent& y) { return x.vcn < y.vcn; });
    uint64_t upTo = 0;
    for (auto& e : known) { if (e.vcn != upTo) break; upTo += e.len; }  // no gaps, and no piece twice: two threads would fill the same items
    if (!known.empty() && upTo != known.back().vcn + known.back().len) bad = true;
    if (bad || upTo * clus < nRec * recSize) runs.clear();
    if (runs.empty()) { err = L"$MFT is not known completely"; CloseHandle(h); if (phys != INVALID_HANDLE_VALUE) CloseHandle(phys); return false; }

    // Build read chunks along the MFT extents, skipping chunks with no records in use.
    const uint32_t CH = 4u << 20;  // 4 MB per request
    std::vector<Chunk> chunks;
    auto anyUsed = [&](uint64_t first, uint64_t count) {
        if (bitmap.empty()) return true;
        uint64_t end = first + count;
        for (uint64_t r = first; r < end;) {
            uint64_t byte = r >> 3;
            if (byte >= bitmap.size()) return false;
            if ((r & 7) == 0 && r + 64 <= end && byte + 8 <= bitmap.size()) {
                if (rd<uint64_t>(bitmap.data() + byte) != 0) return true;
                r += 64; continue;
            }
            if (bitmap[byte] & (1 << (r & 7))) return true;
            r++;
        }
        return false;
    };
    // Only in-use stretches are read: 64 KB blocks with no record in use are skipped,
    // neighbouring used blocks merge into requests of up to 4 MB.
    uint64_t BLK = std::max<uint64_t>(65536, clus);
    BLK = (BLK + recSize - 1) / recSize * recSize;
    uint64_t skipped = 0;
    for (auto& e : runs) {
        uint64_t bytes = e.len * clus;
        uint64_t vbyte = e.vcn * clus;
        uint64_t o = 0;
        auto blockUsed = [&](uint64_t at, uint64_t& b) {
            b = std::min<uint64_t>(BLK, bytes - at);
            uint64_t fr = (vbyte + at) / recSize;
            if (fr >= nRec) return -1;
            uint64_t cnt = std::min<uint64_t>(b / recSize, nRec - fr);
            return anyUsed(fr, cnt) ? 1 : 0;
        };
        while (o < bytes) {
            uint64_t b;
            int u = blockUsed(o, b);
            if (u < 0) break;
            if (u == 0) { o += b; skipped += b; continue; }
            uint64_t start = o;
            while (o < bytes && o - start < CH) {
                int uu = blockUsed(o, b);
                if (uu != 1 || o - start + b > CH) break;
                o += b;
            }
            uint64_t firstRec = (vbyte + start) / recSize;
            uint64_t len = o - start;
            uint64_t cnt = len / recSize;
            if (firstRec + cnt > nRec) { cnt = nRec - firstRec; len = (cnt * recSize + sector - 1) / sector * sector; }
            if (cnt) chunks.push_back({e.lcn * clus + start, (uint32_t)len, firstRec});
        }
    }
    out.skippedBytes = skipped;

    std::vector<std::vector<wchar_t>> chunkNames;
    try { out.nodes.assign((size_t)nRec, Node{}); chunkNames.resize(chunks.size()); }
    catch (...) { err = L"not enough memory"; CloseHandle(h); if (phys != INVALID_HANDLE_VALUE) CloseHandle(phys); return false; }
    unsigned T = std::min(16u, std::max(2u, std::thread::hardware_concurrency()));
    if (const char* e = getenv("WT_MFT_THREADS")) T = std::clamp(atoi(e), 1, 64);
    std::vector<std::vector<ExtContribution>> extC(T);
    std::vector<std::vector<ExtName>> extN(T);
    std::atomic<size_t> nextChunk{0};
    std::atomic<bool> fail{false};
    std::atomic<uint64_t> bytesRead{0}, ioNs{0}, parseNs{0};
    Node* nodes = out.nodes.data();

    auto worker = [&](unsigned tid) {
        uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, CH, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!buf || !ev) fail = true;
        size_t ci;
        try {
        while (!fail && !cancelled() && (ci = nextChunk.fetch_add(1)) < chunks.size()) {
            const Chunk& c = chunks[ci];
            double r0 = NowSec();
            if (!ReadAt(rh, rbase + c.disk, buf, c.bytes, ev, cancel)) { fail = true; break; }
            double r1 = NowSec();
            ioNs += (uint64_t)((r1 - r0) * 1e9);
            bytesRead += c.bytes;
            auto& names = chunkNames[ci];
            names.reserve(c.bytes / recSize * 14);
            uint32_t cnt = c.bytes / recSize;
            for (uint32_t k = 0; k < cnt; k++) {
                if ((k & 255) == 0 && cancelled()) break;
                uint64_t idx = c.firstRec + k;
                if (idx >= nRec) break;
                uint8_t* r = buf + (size_t)k * recSize;
                if (rd<uint32_t>(r) != 0x454C4946) continue;
                uint16_t rflags = rd<uint16_t>(r + 0x16);
                if (!(rflags & 1)) continue;
                if (!ApplyFixup(r, recSize)) continue;
                uint64_t baseRef = rd<uint64_t>(r + 0x20) & 0xFFFFFFFFFFFFull;
                bool isExt = baseRef != 0 && baseRef != idx;
                uint32_t a = rd<uint16_t>(r + 0x14);
                uint32_t used = std::min(rd<uint32_t>(r + 0x18), recSize);
                uint64_t size = 0, alloc = 0, mt = 0; uint32_t fattr = 0;
                int bestPrio = 0; uint32_t bestParent = NONE; const uint8_t* bestName = nullptr; uint32_t bestLen = 0;
                struct Lk { uint32_t parent; const uint8_t* name; uint32_t len; } links[64]; int nLinks = 0;
                while (a + 16 <= used) {
                    uint32_t type = rd<uint32_t>(r + a), len = rd<uint32_t>(r + a + 4);
                    if (type == 0xFFFFFFFF || len < 16 || len > used - a) break;
                    uint8_t nonres = r[a + 8], nameLen = r[a + 9];
                    if (nonres ? len < 0x40 : len < 0x18) { a += len; continue; }  // malformed header
                    if (!nonres && rd<uint16_t>(r + a + 20) + (uint64_t)rd<uint32_t>(r + a + 16) > len) { a += len; continue; }
                    if (type == 0x10 && !nonres) {
                        uint16_t vo = rd<uint16_t>(r + a + 20);
                        if (a + vo + 36 <= used) { mt = rd<uint64_t>(r + a + vo + 8); fattr = rd<uint32_t>(r + a + vo + 32); }
                    } else if (type == 0x30 && !nonres) {
                        uint16_t vo = rd<uint16_t>(r + a + 20);
                        const uint8_t* v = r + a + vo;
                        if (!((a + vo) & 1) && a + vo + 66 <= used) {  // text at an odd place is damage, not a name
                            uint32_t nl = v[64]; uint8_t ns = v[65];
                            if (a + vo + 66 + nl * 2 <= used) {
                                int prio = (ns == 1 || ns == 3) ? 3 : (ns == 0 ? 2 : 1);
                                if (ns != 2 && nLinks < 64) links[nLinks++] = {(uint32_t)(rd<uint64_t>(v) & 0xFFFFFFFFFFFFull), v + 66, nl};
                                if (prio > bestPrio) {
                                    bestPrio = prio;
                                    bestParent = (uint32_t)(rd<uint64_t>(v) & 0xFFFFFFFFFFFFull);
                                    bestName = v + 66; bestLen = nl;
                                }
                            }
                        }
                    } else if (type == 0x80) {
                        if (nonres) {
                            if (rd<uint64_t>(r + a + 16) == 0) {
                                uint16_t af = rd<uint16_t>(r + a + 12);
                                uint64_t as = rd<uint64_t>(r + a + 40);
                                uint64_t ds = rd<uint64_t>(r + a + 48);
                                if ((af & 0x8001) && len >= 72) as = rd<uint64_t>(r + a + 64);
                                if (nameLen == 0) size += ds;
                                alloc += as;
                            }
                        } else if (nameLen == 0) {
                            size += rd<uint32_t>(r + a + 16);
                        }
                    }
                    a += len;
                }
                if (idx == 8) alloc = 0;  // $BadClus:$Bad spans the whole volume as a sparse stream
                if (isExt) {
                    if (baseRef < nRec) {
                        if (size || alloc) extC[tid].push_back({(uint32_t)baseRef, size, alloc});
                        for (int q = 0; q < nLinks; q++)
                            extN[tid].push_back(ExtName{(uint32_t)baseRef, links[q].parent, 3, std::wstring((const wchar_t*)links[q].name, links[q].len)});
                    }
                    continue;
                }
                // extra hard links (other non-DOS names) become their own entries, like Explorer and WizTree show them
                for (int q = 0; q < nLinks; q++) {
                    if (links[q].name == bestName) continue;
                    extN[tid].push_back(ExtName{(uint32_t)idx, links[q].parent, -1, std::wstring((const wchar_t*)links[q].name, links[q].len)});
                }
                Node& n = nodes[idx];
                n.size += size; n.alloc += alloc;  // base record only touched by this thread
                n.mtime = FileTimeToUnix(mt);
                n.ext = NONE;
                uint16_t f = (rflags & 2) ? NF_DIR : 0;
                if (fattr & FILE_ATTRIBUTE_HIDDEN) f |= NF_HIDDEN;
                if (fattr & FILE_ATTRIBUTE_SYSTEM) f |= NF_SYSTEM;
                if (fattr & FILE_ATTRIBUTE_READONLY) f |= NF_READONLY;
                if (fattr & FILE_ATTRIBUTE_COMPRESSED) f |= NF_COMPRESSED;
                if (fattr & FILE_ATTRIBUTE_SPARSE_FILE) f |= NF_SPARSE;
                if (fattr & FILE_ATTRIBUTE_REPARSE_POINT) f |= NF_REPARSE;
                if (bestName) {
                    f |= NF_LIVE;
                    n.parent = bestParent;
                    n.nameOff = (uint32_t)names.size();
                    n.nameLen = (uint16_t)bestLen;
                    names.insert(names.end(), (const wchar_t*)bestName, (const wchar_t*)bestName + bestLen);
                } else {
                    n.parent = NONE;
                    n.nameOff = NONE;  // may get a name from an extension record
                }
                n.flags = f;
            }
            parseNs += (uint64_t)((NowSec() - r1) * 1e9);
            if (progress) progress->fetch_add(cnt);
        }
        } catch (...) { fail = true; }  // out of memory
        if (ev) CloseHandle(ev);
        if (buf) VirtualFree(buf, 0, MEM_RELEASE);
    };
    std::vector<std::thread> ws;
    try { for (unsigned t = 0; t < T; t++) ws.emplace_back(worker, t); } catch (...) { if (ws.empty()) fail = true; }  // fewer threads are fine too
    for (auto& w : ws) w.join();
    double tRead = NowSec() - t0;
    CloseHandle(h);
    if (phys != INVALID_HANDLE_VALUE) CloseHandle(phys);
    if (fail || cancelled()) { err = cancelled() ? L"cancelled" : L"read error or not enough memory"; out.nodes.clear(); return false; }

    // Concatenate names: rebase chunk-local offsets.
    std::vector<uint64_t> base(chunks.size() + 1, 0);
    for (size_t i = 0; i < chunks.size(); i++) base[i + 1] = base[i] + chunkNames[i].size();
    out.names.resize((size_t)base[chunks.size()]);
    ParallelFor(chunks.size(), [&](size_t ci) {
        if (cancelled()) return;
        auto& nm = chunkNames[ci];
        if (!nm.empty()) memcpy(out.names.data() + base[ci], nm.data(), nm.size() * 2);
        uint32_t cnt = chunks[ci].bytes / recSize;
        uint64_t end = std::min<uint64_t>(nRec, chunks[ci].firstRec + cnt);
        for (uint64_t i = chunks[ci].firstRec; i < end; i++) {
            if ((i & 4095) == 0 && cancelled()) return;
            Node& n = nodes[i];
            if ((n.flags & NF_LIVE) && n.nameOff != NONE) n.nameOff += (uint32_t)base[ci];
        }
        std::vector<wchar_t>().swap(nm);
    });
    if (cancelled()) { out.nodes.clear(); out.names.clear(); return false; }
    // Extension records.
    for (auto& v : extC)
        for (auto& e : v) { nodes[e.base].size += e.size; nodes[e.base].alloc += e.alloc; }
    std::vector<ExtName*> extra;
    for (auto& v : extN)
        for (auto& e : v) {
            Node& n = nodes[e.base];
            if (e.prio < 0) { extra.push_back(&e); continue; }   // hard link of a base record
            if (n.flags & NF_LIVE) { extra.push_back(&e); continue; }  // link from an extension record
            if (n.nameOff != NONE) continue;  // base record not in use (never parsed)
            n.parent = e.parent;
            n.nameOff = (uint32_t)out.names.size();
            n.nameLen = (uint16_t)e.name.size();
            out.names.insert(out.names.end(), e.name.begin(), e.name.end());
            n.flags |= NF_LIVE;
        }
    size_t linkCount = 0;
    for (ExtName* e : extra) {
        if (cancelled()) { out.nodes.clear(); out.names.clear(); return false; }
        const Node& b = out.nodes[e->base];
        if (!(b.flags & NF_LIVE)) continue;
        // skip the primary name itself (same parent and same text)
        if (b.parent == e->parent && b.nameLen == e->name.size() &&
            memcmp(out.names.data() + b.nameOff, e->name.data(), e->name.size() * 2) == 0) continue;
        Node x = b;
        x.alloc = 0;  // the clusters belong to the file once; extra names show its size but take no space
        x.parent = e->parent;
        x.nameOff = (uint32_t)out.names.size();
        x.nameLen = (uint16_t)e->name.size();
        out.names.insert(out.names.end(), e->name.begin(), e->name.end());
        out.nodes.push_back(x);
        linkCount++;
    }
    nodes = out.nodes.data();
    // Root and orphans.
    const uint32_t root = 5;
    {
        Node& rn = nodes[root];
        std::wstring rname = std::wstring(1, letter) + L":\\";
        rn.nameOff = (uint32_t)out.names.size();
        rn.nameLen = (uint16_t)rname.size();
        out.names.insert(out.names.end(), rname.begin(), rname.end());
        rn.flags |= NF_LIVE | NF_DIR | NF_VOLROOT;
        rn.parent = NONE;
    }
    const uint64_t nAll = out.nodes.size();
    ParallelFor((size_t)((nAll + 65535) / 65536), [&](size_t b) {
        if (cancelled()) return;
        uint64_t s = b * 65536, e = std::min<uint64_t>(nAll, s + 65536);
        for (uint64_t i = s; i < e; i++) {
            if ((i & 4095) == 0 && cancelled()) return;
            Node& n = nodes[i];
            if (!(n.flags & NF_LIVE) || i == root) continue;
            if (n.flags & NF_DIR) { n.size = 0; n.alloc = 0; }
            uint32_t p = n.parent;
            if (p >= nRec || p == i || !(nodes[p].flags & NF_LIVE) || !(nodes[p].flags & NF_DIR)) n.parent = root;
        }
    });
    if (cancelled()) { out.nodes.clear(); out.names.clear(); return false; }
    out.rootIdx = root;
    out.mft = true;
    out.bytesRead = bytesRead;
    out.ioSec = ioNs / 1e9; out.parseSec = parseNs / 1e9; out.threads = T; out.links = linkCount; out.readWall = tRead;
    out.seconds = NowSec() - t0;
    return true;
}
