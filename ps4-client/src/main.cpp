// Open Patch for PlayStation 4 (OpenOrbis homebrew).
#include <orbis/Pad.h>
#include <orbis/Sysmodule.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include <sys/stat.h>

#include <cstdio>
#include <exception>
#include <sstream>

#include "core/util.h"
#include "downloads/download_manager.h"
#include "metadata/history.h"
#include "metadata/updates.h"
#include "platform/ps4/log.h"
#include "platform/ps4/ps4_http.h"
#include "platform/ps4/ps4_installed.h"
#include "platform/ps4/ps4_installer.h"
#include "platform/ps4/scene2d.h"
#include "repositories/repo_manager.h"
#include "settings/settings.h"
#include "ui/app.h"
#include "ui/renderer.h"

std::stringstream debugLogStream;     // used by the DEBUGLOG helper in log.h

using namespace op;

static const char* kDataDir = "/data/open-patch";
static const int kW = 1920, kH = 1080;

namespace {

// Breadcrumbs: if the app crashes, the last line in /data/open-patch/log.txt shows how far startup got.
void Crumb(const std::string& msg) {
    FILE* f = fopen("/data/open-patch/log.txt", "ab");
    if (!f) return;
    fprintf(f, "[%lld] %s\n", (long long)NowSeconds(), msg.c_str());
    fflush(f); fclose(f);
}

int32_t g_pad = -1;
int g_held[16] = {0};

// Turns raw pad state into "newly pressed" button masks with auto-repeat for the d-pad.
uint32_t ReadButtons() {
    OrbisPadData pd;
    if (g_pad < 0 || scePadReadState(g_pad, &pd) != 0) return 0;
    uint32_t b = pd.buttons, raw = 0;
    if (b & ORBIS_PAD_BUTTON_UP || pd.leftStick.y < 60) raw |= B_UP;
    if (b & ORBIS_PAD_BUTTON_DOWN || pd.leftStick.y > 196) raw |= B_DOWN;
    if (b & ORBIS_PAD_BUTTON_LEFT || pd.leftStick.x < 60) raw |= B_LEFT;
    if (b & ORBIS_PAD_BUTTON_RIGHT || pd.leftStick.x > 196) raw |= B_RIGHT;
    if (b & ORBIS_PAD_BUTTON_CROSS) raw |= B_ACCEPT;
    if (b & ORBIS_PAD_BUTTON_CIRCLE) raw |= B_BACK;
    if (b & ORBIS_PAD_BUTTON_SQUARE) raw |= B_SQUARE;
    if (b & ORBIS_PAD_BUTTON_TRIANGLE) raw |= B_TRIANGLE;
    if (b & ORBIS_PAD_BUTTON_L1) raw |= B_L1;
    if (b & ORBIS_PAD_BUTTON_R1) raw |= B_R1;
    if (b & ORBIS_PAD_BUTTON_L2) raw |= B_L2;
    if (b & ORBIS_PAD_BUTTON_R2) raw |= B_R2;
    if (b & ORBIS_PAD_BUTTON_OPTIONS) raw |= B_OPTIONS;
    uint32_t out = 0;
    for (int i = 0; i < 13; i++) {
        uint32_t bit = 1u << i;
        if (raw & bit) {
            int f = g_held[i]++;
            bool dpad = bit <= B_RIGHT;
            if (f == 0 || (dpad && f > 24 && (f - 24) % 5 == 0)) out |= bit;       // first press, then repeat
        } else g_held[i] = 0;
    }
    return out;
}

bool InitPad() {
    if (scePadInit() != 0) return false;
    OrbisUserServiceInitializeParams p; p.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&p);
    int32_t user = 0;
    if (sceUserServiceGetInitialUser(&user) != 0) return false;
    g_pad = scePadOpen(user, 0, 0, nullptr);
    return g_pad >= 0;
}

}  // namespace

int RunApp();

int main() {
    mkdir("/data/open-patch", 0777);
    Crumb("---- start ----");
    try { return RunApp(); }
    catch (const std::exception& e) { Crumb(std::string("uncaught exception: ") + e.what()); }
    catch (...) { Crumb("uncaught unknown exception"); }
    return 1;
}

