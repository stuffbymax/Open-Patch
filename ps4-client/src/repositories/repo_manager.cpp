#include "repo_manager.h"

#include <algorithm>

#include "../core/json.h"
#include "../core/sha256.h"
#include "../core/util.h"

namespace op {

RepoManager::RepoManager(const std::string& dir, IHttpClient* http, bool verifyTls)
    : dir_(dir), http_(http), verifyTls_(verifyTls), catalog_(std::make_shared<Catalog>()) {}

std::string RepoManager::MakeId(const std::string& url) {
    Sha256 s; s.Update(url.data(), url.size());
    return s.HexDigest().substr(0, 12);
}

std::string RepoManager::CachePath(const std::string& id) const { return JoinPath(JoinPath(dir_, "cache"), id + ".json"); }

int RepoManager::IndexOf(const std::string& id) const {
    for (size_t i = 0; i < repos_.size(); i++) if (repos_[i].id == id) return (int)i;
    return -1;
}

void RepoManager::EnsureLocalLocked() {
    if (IndexOf(kCustomLinksId) >= 0) return;
    RepoEntry e; e.id = kCustomLinksId; e.name = "My links"; e.local = true; e.url = "local";
    repos_.push_back(e);
}

void RepoManager::Load() {
    std::lock_guard<std::mutex> lk(mu_);
    MakeDirs(JoinPath(dir_, "cache"));
    repos_.clear(); loaded_.clear();
    std::string text; Json j; std::string err;
    if (ReadFile(JoinPath(dir_, "repos.json"), &text) && Json::Parse(text, j, err) && j["repositories"].IsArray()) {
        for (auto& r : j["repositories"].Items()) {
            RepoEntry e;
            e.id = r["id"].Str(); e.name = SanitizeText(r["name"].Str(), 100); e.url = r["url"].Str();
            e.enabled = r["enabled"].AsBool(true); e.local = r["local"].AsBool(false);
            e.lastUpdated = r["last_updated"].Int(); e.lastError = SanitizeText(r["last_error"].Str(), 200);
            e.intervalSec = (int)r["interval"].Int(3600);
            if (e.id.empty() || (!e.local && !ParseUrl(e.url, nullptr, nullptr))) continue;
            repos_.push_back(e);
        }
    } else {
        RepoEntry d; d.url = kDefaultRepoUrl; d.id = MakeId(d.url); d.name = "Open Patch (default)";
        repos_.push_back(d);
    }
    EnsureLocalLocked();
    for (auto& e : repos_) LoadCacheLocked(e);
    RebuildCatalogLocked();
    Save();
}

bool RepoManager::LoadCacheLocked(RepoEntry& e) {
    std::string text, err;
    std::string path = e.local ? JoinPath(dir_, "custom_links.json") : CachePath(e.id);
    if (!ReadFile(path, &text, kMaxRepositoryBytes + 1)) return false;
    auto repo = std::make_shared<Repository>();
    if (!ParseRepository(text, repo.get(), &err)) return false;
    e.gameCount = (int)repo->games.size(); e.skipped = repo->skippedEntries; e.warnings = repo->warnings;
    e.patchCount = 0; for (auto& g : repo->games) e.patchCount += (int)g.patches.size();
    if (!repo->meta.name.empty() && !e.local && e.name.empty()) e.name = repo->meta.name;
    if (repo->meta.updateIntervalSec) e.intervalSec = repo->meta.updateIntervalSec;
    loaded_.erase(std::remove_if(loaded_.begin(), loaded_.end(), [&](auto& p) { return p.first == e.id; }), loaded_.end());
    loaded_.emplace_back(e.id, repo);
    return true;
}

void RepoManager::RebuildCatalogLocked() {
    std::vector<RepoSource> src;
    for (auto& e : repos_) {
        if (!e.enabled) continue;
        for (auto& p : loaded_) if (p.first == e.id) src.push_back({e.id, e.name, p.second.get()});
    }
    auto c = std::make_shared<Catalog>(BuildCatalog(src));
    catalog_ = c;       // loaded_ keeps the Repository objects alive for the lifetime of the manager state
}

bool RepoManager::Save() {
    Json arr = Json::MakeArray();
    for (auto& e : repos_) {
        Json o = Json::MakeObject();
        o.Set("id", Json::MakeString(e.id)).Set("name", Json::MakeString(e.name)).Set("url", Json::MakeString(e.url))
         .Set("enabled", Json::MakeBool(e.enabled)).Set("local", Json::MakeBool(e.local))
         .Set("last_updated", Json::MakeInt(e.lastUpdated)).Set("last_error", Json::MakeString(e.lastError))
         .Set("interval", Json::MakeInt(e.intervalSec));
        arr.Push(o);
    }
    Json root = Json::MakeObject();
    root.Set("repositories", arr);
    MakeDirs(dir_);
    return WriteFileAtomic(JoinPath(dir_, "repos.json"), root.Dump(true));
}

std::vector<RepoEntry> RepoManager::List() const { std::lock_guard<std::mutex> lk(mu_); return repos_; }

bool RepoManager::Add(const std::string& rawUrl, const std::string& name, std::string* err) {
    std::string url = Trim(rawUrl);
    std::string e2;
    if (!ParseUrl(url, nullptr, &e2)) { *err = e2; return false; }
    std::lock_guard<std::mutex> lk(mu_);
    std::string id = MakeId(url);
    if (IndexOf(id) >= 0) { *err = "That repository is already in the list"; return false; }
    RepoEntry e; e.id = id; e.url = url; e.name = SanitizeText(Trim(name), 100);
    if (e.name.empty()) { ParsedUrl p; ParseUrl(url, &p, nullptr); e.name = p.host; }
    size_t at = repos_.size();
    if (at && repos_.back().local) at--;          // keep "My links" last
    repos_.insert(repos_.begin() + at, e);
    Save();
    return true;
}

bool RepoManager::Remove(const std::string& id) {
    std::lock_guard<std::mutex> lk(mu_);
    int i = IndexOf(id);
    if (i < 0 || repos_[i].local) return false;       // built-in local repo cannot be removed
    RemoveFile(CachePath(id));
    repos_.erase(repos_.begin() + i);
    loaded_.erase(std::remove_if(loaded_.begin(), loaded_.end(), [&](auto& p) { return p.first == id; }), loaded_.end());
    RebuildCatalogLocked(); Save();
    return true;
}

bool RepoManager::SetEnabled(const std::string& id, bool en) {
    std::lock_guard<std::mutex> lk(mu_);
    int i = IndexOf(id); if (i < 0) return false;
    repos_[i].enabled = en; RebuildCatalogLocked(); Save();
    return true;
}

bool RepoManager::Move(const std::string& id, int delta) {
    std::lock_guard<std::mutex> lk(mu_);
    int i = IndexOf(id), j = i + delta;
    if (i < 0 || j < 0 || j >= (int)repos_.size()) return false;
    std::swap(repos_[i], repos_[j]);
    RebuildCatalogLocked(); Save();
    return true;
}

bool RepoManager::AddCustomLink(const CustomLink& l, std::string* err) {
    std::string tid = ToUpper(Trim(l.titleId));
    if (!IsValidTitleId(tid)) { *err = "Title ID must look like CUSA00000"; return false; }
    if (!IsValidVersion(l.version)) { *err = "Version must look like 1.05"; return false; }
    if (!IsSafeFilename(l.filename)) { *err = "Filename must be a plain .pkg name"; return false; }
    if (!ParseUrl(l.url, nullptr, err)) return false;
    if (!l.sha256.empty() && !IsValidSha256(l.sha256)) { *err = "SHA-256 must be 64 hex characters"; return false; }
    std::lock_guard<std::mutex> lk(mu_);
    std::string path = JoinPath(dir_, "custom_links.json"), text, jerr;
    Json root;
    if (!(ReadFile(path, &text) && Json::Parse(text, root, jerr) && root["games"].IsArray())) {
        root = Json::MakeObject(); root.Set("schema_version", Json::MakeInt(1)); root.Set("games", Json::MakeArray());
    }
    Json games = Json::MakeArray(); Json* dummy = nullptr; (void)dummy;
    bool placed = false;
    Json patch = Json::MakeObject();
    patch.Set("version", Json::MakeString(l.version)).Set("filename", Json::MakeString(l.filename)).Set("url", Json::MakeString(l.url));
    if (!l.sha256.empty()) patch.Set("sha256", Json::MakeString(l.sha256));
    if (!l.requiredBaseVersion.empty()) patch.Set("required_base_version", Json::MakeString(l.requiredBaseVersion));
    for (auto& g : root["games"].Items()) {
        Json gg = g;
        if (g["title_id"].Str() == tid) {
            Json ps = Json::MakeArray();
            for (auto& p : g["patches"].Items()) if (p["version"].Str() != l.version) ps.Push(p);
            ps.Push(patch); gg.Set("patches", ps); placed = true;
        }
        games.Push(gg);
    }
    if (!placed) {
        Json g = Json::MakeObject(), ps = Json::MakeArray(); ps.Push(patch);
        g.Set("title_id", Json::MakeString(tid)).Set("title", Json::MakeString(l.title.empty() ? tid : l.title)).Set("patches", ps);
        games.Push(g);
    }
    root.Set("games", games);
    if (!WriteFileAtomic(path, root.Dump(true))) { *err = "Could not save to the console storage"; return false; }
    int i = IndexOf(kCustomLinksId);
    if (i >= 0) { LoadCacheLocked(repos_[i]); RebuildCatalogLocked(); }
    return true;
}

std::string RepoManager::ExportConfig() const {
    std::lock_guard<std::mutex> lk(mu_);
    Json arr = Json::MakeArray();
    for (auto& e : repos_) {
        if (e.local) continue;
        Json o = Json::MakeObject();
        o.Set("name", Json::MakeString(e.name)).Set("url", Json::MakeString(e.url)).Set("enabled", Json::MakeBool(e.enabled));
        arr.Push(o);
    }
    Json root = Json::MakeObject();
    root.Set("open_patch_config", Json::MakeInt(1)).Set("repositories", arr);
    return root.Dump(true);
}

bool RepoManager::ImportConfig(const std::string& text, int* added, std::string* err) {
    Json j; std::string jerr;
    *added = 0;
    if (!Json::Parse(text, j, jerr)) { *err = "Not valid JSON: " + jerr; return false; }
    if (j["open_patch_config"].Int() != 1 || !j["repositories"].IsArray()) { *err = "Not an Open Patch configuration file"; return false; }
    size_t n = std::min<size_t>(j["repositories"].Size(), 100);
    for (size_t i = 0; i < n; i++) {
        const Json& r = j["repositories"].At(i);
        std::string e2;
        if (Add(r["url"].Str(), r["name"].Str(), &e2)) {
            (*added)++;
            if (!r["enabled"].AsBool(true)) SetEnabled(MakeId(Trim(r["url"].Str())), false);
        }
    }
    return true;
}

bool RepoManager::Refresh(const std::string& id) {
    std::string url, name; bool tls;
    {
        std::lock_guard<std::mutex> lk(mu_);
        int i = IndexOf(id);
        if (i < 0 || repos_[i].local) return false;
        url = repos_[i].url; name = repos_[i].name; tls = verifyTls_;
    }
    std::string body, err;
    HttpResponse r = FetchToString(http_, url, kMaxRepositoryBytes, &body, tls);
    auto repo = std::make_shared<Repository>();
    bool ok = r.status == 200 && ParseRepository(body, repo.get(), &err);
    if (!ok && r.status == 200 && err.empty()) err = "Unreadable repository";
    if (!ok && r.status != 200) err = r.error.empty() ? DescribeHttpStatus(r.status) : r.error;
    std::lock_guard<std::mutex> lk(mu_);
    int i = IndexOf(id);
    if (i < 0) return false;
    RepoEntry& e = repos_[i];
    if (ok) {
        MakeDirs(JoinPath(dir_, "cache"));
        WriteFileAtomic(CachePath(id), body);
        e.lastUpdated = NowSeconds(); e.lastError.clear();
        e.gameCount = (int)repo->games.size(); e.skipped = repo->skippedEntries; e.warnings = repo->warnings;
        e.patchCount = 0; for (auto& g : repo->games) e.patchCount += (int)g.patches.size();
        if (e.name.empty() || e.name == "Open Patch (default)") { if (e.name.empty()) e.name = repo->meta.name; }
        if (repo->meta.updateIntervalSec) e.intervalSec = repo->meta.updateIntervalSec;
        loaded_.erase(std::remove_if(loaded_.begin(), loaded_.end(), [&](auto& p) { return p.first == id; }), loaded_.end());
        loaded_.emplace_back(id, repo);
    } else {
        e.lastError = SanitizeText(err, 200);       // previous cache (if any) stays in use
    }
    RebuildCatalogLocked(); Save();
    return ok;
}

void RepoManager::RefreshAll(bool onlyIfStale) {
    std::vector<std::pair<std::string, bool>> todo;
    {
        std::lock_guard<std::mutex> lk(mu_);
        int64_t now = NowSeconds();
        for (auto& e : repos_)
            if (e.enabled && !e.local && (!onlyIfStale || now - e.lastUpdated >= e.intervalSec)) todo.push_back({e.id, true});
    }
    for (auto& t : todo) Refresh(t.first);        // one failing repository never stops the others
}

std::shared_ptr<const Catalog> RepoManager::GetCatalog() const { std::lock_guard<std::mutex> lk(mu_); return catalog_; }

}  // namespace op
