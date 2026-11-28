// Host-side unit tests (no PS4 needed):  make test
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <thread>

#include <sys/stat.h>
#include <unistd.h>

#include "../src/core/json.h"
#include "../src/core/sha256.h"
#include "../src/core/util.h"
#include "../src/downloads/download_manager.h"
#include "../src/downloads/pkg_check.h"
#include "../src/metadata/history.h"
#include "../src/metadata/install_verify.h"
#include "../src/metadata/installed.h"
#include "../src/metadata/sfo.h"
#include "../src/metadata/updates.h"
#include "../src/repositories/repo_manager.h"
#include "../src/repositories/repository.h"
#include "../src/settings/settings.h"

using namespace op;

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define TEST(name) static void name(); static struct R_##name { R_##name() { tests().push_back({#name, name}); } } r_##name; static void name()
struct T { const char* n; void (*f)(); };
static std::vector<T>& tests() { static std::vector<T> t; return t; }

// ---------- helpers ----------
static std::string TmpDir(const char* tag) {
    char buf[128]; snprintf(buf, sizeof buf, "/tmp/op_test_%s_%d", tag, (int)getpid());
    std::string cmd = std::string("rm -rf ") + buf; (void)!system(cmd.c_str());
    MakeDirs(buf);
    return buf;
}

// A syntactically valid package: magic + content id at 0x40.
static std::string MakePkg(const std::string& titleId, size_t size = 20000, char fill = 'x') {
    std::string s(size, fill);
    memcpy(&s[0], "\x7f" "CNT", 4);
    std::string cid = "UP0001-" + titleId + "_00-AAAAAAAAAAAAAAAA";
    memcpy(&s[0x40], cid.data(), 36);
    return s;
}

struct Route {
    std::string body;
    bool supportRange = true;
    int failFirst = 0, failStatus = 503;      // fail this many calls with failStatus first
    int status = 200;                          // fixed status override (e.g. 404)
    int dropAfter = -1;                        // abort mid-body after N bytes on the first call
    int delayMs = 0;                           // per 4 KB chunk
    int calls = 0;
    std::vector<int64_t> ranges;
};

class MockHttp : public IHttpClient {
public:
    std::map<std::string, Route> routes;
    std::mutex mu;
    HttpResponse Get(const HttpRequest& rq, const ByteSink& sink) override {
        Route* r; int call;
        { std::lock_guard<std::mutex> lk(mu); auto it = routes.find(rq.url); if (it == routes.end()) { HttpResponse x; x.status = 404; return x; } r = &it->second; call = ++r->calls; r->ranges.push_back(rq.rangeStart); }
        HttpResponse resp;
        if (call <= r->failFirst) { resp.status = r->failStatus; resp.transient = true; resp.error = "HTTP " + std::to_string(r->failStatus); return resp; }
        if (r->status != 200) { resp.status = r->status; return resp; }
        int64_t start = (r->supportRange && rq.rangeStart > 0) ? rq.rangeStart : 0;
        if (rq.rangeStart > (int64_t)r->body.size()) { resp.status = 416; return resp; }
        resp.status = start > 0 ? 206 : 200;
        resp.contentLength = (int64_t)r->body.size() - start;
        resp.totalLength = (int64_t)r->body.size();
        if (rq.onHeaders && !rq.onHeaders(resp)) { resp.aborted = true; return resp; }
        int64_t sent = 0;
        for (int64_t p = start; p < (int64_t)r->body.size(); p += 4096) {
            size_t n = std::min<size_t>(4096, r->body.size() - p);
            if (r->dropAfter >= 0 && call == 1 && sent >= r->dropAfter) { resp.error = "connection reset"; resp.transient = true; return resp; }
            if (r->delayMs) std::this_thread::sleep_for(std::chrono::milliseconds(r->delayMs));
            if (!sink((const uint8_t*)r->body.data() + p, n)) { resp.aborted = true; return resp; }
            sent += n;
        }
        return resp;
    }
};

template <class F> static bool WaitFor(F f, int ms = 8000) {
    for (int i = 0; i < ms / 10; i++) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    return f();
}

static DlConfig FastCfg(const std::string& dir) { DlConfig c; c.downloadDir = dir; c.retryBaseDelayMs = 10; c.maxRetries = 2; return c; }

static DownloadSpec Spec(const std::string& url, const std::string& body, const std::string& tid = "CUSA00001", const std::string& ver = "1.01") {
    DownloadSpec s; s.titleId = tid; s.gameTitle = "Game"; s.version = ver; s.filename = "patch_" + ver + ".pkg";
    s.urls = {url}; s.size = (int64_t)body.size();
    Sha256 h; h.Update(body.data(), body.size()); s.sha256 = h.HexDigest();
    return s;
}

static bool WaitState(DownloadManager& m, int id, DlState st, int ms = 8000) {
    return WaitFor([&] { DlTask t; return m.Get(id, &t) && t.state == st; }, ms);
}

