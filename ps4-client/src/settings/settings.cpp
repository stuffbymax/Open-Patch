#include "settings.h"

#include <algorithm>

#include "../core/json.h"
#include "../core/util.h"

namespace op {

void Settings::Clamp() {
    maxConcurrentDownloads = std::max(1, std::min(4, maxConcurrentDownloads));
    maxRetries = std::max(0, std::min(10, maxRetries));
    remindLaterHours = std::max(1, std::min(24 * 30, remindLaterHours));
    // Download directory must be an absolute path without parent references.
    if (downloadDir.empty() || downloadDir[0] != '/' || downloadDir.find("..") != std::string::npos) downloadDir = "/data/open-patch/downloads";
    while (downloadDir.size() > 1 && downloadDir.back() == '/') downloadDir.pop_back();
}

bool Settings::Load(const std::string& path) {
    std::string text, err; Json j;
    if (!ReadFile(path, &text) || !Json::Parse(text, j, err) || !j.IsObject()) { Clamp(); return false; }
    downloadDir = j["download_dir"].Str(downloadDir);
    maxConcurrentDownloads = (int)j["max_concurrent_downloads"].Int(maxConcurrentDownloads);
    maxRetries = (int)j["max_retries"].Int(maxRetries);
    checkUpdatesOnStart = j["check_updates_on_start"].AsBool(false);
    refreshReposOnStart = j["refresh_repositories_on_start"].AsBool(true);
    verifyTls = j["verify_tls"].AsBool(true);
    developerMode = j["developer_mode"].AsBool(false);
    remindLaterHours = (int)j["remind_later_hours"].Int(remindLaterHours);
    Clamp();
    return true;
}

bool Settings::Save(const std::string& path) const {
    Json j = Json::MakeObject();
    j.Set("download_dir", Json::MakeString(downloadDir)).Set("max_concurrent_downloads", Json::MakeInt(maxConcurrentDownloads))
     .Set("max_retries", Json::MakeInt(maxRetries)).Set("check_updates_on_start", Json::MakeBool(checkUpdatesOnStart))
     .Set("refresh_repositories_on_start", Json::MakeBool(refreshReposOnStart)).Set("verify_tls", Json::MakeBool(verifyTls))
     .Set("developer_mode", Json::MakeBool(developerMode)).Set("remind_later_hours", Json::MakeInt(remindLaterHours));
    return WriteFileAtomic(path, j.Dump(true));
}

}  // namespace op