int RunApp() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    sceSystemServiceHideSplashScreen();

    Crumb("video init");
    Scene2D scene(kW, kH, 4);
    if (!scene.Init(0xC000000, 2)) { DEBUGLOG << "video init failed"; for (;;) sceKernelUsleep(1000000); }
    Crumb("video ok");
    if (!InitPad()) DEBUGLOG << "controller init failed";

    Crumb("pad init done");
    Renderer renderer(kW, kH);
    bool fonts = renderer.InitFonts(scene.GetFT(), "/app0/assets/fonts/IBMPlexSans-Regular.ttf", "/app0/assets/fonts/IBMPlexSans-SemiBold.ttf");
    if (!fonts) DEBUGLOG << "font load failed";

    Crumb(fonts ? "fonts ok" : "FONTS FAILED");
    MakeDirs(kDataDir);
    Settings settings;
    settings.Load(JoinPath(kDataDir, "settings.json"));
    MakeDirs(settings.downloadDir);

    Crumb("settings loaded");
    Ps4Http http;
    std::string netErr;
    bool netOk = http.Init(&netErr);
    if (!netOk) DEBUGLOG << "network init failed: " << netErr;

    Crumb(netOk ? "network ok" : "network failed: " + netErr);
    RepoManager repos(JoinPath(kDataDir, "repos"), &http, settings.verifyTls);
    repos.Load();

    Crumb("repositories loaded");
    auto makeCfg = [&] {
        DlConfig c; c.downloadDir = settings.downloadDir; c.maxConcurrent = settings.maxConcurrentDownloads;
        c.maxRetries = settings.maxRetries; c.verifyTls = settings.verifyTls; // free-space pre-check is unavailable in this SDK; a full disk is reported when a write fails
        return c;
    };
    DownloadManager downloads(&http, JoinPath(kDataDir, "state"), makeCfg());
    downloads.Load();
    downloads.Start();

    Crumb("downloads loaded");
    History history(JoinPath(kDataDir, "history.json")); history.Load();
    UpdateState updateState; updateState.Load(JoinPath(kDataDir, "update_state.json"));

    std::unique_ptr<IInstalledProvider> provider;
    std::string mockFile = JoinPath(kDataDir, "mock_installed.json");
    if (settings.developerMode && FileExists(mockFile)) provider = MakeMockProvider(mockFile);
    else provider = MakePs4InstalledProvider();
    Crumb("installed provider ready");
    std::unique_ptr<IInstaller> installer = MakePs4Installer();
    { std::string why; bool ok = installer->Available(&why); Crumb(ok ? "installer available" : "installer unavailable: " + why); }

    Services sv;
    sv.repos = &repos; sv.downloads = &downloads; sv.history = &history; sv.updateState = &updateState; sv.settings = &settings;
    sv.installed = provider.get(); sv.installer = installer.get(); sv.http = &http; sv.dataDir = kDataDir;
    sv.settingsChanged = [&] { downloads.SetConfig(makeCfg()); repos.SetVerifyTls(settings.verifyTls); };
    sv.capabilityNote =
        "Open Patch 1.0.0 (OpenOrbis homebrew build).\n"
        "Needs a console running homebrew with file access. Behaviour on each firmware has not been verified.\n"
        + std::string(netOk ? "Network: ready." : "Network: failed to start (" + netErr + ").");

    Crumb("creating UI");
    App app(sv);
    app.Start();
    Crumb("UI started, entering frame loop");

    int frameId = 0;
    while (!app.wantsQuit()) {
        app.OnPress(ReadButtons());
        if (fonts) app.Draw(renderer); else renderer.Clear(RGB(60, 20, 20));
        uint32_t* dst = scene.ActiveBuffer();
        const uint32_t* src = renderer.pixels();
        for (int i = 0; i < kW * kH; i++) dst[i] = 0x80000000u | (src[i] & 0x00FFFFFFu);
        scene.SubmitFlip(frameId);
        scene.FrameWait(frameId);
        scene.FrameBufferSwap();
        frameId++;
        if (frameId == 1 || frameId == 60) Crumb("frame " + std::to_string(frameId) + " presented");
    }
    downloads.Stop();
    return 0;
}
