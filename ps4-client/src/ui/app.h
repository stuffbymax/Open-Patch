// The Open Patch user interface. Portable: driven by button presses and drawn through Renderer,
// so it runs on the console and in the host screenshot tool.
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include "../core/thread.h"
#include <vector>

#include "../downloads/download_manager.h"
#include "../downloads/http_client.h"
#include "../metadata/history.h"
#include "../metadata/install_verify.h"
#include "../metadata/installed.h"
#include "../metadata/installer.h"
#include "../metadata/updates.h"
#include "../repositories/repo_manager.h"
#include "../settings/settings.h"
#include "renderer.h"

namespace op {

enum Btn : uint32_t {
    B_UP = 1, B_DOWN = 2, B_LEFT = 4, B_RIGHT = 8, B_ACCEPT = 16, B_BACK = 32, B_SQUARE = 64, B_TRIANGLE = 128,
    B_L1 = 256, B_R1 = 512, B_L2 = 1024, B_R2 = 2048, B_OPTIONS = 4096
};

struct Services {
    RepoManager* repos = nullptr;
    DownloadManager* downloads = nullptr;
    History* history = nullptr;
    UpdateState* updateState = nullptr;
    Settings* settings = nullptr;
    IInstalledProvider* installed = nullptr;
    IInstaller* installer = nullptr;
    IHttpClient* http = nullptr;
    std::string dataDir;                         // e.g. /data/open-patch
    std::string capabilityNote;                  // shown in Settings > About (what this firmware can/cannot do)
    std::function<void()> quit;
    std::function<void()> settingsChanged;       // applies download/TLS settings to the engines
};

class App {
public:
    explicit App(const Services& s);
    ~App();
    void Start();                                // honours "check on start" settings; never downloads
    void OnPress(uint32_t buttons);              // newly pressed (and auto-repeated) buttons
    void Draw(Renderer& r);
    bool wantsQuit() const { return quit_; }

    // test hooks for the screenshot tool
    int tab() const { return tab_; }
    void DebugGoto(int tab, const std::string& titleId = "", bool detail = false) { tab_ = tab; sub_ = detail ? (tab == T_GAMES ? S_GAME : S_UPDATE) : S_NONE; subTitleId_ = titleId; patchSel_ = 0; candSel_ = 0; }
    enum PublicTab { TAB_HOME, TAB_GAMES, TAB_UPDATES, TAB_DOWNLOADS, TAB_REPOS, TAB_SETTINGS };
    void WaitIdle();

private:
    enum Tab { T_HOME, T_GAMES, T_UPDATES, T_DOWNLOADS, T_REPOS, T_SETTINGS, T_COUNT };
    enum Sub { S_NONE, S_GAME, S_UPDATE };

    // ---- background work ----
    void Async(const std::string& label, std::function<void()> fn);
    void WorkerLoop();
    void RequestCover(const std::string& titleId, const std::string& url);
    void CoverLoop();
    std::shared_ptr<Image> CoverFor(const std::string& titleId, const std::string& url);
    void RefreshRepos();
    void ScanInstalled();
    void Recompute();
    void PostUi(std::function<void()> fn);

    // ---- drawing ----
    void DrawChrome(Renderer& r);
    void DrawHome(Renderer& r);
    void DrawGames(Renderer& r);
    void DrawGameDetail(Renderer& r);
    void DrawUpdates(Renderer& r);
    void DrawUpdateDetail(Renderer& r);
    void DrawDownloads(Renderer& r);
    void DrawRepos(Renderer& r);
    void DrawSettings(Renderer& r);
    void DrawOverlays(Renderer& r);
    void DrawCover(Renderer& r, const std::string& titleId, const std::string& title, const std::string& url, int x, int y, int w, int h, bool focus);
    void Chip(Renderer& r, int x, int y, const std::string& text, Col c, int* outW = nullptr);
    void Hints(Renderer& r, const std::string& text);

    // ---- input ----
    void InputOsk(uint32_t b);
    void InputDialog(uint32_t b);
    void InputMenu(uint32_t b);
    void SaveSettings();
    void InputHome(uint32_t b);
    void InputGames(uint32_t b);
    void InputGameDetail(uint32_t b);
    void InputUpdates(uint32_t b);
    void InputUpdateDetail(uint32_t b);
    void InputDownloads(uint32_t b);
    void InputRepos(uint32_t b);
    void InputSettings(uint32_t b);

