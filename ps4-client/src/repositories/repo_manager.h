// Manages the user's list of repositories: add/remove/enable/reorder, import/export, refresh and cache.
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../downloads/http_client.h"
#include "repository.h"

namespace op {

constexpr const char* kDefaultRepoUrl = "https://openpatch.zdislav.dpdns.org/api/v1/repository.json";
constexpr const char* kCustomLinksId = "custom-links";

struct RepoEntry {
    std::string id, name, url;
    bool enabled = true;
    bool local = false;                 // the built-in "My links" repository, stored on the console
    int64_t lastUpdated = 0;            // unix seconds of last successful fetch
    std::string lastError;              // empty when the last refresh worked
    int gameCount = 0, patchCount = 0, skipped = 0;
    int intervalSec = 3600;
    std::vector<std::string> warnings;
};

struct CustomLink {
    std::string titleId, title, version, filename, url, sha256, requiredBaseVersion;
};

class RepoManager {
public:
    RepoManager(const std::string& dataDir, IHttpClient* http, bool verifyTls = true);

    // Loads repos.json; creates it with the default repository on first run.
    void Load();
    bool Save();

    std::vector<RepoEntry> List() const;
    // Add by URL. Returns false with err on invalid or duplicate URLs. Does not fetch.
    bool Add(const std::string& url, const std::string& name, std::string* err);
    bool Remove(const std::string& id);
    bool SetEnabled(const std::string& id, bool enabled);
    bool Move(const std::string& id, int delta);          // reorder: -1 up, +1 down

    // Individual download link: stored in the local "My links" repository.
    bool AddCustomLink(const CustomLink& link, std::string* err);

    // Config import/export (repository list only, no cached data).
    std::string ExportConfig() const;
    bool ImportConfig(const std::string& json, int* added, std::string* err);

    // Fetch one repository (or all enabled). A failure keeps the previous cache and records lastError.
    bool Refresh(const std::string& id);
    void RefreshAll(bool onlyIfStale = false);

    std::shared_ptr<const Catalog> GetCatalog() const;
    void SetVerifyTls(bool v) { verifyTls_ = v; }

private:
    int IndexOf(const std::string& id) const;
    void RebuildCatalogLocked();
    bool LoadCacheLocked(RepoEntry& e);
    std::string CachePath(const std::string& id) const;
    void EnsureLocalLocked();
    static std::string MakeId(const std::string& url);

    std::string dir_;
    IHttpClient* http_;
    bool verifyTls_;
    mutable std::mutex mu_;
    std::vector<RepoEntry> repos_;
    std::vector<std::pair<std::string, std::shared_ptr<Repository>>> loaded_;   // id -> parsed repo
    std::shared_ptr<const Catalog> catalog_;
};

}  // namespace op