// ---------- json / util / sha ----------
TEST(json_roundtrip_and_errors) {
    Json j; std::string e;
    CHECK(Json::Parse("{\"a\":[1,2.5,\"x\\u00e9\\n\",true,null],\"b\":{\"c\":-7}}", j, e));
    CHECK(j["a"].At(0).Int() == 1 && j["a"].At(1).Num() == 2.5 && j["a"].At(2).Str() == "x\xc3\xa9\n" && j["a"].At(3).AsBool());
    CHECK(j["b"]["c"].Int() == -7 && j["missing"]["deep"].IsNull() && j["a"].At(99).IsNull());
    Json k; CHECK(Json::Parse(j.Dump(), k, e) && k.Dump() == j.Dump());
    CHECK(Json::Parse("\"\\ud83d\\ude00\"", j, e) && j.Str() == "\xf0\x9f\x98\x80");
    for (const char* bad : {"", "{", "{\"a\":}", "[1,]", "{\"a\":1} x", "\"\\ud800\"", "01", "\"a\nb\"", "nul", "{'a':1}", "[1 2]"})
        CHECK(!Json::Parse(bad, j, e));
    std::string deep(200, '['); CHECK(!Json::Parse(deep, j, e));
    CHECK(Json::Parse("{\"x\":\"a\"}", j, e) && j["x"].Int(5) == 5 && j["x"].AsBool(true));   // wrong type -> default
}

TEST(util_versions_urls_names) {
    CHECK(CompareVersions("1.10", "1.9") > 0 && CompareVersions("01.05", "1.05") == 0 && CompareVersions("1.0", "1.0.0") == 0 && CompareVersions("2.00", "1.99") > 0);
    CHECK(IsValidVersion("1.05") && IsValidVersion("1.2.3") && !IsValidVersion("1") && !IsValidVersion("v1.0") && !IsValidVersion("1..2") && !IsValidVersion("1.0.0.0.0"));
    CHECK(IsValidTitleId("CUSA00000") && !IsValidTitleId("cusa00000") && !IsValidTitleId("CUSA0000") && !IsValidTitleId("../CUSA0000"));
    CHECK(IsSafeFilename("a_patch (1.05).pkg") && !IsSafeFilename("../a.pkg") && !IsSafeFilename("a/b.pkg") && !IsSafeFilename("a.exe") && !IsSafeFilename("a\\b.pkg") && !IsSafeFilename(".a.pkg") && !IsSafeFilename("a..b.pkg"));
    ParsedUrl p; std::string e;
    CHECK(ParseUrl("https://example.com:8443/a/b.pkg?x=1#frag", &p, &e) && p.host == "example.com" && p.port == 8443 && p.path == "/a/b.pkg?x=1");
    CHECK(ParseUrl("http://example.com", &p, &e) && p.port == 80 && p.path == "/");
    CHECK(ParseUrl("http://[::1]:8080/x", &p, &e) && p.host == "[::1]" && p.port == 8080);
    for (const char* bad : {"ftp://a/b", "file:///etc/passwd", "javascript:1", "http://", "http://u:p@a.com/", "http://a.com:99999/", "http://a.com:/", "http://a b/", "a.com/x", "http://a.com/\n", "http://a.com:80x/"})
        CHECK(!ParseUrl(bad, &p, &e));
    CHECK(!ParseUrl(std::string("http://a.com/") + std::string(3000, 'a'), &p, &e));
    CHECK(SanitizeText("a\x01" "b\x7f" "c", 10) == "abc" && SanitizeText("\xc3\xa9\xc3\xa9", 3) == "\xc3\xa9");
}

TEST(sha256_vectors) {
    Sha256 a; a.Update("abc", 3);
    CHECK(a.HexDigest() == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    Sha256 b; CHECK(b.HexDigest() == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    Sha256 c; std::string m(1000000, 'a'); c.Update(m.data(), m.size());
    CHECK(c.HexDigest() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

// ---------- sfo / installed ----------
static std::string MakeSfo(const std::vector<std::pair<std::string, std::string>>& kv) {
    std::string keys, data, entries;
    for (auto& p : kv) {
        uint16_t ko = (uint16_t)keys.size(); uint32_t dof = (uint32_t)data.size(), len = (uint32_t)p.second.size() + 1;
        keys += p.first; keys += '\0'; data += p.second; data += '\0';
        auto w16 = [&](uint16_t v) { entries += (char)(v & 255); entries += (char)(v >> 8); };
        auto w32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) entries += (char)((v >> (8 * i)) & 255); };
        w16(ko); w16(0x0204); w32(len); w32(len); w32(dof);
    }
    uint32_t keyOff = 20 + (uint32_t)entries.size(), dataOff = keyOff + (uint32_t)keys.size();
    std::string h("\0PSF", 4);
    auto w32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) h += (char)((v >> (8 * i)) & 255); };
    w32(0x101); w32(keyOff); w32(dataOff); w32((uint32_t)kv.size());
    return h + entries + keys + data;
}

