// Update check against the GitHub releases of the project and download of the newer installer.
// The only request is an anonymous GET of the public "latest release" JSON; nothing about the user is sent.
#include "common.h"
#include <winhttp.h>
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
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
        const wchar_t* hdr = L"Accept: application/vnd.github+json\r\n";
        if (WinHttpSendRequest(r, hdr, (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
            if (status == 200) {
                FILE* f = nullptr;
                if (saveTo) _wfopen_s(&f, saveTo, L"wb");
                ok = !saveTo || f;
                DWORD avail = 0;
                std::vector<char> buf(1 << 16);
                while (ok && WinHttpQueryDataAvailable(r, &avail) && avail) {
                    DWORD got = 0;
                    if (!WinHttpReadData(r, buf.data(), std::min<DWORD>(avail, (DWORD)buf.size()), &got) || !got) break;
                    if (f) fwrite(buf.data(), 1, got, f); else body.append(buf.data(), got);
                }
                if (f) fclose(f);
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

// Returns true and fills version + installer URL when the latest release is newer than this build.
bool CheckForUpdate(std::wstring& version, std::wstring& url) {
    std::string j;
    if (!HttpGet(L"api.github.com", WT_REPO_API, j)) return false;
    std::string tag = JsonString(j, "tag_name");
    if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);
    const char* cur = getenv("WT_FAKE_VERSION");  // test hook: pretend to be an older build
    if (tag.empty() || CompareVersions(cur ? cur : WT_VERSION, tag) >= 0) return false;
    // the setup asset: "...-Setup-x64.exe"
    size_t p = 0;
    std::string found;
    while ((p = j.find("\"browser_download_url\"", p)) != std::string::npos) {
        std::string u = JsonString(j, "browser_download_url", p);
        if (u.size() > 14 && u.compare(u.size() - 14, 14, "-Setup-x64.exe") == 0) { found = u; break; }
        p++;
    }
    if (found.empty()) return false;
    version.assign(tag.begin(), tag.end());
    url.assign(found.begin(), found.end());
    return true;
}

bool DownloadFile(const std::wstring& url, const std::wstring& path) {
    // https://host/path
    if (url.rfind(L"https://", 0) != 0) return false;
    size_t slash = url.find(L'/', 8);
    if (slash == std::wstring::npos) return false;
    std::wstring host = url.substr(8, slash - 8), rest = url.substr(slash);
    if (host != L"github.com" && host.find(L".githubusercontent.com") == std::wstring::npos) return false;  // only the project's own release assets
    std::string dummy;
    return HttpGet(host.c_str(), rest, dummy, path.c_str());
}
