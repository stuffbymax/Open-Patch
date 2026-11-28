#pragma once
#include <memory>

#include "../../metadata/installer.h"

namespace op {
std::unique_ptr<IInstaller> MakePs4Installer();     // returns an "unavailable" installer (with a reason) if BGFT cannot start
}