TEST(sfo_and_installed_app) {
    InstalledApp a; std::string e;
    CHECK(AppFromSfoBytes("CUSA00001", MakeSfo({{"TITLE", "My Game"}, {"APP_VER", "01.05"}, {"CATEGORY", "gd"}}), &a, &e));
    CHECK(a.title == "My Game" && a.version == "01.05" && a.category == "gd" && a.sizeBytes == -1 && a.source == "console");
    CHECK(AppFromSfoBytes("CUSA00001", MakeSfo({{"TITLE", "T"}, {"VERSION", "1.00"}}), &a, &e) && a.version == "1.00");
    CHECK(AppFromSfoBytes("CUSA00001", MakeSfo({{"TITLE", "T"}, {"APP_VER", "garbage"}}), &a, &e) && !a.versionKnown());   // unknown stays unknown
    CHECK(!AppFromSfoBytes("CUSA00001", "nope", &a, &e));
    std::string good = MakeSfo({{"TITLE", "T"}, {"APP_VER", "1.00"}});
    for (size_t cut = 0; cut < good.size(); cut += 3) { Sfo s; std::string er; (void)ParseSfo(good.substr(0, cut), &s, &er); }   // truncation never crashes
    std::string corrupt = good; corrupt[16] = (char)0xff; corrupt[17] = (char)0xff;
    Sfo s; CHECK(!ParseSfo(corrupt, &s, &e));
}

// ---------- repository ----------
static const char* kRepo = R"J({"schema_version":1,"repository":{"name":"R","update_interval_seconds":5},
 "games":[{"title":"Alpha","title_id":"CUSA00001","cover":"https://x.test/c.png","patches":[
   {"version":"1.01","filename":"a_101.pkg","size":100,"url":"https://x.test/a1.pkg","sha256":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA","required_base_version":"1.00","mirrors":["https://m.test/a1.pkg","ftp://bad/x","not a url"]},
   {"version":"1.02","filename":"../evil.pkg","url":"https://x.test/a2.pkg"},
   {"version":"1.03","filename":"a_103.pkg","url":"file:///etc/passwd"},
   {"version":"x","filename":"a_104.pkg","url":"https://x.test/a4.pkg"},
   {"version":"1.05","filename":"a_105.pkg","url":"https://x.test/a5.pkg","sha256":"short"},
   {"version":"1.06","filename":"a_106.pkg","url":"https://x.test/a6.pkg"}]},
  {"title":"","title_id":"CUSA00002","patches":[]},
  {"title":"Beta","title_id":"bad","patches":[]},
  {"title":"Gamma","title_id":"CUSA00003"}]})J";

TEST(repository_parsing_is_defensive) {
    Repository r; std::string e;
    CHECK(ParseRepository(kRepo, &r, &e));
    CHECK(r.games.size() == 2);                                    // Alpha + Gamma
    CHECK(r.games[0].patches.size() == 2);                         // 1.01 and 1.06 survive
    CHECK(r.games[0].patches[0].sha256 == std::string(64, 'a') && r.games[0].patches[0].mirrors.size() == 1);
    CHECK(r.skippedEntries >= 6 && !r.warnings.empty());
    CHECK(r.meta.updateIntervalSec == 300);                        // clamped
    CHECK(!ParseRepository("{\"schema_version\":2,\"games\":[]}", &r, &e) && e.find("Unsupported") != std::string::npos);
    CHECK(!ParseRepository("{\"games\":[]}", &r, &e));
    CHECK(!ParseRepository("[]", &r, &e) && !ParseRepository("nope", &r, &e));
    CHECK(ParseRepository("{\"schema_version\":1,\"games\":[],\"future_field\":{\"x\":1}}", &r, &e));   // unknown fields ignored
    CHECK(!ParseRepository(std::string(9u << 20, ' '), &r, &e));
}

TEST(catalog_merges_sources) {
    Repository a, b; std::string e;
    const char* ra = R"J({"schema_version":1,"games":[{"title":"Zed","title_id":"CUSA00009","patches":[{"version":"1.2","filename":"z.pkg","url":"https://a.test/z.pkg","sha256":"1111111111111111111111111111111111111111111111111111111111111111"}]}]})J";
    const char* rb = R"J({"schema_version":1,"games":[{"title":"Zed (other)","title_id":"CUSA00009","patches":[
      {"version":"1.2","filename":"z.pkg","url":"https://b.test/z.pkg","sha256":"1111111111111111111111111111111111111111111111111111111111111111"},
      {"version":"1.10","filename":"z10.pkg","url":"https://b.test/z10.pkg"}]},{"title":"Alpha","title_id":"CUSA00001","patches":[]}]})J";
    CHECK(ParseRepository(ra, &a, &e) && ParseRepository(rb, &b, &e));
    std::vector<RepoSource> srcs; srcs.push_back(RepoSource{"a", "A", &a}); srcs.push_back(RepoSource{"b", "B", &b});
    Catalog c = BuildCatalog(srcs);
    CHECK(c.games.size() == 2 && c.games[0].title == "Alpha");
    const CatalogGame* z = c.Find("CUSA00009");
    CHECK(z && z->title == "Zed" && z->patches.size() == 2);                         // first repo's title wins; same checksum merged
    CHECK(z->patches[0].patch.version == "1.10" && z->patches[1].patch.mirrors.size() == 1);   // numeric ordering, merged mirror
    CHECK(z->repoNames.size() == 2);
}

