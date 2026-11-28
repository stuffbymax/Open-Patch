#include "pkg_check.h"

#include <cstdio>
#include <cstring>

#include "../core/util.h"

namespace op {

// PS4 PKG header: magic "\x7fCNT" at 0x00, content_id (36 ASCII chars) at 0x40.
PkgInfo InspectPackage(const std::string& path, const std::string& expected) {
    PkgInfo info;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { info.result = PkgCheck::NotAPackage; info.message = "Cannot open the downloaded file"; return info; }
    unsigned char h[0x70] = {0};
    size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    if (n < 0x10 || memcmp(h, "\x7f" "CNT", 4) != 0) {
        info.result = PkgCheck::NotAPackage;
        info.message = "This file is not a PS4 package (the link may point to a web page or a different file type)";
        return info;
    }
    if (n < 0x64) { info.result = PkgCheck::TitleUnverified; info.message = "Package header is short; title could not be verified"; return info; }
    std::string cid((const char*)h + 0x40, 36);
    bool printable = true;
    for (char c : cid) if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_')) printable = false;
    // Expected layout: AA0000-CUSA00000_00-XXXXXXXXXXXXXXXX
    if (!printable || cid.size() != 36 || cid[6] != '-' || cid[16] != '_' || cid[19] != '-') {
        info.result = PkgCheck::TitleUnverified;
        info.message = "Package looks valid but its title could not be read, so it was not matched to the game";
        return info;
    }
    info.contentId = cid;
    info.titleId = cid.substr(7, 9);
    if (!IsValidTitleId(info.titleId)) { info.result = PkgCheck::TitleUnverified; info.message = "Title could not be read from the package"; return info; }
    if (!expected.empty() && info.titleId != expected) {
        info.result = PkgCheck::WrongTitle;
        info.message = "This package is for " + info.titleId + ", not " + expected;
        return info;
    }
    info.result = PkgCheck::Valid;
    info.message = "Package header matches " + info.titleId;
    return info;
}

}  // namespace op
