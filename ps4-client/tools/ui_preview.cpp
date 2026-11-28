// Host tool: runs the real UI against mock services and writes PPM screenshots.
//   make -f Makefile.host preview      (output in /tmp/op_shots)
#include <chrono>
#include <cstdio>
#include <thread>

#include "../src/core/sha256.h"
#include "../src/core/util.h"
#include "../src/ui/app.h"

using namespace op;

static std::string MakePkg(const std::string& titleId, size_t size) {
    std::string s(size, 'x');
    memcpy(&s[0], "\x7f" "CNT", 4);
    std::string cid = "UP0001-" + titleId + "_00-AAAAAAAAAAAAAAAA";
    memcpy(&s[0x40], cid.data(), 36);
    return s;
}

class PreviewHttp : public IHttpClient {
public:
    std::string repoDoc, slowBody;
    HttpResponse Get(const HttpRequest& rq, const ByteSink& sink) override {
        HttpResponse r;
        const std::string* body = nullptr;
        if (rq.url == "https://repo.preview/repository.json") body = &repoDoc;
        else if (rq.url == "https://files.preview/neon_103.pkg") body = &slowBody;
        if (!body) { r.status = 404; return r; }
        int64_t start = rq.rangeStart > 0 && rq.rangeStart < (int64_t)body->size() ? rq.rangeStart : 0;
        r.status = start ? 206 : 200; r.contentLength = (int64_t)body->size() - start; r.totalLength = (int64_t)body->size();
        if (rq.onHeaders && !rq.onHeaders(r)) { r.aborted = true; return r; }
        for (int64_t p = start; p < (int64_t)body->size(); p += 8192) {
            if (body == &slowBody) std::this_thread::sleep_for(std::chrono::milliseconds(4));
            if (!sink((const uint8_t*)body->data() + p, std::min<size_t>(8192, body->size() - p))) { r.aborted = true; return r; }
        }
        return r;
    }
};

class PreviewInstaller : public IInstaller {
public:
    const char* Name() const override { return "preview"; }
    bool Available(std::string*) override { return true; }
    bool Begin(const std::string&, const std::string&, const std::string&, int64_t, std::string*) override { t0_ = std::chrono::steady_clock::now(); return true; }
    InstallProgress Poll() override {
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count();
        InstallProgress p; p.phase = InstallPhase::Installing; p.fraction = std::min(1.0, s / 3); p.message = "The console is installing (" + std::to_string((int)(p.fraction * 100)) + "%)";
        return p;
    }
    void Abort() override {}
private:
    std::chrono::steady_clock::time_point t0_;
};