TEST(repo_manager_lifecycle) {
    std::string dir = TmpDir("repos");
    MockHttp http;
    http.routes["https://a.test/r.json"].body = kRepo;
    http.routes["https://c.test/r.json"].body = "{\"schema_version\":1,\"games\":[{\"title\":\"C\",\"title_id\":\"CUSA00077\",\"patches\":[]}]}";
    http.routes["https://b.test/r.json"].status = 500;
    {
        RepoManager m(dir, &http); m.Load();
        auto l = m.List();
        CHECK(l.size() == 2 && l[0].url == kDefaultRepoUrl && l[1].local);                 // default + "My links"
        std::string e;
        CHECK(m.Add("https://a.test/r.json", "A", &e) && m.Add("https://b.test/r.json", "B", &e) && m.Add("https://c.test/r.json", "C", &e));
        CHECK(!m.Add("https://a.test/r.json", "dup", &e) && !m.Add("ftp://a.test/x", "x", &e) && !m.Add("http://u:p@a.test/", "x", &e));
        CHECK(m.List().back().local);                                                       // My links stays last
        m.RefreshAll();                                                                     // default URL is unreachable (404 in mock), B fails (500)
        auto cat = m.GetCatalog();
        CHECK(cat->Find("CUSA00001") && cat->Find("CUSA00077"));                            // one failure never stops the others
        int failing = 0; for (auto& r : m.List()) if (!r.local && !r.lastError.empty()) failing++;
        CHECK(failing == 2);
        // disable / reorder / remove
        std::string aid; for (auto& r : m.List()) if (r.url == "https://a.test/r.json") aid = r.id;
        CHECK(m.SetEnabled(aid, false) && !m.GetCatalog()->Find("CUSA00001"));
        CHECK(m.SetEnabled(aid, true) && m.GetCatalog()->Find("CUSA00001"));
        size_t before = 0; for (size_t i = 0; i < m.List().size(); i++) if (m.List()[i].id == aid) before = i;
        CHECK(m.Move(aid, -1) && m.List()[before - 1].id == aid && !m.Move(m.List()[0].id, -1));
        // a later failure keeps the previously cached data
        http.routes["https://a.test/r.json"].status = 503;
        CHECK(!m.Refresh(aid) && m.GetCatalog()->Find("CUSA00001"));
        // custom links
        CustomLink cl{"cusa00123", "Mine", "1.07", "mine.pkg", "http://192.168.1.5/mine.pkg", "", "1.00"};
        CHECK(m.AddCustomLink(cl, &e));
        CHECK(m.GetCatalog()->Find("CUSA00123") && m.GetCatalog()->Find("CUSA00123")->patches[0].patch.version == "1.07");
        cl.filename = "../x.pkg"; CHECK(!m.AddCustomLink(cl, &e));
        CHECK(!m.Remove(kCustomLinksId));
        // export / import
        std::string cfg = m.ExportConfig();
        CHECK(cfg.find("a.test") != std::string::npos && cfg.find("custom") == std::string::npos);
        CHECK(m.Remove(aid) && !m.GetCatalog()->Find("CUSA00001"));
    }
    {   // persistence across restart, including cache
        RepoManager m(dir, &http); m.Load();
        CHECK(m.GetCatalog()->Find("CUSA00123") && m.GetCatalog()->Find("CUSA00077") && m.List().size() == 4);
        std::string cfg = m.ExportConfig();
        std::string dir2 = TmpDir("repos2");
        RepoManager m2(dir2, &http); m2.Load();
        int added = 0, before = (int)m2.List().size(); std::string e;
        CHECK(m2.ImportConfig(cfg, &added, &e) && added == 2 && (int)m2.List().size() == before + 2);   // default repo already present
        CHECK(!m2.ImportConfig("{\"x\":1}", &added, &e) && !m2.ImportConfig("junk", &added, &e));
    }
}

// ---------- updates ----------
static Catalog MakeCatalog(const char* json) { static std::vector<std::unique_ptr<Repository>> keep; keep.emplace_back(new Repository); std::string e; ParseRepository(json, keep.back().get(), &e); std::vector<RepoSource> v; v.push_back(RepoSource{"r", "Repo", keep.back().get()}); return BuildCatalog(v); }

