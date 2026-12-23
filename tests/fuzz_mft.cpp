// Coverage guided fuzzing of the MFT reader: the input says which bytes of a good made-up disk to change and how.
#define wmain RobustnessMain
#include "robustness_tests.cpp"
#undef wmain
extern "C" int LLVMFuzzerInitialize(int*, char***) { _putenv("WT_MFT_THREADS=1"); SetErrorMode(SEM_FAILCRITICALERRORS); return 0; }
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t n) {
    static std::vector<uint8_t> good; if (good.empty()) { MakeDisk(); good = disk; } else disk = good;
    while (n >= 4) {  // record (0 and 15 hold the table itself), offset, length, bytes
        const uint32_t rec = p[0] < 60 ? 0 : p[0] < 100 ? 15 : p[0]; const size_t at = (p[1] | p[2] << 8) % Rec, len = std::min<size_t>({(size_t)(p[3] % 32 + 1), n - 4, Rec - at});
        memcpy(disk.data() + RecordAt(rec) + at, p + 4, len);
        // the sector marks are put right again, or every change near a sector's end would only be refused
        for (int i = 0; i < 2 && p[3] < 224; i++) put<uint16_t>(disk.data() + RecordAt(rec) + 510 + i * 512, rd<uint16_t>(disk.data() + RecordAt(rec) + 0x30));
        p += 4 + len; n -= 4 + len;
    }
    bool ok; Use(ok); return 0;
}
