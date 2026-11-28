#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace op {

class Sha256 {
public:
    Sha256() { Reset(); }
    void Reset();
    void Update(const void* data, size_t len);
    std::string HexDigest();                       // finalises; call Reset() to reuse
    static std::string HexOfFile(const std::string& path, std::string* err = nullptr,
                                 bool (*cancel)(void*) = nullptr, void* cancelArg = nullptr);
private:
    void Block(const uint8_t* p);
    uint32_t h_[8];
    uint8_t buf_[64];
    size_t bufLen_;
    uint64_t total_;
};

}  // namespace op