TEST(update_checker_logic) {
    Catalog cat = MakeCatalog(R"J({"schema_version":1,"games":[
      {"title":"A","title_id":"CUSA00001","patches":[
        {"version":"1.05","filename":"a5.pkg","url":"https://x.test/5","required_base_version":"1.04"},
        {"version":"1.04","filename":"a4.pkg","url":"https://x.test/4","required_base_version":"1.00"},
        {"version":"1.10","filename":"a10.pkg","url":"https://x.test/10"}]},
      {"title":"B","title_id":"CUSA00002","patches":[{"version":"1.02","filename":"b.pkg","url":"https://x.test/b","required_base_version":"1.01"}]},
      {"title":"C","title_id":"CUSA00003","patches":[{"version":"1.00","filename":"c.pkg","url":"https://x.test/c"}]}]})J");
    auto mk = [](const char* id, const char* v) { InstalledApp a; a.titleId = id; a.title = id; a.version = v; return a; };
    UpdateState st;
    auto r = CheckUpdates({mk("CUSA00001", "1.00"), mk("CUSA00002", "1.00"), mk("CUSA00003", "0.99"), mk("CUSA00004", "1.00"), mk("CUSA00001", "")}, cat, st, 1000);
    // A@1.00: 1.10 (unknown compat), 1.05 (needs 1.04: incompatible), 1.04 (compatible) -> recommended is 1.04, NOT the highest number
    CHECK(r[0].status == UpdateStatus::UpdateAvailable && r[0].candidates.size() == 3);
    CHECK(r[0].recommended >= 0 && r[0].candidates[r[0].recommended].cp.patch.version == "1.04");
    CHECK(r[0].candidates[0].compat == Compat::Unknown && r[0].candidates[1].compat == Compat::Incompatible);
    CHECK(r[1].status == UpdateStatus::UpToDate && r[1].candidates.size() == 1 && r[1].candidates[0].compat == Compat::Incompatible);   // only incompatible patch
    CHECK(r[2].status == UpdateStatus::CompatibilityUnknown);
    CHECK(r[3].status == UpdateStatus::NotInCatalog);                  // not claimed "up to date"
    CHECK(r[4].status == UpdateStatus::VersionUnknown);                // unknown version is not invented
    auto up = CheckUpdates({mk("CUSA00001", "1.10")}, cat, st, 0);
    CHECK(up[0].status == UpdateStatus::UpToDate && up[0].candidates.empty());
    // skip one candidate without hiding the others
    st.Skip("CUSA00001", "1.04");
    r = CheckUpdates({mk("CUSA00001", "1.00")}, cat, st, 1000);
    CHECK(r[0].hiddenCount == 1 && r[0].recommended < 0 && r[0].status == UpdateStatus::CompatibilityUnknown && r[0].candidates.size() == 3);
    st.Restore("CUSA00001", "1.04");
    st.Snooze("CUSA00001", "1.04", 2000);
    r = CheckUpdates({mk("CUSA00001", "1.00")}, cat, st, 1000); CHECK(r[0].candidates[r[0].candidates.size() - 1].snoozed);
    r = CheckUpdates({mk("CUSA00001", "1.00")}, cat, st, 3000); CHECK(r[0].status == UpdateStatus::UpdateAvailable);     // reminder expired
    // persistence of decisions
    std::string dir = TmpDir("state"), p = dir + "/state.json";
    st.Skip("CUSA00002", "1.02"); CHECK(st.Save(p));
    UpdateState s2; CHECK(s2.Load(p) && s2.IsSkipped("CUSA00002", "1.02") && s2.IsSnoozed("CUSA00001", "1.04", 1000) && !s2.IsSkipped("CUSA00002", "1.03"));
}

// ---------- downloads ----------
TEST(download_success_resume_and_verify) {
    std::string dir = TmpDir("dl1"); MockHttp http;
    std::string body = MakePkg("CUSA00001", 300000);
    http.routes["https://h.test/p.pkg"].body = body;
    DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Load(); m.Start();
    std::string e; int id = m.Add(Spec("https://h.test/p.pkg", body), &e);
    CHECK(id > 0 && WaitState(m, id, DlState::Completed));
    DlTask t; m.Get(id, &t);
    CHECK(t.verify == VerifyResult::Verified && t.pkg == PkgCheck::Valid && t.done == (int64_t)body.size() && FileSize(t.destPath) == (int64_t)body.size() && !FileExists(t.destPath + ".part"));
    // resume: pre-seed a partial file
    std::string body2 = MakePkg("CUSA00001", 200000, 'y');
    http.routes["https://h.test/q.pkg"].body = body2;
    DownloadSpec s2 = Spec("https://h.test/q.pkg", body2, "CUSA00001", "1.02");
    MakeDirs(dir + "/dl/CUSA00001");
    { FILE* f = fopen((dir + "/dl/CUSA00001/" + s2.filename + ".part").c_str(), "wb"); fwrite(body2.data(), 1, 100000, f); fclose(f); }
    int id2 = m.Add(s2, &e);
    CHECK(WaitState(m, id2, DlState::Completed) && http.routes["https://h.test/q.pkg"].ranges[0] == 100000);
    m.Get(id2, &t); CHECK(t.verify == VerifyResult::Verified);
    m.Stop();
}

