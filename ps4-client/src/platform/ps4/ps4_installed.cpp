// Detects installed games by reading the console's application metadata files.
// Nothing here modifies the system; every access is read-only.
#include "ps4_installed.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "../../core/util.h"

namespace op {
namespace {

class Ps4Installed : public IInstalledProvider {
public:
    const char* Name() const override { return "console"; }

    bool Scan(std::vector<InstalledApp>* out, std::string* err) override {
        out->clear();
        std::vector<std::string> names = ListDir("/user/app");
        if (names.empty() && !IsDirectory("/user/app")) {
            *err = std::string("Cannot read /user/app (") + strerror(errno) + "). Installed-game detection needs a jailbroken console that grants file access to Open Patch.";
            return false;
        }
        for (auto& id : names) {
            if (!IsValidTitleId(id) || id.compare(0, 4, "NPXS") == 0) continue;      // skip system applications
            InstalledApp app;
            app.titleId = id; app.title = id; app.source = "console";
            std::string bytes, e;
            // PARAM.SFO is stored in the app metadata folder; the first readable location wins.
            const std::string candidates[] = {"/system_data/priv/appmeta/" + id + "/param.sfo", "/user/appmeta/" + id + "/param.sfo"};
            for (auto& path : candidates) {
                if (ReadFile(path, &bytes, 1u << 20) && AppFromSfoBytes(id, bytes, &app, &e)) break;
            }
            int64_t total = 0; bool any = false;
            for (const std::string& f : {"/user/app/" + id + "/app.pkg", "/user/patch/" + id + "/patch.pkg"}) {
                int64_t sz = FileSize(f);
                if (sz >= 0) { total += sz; any = true; }
            }
            app.sizeBytes = any ? total : -1;                                             // -1 = not available, never guessed
            out->push_back(app);
        }
        std::sort(out->begin(), out->end(), [](const InstalledApp& a, const InstalledApp& b) { return ToUpper(a.title) < ToUpper(b.title); });
        return true;
    }

    std::string Limitations() const override {
        return "Reads /user/app and each game's PARAM.SFO. The version is the APP_VER entry; it is shown as unavailable if the file cannot be read. "
               "Size is the app and patch package files when readable. Requires file access granted by a jailbreak. Not verified on every firmware.";
    }
};

}  // namespace

std::unique_ptr<IInstalledProvider> MakePs4InstalledProvider() { return std::unique_ptr<IInstalledProvider>(new Ps4Installed()); }

}  // namespace op
