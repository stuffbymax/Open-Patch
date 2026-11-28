// Repository data model, parser (untrusted input) and catalog merging.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace op {

struct Patch {
    std::string version, filename, url, sha256, requiredBaseVersion, notes, releaseDate;
    std::vector<std::string> mirrors;
    int64_t size = -1;                 // -1 = unknown
    std::vector<std::string> AllUrls() const;
};

struct Game {
    std::string titleId, title, description, cover;
    std::vector<Patch> patches;
};

struct RepoMeta {
    std::string name, description, url, maintainer, icon, version;
    int updateIntervalSec = 3600;
};

struct Repository {
    RepoMeta meta;
    std::vector<Game> games;
    int skippedEntries = 0;                   // invalid games/patches dropped during parsing
    std::vector<std::string> warnings;        // human-readable, capped
};

constexpr int kSupportedSchemaVersion = 1;
constexpr size_t kMaxRepositoryBytes = 8u << 20;

// Strict, defensive parse. Returns false only when the whole document is unusable
// (bad JSON, unsupported schema); individual bad entries are skipped and counted.
bool ParseRepository(const std::string& text, Repository* out, std::string* err);

// ---- merged view over all enabled repositories ----
struct CatalogPatch {
    Patch patch;
    std::string repoId, repoName;
    bool hasChecksum() const { return !patch.sha256.empty(); }
};

struct CatalogGame {
    std::string titleId, title, description, cover;
    std::vector<CatalogPatch> patches;        // newest version first
    std::vector<std::string> repoNames;
};

struct Catalog {
    std::vector<CatalogGame> games;           // sorted by title
    const CatalogGame* Find(const std::string& titleId) const;
};

struct RepoSource { std::string id, name; const Repository* repo; };

// Repositories earlier in the list win when metadata conflicts. Patches with the same
// version and the same non-empty checksum are merged into one entry with extra mirrors.
Catalog BuildCatalog(const std::vector<RepoSource>& sources);

}  // namespace op