TEST(download_server_ignores_range_restarts) {
    std::string dir = TmpDir("dl2"); MockHttp http;
    std::string body = MakePkg("CUSA00001", 120000, 'z');
    auto& r = http.routes["https://h.test/p.pkg"]; r.body = body; r.supportRange = false;
    DownloadSpec s = Spec("https://h.test/p.pkg", body);
    MakeDirs(dir + "/dl/CUSA00001");
    { FILE* f = fopen((dir + "/dl/CUSA00001/" + s.filename + ".part").c_str(), "wb"); fwrite("garbage", 1, 7, f); fclose(f); }
    DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Start();
    std::string e; int id = m.Add(s, &e);
    CHECK(WaitState(m, id, DlState::Completed));
    DlTask t; m.Get(id, &t); CHECK(t.verify == VerifyResult::Verified && t.note.find("restarted") != std::string::npos);
}

TEST(download_retries_transient_errors) {
    std::string dir = TmpDir("dl3"); MockHttp http;
    std::string body = MakePkg("CUSA00001", 90000);
    auto& r = http.routes["https://h.test/p.pkg"]; r.body = body; r.failFirst = 2;
    DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Start();
    std::string e; int id = m.Add(Spec("https://h.test/p.pkg", body), &e);
    CHECK(WaitState(m, id, DlState::Completed) && r.calls == 3);
    // connection dropped mid-way: resumes from the partial file
    auto& r2 = http.routes["https://h.test/d.pkg"]; std::string b2 = MakePkg("CUSA00001", 200000, 'q'); r2.body = b2; r2.dropAfter = 40000;
    int id2 = m.Add(Spec("https://h.test/d.pkg", b2, "CUSA00001", "1.09"), &e);
    CHECK(WaitState(m, id2, DlState::Completed) && r2.calls == 2 && r2.ranges[1] > 0);
}

TEST(download_mirror_fallback_and_failures) {
    std::string dir = TmpDir("dl4"); MockHttp http;
    std::string body = MakePkg("CUSA00001", 70000);
    http.routes["https://dead.test/p.pkg"].status = 404;
    http.routes["https://flaky.test/p.pkg"].failFirst = 100;
    http.routes["https://ok.test/p.pkg"].body = body;
    DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Start();
    DownloadSpec s = Spec("https://dead.test/p.pkg", body); s.urls = {"https://dead.test/p.pkg", "https://flaky.test/p.pkg", "https://ok.test/p.pkg"};
    std::string e; int id = m.Add(s, &e);
    CHECK(WaitState(m, id, DlState::Completed));
    // everything dead -> clear message
    DownloadSpec bad = Spec("https://dead.test/p.pkg", body, "CUSA00001", "1.03");
    int id2 = m.Add(bad, &e); CHECK(WaitState(m, id2, DlState::Failed));
    DlTask t; m.Get(id2, &t); CHECK(t.error.find("404") != std::string::npos && t.error.find("outdated") != std::string::npos);
    CHECK(m.Retry(id2) && WaitState(m, id2, DlState::Failed));
    CHECK(m.Remove(id2) && !m.Get(id2, &t));
}

TEST(download_rejects_bad_files) {
    std::string dir = TmpDir("dl5"); MockHttp http;
    std::string good = MakePkg("CUSA00001", 50000), html = "<html>Not found</html>" + std::string(30000, ' ');
    http.routes["https://h.test/html.pkg"].body = html;
    http.routes["https://h.test/other.pkg"].body = MakePkg("CUSA00099", 50000);
    http.routes["https://h.test/tampered.pkg"].body = MakePkg("CUSA00001", 50000, 'T');
    DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Start();
    std::string e;
    int a = m.Add(Spec("https://h.test/html.pkg", html, "CUSA00001", "1.01"), &e);                       // checksum fine, but not a package
    int b = m.Add(Spec("https://h.test/other.pkg", http.routes["https://h.test/other.pkg"].body, "CUSA00001", "1.02"), &e);   // package for another game
    DownloadSpec tam = Spec("https://h.test/tampered.pkg", good, "CUSA00001", "1.03"); tam.size = 50000;   // checksum of different content
    int c = m.Add(tam, &e);
    CHECK(WaitState(m, a, DlState::Failed) && WaitState(m, b, DlState::Failed) && WaitState(m, c, DlState::Failed));
    DlTask t;
    m.Get(a, &t); CHECK(t.error.find("not a PS4 package") != std::string::npos && !FileExists(t.destPath) && !FileExists(t.destPath + ".part"));
    m.Get(b, &t); CHECK(t.error.find("CUSA00099") != std::string::npos);
    m.Get(c, &t); CHECK(t.error.find("Checksum mismatch") != std::string::npos);
    // no checksum: completes but is flagged
    std::string body = MakePkg("CUSA00001", 40000, 'n'); http.routes["https://h.test/n.pkg"].body = body;
    DownloadSpec n = Spec("https://h.test/n.pkg", body, "CUSA00001", "1.04"); n.sha256.clear();
    int d = m.Add(n, &e); CHECK(WaitState(m, d, DlState::Completed)); m.Get(d, &t); CHECK(t.verify == VerifyResult::NoChecksum);
    // declared size contradicting the server
    DownloadSpec w = Spec("https://h.test/n.pkg", body, "CUSA00001", "1.05"); w.size = 12345; w.sha256.clear();
    int f = m.Add(w, &e); CHECK(WaitState(m, f, DlState::Failed)); m.Get(f, &t); CHECK(t.error.find("Size mismatch") != std::string::npos);
}

