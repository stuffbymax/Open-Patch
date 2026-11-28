#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../core/sha256.h"
#include "../core/util.h"
#include "../downloads/pkg_check.h"

namespace op {

// ---------- palette ----------
static const Col BG = RGB(13, 16, 22), SURFACE = RGB(22, 28, 38), RAISED = RGB(32, 40, 55), LINE = RGB(48, 60, 80);
static const Col TEXT = RGB(232, 236, 243), MUTED = RGB(140, 152, 168), ACCENT = RGB(143, 180, 255), OK = RGB(127, 209, 160);
static const Col WARN = RGB(230, 183, 106), BAD = RGB(238, 139, 139), ACCENT_INK = RGB(11, 20, 38);
static const int W = 1920, H = 1080, MX = 80;
static const char* kTabs[] = {"Home", "Games", "Updates", "Downloads", "Repositories", "Settings"};

static Col HueColor(const std::string& key, float sat, float val) {
    Sha256 h; h.Update(key.data(), key.size());
    float hue = (float)(strtol(h.HexDigest().substr(0, 4).c_str(), nullptr, 16) % 360);
    float c = val * sat, x = c * (1 - std::fabs(std::fmod(hue / 60.f, 2.f) - 1)), m = val - c, r = 0, g = 0, b = 0;
    if (hue < 60) { r = c; g = x; } else if (hue < 120) { r = x; g = c; } else if (hue < 180) { g = c; b = x; }
    else if (hue < 240) { g = x; b = c; } else if (hue < 300) { r = x; b = c; } else { r = c; b = x; }
    return RGB((uint8_t)((r + m) * 255), (uint8_t)((g + m) * 255), (uint8_t)((b + m) * 255));
}

static std::vector<std::string> Wrap(Renderer& r, const std::string& text, int size, int maxW, bool bold = false) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        std::string para = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string line, word;
        for (size_t i = 0; i <= para.size(); i++) {
            if (i == para.size() || para[i] == ' ') {
                std::string trial = line.empty() ? word : line + " " + word;
                if (!line.empty() && r.TextWidth(trial, size, bold) > maxW) { out.push_back(line); line = word; }
                else line = trial;
                word.clear();
            } else word += para[i];
        }
        out.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return out;
}

static std::string Ago(int64_t t) {
    if (t <= 0) return "never";
    int64_t d = NowSeconds() - t;
    if (d < 90) return "just now";
    if (d < 5400) return std::to_string(d / 60) + " min ago";
    if (d < 172800) return std::to_string(d / 3600) + " h ago";
    return std::to_string(d / 86400) + " days ago";
}

// ---------- construction / background ----------
App::App(const Services& s) : s_(s) {
    catalog_ = s_.repos->GetCatalog();
    worker_ = Thread([this] { WorkerLoop(); });
    coverThread_ = Thread([this] { CoverLoop(); });
}

App::~App() {
    { std::lock_guard<std::mutex> lk(jobMu_); stopWorkers_ = true; }
    jobCv_.notify_all();
    { std::lock_guard<std::mutex> lk(coverMu_); }
    coverCv_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (coverThread_.joinable()) coverThread_.join();
}

void App::Async(const std::string& label, std::function<void()> fn) {
    { std::lock_guard<std::mutex> lk(jobMu_); jobs_.push({label, std::move(fn)}); pending_++; }
    jobCv_.notify_one();
}

void App::WorkerLoop() {
    for (;;) {
        std::pair<std::string, std::function<void()>> job;
        {
            std::unique_lock<std::mutex> lk(jobMu_);
            jobCv_.wait(lk, [&] { return stopWorkers_ || !jobs_.empty(); });
            if (stopWorkers_ && jobs_.empty()) return;
            if (stopWorkers_) return;
            job = std::move(jobs_.front()); jobs_.pop();
            busy_ = job.first;
        }
        job.second();
        { std::lock_guard<std::mutex> lk(jobMu_); pending_--; if (jobs_.empty()) busy_.clear(); }
    }
}

