// Package installation interface. Installing is always a separate, user-confirmed step after downloading.
#pragma once
#include <memory>
#include <string>

namespace op {

enum class InstallPhase { Idle, Preparing, Installing, Succeeded, Failed };

struct InstallProgress {
    InstallPhase phase = InstallPhase::Idle;
    double fraction = 0;          // 0..1 when known
    std::string message;          // what the console reported, never invented
};

class IInstaller {
public:
    virtual ~IInstaller() = default;
    virtual const char* Name() const = 0;
    // False when this firmware/environment cannot install packages; reason explains why.
    virtual bool Available(std::string* reason) = 0;
    // Hands the package to the console's installer. Returns immediately; call Poll() to follow progress.
    virtual bool Begin(const std::string& pkgPath, const std::string& contentId, const std::string& titleId, int64_t size, std::string* err) = 0;
    virtual InstallProgress Poll() = 0;
    virtual void Abort() = 0;
};

namespace detail {
class UnavailableInstaller : public IInstaller {
public:
    explicit UnavailableInstaller(std::string why) : why_(std::move(why)) {}
    const char* Name() const override { return "none"; }
    bool Available(std::string* r) override { if (r) *r = why_; return false; }
    bool Begin(const std::string&, const std::string&, const std::string&, int64_t, std::string* e) override { *e = why_; return false; }
    InstallProgress Poll() override { return {}; }
    void Abort() override {}
private:
    std::string why_;
};
}  // namespace detail

inline std::unique_ptr<IInstaller> MakeUnavailableInstaller(const std::string& why) { return std::unique_ptr<IInstaller>(new detail::UnavailableInstaller(why)); }

}  // namespace op