TEST(download_input_validation) {
    std::string dir = TmpDir("dl6"); MockHttp http; DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl"));
    std::string e; DownloadSpec s = Spec("https://h.test/p.pkg", "x");
    DownloadSpec t = s; t.filename = "../../etc/passwd.pkg"; CHECK(m.Add(t, &e) < 0);
    t = s; t.titleId = "../CUSA0001"; CHECK(m.Add(t, &e) < 0);
    t = s; t.urls = {"file:///etc/passwd"}; CHECK(m.Add(t, &e) < 0);
    t = s; t.urls.clear(); CHECK(m.Add(t, &e) < 0);
    t = s; t.sha256 = "zz"; CHECK(m.Add(t, &e) < 0);
    CHECK(m.Add(s, &e) > 0 && m.Add(s, &e) < 0 && e.find("already") != std::string::npos);    // duplicates rejected
}

TEST(download_pause_resume_cancel_and_persistence) {
    std::string dir = TmpDir("dl7"); MockHttp http;
    std::string body = MakePkg("CUSA00001", 600000, 'p');
    auto& r = http.routes["https://h.test/p.pkg"]; r.body = body; r.delayMs = 3;
    std::string e;
    {
        DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Start();
        int id = m.Add(Spec("https://h.test/p.pkg", body), &e);
        CHECK(WaitFor([&] { DlTask t; return m.Get(id, &t) && t.done > 20000; }));
        CHECK(m.Pause(id) && WaitState(m, id, DlState::Paused));
        DlTask t; m.Get(id, &t); CHECK(t.done > 0 && t.done < (int64_t)body.size() && FileExists(t.destPath + ".part"));
        r.delayMs = 0;
        CHECK(m.Resume(id) && WaitState(m, id, DlState::Completed) && r.ranges.back() > 0);
        m.Get(id, &t); CHECK(t.verify == VerifyResult::Verified);
        // cancel while running
        std::string b2 = MakePkg("CUSA00001", 600000, 'c'); auto& r2 = http.routes["https://h.test/c.pkg"]; r2.body = b2; r2.delayMs = 5;
        int c = m.Add(Spec("https://h.test/c.pkg", b2, "CUSA00001", "1.09"), &e);
        CHECK(WaitFor([&] { DlTask x; return m.Get(c, &x) && x.done > 10000; }));
        CHECK(m.Cancel(c) && WaitState(m, c, DlState::Cancelled));
        m.Get(c, &t); CHECK(!FileExists(t.destPath + ".part") && t.done == 0);
        // leave one in progress and shut down mid-download
        std::string b3 = MakePkg("CUSA00001", 600000, 'd'); auto& r3 = http.routes["https://h.test/d.pkg"]; r3.body = b3; r3.delayMs = 5;
        int d = m.Add(Spec("https://h.test/d.pkg", b3, "CUSA00001", "1.10"), &e);
        CHECK(WaitFor([&] { DlTask x; return m.Get(d, &x) && x.done > 10000; }));
        m.Stop();
    }
    {   // restart: nothing resumes on its own
        DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Load();
        auto all = m.Snapshot();
        CHECK(all.size() == 3);
        int paused = 0, completed = 0; for (auto& t : all) { if (t.state == DlState::Paused) paused++; if (t.state == DlState::Completed) completed++; }
        CHECK(paused == 1 && completed == 1);
        m.Start(); std::this_thread::sleep_for(std::chrono::milliseconds(300));
        for (auto& t : m.Snapshot()) if (t.spec.version == "1.10") CHECK(t.state == DlState::Paused && t.done > 0);
        http.routes["https://h.test/d.pkg"].delayMs = 0;
        int id = 0; for (auto& t : m.Snapshot()) if (t.spec.version == "1.10") id = t.id;
        CHECK(m.Resume(id) && WaitState(m, id, DlState::Completed));
        // deleting a completed entry removes its file
        DlTask t; m.Get(id, &t); std::string path = t.destPath; CHECK(m.DeleteFile(id) && !FileExists(path));
    }
}

TEST(download_concurrency_limit) {
    std::string dir = TmpDir("dl8"); MockHttp http;
    DlConfig cfg = FastCfg(dir + "/dl"); cfg.maxConcurrent = 2;
    DownloadManager m(&http, dir + "/state", cfg); std::string e;
    std::vector<int> ids;
    for (int i = 0; i < 4; i++) {
        std::string url = "https://h.test/" + std::to_string(i) + ".pkg", body = MakePkg("CUSA0000" + std::to_string(i + 1), 300000, 'a' + i);
        http.routes[url].body = body; http.routes[url].delayMs = 4;
        ids.push_back(m.Add(Spec(url, body, "CUSA0000" + std::to_string(i + 1), "1.01"), &e));
    }
    m.Start();
    int maxActive = 0;
    CHECK(WaitFor([&] { maxActive = std::max(maxActive, m.ActiveCount()); int c = 0; for (auto& t : m.Snapshot()) if (t.state == DlState::Completed) c++; return c == 4; }, 20000));
    CHECK(maxActive == 2);
}

