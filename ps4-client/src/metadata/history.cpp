#include "history.h"

#include "../core/json.h"
#include "../core/util.h"

namespace op {

const char* InstallResultName(InstallResult r) {
    switch (r) {
        case InstallResult::Submitted: return "Submitted, awaiting console confirmation";
        case InstallResult::Confirmed: return "Installed";
        case InstallResult::Failed: return "Failed";
        case InstallResult::Cancelled: return "Cancelled";
    }
    return "?";
}

bool History::Load() {
    entries_.clear();
    std::string text, err; Json j;
    if (!ReadFile(path_, &text) || !Json::Parse(text, j, err)) return false;
    for (auto& o : j["history"].Items()) {
        HistoryEntry e;
        e.titleId = o["title_id"].Str(); e.gameTitle = SanitizeText(o["game_title"].Str(), 200);
        e.previousVersion = o["previous_version"].Str(); e.installedVersion = o["installed_version"].Str();
        e.source = SanitizeText(o["source"].Str(), 200); e.detail = SanitizeText(o["detail"].Str(), 300);
        e.timestamp = o["timestamp"].Int();
        int r = (int)o["result"].Int();
        e.result = (r >= 0 && r <= 3) ? (InstallResult)r : InstallResult::Failed;
        entries_.push_back(e);
    }
    return true;
}

bool History::Save() const {
    Json arr = Json::MakeArray();
    for (auto& e : entries_) {
        Json o = Json::MakeObject();
        o.Set("title_id", Json::MakeString(e.titleId)).Set("game_title", Json::MakeString(e.gameTitle))
         .Set("previous_version", Json::MakeString(e.previousVersion)).Set("installed_version", Json::MakeString(e.installedVersion))
         .Set("source", Json::MakeString(e.source)).Set("detail", Json::MakeString(e.detail))
         .Set("timestamp", Json::MakeInt(e.timestamp)).Set("result", Json::MakeInt((int)e.result));
        arr.Push(o);
    }
    Json root = Json::MakeObject(); root.Set("history", arr);
    return WriteFileAtomic(path_, root.Dump(true));
}

int History::Add(const HistoryEntry& e) {
    entries_.push_back(e);
    if (entries_.size() > 500) entries_.erase(entries_.begin());
    Save();
    return (int)entries_.size() - 1;
}

bool History::Update(int i, InstallResult r, const std::string& detail) {
    if (i < 0 || i >= (int)entries_.size()) return false;
    entries_[i].result = r; entries_[i].detail = detail;
    Save();
    return true;
}

}  // namespace op
