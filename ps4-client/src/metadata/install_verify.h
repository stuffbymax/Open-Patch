// Pre-installation checks. Run these immediately before asking the user to confirm an install.
#pragma once
#include <string>
#include <vector>

#include "../downloads/download_manager.h"

namespace op {

struct InstallCheck {
    bool ok = false;                       // safe to offer to the user
    bool needsExtraConfirmation = false;   // warnings that require an explicit "I understand"
    std::vector<std::string> errors;       // blocking problems
    std::vector<std::string> warnings;     // shown to the user before confirming
    std::vector<std::string> info;         // facts to display (version, size, checksum status)
};

// Re-validates the file on disk: exists, complete, checksum (if known), package header and title.
InstallCheck VerifyBeforeInstall(const DlTask& task, const std::string& installedVersion);

}  // namespace op