TEST(free_space_check) {
    std::string dir = TmpDir("dl9"); MockHttp http; std::string body = MakePkg("CUSA00001", 50000); http.routes["https://h.test/p.pkg"].body = body;
    DlConfig cfg = FastCfg(dir + "/dl"); cfg.freeSpace = [](const std::string&) { return (int64_t)1000; };
    DownloadManager m(&http, dir + "/state", cfg); m.Start(); std::string e;
    int id = m.Add(Spec("https://h.test/p.pkg", body), &e);
    CHECK(WaitState(m, id, DlState::Failed)); DlTask t; m.Get(id, &t); CHECK(t.error.find("Not enough free space") != std::string::npos);
}

// ---------- install verification / history / settings ----------
TEST(install_verification_and_history) {
    std::string dir = TmpDir("inst"); MockHttp http; std::string body = MakePkg("CUSA00001", 60000);
    http.routes["https://h.test/p.pkg"].body = body;
    DownloadManager m(&http, dir + "/state", FastCfg(dir + "/dl")); m.Start(); std::string e;
    DownloadSpec s = Spec("https://h.test/p.pkg", body); s.requiredBaseVersion = "1.00";
    int id = m.Add(s, &e); CHECK(WaitState(m, id, DlState::Completed));
    DlTask t; m.Get(id, &t);
    InstallCheck c = VerifyBeforeInstall(t, "1.00");
    CHECK(c.ok && !c.needsExtraConfirmation && c.errors.empty());
    c = VerifyBeforeInstall(t, "");                                   // unknown installed version -> warning, extra confirmation
    CHECK(c.ok && c.needsExtraConfirmation);
    DlTask old = t; old.spec.requiredBaseVersion = "1.50"; c = VerifyBeforeInstall(old, "1.00"); CHECK(!c.ok);
    DlTask nochk = t; nochk.spec.sha256.clear(); c = VerifyBeforeInstall(nochk, "1.00"); CHECK(c.ok && c.needsExtraConfirmation);
    { FILE* f = fopen(t.destPath.c_str(), "ab"); fputs("tamper", f); fclose(f); }
    c = VerifyBeforeInstall(t, "1.00"); CHECK(!c.ok);                 // modified after download
    DlTask pending = t; pending.state = DlState::Downloading; CHECK(!VerifyBeforeInstall(pending, "1.00").ok);
    RemoveFile(t.destPath); CHECK(!VerifyBeforeInstall(t, "1.00").ok);

    History h(dir + "/history.json");
    HistoryEntry he; he.titleId = "CUSA00001"; he.gameTitle = "G"; he.previousVersion = "1.00"; he.installedVersion = "1.01"; he.timestamp = 5; he.source = "Repo";
    int i = h.Add(he);
    CHECK(h.Entries()[i].result == InstallResult::Submitted);         // never "installed" until confirmed
    CHECK(h.Update(i, InstallResult::Confirmed, "Console reported 1.01"));
    History h2(dir + "/history.json"); CHECK(h2.Load() && h2.Entries().size() == 1 && h2.Entries()[0].result == InstallResult::Confirmed);
}

TEST(settings_are_clamped) {
    std::string dir = TmpDir("set"); Settings s; CHECK(!s.Load(dir + "/none.json")); CHECK(!s.checkUpdatesOnStart && s.verifyTls && !s.developerMode);
    s.maxConcurrentDownloads = 99; s.downloadDir = "/data/../etc"; s.maxRetries = -5; s.Save(dir + "/s.json");
    Settings t; CHECK(t.Load(dir + "/s.json") && t.maxConcurrentDownloads == 4 && t.downloadDir == "/data/open-patch/downloads" && t.maxRetries == 0);
}

TEST(mock_provider_only_from_file) {
    std::string dir = TmpDir("mock");
    WriteFileAtomic(dir + "/m.json", R"J({"apps":[{"title_id":"CUSA00001","title":"A","version":"1.00","size":5},{"title_id":"bad"},{"title_id":"CUSA00002","title":"B"}]})J");
    auto p = MakeMockProvider(dir + "/m.json"); std::vector<InstalledApp> v; std::string e;
    CHECK(p->Scan(&v, &e) && v.size() == 2 && v[0].source == "mock" && !v[1].versionKnown() && std::string(p->Name()) == "MOCK DATA");
    CHECK(!MakeMockProvider(dir + "/missing.json")->Scan(&v, &e));
}

int main(int argc, char** argv) {
    const char* only = argc > 1 ? argv[1] : nullptr;
    for (auto& t : tests()) {
        if (only && strcmp(only, t.n)) continue;
        int f0 = g_fail; printf("[ RUN  ] %s\n", t.n); fflush(stdout);
        t.f();
        printf("[ %s ] %s\n", g_fail == f0 ? " OK " : "FAIL", t.n);
    }
    printf("\n%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