    // ---- actions ----
    void Toast(const std::string& s, bool bad = false);
    void Message(const std::string& title, const std::vector<std::string>& lines, std::function<void(int)> cb = nullptr, std::vector<std::string> buttons = {"OK"});
    void Menu(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb);
    void AskText(const std::string& title, const std::string& initial, std::function<void(const std::string&)> cb);
    void ConfirmDownload(const std::string& titleId, const std::string& gameTitle, const CatalogPatch& cp, const std::string& installedVersion);
    void StartDownload(const std::string& titleId, const std::string& gameTitle, const CatalogPatch& cp);
    void BeginInstall(const DlTask& task, const AppUpdateInfo* info);
    void ConfirmInstall(const DlTask& task, const InstallCheck& check, const std::string& installedVersion);
    void StartInstaller(const DlTask& task, const std::string& installedVersion);
    void PollInstall();
    void SaveState();
    void AddRepoFlow();
    void AddLinkFlow();
    void ImportFromFile();
    void RebuildGameFilter();
    const AppUpdateInfo* FindInfo(const std::string& titleId) const;
    const DlTask* FindTask(const std::string& titleId, const std::string& version, const std::vector<DlTask>& tasks) const;
    std::string StatusText(const AppUpdateInfo& i) const;
    Col StatusColor(UpdateStatus s) const;
    int NavGrid(uint32_t b, int sel, int count, int cols);

    Services s_;
    bool quit_ = false;
    int tab_ = T_HOME, sub_ = S_NONE;
    std::string subTitleId_;

    // background
    Thread worker_, coverThread_;
    std::mutex jobMu_;
    std::condition_variable jobCv_;
    std::queue<std::pair<std::string, std::function<void()>>> jobs_;
    std::string busy_;
    int pending_ = 0;
    std::atomic<bool> stopWorkers_{false};

    std::mutex uiMu_;
    std::vector<std::function<void()>> uiQueue_;

    // covers
    struct CoverEntry { std::shared_ptr<Image> img; bool loading = false, failed = false; };
    std::mutex coverMu_;
    std::map<std::string, CoverEntry> covers_;
    std::queue<std::pair<std::string, std::string>> coverQueue_;
    std::condition_variable coverCv_;

    // data snapshots
    std::mutex dataMu_;
    std::vector<InstalledApp> installedApps_;
    std::string scanError_;
    bool scanned_ = false;
    std::vector<AppUpdateInfo> infos_;
    std::vector<DlTask> tasks_;
    std::shared_ptr<const Catalog> catalog_;
    int64_t lastRecompute_ = 0;
    uint64_t frame_ = 0;

    // per-screen state
    int homeSel_ = 0, gamesSel_ = 0, gamesRepo_ = -1, patchSel_ = 0, updSel_ = 0, updView_ = 0, candSel_ = 0, dlSel_ = 0, repoSel_ = 0, setSel_ = 0, histSel_ = 0;
    std::string gamesQuery_;
    std::vector<int> filtered_;
    std::shared_ptr<const Catalog> filterCatalog_;
    std::string filterKey_;

    // overlays
    struct Dialog { bool open = false; std::string title; std::vector<std::string> lines; std::vector<std::string> buttons; int sel = 0; std::function<void(int)> cb; };
    struct MenuState { bool open = false; std::string title; std::vector<std::string> items; int sel = 0; std::function<void(int)> cb; };
    struct Osk { bool open = false; std::string title, text; int row = 0, col = 0; bool shift = false; std::function<void(const std::string&)> cb; };
    Dialog dlg_;
    MenuState menu_;
    Osk osk_;
    std::string toast_; bool toastBad_ = false; int64_t toastUntil_ = 0;

    // install in progress
    struct InstallJob { bool active = false; std::string titleId, gameTitle, version, source, previous; int historyIndex = -1; InstallProgress last; int64_t startedAt = 0; };
    InstallJob install_;
};

}  // namespace op
