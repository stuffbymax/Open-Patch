#include "repository.h"

#include <algorithm>

#include "../core/json.h"
#include "../core/util.h"

namespace op {

std::vector<std::string> Patch::AllUrls() const {
    std::vector<std::string> v{url};
    for (auto& m : mirrors) if (std::find(v.begin(), v.end(), m) == v.end()) v.push_back(m);
    return v;
}

static void Warn(Repository* r, const std::string& msg) {
    r->skippedEntries++;
    if (r->warnings.size() < 20) r->warnings.push_back(msg);
}

static bool ValidUrl(const std::string& u) { return ParseUrl(u, nullptr, nullptr); }

static bool ParsePatch(const Json& j, Patch* p, std::string* why) {
    if (!j.IsObject()) { *why = "patch is not an object"; return false; }
    p->version = Trim(j["version"].Str());
    p->filename = Trim(j["filename"].Str());
    p->url = Trim(j["url"].Str());
    if (!IsValidVersion(p->version)) { *why = "invalid version"; return false; }
    if (!IsSafeFilename(p->filename)) { *why = "unsafe filename"; return false; }
    std::string err;
    if (!ParseUrl(p->url, nullptr, &err)) { *why = "bad url (" + err + ")"; return false; }
    if (j["size"].IsNumber()) { int64_t s = j["size"].Int(-1); p->size = (s >= 0 && s < (1LL << 42)) ? s : -1; }
    std::string h = Trim(j["sha256"].Str());
    p->sha256.clear();
    if (!h.empty()) {
        if (!IsValidSha256(h)) { *why = "invalid sha256"; return false; }
        for (auto& c : h) c = (char)tolower((unsigned char)c);
        p->sha256 = h;
    }
    std::string rb = Trim(j["required_base_version"].Str());
    if (!rb.empty()) {
        if (!IsValidVersion(rb)) { *why = "invalid required_base_version"; return false; }
        p->requiredBaseVersion = rb;
    }
    p->notes = SanitizeText(j["notes"].Str(), 2000);
    p->releaseDate = SanitizeText(j["release_date"].Str(), 10);
    const Json& m = j["mirrors"];
    for (size_t i = 0; i < m.Size() && p->mirrors.size() < 10; i++) {
        std::string u = Trim(m.At(i).Str());
        if (ValidUrl(u)) p->mirrors.push_back(u);          // bad mirrors are dropped silently
    }
    return true;
}

bool ParseRepository(const std::string& text, Repository* out, std::string* err) {
    if (text.size() > kMaxRepositoryBytes) { *err = "Repository file is too large"; return false; }
    Json doc;
    std::string jerr;
    if (!Json::Parse(text, doc, jerr)) { *err = "Not valid JSON: " + jerr; return false; }
    if (!doc.IsObject()) { *err = "Repository must be a JSON object"; return false; }
    if (!doc["schema_version"].IsNumber()) { *err = "Missing schema_version"; return false; }
    int sv = (int)doc["schema_version"].Int();
    if (sv != kSupportedSchemaVersion) {
        *err = "Unsupported schema_version " + std::to_string(sv) + (sv > kSupportedSchemaVersion ? " (update Open Patch)" : "");
        return false;
    }
    if (!doc["games"].IsArray()) { *err = "'games' must be a list"; return false; }

    Repository r;
    const Json& m = doc["repository"];
    r.meta.name = SanitizeText(m["name"].Str(), 100);
    r.meta.description = SanitizeText(m["description"].Str(), 500);
    r.meta.maintainer = SanitizeText(m["maintainer"].Str(), 100);
    r.meta.version = SanitizeText(m["version"].Str(), 20);
    r.meta.url = ValidUrl(m["url"].Str()) ? m["url"].Str() : "";
    r.meta.icon = ValidUrl(m["icon"].Str()) ? m["icon"].Str() : "";
    int64_t iv = m["update_interval_seconds"].Int(3600);
    r.meta.updateIntervalSec = (int)std::min<int64_t>(604800, std::max<int64_t>(300, iv));

    size_t nGames = std::min<size_t>(doc["games"].Size(), 5000);
    if (doc["games"].Size() > nGames) Warn(&r, "Repository lists more than 5000 games; extras ignored");
    for (size_t gi = 0; gi < nGames; gi++) {
        const Json& g = doc["games"].At(gi);
        Game game;
        game.titleId = ToUpper(Trim(g["title_id"].Str()));
        game.title = SanitizeText(Trim(g["title"].Str()), 200);
        if (!g.IsObject() || !IsValidTitleId(game.titleId) || game.title.empty()) { Warn(&r, "Skipped a game with an invalid title or title ID"); continue; }
        game.description = SanitizeText(g["description"].Str(), 4000);
        std::string cover = Trim(g["cover"].Str());
        if (ValidUrl(cover)) game.cover = cover;
        size_t nP = std::min<size_t>(g["patches"].Size(), 200);
        for (size_t pi = 0; pi < nP; pi++) {
            Patch p; std::string why;
            if (!ParsePatch(g["patches"].At(pi), &p, &why)) { Warn(&r, game.titleId + ": skipped patch (" + why + ")"); continue; }
            bool dup = false;
            for (auto& e : game.patches) if (e.version == p.version) dup = true;
            if (dup) { Warn(&r, game.titleId + ": duplicate version " + p.version); continue; }
            game.patches.push_back(std::move(p));
        }
        bool dupGame = false;
        for (auto& e : r.games) if (e.titleId == game.titleId) dupGame = true;
        if (dupGame) { Warn(&r, "Duplicate game " + game.titleId); continue; }
        r.games.push_back(std::move(game));
    }
    *out = std::move(r);
    return true;
}

const CatalogGame* Catalog::Find(const std::string& id) const {
    for (auto& g : games) if (g.titleId == id) return &g;
    return nullptr;
}

Catalog BuildCatalog(const std::vector<RepoSource>& sources) {
    std::map<std::string, CatalogGame> byId;
    for (auto& s : sources) {
        if (!s.repo) continue;
        for (auto& g : s.repo->games) {
            CatalogGame& cg = byId[g.titleId];
            if (cg.titleId.empty()) { cg.titleId = g.titleId; cg.title = g.title; }
            if (cg.cover.empty()) cg.cover = g.cover;
            if (cg.description.empty()) cg.description = g.description;
            if (std::find(cg.repoNames.begin(), cg.repoNames.end(), s.name) == cg.repoNames.end()) cg.repoNames.push_back(s.name);
            for (auto& p : g.patches) {
                bool merged = false;
                if (!p.sha256.empty())
                    for (auto& e : cg.patches)
                        if (e.patch.version == p.version && e.patch.sha256 == p.sha256) {
                            for (auto& u : p.AllUrls())
                                if (std::find(e.patch.mirrors.begin(), e.patch.mirrors.end(), u) == e.patch.mirrors.end() && u != e.patch.url && e.patch.mirrors.size() < 10)
                                    e.patch.mirrors.push_back(u);
                            merged = true;
                        }
                if (!merged) cg.patches.push_back({p, s.id, s.name});
            }
        }
    }
    Catalog c;
    for (auto& kv : byId) {
        std::stable_sort(kv.second.patches.begin(), kv.second.patches.end(), [](const CatalogPatch& a, const CatalogPatch& b) {
            return CompareVersions(a.patch.version, b.patch.version) > 0;
        });
        c.games.push_back(std::move(kv.second));
    }
    std::sort(c.games.begin(), c.games.end(), [](const CatalogGame& a, const CatalogGame& b) {
        std::string x = ToUpper(a.title), y = ToUpper(b.title);
        return x == y ? a.titleId < b.titleId : x < y;
    });
    return c;
}

}  // namespace op
