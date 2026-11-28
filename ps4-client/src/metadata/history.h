// Local installation history.
#pragma once
#include <string>
#include <vector>

namespace op {

// "Submitted" means the console accepted the request. Only "Confirmed" may be presented as installed:
// it is set after the console reports completion or a rescan shows the new version.
enum class InstallResult { Submitted, Confirmed, Failed, Cancelled };
const char* InstallResultName(InstallResult r);

struct HistoryEntry {
    std::string titleId, gameTitle, previousVersion, installedVersion, source, detail;
    int64_t timestamp = 0;
    InstallResult result = InstallResult::Submitted;
};

class History {
public:
    explicit History(const std::string& path) : path_(path) {}
    bool Load();
    bool Save() const;
    int Add(const HistoryEntry& e);                          // returns index
    bool Update(int index, InstallResult r, const std::string& detail);
    const std::vector<HistoryEntry>& Entries() const { return entries_; }
private:
    std::string path_;
    std::vector<HistoryEntry> entries_;
};

}  // namespace op
