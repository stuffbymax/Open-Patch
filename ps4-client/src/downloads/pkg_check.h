// Cheap structural checks on a downloaded PS4 package. This is NOT a signature check;
// it only catches HTML error pages, truncated files and packages for the wrong title.
#pragma once
#include <string>

namespace op {

enum class PkgCheck { NotChecked, Valid, TitleUnverified, WrongTitle, NotAPackage };

struct PkgInfo {
    PkgCheck result = PkgCheck::NotChecked;
    std::string contentId;     // e.g. UP0001-CUSA00000_00-XXXXXXXXXXXXXXXX when readable
    std::string titleId;       // extracted from contentId when well-formed
    std::string message;
};

PkgInfo InspectPackage(const std::string& path, const std::string& expectedTitleId);

}  // namespace op
