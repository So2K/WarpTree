// --demo: a synthetic but realistic drive for screenshots and videos (no real files, no personal data).
#include "common.h"
#include <memory>
#include <cmath>
#include <random>

namespace {
struct Gen {
    VolScan* s;
    std::mt19937_64 rng{20261130};
    uint32_t now = 1764460800;  // 2025-11-30
    double U() { return std::uniform_real_distribution<double>(0, 1)(rng); }
    uint64_t LogN(double mu, double sigma) { return (uint64_t)std::exp(std::normal_distribution<double>(mu, sigma)(rng)); }
    uint32_t Add(uint32_t parent, const std::wstring& name, bool dir, uint64_t size = 0) {
        Node n{};
        n.parent = parent;
        n.nameOff = (uint32_t)s->names.size(); n.nameLen = (uint16_t)name.size();
        s->names.insert(s->names.end(), name.begin(), name.end());
        n.flags = NF_LIVE | (dir ? NF_DIR : 0);
        n.ext = NONE;
        n.size = size; n.alloc = dir ? 0 : (size + 4095) / 4096 * 4096;
        n.mtime = now - (uint32_t)(U() * 86400 * 900);
        s->nodes.push_back(n);
        return (uint32_t)s->nodes.size() - 1;
    }
    uint32_t Dir(uint32_t p, const std::wstring& n) { return Add(p, n, true); }
    void Files(uint32_t dir, int count, const wchar_t* stem, const std::vector<const wchar_t*>& exts, double mu, double sigma) {
        for (int i = 0; i < count; i++) {
            wchar_t b[96];
            swprintf_s(b, L"%s_%04d.%s", stem, (int)(U() * 9999), exts[(size_t)(U() * exts.size()) % exts.size()]);
            Add(dir, b, false, LogN(mu, sigma));
        }
    }
    void NodeModules(uint32_t p, int packages) {
        uint32_t nm = Dir(p, L"node_modules");
        static const wchar_t* pk[] = {L"react", L"lodash", L"webpack", L"typescript", L"esbuild", L"@babel", L"eslint", L"vite", L"rxjs", L"three",
                                      L"axios", L"jest", L"prettier", L"sass", L"date-fns", L"zod", L"chalk", L"semver", L"uuid", L"core-js"};
        for (int i = 0; i < packages; i++) {
            wchar_t b[64]; swprintf_s(b, L"%s%s", pk[i % 20], i >= 20 ? (L"-" + std::to_wstring(i)).c_str() : L"");
            uint32_t d = Dir(nm, b);
            uint32_t dist = Dir(d, L"dist");
            Files(dist, 8 + (int)(U() * 40), L"index", {L"js", L"mjs", L"d.ts", L"map"}, 8.5, 1.4);
            Files(d, 3, L"package", {L"json", L"md"}, 7.5, 1.0);
        }
    }
    void Game(uint32_t common, const std::wstring& name, double gb) {
        uint32_t g = Dir(common, name);
        uint32_t content = Dir(g, L"Content");
        uint32_t paks = Dir(content, L"Paks");
        int n = 3 + (int)(U() * 6);
        for (int i = 0; i < n; i++) {
            wchar_t b[64]; swprintf_s(b, L"pakchunk%d-Windows.pak", i);
            Add(paks, b, false, (uint64_t)(gb * 1e9 * (i == 0 ? 0.55 : 0.45 / n) * (0.8 + 0.4 * U())));
        }
        uint32_t movies = Dir(content, L"Movies");
        Files(movies, 6 + (int)(U() * 10), L"cinematic", {L"bk2", L"mp4"}, 18.5, 0.8);
        uint32_t bin = Dir(g, L"Binaries");
        uint32_t w64 = Dir(bin, L"Win64");
        Files(w64, 30, L"module", {L"dll"}, 14.5, 1.3);
        Add(w64, name.substr(0, std::min<size_t>(10, name.size())) + L"-Win64-Shipping.exe", false, LogN(18.3, 0.3));
        uint32_t saves = Dir(g, L"Saved");
        Files(saves, 12, L"save", {L"sav"}, 12, 1);
    }
};
}  // namespace

