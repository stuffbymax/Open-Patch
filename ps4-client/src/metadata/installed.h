// Installed application detection. The real implementation lives in platform/ps4; this header is portable.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace op {

struct InstalledApp {
    std::string titleId, title;
    std::string version;            // empty when the console did not expose it
    int64_t sizeBytes = -1;         // -1 = unavailable
    std::string category;           // e.g. "gd"
    std::string source;             // where the data came from: "console" or "mock"
    bool versionKnown() const { return !version.empty(); }
};

class IInstalledProvider {
public:
    virtual ~IInstalledProvider() = default;
    // Returns apps sorted by title. On total failure returns false with err; partial results are fine.
    virtual bool Scan(std::vector<InstalledApp>* out, std::string* err) = 0;
    virtual const char* Name() const = 0;
    // Describes what this provider cannot report (shown in the UI instead of inventing values).
    virtual std::string Limitations() const = 0;
};

// Reads a developer-supplied JSON file. Only constructed in developer mode; the UI labels the data as MOCK.
std::unique_ptr<IInstalledProvider> MakeMockProvider(const std::string& jsonPath);

// Portable parsing helpers used by the console provider and tested on the host.
bool AppFromSfoBytes(const std::string& titleId, const std::string& sfoBytes, InstalledApp* out, std::string* err);

}  // namespace op
