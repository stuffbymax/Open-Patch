#pragma once
#include <string>

namespace op {

struct Settings {
    std::string downloadDir = "/data/open-patch/downloads";
    int maxConcurrentDownloads = 2;          // 1..4
    int maxRetries = 3;                      // 0..10
    bool checkUpdatesOnStart = false;        // checks only; downloads and installs always need confirmation
    bool refreshReposOnStart = true;
    bool verifyTls = true;                   // turning this off is a user-visible, explicit choice
    bool developerMode = false;              // enables mock installed apps for testing without a console
    int remindLaterHours = 24;

    bool Load(const std::string& path);      // missing file => defaults; invalid values are clamped
    bool Save(const std::string& path) const;
    void Clamp();
};

}  // namespace op
