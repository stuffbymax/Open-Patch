// Package installation through the console's background file transfer service (libSceBgft).
// EXPERIMENTAL: written against the OpenOrbis headers and not verified on hardware or on every firmware.
// If BGFT cannot be initialised the app falls back to "export or locate the package" instructions.
#include "ps4_installer.h"

#include <orbis/Bgft.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace op {
namespace {

std::string Hex(int v) { char b[16]; snprintf(b, sizeof b, "0x%08X", (unsigned)v); return b; }

class Ps4Installer : public IInstaller {
public:
    ~Ps4Installer() override { if (ready_) sceBgftServiceIntTerm(); free(heap_); }

    const char* Name() const override { return "bgft"; }

    bool Init(std::string* why) {
        if (sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_BGFT) < 0) { *why = "The BGFT system module could not be loaded on this firmware."; return false; }
        heap_ = malloc(kHeap);
        if (!heap_) { *why = "Out of memory"; return false; }
        OrbisBgftInitParams p; p.heap = heap_; p.heapSize = kHeap;
        int rc = sceBgftServiceIntInit(&p);
        if (rc < 0 && rc != (int)0x80F00001) { *why = "The console installer service refused to start (" + Hex(rc) + "). This usually means the app lacks the required privileges."; return false; }
        ready_ = true;
        return true;
    }

    bool Available(std::string* reason) override { if (!ready_ && reason) *reason = "The console installer service is not initialised."; return ready_; }

    bool Begin(const std::string& path, const std::string& contentId, const std::string& titleId, int64_t size, std::string* err) override {
        if (!ready_) { *err = "The console installer service is not initialised."; return false; }
        if (contentId.size() != 36) { *err = "The package's content ID could not be read, so it cannot be handed to the installer."; return false; }
        std::string name = titleId + " update";
        OrbisBgftDownloadParam prm; memset(&prm, 0, sizeof prm);
        int32_t user = 0; sceUserServiceGetInitialUser(&user);
        prm.userId = user;
        prm.entitlementType = 5;
        prm.id = contentId.c_str();
        prm.contentUrl = path.c_str();                 // local file; the debug registration call accepts a path on disk
        prm.contentName = name.c_str();
        prm.iconPath = "";
        prm.playgoScenarioId = "0";
        prm.option = ORBIS_BGFT_TASK_OPT_DISABLE_CDN_QUERY_PARAM;
        prm.packageType = "PS4GD";
        prm.packageSubType = "";
        prm.packageSize = size > 0 && size < 0xFFFFFFFFLL ? (uint32_t)size : 0;
        int32_t task = -1;
        int rc = sceBgftServiceIntDebugDownloadRegisterPkg(&prm, &task);
        if (rc < 0) { *err = "The console rejected the package (" + Hex(rc) + ")."; return false; }
        rc = sceBgftServiceDownloadStartTask(task);
        if (rc < 0) { *err = "The console could not start the installation (" + Hex(rc) + ")."; sceBgftServiceIntDownloadUnregisterTask(task); return false; }
        task_ = task; active_ = true; lastPoll_ = 0; last_ = InstallProgress(); last_.phase = InstallPhase::Preparing; last_.message = "Waiting for the console to begin...";
        return true;
    }

    InstallProgress Poll() override {
        if (!active_) return last_;
        uint64_t now = sceKernelGetProcessTime();
        if (now - lastPoll_ < 500000) return last_;      // query the console twice a second at most
        lastPoll_ = now;
        OrbisBgftTaskProgress pr; memset(&pr, 0, sizeof pr);
        int rc = sceBgftServiceIntDownloadGetProgress(task_, &pr);
        if (rc < 0) { last_.phase = InstallPhase::Failed; last_.message = "Lost contact with the console installer (" + Hex(rc) + ")."; active_ = false; return last_; }
        if (pr.errorResult != 0) { last_.phase = InstallPhase::Failed; last_.message = "The console reported error " + Hex(pr.errorResult) + "."; active_ = false; return last_; }
        if (pr.length > 0 && pr.transferred >= pr.length) {
            last_.phase = InstallPhase::Succeeded; last_.fraction = 1; last_.message = "The console reports the installation finished."; active_ = false;
            sceBgftServiceIntDownloadUnregisterTask(task_);
            return last_;
        }
        last_.phase = pr.length > 0 ? InstallPhase::Installing : InstallPhase::Preparing;
        last_.fraction = pr.length > 0 ? (double)pr.transferred / pr.length : (double)pr.preparingPercent / 100.0;
        last_.message = pr.length > 0 ? "Installing: " + std::to_string((int)(last_.fraction * 100)) + "%" : "Preparing: " + std::to_string(pr.preparingPercent) + "%";
        return last_;
    }

    void Abort() override { if (active_) { sceBgftServiceDownloadStopTask(task_); active_ = false; } }

private:
    static constexpr size_t kHeap = 1 << 20;
    void* heap_ = nullptr;
    bool ready_ = false, active_ = false;
    int32_t task_ = -1;
    uint64_t lastPoll_ = 0;
    InstallProgress last_;
};

}  // namespace

std::unique_ptr<IInstaller> MakePs4Installer() {
    std::unique_ptr<Ps4Installer> inst(new Ps4Installer());
    std::string why;
    if (!inst->Init(&why)) return MakeUnavailableInstaller(why);
    return std::unique_ptr<IInstaller>(inst.release());
}

}  // namespace op
