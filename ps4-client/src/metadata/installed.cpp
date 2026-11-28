#include "installed.h"

#include <algorithm>

#include "../core/json.h"
#include "../core/util.h"
#include "sfo.h"

namespace op {

bool AppFromSfoBytes(const std::string& titleId, const std::string& bytes, InstalledApp* out, std::string* err) {
    Sfo s;
    if (!ParseSfo(bytes, &s, err)) return false;
    InstalledApp a;
    a.titleId = titleId;
    a.title = SanitizeText(s.Str("TITLE", titleId), 200);
    std::string ver = Trim(s.Str("APP_VER"));
    if (!IsValidVersion(ver)) ver = Trim(s.Str("VERSION"));
    a.version = IsValidVersion(ver) ? ver : "";
    a.category = s.Str("CATEGORY");
    a.source = "console";
    *out = a;
    return true;
}

namespace {
class MockProvider : public IInstalledProvider {
public:
    explicit MockProvider(std::string p) : path_(std::move(p)) {}
    bool Scan(std::vector<InstalledApp>* out, std::string* err) override {
        std::string text; Json j; std::string e;
        if (!ReadFile(path_, &text) || !Json::Parse(text, j, e) || !j["apps"].IsArray()) { *err = "Cannot read mock file " + path_; return false; }
        out->clear();
        for (auto& a : j["apps"].Items()) {
            InstalledApp x;
            x.titleId = ToUpper(a["title_id"].Str());
            if (!IsValidTitleId(x.titleId)) continue;
            x.title = SanitizeText(a["title"].Str(x.titleId), 200);
            std::string v = a["version"].Str();
            x.version = IsValidVersion(v) ? v : "";
            x.sizeBytes = a["size"].Int(-1);
            x.source = "mock";
            out->push_back(x);
        }
        return true;
    }
    const char* Name() const override { return "MOCK DATA"; }
    std::string Limitations() const override { return "Developer mode: apps are read from a mock file, not from the console."; }
private:
    std::string path_;
};
}  // namespace

std::unique_ptr<IInstalledProvider> MakeMockProvider(const std::string& p) { return std::unique_ptr<IInstalledProvider>(new MockProvider(p)); }

}  // namespace op
