// Update checker: compares installed applications with the merged catalog.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "../downloads/download_manager.h"
#include "../repositories/repository.h"
#include "installed.h"

namespace op {

enum class UpdateStatus {
    UpToDate, UpdateAvailable, Checking, Downloading, ReadyToInstall, InstallFailed, CompatibilityUnknown,
    NotInCatalog,        // extra: no enabled repository lists this title, so "up to date" would be a guess
    VersionUnknown       // extra: the console did not expose the installed version
};
const char* UpdateStatusName(UpdateStatus s);

enum class Compat { Compatible, Incompatible, Unknown };

struct UpdateCandidate {
    CatalogPatch cp;
    Compat compat = Compat::Unknown;
    std::string compatNote;
    bool skipped = false;
    bool snoozed = false;
};

struct AppUpdateInfo {
    InstalledApp app;
    UpdateStatus status = UpdateStatus::UpToDate;
    std::vector<UpdateCandidate> candidates;   // newer than installed, newest first
    int recommended = -1;                      // index of the highest *compatible* candidate, -1 if none
    int hiddenCount = 0;                       // skipped or snoozed candidates
    std::string summary;
};

struct SkipKey { std::string titleId, version; };

// User decisions about updates; persisted by settings/update_state.
class UpdateState {
public:
    bool IsSkipped(const std::string& titleId, const std::string& version) const;
    bool IsSnoozed(const std::string& titleId, const std::string& version, int64_t now) const;
    void Skip(const std::string& titleId, const std::string& version);
    void Restore(const std::string& titleId, const std::string& version);
    void Snooze(const std::string& titleId, const std::string& version, int64_t untilEpoch);
    std::vector<SkipKey> Skipped() const { return skipped_; }
    bool Load(const std::string& path);
    bool Save(const std::string& path) const;
private:
    std::vector<SkipKey> skipped_;
    struct Snz { std::string titleId, version; int64_t until; };
    std::vector<Snz> snoozed_;
};

// Pure function: never contacts the network and never downloads anything.
std::vector<AppUpdateInfo> CheckUpdates(const std::vector<InstalledApp>& apps, const Catalog& catalog,
                                        const UpdateState& state, int64_t now);

Compat EvaluateCompat(const std::string& installedVersion, const Patch& p, std::string* note);

// Overlays download progress/history onto the statuses (Downloading, Ready to install, Install failed).
struct HistoryEntry;
void ApplyActivity(std::vector<AppUpdateInfo>* infos, const std::vector<DlTask>& tasks, const std::vector<HistoryEntry>& history);

}  // namespace op
