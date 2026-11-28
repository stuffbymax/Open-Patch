// PARAM.SFO reader (the metadata file every PS4 title carries).
#pragma once
#include <cstdint>
#include <map>
#include <string>

namespace op {

struct SfoValue { bool isInt = false; int64_t num = 0; std::string str; };
struct Sfo {
    std::map<std::string, SfoValue> values;
    std::string Str(const std::string& k, const std::string& def = "") const;
    bool Has(const std::string& k) const { return values.count(k) != 0; }
};

// Bounds-checked: malformed files return false and never read out of range.
bool ParseSfo(const std::string& bytes, Sfo* out, std::string* err);

}  // namespace op
