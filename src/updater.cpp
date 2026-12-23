// Update check against the GitHub releases of the project and download of the newer installer.
// The only request is an anonymous GET of the public "latest release" JSON; nothing about the user is sent.
#include "common.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <cstdio>
#include <cstdlib>

#define WT_REPO_API L"/repos/So2K/WarpTree/releases/latest"

static bool HttpGet(const wchar_t* host, const std::wstring& path, std::string& body, const wchar_t* saveTo = nullptr, int depth = 0) {
    if (depth > 5) return false;
    HINTERNET s = WinHttpOpen(L"WarpTree/" WT_VERSION_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 8000, 8000, 15000, 60000);
    HINTERNET c = WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = false;
    if (r) {
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
        const wchar_t* hdr = L"Accept: application/vnd.github+json\r\n";
        if (WinHttpSendRequest(r, hdr, (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
            if (status == 200) {
                FILE* f = nullptr;
                if (saveTo) _wfopen_s(&f, saveTo, L"wb");
                ok = !saveTo || f;
                wchar_t len[32] = {}; DWORD ls = sizeof(len);
                const uint64_t expect = WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &ls, nullptr) ? _wcstoui64(len, nullptr, 10) : 0;
                uint64_t have = 0;
                DWORD avail = 0;
                std::vector<char> buf(1 << 16);
                while (ok) {
                    DWORD got = 0;
                    if (!WinHttpQueryDataAvailable(r, &avail)) { ok = false; break; }
                    if (!avail) break;
                    if (!WinHttpReadData(r, buf.data(), std::min<DWORD>(avail, (DWORD)buf.size()), &got) || !got) { ok = false; break; }
                    if (f) ok = fwrite(buf.data(), 1, got, f) == got; else body.append(buf.data(), got);
                    have += got;
                }
                if (expect && have != expect) ok = false;  // the connection broke: half an installer must not run
                if (f) { if (fclose(f)) ok = false; if (!ok) DeleteFileW(saveTo); }
            }
        }
        WinHttpCloseHandle(r);
    }
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

static std::string JsonString(const std::string& j, const std::string& key, size_t from = 0) {
    size_t k = j.find("\"" + key + "\"", from);
    if (k == std::string::npos) return "";
    size_t q = j.find('"', j.find(':', k) + 1);
    if (q == std::string::npos) return "";
    size_t e = j.find('"', q + 1);
    return e == std::string::npos ? "" : j.substr(q + 1, e - q - 1);
}

static int CompareVersions(const std::string& a, const std::string& b) {
    int x[3] = {}, y[3] = {};
    sscanf_s(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf_s(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

// Fills the version, the installer URL and its SHA-256 when the release is newer than `current`.
// GitHub computes the hash itself when the file is uploaded; a release without one is not installed.
bool ParseRelease(const std::string& j, const char* current, UpdateInfo& info) {
    std::string tag = JsonString(j, "tag_name");
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    if (tag.empty() || tag.size() > 20 || tag.find_first_not_of("0123456789.") != std::string::npos) return false;  // it becomes a file name
    if (CompareVersions(current, tag) >= 0) return false;
    const std::string key = "\"browser_download_url\"", tail = "-Setup-x64.exe";
    for (size_t before = 0, p = 0; (p = j.find(key, p)) != std::string::npos; before = p += key.size()) {
        std::string u = JsonString(j, "browser_download_url", p);
        if (!u.ends_with(tail)) continue;
        // "digest" stands before the URL inside the same asset
        const std::string mark = "\"sha256:";
        size_t d = j.rfind(mark, p);
        if (d == std::string::npos || d < before) return false;
        std::string sha = j.substr(d + mark.size(), 64);
        if (sha.size() != 64 || sha.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
        info.version.assign(tag.begin(), tag.end());
        info.url.assign(u.begin(), u.end());
        info.sha256.assign(sha.begin(), sha.end());
        return true;
    }
    return false;
}

bool CheckForUpdate(UpdateInfo& info) {
    std::string j;
    if (!HttpGet(L"api.github.com", WT_REPO_API, j)) return false;
    const char* cur = getenv("WT_FAKE_VERSION");  // test hook: pretend to be an older build
    return ParseRelease(j, cur ? cur : WT_VERSION, info);
}

// The file stays open (others may only read it) from the check until the installer has started.
HANDLE OpenVerified(const std::wstring& path, const std::wstring& sha256) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return f;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h, nullptr, 0, nullptr, 0, 0) == 0;
    std::vector<UCHAR> buf(1 << 16);
    for (DWORD got = 0; ok;) {
        if (!ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr)) ok = false;
        else if (!got) break;
        else ok = BCryptHashData(h, buf.data(), got, 0) == 0;
    }
    UCHAR sum[32] = {};
    ok = ok && BCryptFinishHash(h, sum, sizeof(sum), 0) == 0;
    if (h) BCryptDestroyHash(h);
    wchar_t hex[65] = {};
    for (int i = 0; i < 32; i++) swprintf_s(hex + i * 2, 3, L"%02x", sum[i]);
    if (ok && _wcsicmp(hex, sha256.c_str()) == 0) return f;
    CloseHandle(f);
    return INVALID_HANDLE_VALUE;
}

bool DownloadFile(const std::wstring& url, const std::wstring& path) {
    // https://host/path
    if (url.rfind(L"https://", 0) != 0) return false;
    size_t slash = url.find(L'/', 8);
    if (slash == std::wstring::npos) return false;
    std::wstring host = url.substr(8, slash - 8), rest = url.substr(slash);
    if (host != L"github.com" && !host.ends_with(L".githubusercontent.com")) return false;  // only the project's own release assets
    std::string dummy;
    return HttpGet(host.c_str(), rest, dummy, path.c_str());
}
