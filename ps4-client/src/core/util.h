// Validation, version comparison, URL parsing and small filesystem helpers (portable C++17 + POSIX).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace op {

// ---- validation (all inputs from repositories are untrusted) ----
bool IsValidTitleId(const std::string& s);      // 4 capital letters + 5 digits
bool IsValidVersion(const std::string& s);      // digits and dots, 2 to 4 segments
bool IsSafeFilename(const std::string& s);      // plain *.pkg name, no separators or ".."
bool IsValidSha256(const std::string& s);
std::string SanitizeText(const std::string& s, size_t maxLen);   // strips control chars, truncates on UTF-8 boundary

// Dotted numeric comparison: returns -1, 0, 1. Missing segments count as zero ("1.1" == "1.10"? no: 1.1 == 1.01).
int CompareVersions(const std::string& a, const std::string& b);

struct ParsedUrl {
    std::string scheme, host, path;   // path includes query
    int port = 0;
};
// Accepts http and https only; rejects credentials, whitespace/control chars, bad ports and overlong URLs.
bool ParseUrl(const std::string& url, ParsedUrl* out, std::string* err);

// ---- strings ----
std::string Trim(const std::string& s);
std::string ToUpper(const std::string& s);
std::string FormatBytes(int64_t n);
std::string FormatDuration(int64_t seconds);
std::string FormatSpeed(double bytesPerSec);
bool StartsWith(const std::string& s, const std::string& p);
bool EndsWithNoCase(const std::string& s, const std::string& suffix);

// ---- files ----
bool FileExists(const std::string& path);
int64_t FileSize(const std::string& path);                 // -1 if missing
bool IsDirectory(const std::string& path);
bool MakeDirs(const std::string& path);
std::string JoinPath(const std::string& a, const std::string& b);
bool ReadFile(const std::string& path, std::string* out, size_t maxBytes = 64u << 20);
bool WriteFileAtomic(const std::string& path, const std::string& data);   // write temp + rename
bool RemoveFile(const std::string& path);
bool RenameFile(const std::string& from, const std::string& to);
std::vector<std::string> ListDir(const std::string& path);  // names only, no "." or ".."
int64_t NowSeconds();

}  // namespace op