void App::WaitIdle() {
    for (int i = 0; i < 3000; i++) {
        { std::lock_guard<std::mutex> lk(jobMu_); if (pending_ == 0) break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    for (int i = 0; i < 300; i++) {          // let queued cover downloads finish too
        { std::lock_guard<std::mutex> lk(coverMu_); if (coverQueue_.empty()) { bool loading = false; for (auto& c : covers_) if (c.second.loading) loading = true; if (!loading) break; } }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void App::PostUi(std::function<void()> fn) { std::lock_guard<std::mutex> lk(uiMu_); uiQueue_.push_back(std::move(fn)); }

void App::RefreshRepos() { s_.repos->RefreshAll(false); }

void App::ScanInstalled() {
    std::vector<InstalledApp> apps; std::string err;
    bool ok = s_.installed ? s_.installed->Scan(&apps, &err) : false;
    if (!s_.installed) err = "No installed-application provider is available.";
    std::lock_guard<std::mutex> lk(dataMu_);
    scanned_ = true;
    if (ok) { installedApps_ = apps; scanError_.clear(); } else { installedApps_.clear(); scanError_ = err; }
}

void App::Start() {
    Async("Reading installed games", [this] { ScanInstalled(); });
    if (s_.settings->checkUpdatesOnStart) Async("Checking for updates", [this] { RefreshRepos(); });
    else if (s_.settings->refreshReposOnStart) Async("Refreshing repositories", [this] { s_.repos->RefreshAll(true); });
}

void App::Recompute() {
    std::vector<InstalledApp> apps;
    { std::lock_guard<std::mutex> lk(dataMu_); apps = installedApps_; }
    catalog_ = s_.repos->GetCatalog();
    tasks_ = s_.downloads->Snapshot();
    infos_ = CheckUpdates(apps, *catalog_, *s_.updateState, NowSeconds());
    ApplyActivity(&infos_, tasks_, s_.history->Entries());
}

const AppUpdateInfo* App::FindInfo(const std::string& id) const {
    for (auto& i : infos_) if (i.app.titleId == id) return &i;
    return nullptr;
}

const DlTask* App::FindTask(const std::string& id, const std::string& ver, const std::vector<DlTask>& tasks) const {
    const DlTask* best = nullptr;
    for (auto& t : tasks) if (t.spec.titleId == id && t.spec.version == ver && t.state != DlState::Cancelled) best = &t;
    return best;
}

// ---------- covers ----------
void App::RequestCover(const std::string& id, const std::string& url) {
    std::lock_guard<std::mutex> lk(coverMu_);
    if (covers_.size() > 160) { for (auto it = covers_.begin(); it != covers_.end();) it = (!it->second.loading && it->first != id) ? covers_.erase(it) : std::next(it); }
    auto& e = covers_[id];
    if (e.loading || e.img || e.failed) return;
    e.loading = true;
    coverQueue_.push({id, url});
    coverCv_.notify_one();
}

std::shared_ptr<Image> App::CoverFor(const std::string& id, const std::string& url) {
    if (url.empty()) return nullptr;
    { std::lock_guard<std::mutex> lk(coverMu_); auto it = covers_.find(id); if (it != covers_.end() && (it->second.img || it->second.failed || it->second.loading)) return it->second.img; }
    RequestCover(id, url);
    return nullptr;
}

void App::CoverLoop() {
    for (;;) {
        std::pair<std::string, std::string> item;
        {
            std::unique_lock<std::mutex> lk(coverMu_);
            coverCv_.wait(lk, [&] { return !coverQueue_.empty() || stopWorkers_; });
            if (stopWorkers_) return;
            item = coverQueue_.front(); coverQueue_.pop();
        }
        Sha256 h; h.Update(item.second.data(), item.second.size());
        std::string dir = JoinPath(s_.dataDir, "covers"), path = JoinPath(dir, h.HexDigest().substr(0, 16) + ".img"), bytes;
        MakeDirs(dir);
        bool have = ReadFile(path, &bytes, 1u << 20) && !bytes.empty();
        if (!have && s_.http) {
            HttpResponse r = FetchToString(s_.http, item.second, 1u << 20, &bytes, s_.settings->verifyTls);
            have = r.status == 200 && !bytes.empty();
            if (have) WriteFileAtomic(path, bytes);
        }
        auto img = std::make_shared<Image>(have ? DecodeCover(bytes, 300, 400) : Image());
        std::lock_guard<std::mutex> lk(coverMu_);
        auto& e = covers_[item.first];
        e.loading = false;
        if (img->ok()) e.img = img; else e.failed = true;
    }
}

// ---------- small helpers ----------
void App::Toast(const std::string& s, bool bad) { toast_ = s; toastBad_ = bad; toastUntil_ = NowSeconds() + 4; }

void App::Message(const std::string& title, const std::vector<std::string>& lines, std::function<void(int)> cb, std::vector<std::string> buttons) {
    dlg_.open = true; dlg_.title = title; dlg_.lines = lines; dlg_.buttons = buttons; dlg_.sel = 0; dlg_.cb = cb;
}

void App::Menu(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb) {
    menu_.open = true; menu_.title = title; menu_.items = items; menu_.sel = 0; menu_.cb = cb;
}

void App::AskText(const std::string& title, const std::string& initial, std::function<void(const std::string&)> cb) {
    osk_.open = true; osk_.title = title; osk_.text = initial; osk_.row = 1; osk_.col = 0; osk_.shift = false; osk_.cb = cb;
}

void App::SaveState() { s_.updateState->Save(JoinPath(s_.dataDir, "update_state.json")); }

Col App::StatusColor(UpdateStatus s) const {
    switch (s) {
        case UpdateStatus::UpToDate: return OK;
        case UpdateStatus::UpdateAvailable: return ACCENT;
        case UpdateStatus::Downloading: return ACCENT;
        case UpdateStatus::ReadyToInstall: return OK;
        case UpdateStatus::InstallFailed: return BAD;
        case UpdateStatus::CompatibilityUnknown: case UpdateStatus::VersionUnknown: return WARN;
        default: return MUTED;
    }
}

std::string App::StatusText(const AppUpdateInfo& i) const { return UpdateStatusName(i.status); }

int App::NavGrid(uint32_t b, int sel, int count, int cols) {
    if (count <= 0) return 0;
    if (b & B_LEFT) { if (sel % cols > 0) sel--; }
    if (b & B_RIGHT) { if (sel % cols < cols - 1 && sel + 1 < count) sel++; }
    if (b & B_UP) { if (sel - cols >= 0) sel -= cols; }
    if (b & B_DOWN) { if (sel + cols < count) sel += cols; else if (sel / cols < (count - 1) / cols) sel = count - 1; }
    return std::max(0, std::min(count - 1, sel));
}

// ---------- shared drawing ----------
void App::Chip(Renderer& r, int x, int y, const std::string& text, Col c, int* outW) {
    int w = r.TextWidth(text, 20, true) + 28;
    r.RoundRect(x, y, w, 34, 17, {c.r, c.g, c.b, 38});
    r.RoundStroke(x, y, w, 34, 17, 2, {c.r, c.g, c.b, 150});
    r.Text(x + 14, y + 5, text, 20, c, true);
    if (outW) *outW = w;
}

void App::Hints(Renderer& r, const std::string& text) {
    r.Rect(0, H - 64, W, 64, RGB(10, 12, 17));
    r.Rect(0, H - 64, W, 1, LINE);
    r.Text(MX, H - 46, text, 22, MUTED);
}

void App::DrawCover(Renderer& r, const std::string& id, const std::string& title, const std::string& url, int x, int y, int w, int h, bool focus) {
    std::shared_ptr<Image> img = CoverFor(id, url);
    if (img) r.BlitScaled(*img, x, y, w, h, 12);
    else {
        Col c = HueColor(id, 0.35f, 0.30f);
        r.RoundRect(x, y, w, h, 12, c);
        std::string ini; int n = 0;
        for (size_t i = 0; i < title.size() && n < 2; i++) if (isalnum((unsigned char)title[i]) && (i == 0 || title[i - 1] == ' ')) { ini += (char)toupper((unsigned char)title[i]); n++; }
        if (ini.empty()) ini = "?";
        r.TextCentered(x + w / 2, y + h / 2 - w / 4, ini, w / 2, HueColor(id, 0.30f, 0.80f), true);
    }
    if (focus) r.RoundStroke(x - 6, y - 6, w + 12, h + 12, 16, 4, ACCENT);
    else r.RoundStroke(x, y, w, h, 12, 2, {255, 255, 255, 22});
}

void App::DrawChrome(Renderer& r) {
    r.Clear(BG);
    r.RoundStroke(MX, 38, 30, 30, 6, 3, ACCENT);
    r.Rect(MX + 9, 47, 12, 12, {143, 180, 255, 110});
    r.Text(MX + 46, 34, "Open Patch", 34, TEXT, true);
    int x = 440;
    for (int i = 0; i < T_COUNT; i++) {
        int w = r.TextWidth(kTabs[i], 28, i == tab_);
        r.Text(x, 38, kTabs[i], 28, i == tab_ ? TEXT : MUTED, i == tab_);
        if (i == tab_) r.RoundRect(x, 78, w, 4, 2, ACCENT);
        x += w + 44;
    }
    std::string busy; { std::lock_guard<std::mutex> lk(jobMu_); busy = busy_; }
    int right = W - MX;
    if (!busy.empty()) {
        std::string dots(1 + (frame_ / 20) % 3, '.');
        std::string t = busy + dots; int w = r.TextWidth(t, 22);
        r.Text(right - w, 44, t, 22, ACCENT); right -= w + 24;
    }
    if (s_.installed && std::string(s_.installed->Name()) == "MOCK DATA") { int w; Chip(r, right - 150, 38, "MOCK DATA", WARN, &w); }
    r.Rect(0, 100, W, 1, LINE);
}

// ---------- screens ----------
static std::string LatestText(const AppUpdateInfo& i) {
    if (i.recommended >= 0) return i.candidates[i.recommended].cp.patch.version;
    for (auto& c : i.candidates) if (!c.skipped && !c.snoozed) return c.cp.patch.version;
    return "";
}

static bool NeedsAttention(const AppUpdateInfo& i) {
    return i.status == UpdateStatus::UpdateAvailable || i.status == UpdateStatus::CompatibilityUnknown || i.status == UpdateStatus::ReadyToInstall ||
           i.status == UpdateStatus::InstallFailed || i.status == UpdateStatus::Downloading;
}

void App::DrawHome(Renderer& r) {
    auto repos = s_.repos->List();
    int enabled = 0, failing = 0, upd = 0;
    for (auto& e : repos) { if (e.enabled) enabled++; if (e.enabled && !e.lastError.empty()) failing++; }
    for (auto& i : infos_) if (NeedsAttention(i)) upd++;
    size_t nInstalled; bool scanned; std::string err;
    { std::lock_guard<std::mutex> lk(dataMu_); nInstalled = installedApps_.size(); scanned = scanned_; err = scanError_; }

    struct Tile { std::string label, value, sub; Col c; } tiles[4] = {
        {"Repositories", std::to_string(enabled) + " active", failing ? std::to_string(failing) + " unreachable" : "all reachable", failing ? WARN : OK},
        {"Catalog", std::to_string(catalog_->games.size()), "games listed", ACCENT},
        {"Installed games", !scanned ? "..." : err.empty() ? std::to_string(nInstalled) : "n/a", err.empty() ? "detected on this console" : "detection unavailable", err.empty() ? ACCENT : WARN},
        {"Updates", std::to_string(upd), upd ? "need your attention" : "nothing pending", upd ? ACCENT : OK}};
    for (int i = 0; i < 4; i++) {
        int x = MX + i * 448;
        r.RoundRect(x, 130, 416, 140, 14, SURFACE);
        r.Text(x + 28, 148, tiles[i].label, 22, MUTED);
        r.Text(x + 28, 180, tiles[i].value, 44, TEXT, true);
        r.Text(x + 28, 238, tiles[i].sub, 20, tiles[i].c);
    }
    const char* an[3] = {"Check for updates", "Browse games", "Manage repositories"};
    const char* as[3] = {"Refreshes every repository and rescans installed games", "Search the combined catalog", "Add, reorder or remove sources"};
    for (int i = 0; i < 3; i++) {
        int x = MX + i * 602;
        bool f = homeSel_ == i;
        r.RoundRect(x, 296, 556, 108, 14, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(x, 296, 556, 108, 14, 3, ACCENT);
        r.Text(x + 28, 314, an[i], 30, TEXT, true);
        r.Text(x + 28, 358, as[i], 20, MUTED, false, 500);
    }
    r.Text(MX, 436, "Needs your attention", 28, TEXT, true);
    int y = 482, shown = 0;
    for (auto& i : infos_) {
        if (!NeedsAttention(i) || shown >= 6) continue;
        r.RoundRect(MX, y, W - 2 * MX, 70, 12, SURFACE);
        r.Text(MX + 24, y + 10, i.app.title, 26, TEXT, true, 760);
        std::string sub = i.app.titleId + "  ·  installed " + (i.app.versionKnown() ? i.app.version : "unknown");
        std::string lt = LatestText(i);
        if (!lt.empty()) sub += "  ->  " + lt;
        r.Text(MX + 24, y + 40, sub, 19, MUTED, false, 900);
        int w = r.TextWidth(UpdateStatusName(i.status), 20, true) + 28;
        Chip(r, W - MX - 24 - w, y + 18, UpdateStatusName(i.status), StatusColor(i.status));
        y += 80; shown++;
    }
    if (!shown) r.Text(MX, y, scanned && !err.empty() ? "Installed games cannot be listed here, but you can still browse and download patches." : "No pending updates. Use \"Check for updates\" to look again.", 22, MUTED);
    if (!err.empty() || (s_.installed && std::string(s_.installed->Name()) == "MOCK DATA")) {
        std::string note = err.empty() ? s_.installed->Limitations() : "Installed-game detection: " + err;
        auto lines = Wrap(r, note, 20, W - 2 * MX - 60);
        int h = 30 + (int)lines.size() * 26;
        r.RoundRect(MX, H - 64 - 24 - h, W - 2 * MX, h, 12, {230, 183, 106, 28});
        r.RoundStroke(MX, H - 64 - 24 - h, W - 2 * MX, h, 12, 2, {230, 183, 106, 120});
        for (size_t k = 0; k < lines.size(); k++) r.Text(MX + 30, H - 64 - 24 - h + 14 + (int)k * 26, lines[k], 20, WARN);
    }
    Hints(r, "[X] Select      [L1]/[R1] Switch tab      [Options] Quit");
}

void App::RebuildGameFilter() {
    auto repos = s_.repos->List();
    std::string repoName = (gamesRepo_ >= 0 && gamesRepo_ < (int)repos.size()) ? repos[gamesRepo_].name : "";
    std::string key = gamesQuery_ + "|" + repoName;
    if (catalog_ == filterCatalog_ && key == filterKey_) return;
    filterCatalog_ = catalog_; filterKey_ = key;
    filtered_.clear();
    std::string q = ToUpper(gamesQuery_);
    for (size_t i = 0; i < catalog_->games.size(); i++) {
        auto& g = catalog_->games[i];
        if (!q.empty() && ToUpper(g.title).find(q) == std::string::npos && g.titleId.find(q) == std::string::npos) continue;
        if (!repoName.empty() && std::find(g.repoNames.begin(), g.repoNames.end(), repoName) == g.repoNames.end()) continue;
        filtered_.push_back((int)i);
    }
    gamesSel_ = std::max(0, std::min(gamesSel_, (int)filtered_.size() - 1));
}

void App::DrawGames(Renderer& r) {
    RebuildGameFilter();
    auto repos = s_.repos->List();
    std::string src = (gamesRepo_ >= 0 && gamesRepo_ < (int)repos.size()) ? repos[gamesRepo_].name : "All repositories";
    r.Text(MX, 118, "Search: " + (gamesQuery_.empty() ? std::string("(none)") : gamesQuery_), 22, gamesQuery_.empty() ? MUTED : TEXT);
    r.Text(MX + 520, 118, "Source: " + src, 22, MUTED, false, 600);
    std::string cnt = std::to_string(filtered_.size()) + " games";
    r.Text(W - MX - r.TextWidth(cnt, 22), 118, cnt, 22, MUTED);
    if (filtered_.empty()) {
        r.TextCentered(W / 2, 420, catalog_->games.empty() ? "The catalog is empty." : "No games match.", 34, TEXT, true);
        r.TextCentered(W / 2, 470, catalog_->games.empty() ? "Add or refresh a repository in the Repositories tab." : "Press [Triangle] to change the search.", 22, MUTED);
        Hints(r, "[Triangle] Search      [Square] Source      [L1]/[R1] Switch tab");
        return;
    }
    const int cols = 6, cw = 250, ch = 330, gap = 52;
    int selRow = gamesSel_ / cols, rows = ((int)filtered_.size() + cols - 1) / cols;
    int top = std::max(0, std::min(selRow - 1, rows - 2));
    for (int row = top; row < std::min(rows, top + 2); row++) {
        for (int c = 0; c < cols; c++) {
            int idx = row * cols + c;
            if (idx >= (int)filtered_.size()) break;
            const CatalogGame& g = catalog_->games[filtered_[idx]];
            int x = MX + c * (cw + gap), y = 170 + (row - top) * 424;
            DrawCover(r, g.titleId, g.title, g.cover, x, y, cw, ch, idx == gamesSel_);
            const AppUpdateInfo* info = FindInfo(g.titleId);
            if (info && NeedsAttention(*info)) Chip(r, x + 10, y + 10, info->status == UpdateStatus::UpdateAvailable ? "Update" : info->status == UpdateStatus::CompatibilityUnknown ? "Check" : info->status == UpdateStatus::ReadyToInstall ? "Ready" : info->status == UpdateStatus::InstallFailed ? "Failed" : "Downloading", StatusColor(info->status));
            r.Text(x, y + ch + 14, g.title, 22, TEXT, true, cw);
            std::string sub = g.titleId + (g.patches.empty() ? "  ·  no patches" : "  ·  latest " + g.patches[0].patch.version);
            r.Text(x, y + ch + 42, sub, 18, MUTED, false, cw);
        }
    }
    Hints(r, "[X] Open      [Triangle] Search      [Square] Source      [L1]/[R1] Switch tab");
}

void App::DrawGameDetail(Renderer& r) {
    const CatalogGame* g = catalog_->Find(subTitleId_);
    if (!g) { sub_ = S_NONE; return; }
    const AppUpdateInfo* info = FindInfo(g->titleId);
    std::string installed = info && info->app.versionKnown() ? info->app.version : "";
    DrawCover(r, g->titleId, g->title, g->cover, MX, 140, 300, 400, false);
    int x = 440;
    r.Text(x, 132, g->title, 44, TEXT, true, W - x - MX);
    std::string repoLine = g->titleId + "  ·  from ";
    for (size_t i = 0; i < g->repoNames.size(); i++) repoLine += (i ? ", " : "") + g->repoNames[i];
    r.Text(x, 190, repoLine, 22, MUTED, false, W - x - MX);
    r.Text(x, 224, info ? (installed.empty() ? "Installed (version unavailable)" : "Installed version " + installed) : "Not detected on this console", 24, info ? OK : MUTED);
    int y = 262;
    if (!g->description.empty()) for (auto& l : Wrap(r, g->description, 20, W - x - MX)) { if (y > 330) break; r.Text(x, y, l, 20, MUTED); y += 26; }
    r.Text(x, 350, "Patches", 28, TEXT, true);
    y = 396;
    if (g->patches.empty()) r.Text(x, y, "No patches are listed for this game.", 22, MUTED);
    int first = std::max(0, std::min(patchSel_ - 4, (int)g->patches.size() - 6));
    for (int i = first; i < (int)g->patches.size() && i < first + 6; i++) {
        const CatalogPatch& cp = g->patches[i];
        bool f = i == patchSel_;
        r.RoundRect(x, y, W - x - MX, 98, 12, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(x, y, W - x - MX, 98, 12, 3, ACCENT);
        r.Text(x + 24, y + 10, "Version " + cp.patch.version, 28, TEXT, true);
        std::string note; Compat cm = installed.empty() ? EvaluateCompat("", cp.patch, &note) : EvaluateCompat(installed, cp.patch, &note);
        bool older = !installed.empty() && CompareVersions(cp.patch.version, installed) <= 0;
        int cx = x + 270, w;
        if (older) { Chip(r, cx, y + 10, "Installed or older", MUTED, &w); cx += w + 10; }
        else { Chip(r, cx, y + 10, cm == Compat::Compatible ? "Compatible" : cm == Compat::Incompatible ? "Needs earlier update" : "Compatibility unknown", cm == Compat::Compatible ? OK : cm == Compat::Incompatible ? BAD : WARN, &w); cx += w + 10; }
        Chip(r, cx, y + 10, cp.hasChecksum() ? "SHA-256 listed" : "No checksum", cp.hasChecksum() ? OK : WARN, &w); cx += w + 10;
        DlTask* tk = nullptr; DlTask copy;
        for (auto& t : tasks_) if (t.spec.titleId == g->titleId && t.spec.version == cp.patch.version && t.state != DlState::Cancelled) { copy = t; tk = &copy; }
        if (tk) { std::string st = DlStateName(tk->state); if (tk->state == DlState::Downloading && tk->total > 0) st += " " + std::to_string(tk->done * 100 / tk->total) + "%"; Chip(r, cx, y + 10, st, tk->state == DlState::Failed ? BAD : ACCENT); }
        r.Text(x + 24, y + 54, FormatBytes(cp.patch.size) + "  ·  " + cp.repoName + "  ·  " + cp.patch.filename, 19, MUTED, false, W - x - MX - 48);
        r.Text(x + 24, y + 74, note, 17, MUTED, false, W - x - MX - 48);
        y += 108;
    }
    Hints(r, "[X] Download      [Circle] Back      [L1]/[R1] Switch tab");
}

void App::DrawUpdates(Renderer& r) {
    const char* views[4] = {"All games", "Updates only", "Skipped", "History"};
    int x = MX;
    for (int i = 0; i < 4; i++) {
        int w = r.TextWidth(views[i], 24, i == updView_);
        r.Text(x, 118, views[i], 24, i == updView_ ? TEXT : MUTED, i == updView_);
        if (i == updView_) r.RoundRect(x, 150, w, 3, 1, ACCENT);
        x += w + 40;
    }
    bool scanned; std::string err; size_t n;
    { std::lock_guard<std::mutex> lk(dataMu_); scanned = scanned_; err = scanError_; n = installedApps_.size(); }

    if (updView_ == 3) {
        auto& hs = s_.history->Entries();
        if (hs.empty()) { r.TextCentered(W / 2, 420, "No update activity yet.", 32, TEXT, true); Hints(r, "[Square] Change view      [L1]/[R1] Switch tab"); return; }
        histSel_ = std::max(0, std::min(histSel_, (int)hs.size() - 1));
        int first = std::max(0, std::min(histSel_ - 5, (int)hs.size() - 9));
        for (int k = 0; k < 9 && first + k < (int)hs.size(); k++) {
            const HistoryEntry& h = hs[hs.size() - 1 - (first + k)];
            int y = 176 + k * 92;
            bool f = first + k == histSel_;
            r.RoundRect(MX, y, W - 2 * MX, 84, 12, f ? RAISED : SURFACE);
            r.Text(MX + 24, y + 10, h.gameTitle + "  " + h.previousVersion + " -> " + h.installedVersion, 26, TEXT, true, 1100);
            r.Text(MX + 24, y + 46, h.titleId + "  ·  " + h.source + "  ·  " + (h.detail.empty() ? "" : h.detail), 18, MUTED, false, 1250);
            Col c = h.result == InstallResult::Confirmed ? OK : h.result == InstallResult::Failed ? BAD : h.result == InstallResult::Cancelled ? MUTED : WARN;
            std::string t = InstallResultName(h.result); int w = r.TextWidth(t, 20, true) + 28;
            Chip(r, W - MX - 24 - w, y + 12, t, c);
        }
        Hints(r, "[Square] Change view      [L1]/[R1] Switch tab");
        return;
    }
    if (updView_ == 2) {
        auto sk = s_.updateState->Skipped();
        if (sk.empty()) { r.TextCentered(W / 2, 420, "Nothing skipped.", 32, TEXT, true); r.TextCentered(W / 2, 470, "Updates you skip are listed here so you can restore them.", 22, MUTED); Hints(r, "[Square] Change view      [L1]/[R1] Switch tab"); return; }
        updSel_ = std::max(0, std::min(updSel_, (int)sk.size() - 1));
        for (int k = 0; k < (int)sk.size() && k < 9; k++) {
            int y = 176 + k * 92; bool f = k == updSel_;
            std::string title = sk[k].titleId; if (auto* g = catalog_->Find(sk[k].titleId)) title = g->title;
            r.RoundRect(MX, y, W - 2 * MX, 84, 12, f ? RAISED : SURFACE);
            r.Text(MX + 24, y + 10, title, 26, TEXT, true, 900);
            r.Text(MX + 24, y + 46, sk[k].titleId + "  ·  version " + sk[k].version + " is skipped", 18, MUTED);
            Chip(r, W - MX - 170, y + 24, "Skipped", MUTED);
        }
        Hints(r, "[X] Restore this update      [Square] Change view      [L1]/[R1] Switch tab");
        return;
    }
    std::vector<const AppUpdateInfo*> list;
    for (auto& i : infos_) if (updView_ == 0 || NeedsAttention(i)) list.push_back(&i);
    if (list.empty()) {
        if (!scanned) r.TextCentered(W / 2, 420, "Reading installed games...", 32, TEXT, true);
        else if (!err.empty()) { r.TextCentered(W / 2, 380, "Installed games cannot be detected here.", 32, TEXT, true); int y = 430; for (auto& l : Wrap(r, err, 22, 1200)) { r.TextCentered(W / 2, y, l, 22, MUTED); y += 30; } r.TextCentered(W / 2, y + 20, "You can still browse and download patches from the Games tab.", 22, MUTED); }
        else if (n == 0) r.TextCentered(W / 2, 420, "No installed games were found.", 32, TEXT, true);
        else r.TextCentered(W / 2, 420, "Everything listed is up to date.", 32, TEXT, true);
        Hints(r, "[Triangle] Check for updates      [Square] Change view      [L1]/[R1] Switch tab");
        return;
    }
    updSel_ = std::max(0, std::min(updSel_, (int)list.size() - 1));
    int first = std::max(0, std::min(updSel_ - 5, (int)list.size() - 9));
    for (int k = 0; k < 9 && first + k < (int)list.size(); k++) {
        const AppUpdateInfo& i = *list[first + k];
        int y = 176 + k * 92; bool f = first + k == updSel_;
        r.RoundRect(MX, y, W - 2 * MX, 84, 12, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(MX, y, W - 2 * MX, 84, 12, 3, ACCENT);
        r.Text(MX + 24, y + 10, i.app.title, 26, TEXT, true, 900);
        std::string sub = i.app.titleId + "  ·  installed " + (i.app.versionKnown() ? i.app.version : "unavailable");
        std::string lt = LatestText(i); if (!lt.empty()) sub += "  ·  available " + lt;
        if (i.app.sizeBytes >= 0) sub += "  ·  " + FormatBytes(i.app.sizeBytes);
        r.Text(MX + 24, y + 46, sub, 18, MUTED, false, 1250);
        std::string t = StatusText(i); int w = r.TextWidth(t, 20, true) + 28;
        Chip(r, W - MX - 24 - w, y + 24, t, StatusColor(i.status));
    }
    Hints(r, "[X] Details      [Triangle] Check for updates      [Square] Change view      [L1]/[R1] Switch tab");
}

void App::DrawUpdateDetail(Renderer& r) {
    const AppUpdateInfo* info = FindInfo(subTitleId_);
    if (!info) { sub_ = S_NONE; return; }
    const CatalogGame* g = catalog_->Find(info->app.titleId);
    DrawCover(r, info->app.titleId, info->app.title, g ? g->cover : "", MX, 140, 240, 320, false);
    int x = 380;
    r.Text(x, 132, info->app.title, 42, TEXT, true, W - x - MX - 300);
    int w; Chip(r, W - MX - r.TextWidth(StatusText(*info), 20, true) - 28, 140, StatusText(*info), StatusColor(info->status), &w);
    r.Text(x, 188, info->app.titleId, 22, MUTED);
    r.Text(x, 222, "Installed version: " + (info->app.versionKnown() ? info->app.version : std::string("unavailable (the console did not report it)")), 24, TEXT);
    r.Text(x, 258, "Installed size: " + (info->app.sizeBytes >= 0 ? FormatBytes(info->app.sizeBytes) : std::string("unavailable")), 22, MUTED);
    int y = 296; for (auto& l : Wrap(r, info->summary, 22, W - x - MX)) { r.Text(x, y, l, 22, MUTED); y += 28; }
    r.Text(MX, 486, "Available updates", 28, TEXT, true);
    y = 530;
    if (info->candidates.empty()) r.Text(MX, y, "No newer patch is listed in your enabled repositories.", 22, MUTED);
    candSel_ = std::max(0, std::min(candSel_, (int)info->candidates.size() - 1));
    int first = std::max(0, std::min(candSel_ - 2, (int)info->candidates.size() - 4));
    for (int i = first; i < (int)info->candidates.size() && i < first + 4; i++) {
        const UpdateCandidate& c = info->candidates[i];
        bool f = i == candSel_;
        r.RoundRect(MX, y, W - 2 * MX, 118, 12, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(MX, y, W - 2 * MX, 118, 12, 3, ACCENT);
        r.Text(MX + 24, y + 10, "Version " + c.cp.patch.version, 28, TEXT, true);
        int cx = MX + 280, cw;
        Chip(r, cx, y + 10, c.compat == Compat::Compatible ? "Compatible" : c.compat == Compat::Incompatible ? "Needs earlier update" : "Compatibility unknown", c.compat == Compat::Compatible ? OK : c.compat == Compat::Incompatible ? BAD : WARN, &cw); cx += cw + 10;
        Chip(r, cx, y + 10, c.cp.hasChecksum() ? "SHA-256 listed" : "No checksum", c.cp.hasChecksum() ? OK : WARN, &cw); cx += cw + 10;
        if (i == info->recommended) { Chip(r, cx, y + 10, "Recommended", ACCENT, &cw); cx += cw + 10; }
        if (c.skipped) { Chip(r, cx, y + 10, "Skipped", MUTED, &cw); cx += cw + 10; }
        if (c.snoozed) { Chip(r, cx, y + 10, "Reminder later", MUTED, &cw); cx += cw + 10; }
        const DlTask* t = FindTask(info->app.titleId, c.cp.patch.version, tasks_);
        if (t) { std::string st = DlStateName(t->state); if (t->state == DlState::Downloading && t->total > 0) st += " " + std::to_string(t->done * 100 / t->total) + "%"; Chip(r, cx, y + 10, st, t->state == DlState::Failed ? BAD : t->state == DlState::Completed ? OK : ACCENT); }
        r.Text(MX + 24, y + 56, FormatBytes(c.cp.patch.size) + "  ·  source: " + c.cp.repoName + "  ·  " + c.cp.patch.filename, 19, MUTED, false, W - 2 * MX - 48);
        r.Text(MX + 24, y + 84, c.compatNote, 18, c.compat == Compat::Compatible ? MUTED : c.compat == Compat::Incompatible ? BAD : WARN, false, W - 2 * MX - 48);
        y += 128;
    }
    const UpdateCandidate* sel = info->candidates.empty() ? nullptr : &info->candidates[candSel_];
    const DlTask* st = sel ? FindTask(info->app.titleId, sel->cp.patch.version, tasks_) : nullptr;
    std::string primary = !sel ? "" : (st && st->state == DlState::Completed) ? "[X] Install" : (st && (st->state == DlState::Downloading || st->state == DlState::Queued)) ? "[X] See Downloads" : "[X] Download";
    Hints(r, primary + "      [Square] " + (sel && sel->skipped ? "Restore" : "Skip") + "      [Triangle] Remind me later      [Options] Details      [Circle] Back");
}

void App::DrawDownloads(Renderer& r) {
    if (tasks_.empty()) {
        r.TextCentered(W / 2, 400, "No downloads yet.", 34, TEXT, true);
        r.TextCentered(W / 2, 450, "Choose a patch from the Games or Updates tabs. Nothing downloads without your confirmation.", 22, MUTED);
        Hints(r, "[L1]/[R1] Switch tab");
        return;
    }
    dlSel_ = std::max(0, std::min(dlSel_, (int)tasks_.size() - 1));
    int first = std::max(0, std::min(dlSel_ - 3, (int)tasks_.size() - 6));
    for (int k = 0; k < 6 && first + k < (int)tasks_.size(); k++) {
        const DlTask& t = tasks_[tasks_.size() - 1 - (first + k)];
        int y = 126 + k * 148; bool f = first + k == dlSel_;
        r.RoundRect(MX, y, W - 2 * MX, 136, 14, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(MX, y, W - 2 * MX, 136, 14, 3, ACCENT);
        r.Text(MX + 28, y + 12, t.spec.gameTitle.empty() ? t.spec.titleId : t.spec.gameTitle, 28, TEXT, true, 1000);
        r.Text(MX + 28, y + 48, t.spec.titleId + "  ·  version " + t.spec.version + "  ·  " + t.spec.filename, 18, MUTED, false, 1100);
        Col sc = t.state == DlState::Failed ? BAD : t.state == DlState::Completed ? OK : t.state == DlState::Paused || t.state == DlState::Cancelled ? MUTED : ACCENT;
        std::string stn = DlStateName(t.state); int w = r.TextWidth(stn, 20, true) + 28;
        Chip(r, W - MX - 28 - w, y + 14, stn, sc);
        int bw = 1100; double frac = t.total > 0 ? (double)t.done / t.total : 0; if (t.state == DlState::Completed) frac = 1;
        r.RoundRect(MX + 28, y + 80, bw, 14, 7, {255, 255, 255, 25});
        if (frac > 0) r.RoundRect(MX + 28, y + 80, std::max(14, (int)(bw * std::min(1.0, frac))), 14, 7, sc);
        std::string info = FormatBytes(t.done) + (t.total > 0 ? " / " + FormatBytes(t.total) + "  (" + std::to_string((int)(frac * 100)) + "%)" : "");
        if (t.state == DlState::Downloading) info += "   " + FormatSpeed(t.speedBps) + "   ETA " + FormatDuration(t.etaSec);
        r.Text(MX + 28 + bw + 24, y + 70, info, 19, MUTED, false, 520);
        std::string line2;
        if (!t.error.empty()) line2 = t.error; else if (!t.note.empty()) line2 = t.note;
        else if (t.state == DlState::Completed) line2 = std::string(t.verify == VerifyResult::Verified ? "Checksum verified. " : t.verify == VerifyResult::NoChecksum ? "No checksum was provided, so the file is unverified. " : "") + t.pkgMessage;
        r.Text(MX + 28, y + 104, line2, 18, !t.error.empty() ? BAD : t.verify == VerifyResult::NoChecksum ? WARN : MUTED, false, W - 2 * MX - 56);
    }
    const DlTask& cur = tasks_[tasks_.size() - 1 - dlSel_];
    std::string hint = "[Options] More";
    if (cur.state == DlState::Downloading || cur.state == DlState::Queued) hint = "[X] Pause      [Square] Cancel      " + hint;
    else if (cur.state == DlState::Paused) hint = "[X] Resume      [Square] Cancel      " + hint;
    else if (cur.state == DlState::Failed || cur.state == DlState::Cancelled) hint = "[X] Retry      [Triangle] Remove from list      " + hint;
    else if (cur.state == DlState::Completed) hint = "[Triangle] Remove from list      " + hint;
    Hints(r, hint + "      [L1]/[R1] Switch tab");
}

void App::DrawRepos(Renderer& r) {
    auto repos = s_.repos->List();
    repoSel_ = std::max(0, std::min(repoSel_, (int)repos.size() - 1));
    int first = std::max(0, std::min(repoSel_ - 3, (int)repos.size() - 6));
    for (int k = 0; k < 6 && first + k < (int)repos.size(); k++) {
        const RepoEntry& e = repos[first + k];
        int y = 126 + k * 148; bool f = first + k == repoSel_;
        r.RoundRect(MX, y, W - 2 * MX, 136, 14, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(MX, y, W - 2 * MX, 136, 14, 3, ACCENT);
        r.Text(MX + 28, y + 12, e.name, 28, e.enabled ? TEXT : MUTED, true, 900);
        r.Text(MX + 28, y + 50, e.local ? "Stored on this console. Holds links you add by hand." : e.url, 18, MUTED, false, 1250);
        std::string stats = std::to_string(e.gameCount) + " games  ·  " + std::to_string(e.patchCount) + " patches" + (e.local ? "" : "  ·  updated " + Ago(e.lastUpdated));
        r.Text(MX + 28, y + 80, stats, 20, MUTED, false, 900);
        if (!e.lastError.empty()) r.Text(MX + 28, y + 106, "Last refresh failed: " + e.lastError + (e.lastUpdated ? " (using saved copy)" : ""), 18, BAD, false, 1300);
        else if (e.skipped) r.Text(MX + 28, y + 106, std::to_string(e.skipped) + " invalid entries were ignored" + (e.warnings.empty() ? "" : ": " + e.warnings[0]), 18, WARN, false, 1300);
        std::string t = e.enabled ? "Enabled" : "Disabled"; int w = r.TextWidth(t, 20, true) + 28;
        Chip(r, W - MX - 28 - w, y + 16, t, e.enabled ? OK : MUTED);
        if (f) { r.Text(W - MX - 28 - 420, y + 80, "[L2] / [R2] reorder", 18, MUTED); }
    }
    Hints(r, "[X] Enable / disable      [Square] Refresh      [Triangle] Add repository      [Options] More      [L1]/[R1] Switch tab");
}

void App::DrawSettings(Renderer& r) {
    Settings& st = *s_.settings;
    struct Row { std::string label, value, note; Col c; };
    std::vector<Row> rows = {
        {"Download folder", st.downloadDir, "Packages are saved in a sub-folder per title ID", TEXT},
        {"Simultaneous downloads", std::to_string(st.maxConcurrentDownloads), "1 to 4", TEXT},
        {"Automatic retries", std::to_string(st.maxRetries), "Per link, for temporary network errors", TEXT},
        {"Check for updates on startup", st.checkUpdatesOnStart ? "On" : "Off", "Only checks. Downloads and installs always need your confirmation", TEXT},
        {"Refresh repositories on startup", st.refreshReposOnStart ? "On" : "Off", "Re-fetches repositories that are out of date", TEXT},
        {"Verify HTTPS certificates", st.verifyTls ? "On" : "OFF", st.verifyTls ? "Recommended" : "Warning: connections can be intercepted", st.verifyTls ? TEXT : WARN},
        {"Remind me later delay", std::to_string(st.remindLaterHours) + " hours", "How long a postponed update stays hidden", TEXT},
        {"Developer mode", st.developerMode ? "On" : "Off", "Reads mock installed games from a file. Restart required", TEXT},
        {"About and capabilities", "", "What this console and firmware can do", TEXT},
        {"Quit Open Patch", "", "", TEXT}};
    setSel_ = std::max(0, std::min(setSel_, (int)rows.size() - 1));
    for (int i = 0; i < (int)rows.size(); i++) {
        int y = 124 + i * 86; bool f = i == setSel_;
        r.RoundRect(MX, y, W - 2 * MX, 76, 12, f ? RAISED : SURFACE);
        if (f) r.RoundStroke(MX, y, W - 2 * MX, 76, 12, 3, ACCENT);
        r.Text(MX + 28, y + 10, rows[i].label, 26, TEXT, true);
        r.Text(MX + 28, y + 45, rows[i].note, 18, MUTED, false, 900);
        if (!rows[i].value.empty()) { int w = r.TextWidth(rows[i].value, 26, true); r.Text(W - MX - 28 - std::min(w, 700), y + 22, rows[i].value, 26, rows[i].c == WARN ? WARN : ACCENT, true, 700); }
    }
    Hints(r, "[X] Change      [Left]/[Right] Adjust      [L1]/[R1] Switch tab");
}

void App::DrawOverlays(Renderer& r) {
    if (install_.active) {
        r.Rect(0, 0, W, H, {0, 0, 0, 190});
        int w = 960, h = 300, x = (W - w) / 2, y = (H - h) / 2;
        r.RoundRect(x, y, w, h, 18, SURFACE); r.RoundStroke(x, y, w, h, 18, 2, LINE);
        r.Text(x + 40, y + 30, "Installing " + install_.gameTitle + " " + install_.version, 32, TEXT, true, w - 80);
        r.RoundRect(x + 40, y + 110, w - 80, 18, 9, {255, 255, 255, 25});
        double fr = std::max(0.0, std::min(1.0, install_.last.fraction));
        if (fr > 0) r.RoundRect(x + 40, y + 110, std::max(18, (int)((w - 80) * fr)), 18, 9, ACCENT);
        r.Text(x + 40, y + 150, install_.last.message.empty() ? "Waiting for the console..." : install_.last.message, 22, MUTED, false, w - 80);
        r.Text(x + 40, y + 220, "Success is only reported after the console confirms it.   [Circle] Stop waiting", 20, MUTED);
    }
    if (menu_.open) {
        r.Rect(0, 0, W, H, {0, 0, 0, 170});
        int w = 700, h = 100 + (int)menu_.items.size() * 64, x = (W - w) / 2, y = (H - h) / 2;
        r.RoundRect(x, y, w, h, 18, SURFACE); r.RoundStroke(x, y, w, h, 18, 2, LINE);
        r.Text(x + 36, y + 24, menu_.title, 30, TEXT, true);
        for (int i = 0; i < (int)menu_.items.size(); i++) {
            bool f = i == menu_.sel;
            r.RoundRect(x + 24, y + 80 + i * 64, w - 48, 56, 10, f ? RAISED : SURFACE);
            if (f) r.RoundStroke(x + 24, y + 80 + i * 64, w - 48, 56, 10, 3, ACCENT);
            r.Text(x + 48, y + 92 + i * 64, menu_.items[i], 24, TEXT, f, w - 96);
        }
    }
    if (dlg_.open) {
        r.Rect(0, 0, W, H, {0, 0, 0, 190});
        int w = 1120, tw = w - 80;
        std::vector<std::string> lines;
        for (auto& l : dlg_.lines) { if (l.empty()) { lines.push_back(""); continue; } for (auto& s : Wrap(r, l, 22, tw)) lines.push_back(s); }
        int h = 190 + (int)lines.size() * 30, x = (W - w) / 2, y = std::max(40, (H - h) / 2);
        r.RoundRect(x, y, w, h, 18, SURFACE); r.RoundStroke(x, y, w, h, 18, 2, LINE);
        r.Text(x + 40, y + 28, dlg_.title, 32, TEXT, true, tw);
        for (size_t i = 0; i < lines.size(); i++) {
            Col c = TEXT; std::string l = lines[i];
            if (!l.empty() && l[0] == '!') { c = WARN; }
            else if (!l.empty() && l[0] == '#') { c = BAD; l = l.substr(1); }
            r.Text(x + 40, y + 84 + (int)i * 30, l, 22, c);
        }
        int bx = x + w - 40;
        for (int i = (int)dlg_.buttons.size() - 1; i >= 0; i--) {
            int bw = r.TextWidth(dlg_.buttons[i], 24, true) + 64; bx -= bw;
            bool f = i == dlg_.sel;
            r.RoundRect(bx, y + h - 78, bw, 52, 12, f ? ACCENT : RAISED);
            r.TextCentered(bx + bw / 2, y + h - 66, dlg_.buttons[i], 24, f ? ACCENT_INK : TEXT, true);
            bx -= 16;
        }
    }
    if (osk_.open) {
        r.Rect(0, 0, W, H, {0, 0, 0, 200});
        int w = 1240, h = 760, x = (W - w) / 2, y = (H - h) / 2;
        r.RoundRect(x, y, w, h, 18, SURFACE); r.RoundStroke(x, y, w, h, 18, 2, LINE);
        r.Text(x + 40, y + 24, osk_.title, 30, TEXT, true, w - 80);
        r.RoundRect(x + 40, y + 76, w - 80, 66, 10, BG); r.RoundStroke(x + 40, y + 76, w - 80, 66, 10, 2, ACCENT);
        std::string shown = osk_.text; int tw = r.TextWidth(shown, 26);
        while (tw > w - 130 && shown.size() > 1) { shown.erase(0, 1); tw = r.TextWidth(shown, 26); }
        r.Text(x + 56, y + 94, shown, 26, TEXT);
        if ((frame_ / 30) % 2 == 0) r.Rect(x + 58 + tw, y + 90, 3, 36, ACCENT);
        static const std::vector<std::vector<std::string>> keys = {
            {"1","2","3","4","5","6","7","8","9","0"}, {"q","w","e","r","t","y","u","i","o","p"}, {"a","s","d","f","g","h","j","k","l","-"},
            {"z","x","c","v","b","n","m",".","_","/"}, {":","?","=","&","%","+","@","#","~","!"},
            {"Shift","Space","Delete","https://",".json","Done"}};
        for (int row = 0; row < (int)keys.size(); row++) {
            int kx = x + 40, ky = y + 168 + row * 88;
            for (int c = 0; c < (int)keys[row].size(); c++) {
                std::string k = keys[row][c];
                int kw = row == 5 ? (k == "Space" ? 200 : k == "https://" ? 190 : 150) : 108;
                if (row == 5 && k == "Done") kw = 160;
                bool f = row == osk_.row && c == osk_.col;
                std::string label = k;
                if (row < 5 && osk_.shift && k.size() == 1 && isalpha((unsigned char)k[0])) label = std::string(1, (char)toupper((unsigned char)k[0]));
                r.RoundRect(kx, ky, kw - 8, 78, 10, f ? ACCENT : RAISED);
                r.TextCentered(kx + (kw - 8) / 2, ky + 24, label, row == 5 ? 22 : 28, f ? ACCENT_INK : (k == "Shift" && osk_.shift ? ACCENT : TEXT), true);
                kx += kw;
            }
        }
        r.Text(x + 40, y + h - 56, "[X] Type   [Square] Delete   [Triangle] Shift   [Options] Done   [Circle] Cancel", 20, MUTED);
    }
    if (!toast_.empty() && NowSeconds() < toastUntil_) {
        int w = std::min(1400, r.TextWidth(toast_, 24, true) + 80), x = (W - w) / 2;
        r.RoundRect(x, H - 150, w, 60, 30, toastBad_ ? RGB(70, 30, 34) : RGB(30, 48, 74));
        r.RoundStroke(x, H - 150, w, 60, 30, 2, toastBad_ ? BAD : ACCENT);
        r.TextCentered(W / 2, H - 136, toast_, 24, TEXT, true, w - 60);
    }
}

void App::Draw(Renderer& r) {
    frame_++;
    std::vector<std::function<void()>> q;
    { std::lock_guard<std::mutex> lk(uiMu_); q.swap(uiQueue_); }
    for (auto& f : q) f();
    if (frame_ == 1 || frame_ % 30 == 0) Recompute();
    if (install_.active) PollInstall();
    DrawChrome(r);
    if (tab_ == T_GAMES && sub_ == S_GAME) DrawGameDetail(r);
    else if (tab_ == T_UPDATES && sub_ == S_UPDATE) DrawUpdateDetail(r);
    else switch (tab_) {
        case T_HOME: DrawHome(r); break;
        case T_GAMES: DrawGames(r); break;
        case T_UPDATES: DrawUpdates(r); break;
        case T_DOWNLOADS: DrawDownloads(r); break;
        case T_REPOS: DrawRepos(r); break;
        case T_SETTINGS: DrawSettings(r); break;
    }
    DrawOverlays(r);
}


// ---------- actions ----------
void App::SaveSettings() {
    s_.settings->Clamp();
    s_.settings->Save(JoinPath(s_.dataDir, "settings.json"));
    if (s_.settingsChanged) s_.settingsChanged();
}

void App::ConfirmDownload(const std::string& id, const std::string& title, const CatalogPatch& cp, const std::string& installed) {
    std::vector<std::string> lines = {title + "  ·  version " + cp.patch.version, "Source: " + cp.repoName, "Size: " + FormatBytes(cp.patch.size) + "   File: " + cp.patch.filename};
    bool warn = false;
    if (cp.hasChecksum()) lines.push_back("The file will be checked against the repository's SHA-256 after downloading.");
    else { lines.push_back("!This repository gave no checksum, so the download cannot be verified."); warn = true; }
    std::string note; Compat c = EvaluateCompat(installed, cp.patch, &note);
    if (c == Compat::Compatible) lines.push_back("Compatibility: " + note);
    else if (c == Compat::Unknown) { lines.push_back("!Compatibility is unknown. " + note); warn = true; }
    else { lines.push_back("#" + note); }
    if (cp.patch.AllUrls().size() > 1) lines.push_back("Alternative download links: " + std::to_string(cp.patch.AllUrls().size() - 1) + " (used automatically if the first fails)");
    lines.push_back("");
    lines.push_back("Downloading does not install anything. You will be asked again before installing.");
    CatalogPatch copy = cp; std::string gid = id, gt = title;
    if (c == Compat::Incompatible) { Message("This patch does not fit the installed version", lines, nullptr, {"OK"}); return; }
    Message(warn ? "Download with warnings?" : "Download this patch?", lines, [this, gid, gt, copy](int i) { if (i == 0) StartDownload(gid, gt, copy); }, {"Download", "Cancel"});
}

void App::StartDownload(const std::string& id, const std::string& title, const CatalogPatch& cp) {
    DownloadSpec sp;
    sp.titleId = id; sp.gameTitle = title; sp.version = cp.patch.version; sp.filename = cp.patch.filename;
    sp.sha256 = cp.patch.sha256; sp.requiredBaseVersion = cp.patch.requiredBaseVersion; sp.urls = cp.patch.AllUrls(); sp.size = cp.patch.size;
    std::string err;
    if (s_.downloads->Add(sp, &err) < 0) Toast(err, true); else Toast("Added to Downloads");
}

void App::BeginInstall(const DlTask& task, const AppUpdateInfo* info) {
    std::string installed = info ? info->app.version : "";
    DlTask t = task;
    Async("Verifying the downloaded package", [this, t, installed] {
        InstallCheck c = VerifyBeforeInstall(t, installed);
        PostUi([this, t, c, installed] { ConfirmInstall(t, c, installed); });
    });
}

void App::ConfirmInstall(const DlTask& task, const InstallCheck& c, const std::string& installed) {
    std::vector<std::string> lines = c.info;
    for (auto& w : c.warnings) lines.push_back("!" + w);
    for (auto& e : c.errors) lines.push_back("#" + e);
    if (!c.ok) { Message("This package cannot be installed", lines, nullptr, {"OK"}); return; }
    std::string why;
    if (!s_.installer || !s_.installer->Available(&why)) {
        lines.clear();
        lines.push_back(s_.installer ? why : "No installer is available.");
        lines.push_back("");
        lines.push_back("The verified package is saved here:");
        lines.push_back(task.destPath);
        lines.push_back("Copy it to a USB drive or open it with a compatible package installer to finish installing.");
        Message("Installing from this app is not available", lines, nullptr, {"OK"});
        return;
    }
    lines.push_back("");
    lines.push_back("Installing changes this game. Your save data is not touched by Open Patch.");
    DlTask t = task;
    if (c.needsExtraConfirmation) Message("Install with warnings?", lines, [this, t, installed](int i) { if (i == 1) StartInstaller(t, installed); }, {"Cancel", "Install anyway"});
    else Message("Install this update?", lines, [this, t, installed](int i) { if (i == 0) StartInstaller(t, installed); }, {"Install", "Cancel"});
}

void App::StartInstaller(const DlTask& task, const std::string& installed) {
    PkgInfo pi = InspectPackage(task.destPath, task.spec.titleId);
    std::string err;
    HistoryEntry he; he.titleId = task.spec.titleId; he.gameTitle = task.spec.gameTitle; he.previousVersion = installed.empty() ? "unknown" : installed;
    he.installedVersion = task.spec.version; he.timestamp = NowSeconds(); he.source = "unknown";
    if (const CatalogGame* g = catalog_->Find(task.spec.titleId)) for (auto& p : g->patches) if (p.patch.version == task.spec.version) he.source = p.repoName;
    if (!s_.installer->Begin(task.destPath, pi.contentId, task.spec.titleId, FileSize(task.destPath), &err)) {
        he.result = InstallResult::Failed; he.detail = err;
        s_.history->Add(he);
        Message("Installation could not start", {err}, nullptr, {"OK"});
        return;
    }
    he.result = InstallResult::Submitted; he.detail = "Handed to the console installer";
    install_ = InstallJob();
    install_.active = true; install_.titleId = task.spec.titleId; install_.gameTitle = task.spec.gameTitle; install_.version = task.spec.version;
    install_.historyIndex = s_.history->Add(he); install_.startedAt = NowSeconds();
}

void App::PollInstall() {
    InstallProgress p = s_.installer->Poll();
    install_.last = p;
    if (p.phase == InstallPhase::Failed) {
        s_.history->Update(install_.historyIndex, InstallResult::Failed, p.message);
        std::string msg = p.message.empty() ? "The console reported an error." : p.message;
        install_.active = false;
        Message("Installation failed", {msg, "", "Your installed game was not modified by Open Patch."}, nullptr, {"OK"});
    } else if (p.phase == InstallPhase::Succeeded) {
        InstallJob job = install_; install_.active = false;
        Async("Confirming with the console", [this, job] {
            ScanInstalled();
            std::string now;
            { std::lock_guard<std::mutex> lk(dataMu_); for (auto& a : installedApps_) if (a.titleId == job.titleId) now = a.version; }
            PostUi([this, job, now] {
                bool ok = !now.empty() && CompareVersions(now, job.version) >= 0;
                s_.history->Update(job.historyIndex, ok ? InstallResult::Confirmed : InstallResult::Submitted,
                                   ok ? "The console now reports version " + now : "The console reported completion, but version " + job.version + " is not visible yet. Check again later.");
                Toast(ok ? job.gameTitle + " " + job.version + " is installed" : "The console finished, but the new version is not visible yet", !ok);
            });
        });
    }
}

void App::AddRepoFlow() {
    AskText("Repository URL (a repository.json address)", "https://", [this](const std::string& url) {
        std::string err;
        if (!s_.repos->Add(url, "", &err)) { Toast(err, true); return; }
        std::string id;
        for (auto& e : s_.repos->List()) if (e.url == Trim(url)) id = e.id;
        Toast("Repository added. Fetching...");
        Async("Fetching repository", [this, id] { if (!s_.repos->Refresh(id)) PostUi([this] { Toast("Added, but it could not be fetched yet. Check the address.", true); }); });
    });
}

void App::AddLinkFlow() {
    auto link = std::make_shared<CustomLink>();
    AskText("Title ID (for example CUSA00000)", "CUSA", [this, link](const std::string& tid) {
        link->titleId = tid;
        AskText("Patch version (for example 1.05)", "", [this, link](const std::string& v) {
            link->version = v;
            AskText("File name (must end in .pkg)", "", [this, link](const std::string& f) {
                link->filename = f;
                AskText("Download link", "https://", [this, link](const std::string& u) {
                    link->url = u;
                    AskText("SHA-256 (optional, leave empty if unknown)", "", [this, link](const std::string& h) {
                        link->sha256 = Trim(h);
                        AskText("Required base version (optional)", "", [this, link](const std::string& b) {
                            link->requiredBaseVersion = Trim(b);
                            if (const CatalogGame* g = catalog_->Find(ToUpper(Trim(link->titleId)))) link->title = g->title;
                            std::string err;
                            if (s_.repos->AddCustomLink(*link, &err)) Toast("Link saved in \"My links\""); else Toast(err, true);
                        });
                    });
                });
            });
        });
    });
}

void App::ImportFromFile() {
    std::string path = JoinPath(JoinPath(s_.dataDir, "import"), "repositories.json"), text, err; int added = 0;
    if (!ReadFile(path, &text)) { Message("Nothing to import", {"Place an Open Patch configuration file at:", path, "then choose Import again."}); return; }
    if (!s_.repos->ImportConfig(text, &added, &err)) { Toast(err, true); return; }
    Toast("Imported " + std::to_string(added) + " new repositories");
    Async("Refreshing repositories", [this] { RefreshRepos(); });
}

// ---------- input ----------
void App::InputOsk(uint32_t b) {
    static const std::vector<std::vector<std::string>> keys = {
        {"1","2","3","4","5","6","7","8","9","0"}, {"q","w","e","r","t","y","u","i","o","p"}, {"a","s","d","f","g","h","j","k","l","-"},
        {"z","x","c","v","b","n","m",".","_","/"}, {":","?","=","&","%","+","@","#","~","!"}, {"Shift","Space","Delete","https://",".json","Done"}};
    auto finish = [&](bool ok) { auto cb = osk_.cb; std::string t = osk_.text; osk_.open = false; if (ok && cb) cb(t); };
    if (b & B_BACK) { finish(false); return; }
    if (b & B_OPTIONS) { finish(true); return; }
    if (b & B_UP) osk_.row = std::max(0, osk_.row - 1);
    if (b & B_DOWN) osk_.row = std::min((int)keys.size() - 1, osk_.row + 1);
    if (b & B_LEFT) osk_.col = std::max(0, osk_.col - 1);
    if (b & B_RIGHT) osk_.col++;
    osk_.col = std::min(osk_.col, (int)keys[osk_.row].size() - 1);
    if (b & B_SQUARE) { if (!osk_.text.empty()) osk_.text.pop_back(); }
    if (b & B_TRIANGLE) osk_.shift = !osk_.shift;
    if (b & B_ACCEPT) {
        const std::string& k = keys[osk_.row][osk_.col];
        if (k == "Shift") osk_.shift = !osk_.shift;
        else if (k == "Space") osk_.text += ' ';
        else if (k == "Delete") { if (!osk_.text.empty()) osk_.text.pop_back(); }
        else if (k == "Done") finish(true);
        else if (osk_.text.size() < 2000) {
            if (k.size() == 1 && isalpha((unsigned char)k[0]) && osk_.shift) { osk_.text += (char)toupper((unsigned char)k[0]); osk_.shift = false; }
            else osk_.text += k;
        }
    }
}

void App::InputDialog(uint32_t b) {
    if (b & B_LEFT) dlg_.sel = std::max(0, dlg_.sel - 1);
    if (b & B_RIGHT) dlg_.sel = std::min((int)dlg_.buttons.size() - 1, dlg_.sel + 1);
    if (b & (B_ACCEPT | B_BACK)) {
        int idx = (b & B_ACCEPT) ? dlg_.sel : -1;
        auto cb = dlg_.cb; dlg_.open = false; dlg_.cb = nullptr;
        if (cb) cb(idx);
    }
}

void App::InputMenu(uint32_t b) {
    if (b & B_UP) menu_.sel = std::max(0, menu_.sel - 1);
    if (b & B_DOWN) menu_.sel = std::min((int)menu_.items.size() - 1, menu_.sel + 1);
    if (b & (B_ACCEPT | B_BACK)) {
        int idx = (b & B_ACCEPT) ? menu_.sel : -1;
        auto cb = menu_.cb; menu_.open = false; menu_.cb = nullptr;
        if (cb && idx >= 0) cb(idx);
    }
}

void App::OnPress(uint32_t b) {
    if (!b) return;
    if (osk_.open) { InputOsk(b); return; }
    if (dlg_.open) { InputDialog(b); return; }
    if (menu_.open) { InputMenu(b); return; }
    if (install_.active) { if (b & B_BACK) { s_.installer->Abort(); s_.history->Update(install_.historyIndex, InstallResult::Submitted, "You stopped waiting. The console may still be installing; check again later."); install_.active = false; } return; }
    if (b & B_L1) { tab_ = (tab_ + T_COUNT - 1) % T_COUNT; sub_ = S_NONE; return; }
    if (b & B_R1) { tab_ = (tab_ + 1) % T_COUNT; sub_ = S_NONE; return; }
    switch (tab_) {
        case T_HOME: InputHome(b); break;
        case T_GAMES: if (sub_ == S_GAME) InputGameDetail(b); else InputGames(b); break;
        case T_UPDATES: if (sub_ == S_UPDATE) InputUpdateDetail(b); else InputUpdates(b); break;
        case T_DOWNLOADS: InputDownloads(b); break;
        case T_REPOS: InputRepos(b); break;
        case T_SETTINGS: InputSettings(b); break;
    }
}

void App::InputHome(uint32_t b) {
    if (b & B_LEFT) homeSel_ = std::max(0, homeSel_ - 1);
    if (b & B_RIGHT) homeSel_ = std::min(2, homeSel_ + 1);
    if (b & B_OPTIONS) Message("Quit Open Patch?", {"Downloads in progress will be paused and can be resumed next time."}, [this](int i) { if (i == 0) quit_ = true; }, {"Quit", "Stay"});
    if (b & B_ACCEPT) {
        if (homeSel_ == 0) { Toast("Checking repositories and installed games..."); Async("Checking for updates", [this] { RefreshRepos(); ScanInstalled(); }); }
        else if (homeSel_ == 1) tab_ = T_GAMES;
        else tab_ = T_REPOS;
    }
}

void App::InputGames(uint32_t b) {
    gamesSel_ = NavGrid(b, gamesSel_, (int)filtered_.size(), 6);
    if ((b & B_ACCEPT) && !filtered_.empty()) { sub_ = S_GAME; subTitleId_ = catalog_->games[filtered_[gamesSel_]].titleId; patchSel_ = 0; }
    if (b & B_TRIANGLE) AskText("Search by title or title ID", gamesQuery_, [this](const std::string& q) { gamesQuery_ = Trim(q); gamesSel_ = 0; });
    if (b & B_SQUARE) { int n = (int)s_.repos->List().size(); gamesRepo_ = gamesRepo_ + 1 >= n ? -1 : gamesRepo_ + 1; gamesSel_ = 0; }
}

void App::InputGameDetail(uint32_t b) {
    const CatalogGame* g = catalog_->Find(subTitleId_);
    if (!g) { sub_ = S_NONE; return; }
    if (b & B_BACK) { sub_ = S_NONE; return; }
    if (b & B_UP) patchSel_ = std::max(0, patchSel_ - 1);
    if (b & B_DOWN) patchSel_ = std::min((int)g->patches.size() - 1, patchSel_ + 1);
    if ((b & B_ACCEPT) && !g->patches.empty()) {
        const AppUpdateInfo* info = FindInfo(g->titleId);
        const CatalogPatch& cp = g->patches[patchSel_];
        const DlTask* t = FindTask(g->titleId, cp.patch.version, tasks_);
        if (t && t->state != DlState::Failed) { tab_ = T_DOWNLOADS; sub_ = S_NONE; return; }
        ConfirmDownload(g->titleId, g->title, cp, info ? info->app.version : "");
    }
}

void App::InputUpdates(uint32_t b) {
    if (b & B_SQUARE) { updView_ = (updView_ + 1) % 4; updSel_ = 0; return; }
    if (b & B_TRIANGLE) { Toast("Checking repositories and installed games..."); Async("Checking for updates", [this] { RefreshRepos(); ScanInstalled(); }); return; }
    std::vector<const AppUpdateInfo*> list;
    for (auto& i : infos_) if (updView_ == 0 || NeedsAttention(i)) list.push_back(&i);
    int count = updView_ == 2 ? (int)s_.updateState->Skipped().size() : updView_ == 3 ? (int)s_.history->Entries().size() : (int)list.size();
    int& sel = updView_ == 3 ? histSel_ : updSel_;
    if (b & B_UP) sel = std::max(0, sel - 1);
    if (b & B_DOWN) sel = std::min(std::max(0, count - 1), sel + 1);
    if (!(b & B_ACCEPT) || count == 0) return;
    if (updView_ == 2) {
        auto sk = s_.updateState->Skipped();
        s_.updateState->Restore(sk[updSel_].titleId, sk[updSel_].version); SaveState();
        Toast("Restored. It will show up again in the update list."); Recompute();
    } else if (updView_ < 2) {
        sub_ = S_UPDATE; subTitleId_ = list[updSel_]->app.titleId; candSel_ = std::max(0, list[updSel_]->recommended);
    }
}

void App::InputUpdateDetail(uint32_t b) {
    const AppUpdateInfo* info = FindInfo(subTitleId_);
    if (!info) { sub_ = S_NONE; return; }
    if (b & B_BACK) { sub_ = S_NONE; return; }
    int n = (int)info->candidates.size();
    if (b & B_UP) candSel_ = std::max(0, candSel_ - 1);
    if (b & B_DOWN) candSel_ = std::min(std::max(0, n - 1), candSel_ + 1);
    if (n == 0) return;
    const UpdateCandidate& c = info->candidates[candSel_];
    const DlTask* t = FindTask(info->app.titleId, c.cp.patch.version, tasks_);
    if (b & B_ACCEPT) {
        if (t && t->state == DlState::Completed) BeginInstall(*t, info);
        else if (t && t->state != DlState::Failed) { tab_ = T_DOWNLOADS; sub_ = S_NONE; }
        else ConfirmDownload(info->app.titleId, info->app.title, c.cp, info->app.version);
    }
    if (b & B_SQUARE) {
        if (c.skipped) { s_.updateState->Restore(info->app.titleId, c.cp.patch.version); Toast("Restored"); }
        else { s_.updateState->Skip(info->app.titleId, c.cp.patch.version); Toast("Skipped version " + c.cp.patch.version + ". Other updates are unaffected."); }
        SaveState(); Recompute();
    }
    if (b & B_TRIANGLE) {
        s_.updateState->Snooze(info->app.titleId, c.cp.patch.version, NowSeconds() + (int64_t)s_.settings->remindLaterHours * 3600);
        SaveState(); Toast("Okay, reminding you in " + std::to_string(s_.settings->remindLaterHours) + " hours"); Recompute();
    }
    if (b & B_OPTIONS) {
        std::vector<std::string> lines = {"File: " + c.cp.patch.filename, "Source repository: " + c.cp.repoName, "Size: " + FormatBytes(c.cp.patch.size)};
        lines.push_back("SHA-256: " + (c.cp.patch.sha256.empty() ? std::string("not provided") : c.cp.patch.sha256));
        lines.push_back("Requires base version: " + (c.cp.patch.requiredBaseVersion.empty() ? std::string("not stated") : c.cp.patch.requiredBaseVersion));
        for (auto& u : c.cp.patch.AllUrls()) lines.push_back("Link: " + u);
        if (!c.cp.patch.releaseDate.empty()) lines.push_back("Released: " + c.cp.patch.releaseDate);
        if (!c.cp.patch.notes.empty()) lines.push_back("Notes: " + c.cp.patch.notes);
        Message("Update " + c.cp.patch.version + " details", lines);
    }
}

void App::InputDownloads(uint32_t b) {
    if (tasks_.empty()) return;
    if (b & B_UP) dlSel_ = std::max(0, dlSel_ - 1);
    if (b & B_DOWN) dlSel_ = std::min((int)tasks_.size() - 1, dlSel_ + 1);
    dlSel_ = std::max(0, std::min(dlSel_, (int)tasks_.size() - 1));
    const DlTask t = tasks_[tasks_.size() - 1 - dlSel_];
    DownloadManager* d = s_.downloads;
    if (b & B_ACCEPT) {
        switch (t.state) {
            case DlState::Downloading: case DlState::Queued: d->Pause(t.id); break;
            case DlState::Paused: d->Resume(t.id); break;
            case DlState::Failed: case DlState::Cancelled: d->Retry(t.id); break;
            case DlState::Completed: Message("Downloaded file", {t.destPath, "", t.pkgMessage, t.verify == VerifyResult::Verified ? "Checksum verified." : "No checksum verification was possible.", "", "To install, open the game under Updates and choose Install."}); break;
            default: break;
        }
    }
    if (b & B_SQUARE) { if (t.state == DlState::Downloading || t.state == DlState::Queued || t.state == DlState::Paused || t.state == DlState::Failed) d->Cancel(t.id); }
    if (b & B_TRIANGLE) { if (!d->Remove(t.id)) Toast("Cancel or pause it first", true); }
    if (b & B_OPTIONS) {
        Menu("Download options", {"Remove from list", "Delete the downloaded file", "Show file location"}, [this, t](int i) {
            if (i == 0) { if (!s_.downloads->Remove(t.id)) Toast("Cancel or pause it first", true); }
            else if (i == 1) { if (!s_.downloads->DeleteFile(t.id)) Toast("Only finished downloads have a file to delete", true); else Toast("File deleted"); }
            else Message("File location", {t.destPath});
        });
    }
}

void App::InputRepos(uint32_t b) {
    auto repos = s_.repos->List();
    if (repos.empty()) return;
    if (b & B_UP) repoSel_ = std::max(0, repoSel_ - 1);
    if (b & B_DOWN) repoSel_ = std::min((int)repos.size() - 1, repoSel_ + 1);
    repoSel_ = std::max(0, std::min(repoSel_, (int)repos.size() - 1));
    RepoEntry e = repos[repoSel_];
    if (b & B_ACCEPT) { s_.repos->SetEnabled(e.id, !e.enabled); Toast(e.name + (e.enabled ? " disabled" : " enabled")); }
    if (b & B_SQUARE) {
        if (e.local) Toast("This list is stored on the console and needs no refresh");
        else Async("Refreshing " + e.name, [this, e] { bool ok = s_.repos->Refresh(e.id); PostUi([this, ok, e] { Toast(ok ? e.name + " updated" : e.name + " could not be refreshed", !ok); }); });
    }
    if (b & B_TRIANGLE) AddRepoFlow();
    if (b & B_L2) { if (s_.repos->Move(e.id, -1)) repoSel_ = std::max(0, repoSel_ - 1); }
    if (b & B_R2) { if (s_.repos->Move(e.id, +1)) repoSel_ = std::min((int)repos.size() - 1, repoSel_ + 1); }
    if (b & B_OPTIONS) {
        Menu("Repositories", {"Refresh all repositories", "Add a repository by URL", "Add a single download link", "Import repositories from file", "Export repositories to file", "Remove the selected repository"}, [this, e](int i) {
            if (i == 0) { Toast("Refreshing..."); Async("Refreshing repositories", [this] { RefreshRepos(); }); }
            else if (i == 1) AddRepoFlow();
            else if (i == 2) AddLinkFlow();
            else if (i == 3) ImportFromFile();
            else if (i == 4) {
                std::string path = JoinPath(JoinPath(s_.dataDir, "export"), "repositories.json");
                MakeDirs(JoinPath(s_.dataDir, "export"));
                if (WriteFileAtomic(path, s_.repos->ExportConfig())) Message("Exported", {"Saved to:", path}); else Toast("Could not write the file", true);
            } else {
                if (e.local) { Toast("\"My links\" is built in and cannot be removed", true); return; }
                Message("Remove " + e.name + "?", {"The repository is removed from this list. Files you already downloaded stay on the console."}, [this, e](int k) { if (k == 0) { s_.repos->Remove(e.id); Toast("Removed"); } }, {"Remove", "Cancel"});
            }
        });
    }
}

void App::InputSettings(uint32_t b) {
    Settings& st = *s_.settings;
    if (b & B_UP) setSel_ = std::max(0, setSel_ - 1);
    if (b & B_DOWN) setSel_ = std::min(9, setSel_ + 1);
    int dir = (b & B_RIGHT) ? 1 : (b & B_LEFT) ? -1 : 0;
    bool act = b & B_ACCEPT, changed = false;
    static const int remind[] = {1, 6, 12, 24, 48, 168};
    switch (setSel_) {
        case 0: if (act) AskText("Download folder (absolute path)", st.downloadDir, [this](const std::string& p) { s_.settings->downloadDir = Trim(p); SaveSettings(); Toast("Download folder updated"); }); break;
        case 1: if (act || dir) { st.maxConcurrentDownloads = dir < 0 ? st.maxConcurrentDownloads - 1 : st.maxConcurrentDownloads % 4 + 1; if (dir < 0 && st.maxConcurrentDownloads < 1) st.maxConcurrentDownloads = 4; changed = true; } break;
        case 2: if (act || dir) { st.maxRetries = dir < 0 ? st.maxRetries - 1 : (st.maxRetries + 1) % 11; if (st.maxRetries < 0) st.maxRetries = 10; changed = true; } break;
        case 3: if (act || dir) { st.checkUpdatesOnStart = !st.checkUpdatesOnStart; changed = true; } break;
        case 4: if (act || dir) { st.refreshReposOnStart = !st.refreshReposOnStart; changed = true; } break;
        case 5:
            if (act || dir) {
                if (st.verifyTls) Message("Turn off certificate checks?", {"!Without certificate checks, anyone on your network could tamper with repository data and downloads.", "Checksums still protect files that list one."}, [this](int i) { if (i == 1) { s_.settings->verifyTls = false; SaveSettings(); } }, {"Keep checking", "Turn off"});
                else { st.verifyTls = true; changed = true; }
            }
            break;
        case 6: if (act || dir) { int idx = 0; for (int k = 0; k < 6; k++) if (remind[k] == st.remindLaterHours) idx = k; idx = dir < 0 ? (idx + 5) % 6 : (idx + 1) % 6; st.remindLaterHours = remind[idx]; changed = true; } break;
        case 7: if (act || dir) { st.developerMode = !st.developerMode; changed = true; Toast("Restart Open Patch to apply developer mode"); } break;
        case 8:
            if (act) {
                std::string why; bool ok = s_.installer && s_.installer->Available(&why);
                std::vector<std::string> lines;
                std::string note = s_.capabilityNote; size_t p = 0;
                while (p < note.size()) { size_t nl = note.find('\n', p); lines.push_back(note.substr(p, nl == std::string::npos ? std::string::npos : nl - p)); if (nl == std::string::npos) break; p = nl + 1; }
                lines.push_back("");
                lines.push_back(std::string("Installed games: ") + (s_.installed ? s_.installed->Limitations() : "unavailable"));
                lines.push_back(std::string("Installing packages from this app: ") + (ok ? "available" : "not available (" + why + ")"));
                Message("About Open Patch 1.0.0", lines);
            }
            break;
        case 9: if (act) Message("Quit Open Patch?", {"Downloads in progress will be paused and can be resumed next time."}, [this](int i) { if (i == 0) quit_ = true; }, {"Quit", "Stay"}); break;
    }
    if (changed) SaveSettings();
}

}  // namespace op
