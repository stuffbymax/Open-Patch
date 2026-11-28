#include "sfo.h"

#include <cstring>

namespace op {

static uint32_t U32(const std::string& b, size_t o) { return (uint8_t)b[o] | (uint8_t)b[o + 1] << 8 | (uint8_t)b[o + 2] << 16 | (uint32_t)(uint8_t)b[o + 3] << 24; }
static uint16_t U16(const std::string& b, size_t o) { return (uint8_t)b[o] | (uint8_t)b[o + 1] << 8; }

std::string Sfo::Str(const std::string& k, const std::string& def) const {
    auto it = values.find(k);
    return (it != values.end() && !it->second.isInt) ? it->second.str : def;
}

bool ParseSfo(const std::string& b, Sfo* out, std::string* err) {
    if (b.size() < 20 || memcmp(b.data(), "\0PSF", 4) != 0) { *err = "not a PARAM.SFO"; return false; }
    uint32_t keyOff = U32(b, 8), dataOff = U32(b, 12), count = U32(b, 16);
    if (count > 512 || 20 + (uint64_t)count * 16 > b.size() || keyOff > b.size() || dataOff > b.size()) { *err = "corrupt PARAM.SFO header"; return false; }
    Sfo s;
    for (uint32_t i = 0; i < count; i++) {
        size_t e = 20 + (size_t)i * 16;
        uint16_t kOff = U16(b, e), fmt = U16(b, e + 2);
        uint32_t len = U32(b, e + 4), dOff = U32(b, e + 12);
        uint64_t ks = (uint64_t)keyOff + kOff;
        if (ks >= b.size()) { *err = "key offset out of range"; return false; }
        size_t kend = b.find('\0', ks);
        if (kend == std::string::npos || kend - ks > 64) { *err = "bad key"; return false; }
        std::string key = b.substr(ks, kend - ks);
        uint64_t ds = (uint64_t)dataOff + dOff;
        if (ds + len > b.size()) { *err = "value out of range"; return false; }
        SfoValue v;
        if (fmt == 0x0404 && len >= 4) { v.isInt = true; v.num = U32(b, ds); }
        else {
            size_t n = len;
            while (n > 0 && b[ds + n - 1] == '\0') n--;
            v.str = b.substr(ds, n);
        }
        s.values[key] = v;
    }
    *out = std::move(s);
    return true;
}

}  // namespace op