static void Save(Renderer& r, const std::string& name) {
    MakeDirs("/tmp/op_shots");
    FILE* f = fopen(("/tmp/op_shots/" + name + ".ppm").c_str(), "wb");
    fprintf(f, "P6\n%d %d\n255\n", r.width(), r.height());
    for (int i = 0; i < r.width() * r.height(); i++) { uint32_t p = r.pixels()[i]; unsigned char c[3] = {(unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p}; fwrite(c, 1, 3, f); }
    fclose(f);
}

int main() {
    std::string root = "/tmp/op_preview_data";
    (void)!system(("rm -rf " + root).c_str());
    MakeDirs(root);
    PreviewHttp http;
    http.slowBody = MakePkg("CUSA90001", 6 * 1024 * 1024);
    Sha256 h; h.Update(http.slowBody.data(), http.slowBody.size());
    http.repoDoc = std::string(R"J({"schema_version":1,"repository":{"name":"Preview Repository","update_interval_seconds":3600},"games":[
 {"title":"Neon Harbor","title_id":"CUSA90001","description":"Fictional sample title. A neon-lit harbour town where every delivery is a heist.","patches":[
  {"version":"1.03","filename":"neon_103.pkg","size":6291456,"url":"https://files.preview/neon_103.pkg","sha256":")J") + h.HexDigest() + R"J(","required_base_version":"1.02","notes":"Fixes dock crash."},
  {"version":"1.02","filename":"neon_102.pkg","size":5242880,"url":"https://files.preview/neon_102.pkg","sha256":"0000000000000000000000000000000000000000000000000000000000000000","required_base_version":"1.00"},
  {"version":"1.10","filename":"neon_110.pkg","size":8388608,"url":"https://files.preview/neon_110.pkg"}]},
 {"title":"Paper Kingdoms","title_id":"CUSA90002","patches":[{"version":"1.05","filename":"paper_105.pkg","size":2147483648,"url":"https://files.preview/p.pkg","required_base_version":"1.00","sha256":"1111111111111111111111111111111111111111111111111111111111111111"}]},
 {"title":"Orbit Drifters","title_id":"CUSA90003","patches":[{"version":"1.11","filename":"orbit_111.pkg","size":734003200,"url":"https://files.preview/o.pkg","required_base_version":"1.10"}]},
 {"title":"Lantern Valley","title_id":"CUSA90004","patches":[]},
 {"title":"Tide & Timber","title_id":"CUSA90005","patches":[{"version":"2.01","filename":"tide_201.pkg","url":"https://files.preview/t.pkg"}]},
 {"title":"Glass Meridian","title_id":"CUSA90006","patches":[]},{"title":"Hollow Cartographer","title_id":"CUSA90007","patches":[]},
 {"title":"Static Bloom","title_id":"CUSA90008","patches":[]},{"title":"Quiet Foundry","title_id":"CUSA90009","patches":[]},
 {"title":"Saffron Run","title_id":"CUSA90010","patches":[]},{"title":"Iron Lullaby","title_id":"CUSA90011","patches":[]},{"title":"Kite & Ember","title_id":"CUSA90012","patches":[]}]})J";
    WriteFileAtomic(root + "/mock_installed.json", R"J({"apps":[
 {"title_id":"CUSA90001","title":"Neon Harbor","version":"1.02","size":23622320128},
 {"title_id":"CUSA90002","title":"Paper Kingdoms","version":"1.00","size":8589934592},
 {"title_id":"CUSA90003","title":"Orbit Drifters","version":"1.00","size":15032385536},
 {"title_id":"CUSA90005","title":"Tide & Timber","version":"1.50"},
 {"title_id":"CUSA90004","title":"Lantern Valley","version":"1.04"},
 {"title_id":"CUSA99999","title":"Homebrew Thing","version":"1.00"}]})J");

    Settings settings; settings.downloadDir = root + "/downloads"; settings.checkUpdatesOnStart = true; settings.developerMode = true;
    RepoManager repos(root + "/repos", &http); repos.Load();
    std::string e;
    repos.Add("https://repo.preview/repository.json", "Preview Repository", &e);
    for (auto& r : repos.List()) if (r.url == kDefaultRepoUrl) repos.Remove(r.id);
    DlConfig dc; dc.downloadDir = settings.downloadDir; dc.retryBaseDelayMs = 10;
    DownloadManager dm(&http, root + "/dl", dc); dm.Load(); dm.Start();
    History hist(root + "/history.json"); UpdateState us;
    HistoryEntry old; old.titleId = "CUSA90003"; old.gameTitle = "Orbit Drifters"; old.previousVersion = "1.00"; old.installedVersion = "1.10"; old.source = "Preview Repository"; old.timestamp = NowSeconds() - 86400 * 3; old.result = InstallResult::Failed; old.detail = "The console reported error 0x80990013";
    hist.Add(old);
    auto provider = MakeMockProvider(root + "/mock_installed.json");
    PreviewInstaller installer;
    Services sv; sv.repos = &repos; sv.downloads = &dm; sv.history = &hist; sv.updateState = &us; sv.settings = &settings; sv.installed = provider.get(); sv.installer = &installer; sv.http = &http;
    sv.dataDir = root; sv.capabilityNote = "Preview build running on a computer.\nNo console features are available here.";

    FT_Library ft; FT_Init_FreeType(&ft);
    Renderer r(1920, 1080);
    if (!r.InitFonts(ft, "assets/fonts/IBMPlexSans-Regular.ttf", "assets/fonts/IBMPlexSans-SemiBold.ttf")) { puts("font load failed"); return 1; }
    App app(sv); app.Start(); app.WaitIdle();

    auto frames = [&](int n) { for (int i = 0; i < n; i++) app.Draw(r); };
    auto shot = [&](const char* name, int settle = 31) { frames(settle); app.WaitIdle(); frames(31); Save(r, name); printf("saved %s\n", name); };
    auto press = [&](uint32_t b, int times = 1) { for (int i = 0; i < times; i++) { app.OnPress(b); frames(1); } };

    shot("01_home");
    app.DebugGoto(App::TAB_GAMES); shot("02_games");
    app.DebugGoto(App::TAB_GAMES, "CUSA90001", true); shot("03_game_detail");
    press(B_ACCEPT); shot("04_download_confirm");
    press(B_ACCEPT); frames(5);                                                  // starts the download of 1.03
    app.DebugGoto(App::TAB_DOWNLOADS); std::this_thread::sleep_for(std::chrono::milliseconds(400)); shot("05_downloads", 5);
    app.DebugGoto(App::TAB_UPDATES); shot("06_updates");
    app.DebugGoto(App::TAB_UPDATES, "CUSA90001", true); shot("07_update_detail");
    app.DebugGoto(App::TAB_REPOS); shot("08_repositories");
    app.DebugGoto(App::TAB_SETTINGS); shot("09_settings");
    app.DebugGoto(App::TAB_GAMES); press(B_TRIANGLE); frames(2); shot("10_osk", 2);
    press(B_BACK);
    for (int i = 0; i < 600; i++) { frames(1); bool done = false; for (auto& t : dm.Snapshot()) if (t.state == DlState::Completed) done = true; if (done) break; std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    app.DebugGoto(App::TAB_DOWNLOADS); shot("11_downloads_done", 5);
    app.DebugGoto(App::TAB_UPDATES, "CUSA90001", true); frames(31);
    press(B_UP, 5); press(B_DOWN, 0); shot("12_update_detail_ready", 31);
    press(B_ACCEPT); app.WaitIdle(); frames(5); shot("13_install_confirm", 1);
    press(B_RIGHT, 0); press(B_ACCEPT); frames(30); shot("14_installing", 1);
    return 0;
}
