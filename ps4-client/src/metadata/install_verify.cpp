#include "install_verify.h"

#include "../core/sha256.h"
#include "../core/util.h"
#include "updates.h"

namespace op {

InstallCheck VerifyBeforeInstall(const DlTask& t, const std::string& installed) {
    InstallCheck c;
    if (t.state != DlState::Completed) { c.errors.push_back("The download has not finished."); return c; }
    int64_t sz = FileSize(t.destPath);
    if (sz < 0) { c.errors.push_back("The downloaded file is missing: " + t.destPath); return c; }
    if (t.spec.size >= 0 && sz != t.spec.size) { c.errors.push_back("The file size (" + FormatBytes(sz) + ") does not match the expected " + FormatBytes(t.spec.size) + "."); return c; }
    c.info.push_back("File: " + t.spec.filename + " (" + FormatBytes(sz) + ")");
    c.info.push_back("Version: " + t.spec.version);

    if (!t.spec.sha256.empty()) {
        std::string err, got = Sha256::HexOfFile(t.destPath, &err);
        if (got.empty()) c.errors.push_back("Could not read the file to verify it.");
        else if (got != t.spec.sha256) c.errors.push_back("The file's SHA-256 no longer matches the repository checksum. Delete it and download again.");
        else c.info.push_back("SHA-256 matches the repository checksum.");
    } else {
        c.warnings.push_back("This repository gave no checksum, so the file's integrity cannot be verified.");
    }

    PkgInfo pi = InspectPackage(t.destPath, t.spec.titleId);
    if (pi.result == PkgCheck::NotAPackage || pi.result == PkgCheck::WrongTitle) c.errors.push_back(pi.message);
    else if (pi.result == PkgCheck::TitleUnverified) c.warnings.push_back(pi.message + ".");
    else c.info.push_back(pi.message + ".");

    Patch p; p.requiredBaseVersion = t.spec.requiredBaseVersion; p.version = t.spec.version;
    std::string note;
    Compat cp = EvaluateCompat(installed, p, &note);
    if (cp == Compat::Incompatible) c.errors.push_back(note);
    else if (cp == Compat::Unknown) c.warnings.push_back("Compatibility could not be established. " + note);
    else c.info.push_back(note);

    c.ok = c.errors.empty();
    c.needsExtraConfirmation = c.ok && !c.warnings.empty();
    return c;
}

}  // namespace op