std::shared_ptr<VolScan> MakeDemoScan() {
    auto s = std::make_shared<VolScan>();
    s->root = L"X:\\";
    s->label = L"Demo";
    s->fs = L"NTFS";
    Gen g; g.s = s.get();
    uint32_t r = g.Add(NONE, L"X:\\", true);
    s->nodes[r].flags |= NF_VOLROOT;
    s->rootIdx = r;
    // Users
    uint32_t users = g.Dir(r, L"Users"), alex = g.Dir(users, L"Alex");
    uint32_t videos = g.Dir(alex, L"Videos");
    uint32_t trips = g.Dir(videos, L"Trips 2025");
    g.Files(trips, 60, L"GX01", {L"mp4"}, 21.0, 0.9);
    uint32_t edits = g.Dir(videos, L"Edits");
    g.Files(edits, 25, L"final_cut", {L"mov", L"mp4"}, 21.4, 0.8);
    uint32_t obs = g.Dir(videos, L"Captures");
    g.Files(obs, 140, L"replay", {L"mkv"}, 20.0, 1.1);
    uint32_t pics = g.Dir(alex, L"Pictures");
    for (int y = 2019; y <= 2025; y++) {
        uint32_t yd = g.Dir(pics, std::to_wstring(y));
        for (int mth = 1; mth <= 12; mth++) {
            wchar_t b[16]; swprintf_s(b, L"%04d-%02d", y, mth);
            uint32_t md = g.Dir(yd, b);
            g.Files(md, 20 + (int)(g.U() * 120), L"IMG", {L"jpg", L"jpg", L"heic", L"png"}, 15.0, 0.6);
            if (y >= 2023) g.Files(md, (int)(g.U() * 40), L"DSC", {L"arw", L"cr3"}, 17.3, 0.3);
        }
    }
    uint32_t docs = g.Dir(alex, L"Documents");
    g.Files(docs, 400, L"doc", {L"pdf", L"docx", L"xlsx", L"pptx", L"txt"}, 11.5, 1.6);
    uint32_t music = g.Dir(alex, L"Music");
    for (int a = 0; a < 60; a++) {
        uint32_t al = g.Dir(music, L"Album " + std::to_wstring(a + 1));
        g.Files(al, 8 + (int)(g.U() * 10), L"track", {L"flac", L"mp3"}, 17.0, 0.5);
    }
    uint32_t dl = g.Dir(alex, L"Downloads");
    g.Files(dl, 180, L"download", {L"zip", L"exe", L"msi", L"7z", L"pdf", L"iso"}, 17.0, 2.2);
    uint32_t appdata = g.Dir(alex, L"AppData"), local = g.Dir(appdata, L"Local");
    uint32_t chrome = g.Dir(g.Dir(g.Dir(local, L"Google"), L"Chrome"), L"User Data");
    uint32_t cache = g.Dir(g.Dir(chrome, L"Default"), L"Cache");
    g.Files(cache, 9000, L"f", {L"tmp"}, 9.0, 1.8);
    uint32_t temp = g.Dir(local, L"Temp");
    g.Files(temp, 3000, L"tmp", {L"tmp", L"log", L"dmp"}, 10.0, 2.4);
    uint32_t npmc = g.Dir(local, L"npm-cache");
    g.Files(npmc, 6000, L"content", {L"tgz"}, 10.5, 1.5);
    // Games
    uint32_t games = g.Dir(r, L"Games"), steam = g.Dir(games, L"SteamLibrary"), sa = g.Dir(steam, L"steamapps"), common = g.Dir(sa, L"common");
    const wchar_t* gn[] = {L"Starfall Odyssey", L"Iron Harbor", L"Neon Drift", L"Echoes of Ash", L"Tidebreaker", L"Pixel Farm", L"Cold Orbit", L"Ember Knights"};
    double gs[] = {118, 74, 52, 46, 31, 3.4, 22, 15};
    for (int i = 0; i < 8; i++) g.Game(common, gn[i], gs[i]);
    // Projects
    uint32_t proj = g.Dir(r, L"Projects");
    const wchar_t* web[] = {L"shop-frontend", L"dashboard", L"landing-page", L"chat-app", L"portfolio"};
    for (int i = 0; i < 5; i++) {
        uint32_t p = g.Dir(proj, web[i]);
        g.NodeModules(p, 90 + (int)(g.U() * 160));
        uint32_t src = g.Dir(p, L"src");
        g.Files(src, 120, L"component", {L"tsx", L"ts", L"css"}, 8.5, 1.0);
        uint32_t git = g.Dir(p, L".git");
        g.Files(g.Dir(git, L"objects"), 800, L"obj", {L"pack", L"idx"}, 9.5, 2.0);
    }
    uint32_t eng = g.Dir(proj, L"game-engine");
    uint32_t inter = g.Dir(g.Dir(eng, L"Intermediate"), L"Build");
    g.Files(inter, 2500, L"unity", {L"obj", L"pch", L"lib"}, 15.5, 1.6);
    g.Files(g.Dir(eng, L"Binaries"), 40, L"Engine", {L"pdb", L"dll"}, 19.0, 1.2);
    uint32_t assets = g.Dir(eng, L"Assets");
    for (int i = 0; i < 40; i++) g.Files(g.Dir(assets, L"Pack_" + std::to_wstring(i)), 60, L"tex", {L"png", L"tga", L"fbx", L"wav"}, 15.5, 1.3);
    uint32_t vm = g.Dir(r, L"VirtualMachines");
    g.Add(g.Dir(vm, L"Ubuntu"), L"ubuntu-24.04.vhdx", false, 64ull << 30);
    g.Add(g.Dir(vm, L"Windows Dev"), L"win11-dev.vhdx", false, 96ull << 30);
    // System
    uint32_t pf = g.Dir(r, L"Program Files");
    const wchar_t* apps[] = {L"Blender Foundation", L"Adobe", L"Microsoft Office", L"NVIDIA Corporation", L"JetBrains", L"Docker", L"Python313", L"Git"};
    for (auto a : apps) g.Files(g.Dir(g.Dir(pf, a), L"bin"), 200 + (int)(g.U() * 600), L"lib", {L"dll", L"exe", L"pyd", L"dat"}, 13.0, 1.7);
    uint32_t win = g.Dir(r, L"Windows");
    uint32_t sxs = g.Dir(win, L"WinSxS");
    for (int i = 0; i < 300; i++) g.Files(g.Dir(sxs, L"amd64_component_" + std::to_wstring(i)), 12, L"x", {L"dll", L"mui", L"manifest"}, 12.0, 1.5);
    uint32_t sys32 = g.Dir(win, L"System32");
    g.Files(sys32, 4000, L"sys", {L"dll", L"exe", L"sys", L"mui"}, 12.5, 1.4);
    g.Add(r, L"pagefile.sys", false, 32ull << 30);
    g.Add(r, L"hiberfil.sys", false, 25ull << 30);
    uint64_t used = 0;
    for (auto& n : s->nodes) used += n.alloc;
    s->total = (uint64_t)(used * 1.18);
    s->freeBytes = s->total - used;
    s->mft = true;
    s->seconds = 0.05;
    return s;
}
