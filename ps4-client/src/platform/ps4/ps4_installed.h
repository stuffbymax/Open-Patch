#pragma once
#include <memory>

#include "../../metadata/installed.h"

namespace op {
std::unique_ptr<IInstalledProvider> MakePs4InstalledProvider();
}
