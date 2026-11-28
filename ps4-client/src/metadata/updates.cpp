#include "updates.h"

#include <algorithm>

#include "../core/json.h"
#include "../core/util.h"
#include "history.h"

namespace op {

const char* UpdateStatusName(UpdateStatus s) {
    switch (s) {
        case UpdateStatus::UpToDate: return "Up to date";
        case UpdateStatus::UpdateAvailable: return "Update available";
        case UpdateStatus::Checking: return "Checking for updates";
        case UpdateStatus::Downloading: return "Downloading";
        case UpdateStatus::ReadyToInstall: return "Ready to install";
        case UpdateStatus::InstallFailed: return "Installation failed";
        case UpdateStatus::CompatibilityUnknown: return "Compatibility unknown";
        case UpdateStatus::NotInCatalog: return "Not in any repository";
        case UpdateStatus::VersionUnknown: return "Installed version unavailable";
    }
    return "?";
}

// ---- user decisions ----
bool UpdateState::IsSkipped(const std::string& t, const std::string& v) const {
    for (auto& k : skipped_) if (k.titleId == t && k.version == v) return true;
    return false;
}
bool UpdateState::IsSnoozed(const std::string& t, const std::string& v, int64_t now) const {
    for (auto& s : snoozed_) if (s.titleId == t && s.version == v && s.until > now) return true;
    return false;
}
void UpdateState::Skip(const std::string& t, const std::string& v) { if (!IsSkipped(t, v)) skipped_.push_back({t, v}); }
void UpdateState::Restore(const std::string& t, const std::string& v) {
    skipped_.erase(std::remove_if(skipped_.begin(), skipped_.end(), [&](const SkipKey& k) { return k.titleId == t && k.version == v; }), skipped_.end());
    snoozed_.erase(std::remove_if(snoozed_.begin(), snoozed_.end(), [&](const Snz& s) { return s.titleId == t && s.version == v; }), snoozed_.end());
}
void UpdateState::Snooze(const std::string& t, const std::string& v, int64_t until) {
    for (auto& s : snoozed_) if (s.titleId == t && s.version == v) { s.until = until; return; }
    snoozed_.push_back({t, v, until});
}
bool UpdateState::Load(const std::string& path) {
    skipped_.clear(); snoozed_.clear();
    std::string text, err; Json j;
    if (!ReadFile(path, &text) || !Json::Parse(text, j, err)) return false;
    for (auto& o : j["skipped"].Items()) if (IsValidTitleId(o["title_id"].Str()) && IsValidVersion(o["version"].Str())) skipped_.push_back({o["title_id"].Str(), o["version"].Str()});
    for (auto& o : j["snoozed"].Items()) if (IsValidTitleId(o["title_id"].Str()) && IsValidVersion(o["version"].Str())) snoozed_.push_back({o["title_id"].Str(), o["version"].Str(), o["until"].Int()});
    return true;
}
bool UpdateState::Save(const std::string& path) const {
    Json s = Json::MakeArray(), z = Json::MakeArray();
    for (auto& k : skipped_) { Json o = Json::MakeObject(); o.Set("title_id", Json::MakeString(k.titleId)).Set("version", Json::MakeString(k.version)); s.Push(o); }
    for (auto& k : snoozed_) { Json o = Json::MakeObject(); o.Set("title_id", Json::MakeString(k.titleId)).Set("version", Json::MakeString(k.version)).Set("until", Json::MakeInt(k.until)); z.Push(o); }
    Json root = Json::MakeObject(); root.Set("skipped", s).Set("snoozed", z);
    return WriteFileAtomic(path, root.Dump(true));
}

// ---- compatibility ----
Compat EvaluateCompat(const std::string& installed, const Patch& p, std::string* note) {
    if (p.requiredBaseVersion.empty()) {
        *note = "The repository does not say which game version this patch needs.";
        return Compat::Unknown;
    }
    if (installed.empty()) { *note = "Requires version " + p.requiredBaseVersion + " or newer; installed version is unknown."; return Compat::Unknown; }
    if (CompareVersions(installed, p.requiredBaseVersion) >= 0) { *note = "Requires " + p.requiredBaseVersion + " or newer. You have " + installed + "."; return Compat::Compatible; }
    *note = "Requires " + p.requiredBaseVersion + " or newer but " + installed + " is installed. Install an earlier update first.";
    return Compat::Incompatible;
}

std::vector<AppUpdateInfo> CheckUpdates(const std::vector<InstalledApp>& apps, const Catalog& catalog, const UpdateState& state, int64_t now) {
    std::vector<AppUpdateInfo> out;
    for (auto& app : apps) {
        AppUpdateInfo info; info.app = app;
        const CatalogGame* g = catalog.Find(app.titleId);
        if (!g) { info.status = UpdateStatus::NotInCatalog; info.summary = "No enabled repository lists this game."; out.push_back(info); continue; }
        for (auto& cp : g->patches) {
            // A patch is a candidate only if it is newer than what is installed. If the installed version is
            // unknown every listed patch is shown, each marked with its (unknown) compatibility.
            if (app.versionKnown() && CompareVersions(cp.patch.version, app.version) <= 0) continue;
            UpdateCandidate c; c.cp = cp;
            c.compat = EvaluateCompat(app.version, cp.patch, &c.compatNote);
            c.skipped = state.IsSkipped(app.titleId, cp.patch.version);
            c.snoozed = state.IsSnoozed(app.titleId, cp.patch.version, now);
            info.candidates.push_back(c);
        }
        // Candidates arrive newest first. "Recommended" is the highest version whose compatibility is *established*;
        // a higher number alone is never enough.
        int visibleCompat = 0, visibleUnknown = 0;
        for (size_t i = 0; i < info.candidates.size(); i++) {
            auto& c = info.candidates[i];
            if (c.skipped || c.snoozed) { info.hiddenCount++; continue; }
            if (c.compat == Compat::Compatible) { visibleCompat++; if (info.recommended < 0) info.recommended = (int)i; }
            else if (c.compat == Compat::Unknown) visibleUnknown++;
        }
        if (!app.versionKnown()) { info.status = UpdateStatus::VersionUnknown; info.summary = "The console did not report the installed version, so compatibility cannot be checked."; }
        else if (visibleCompat) { info.status = UpdateStatus::UpdateAvailable; info.summary = "Version " + info.candidates[info.recommended].cp.patch.version + " is available."; }
        else if (visibleUnknown) { info.status = UpdateStatus::CompatibilityUnknown; info.summary = "A newer patch exists but its compatibility is not documented."; }
        else { info.status = UpdateStatus::UpToDate; info.summary = info.candidates.empty() ? "You have the newest version listed." : "No applicable updates."; }
        out.push_back(std::move(info));
    }
    return out;
}

void ApplyActivity(std::vector<AppUpdateInfo>* infos, const std::vector<DlTask>& tasks, const std::vector<HistoryEntry>& history) {
    for (auto& info : *infos) {
        for (auto& t : tasks) {
            if (t.spec.titleId != info.app.titleId) continue;
            if (t.state == DlState::Downloading || t.state == DlState::Queued || t.state == DlState::Verifying) info.status = UpdateStatus::Downloading;
            else if (t.state == DlState::Completed && CompareVersions(t.spec.version, info.app.version) > 0 && info.status != UpdateStatus::Downloading) info.status = UpdateStatus::ReadyToInstall;
        }
        for (auto it = history.rbegin(); it != history.rend(); ++it) {
            if (it->titleId != info.app.titleId) continue;
            if (it->result == InstallResult::Failed && info.status != UpdateStatus::Downloading && info.status != UpdateStatus::ReadyToInstall) info.status = UpdateStatus::InstallFailed;
            break;       // only the latest attempt matters
        }
    }
}

}  // namespace op
