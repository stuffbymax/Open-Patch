#include "download_manager.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

#include "../core/json.h"
#include "../core/sha256.h"
#include "../core/util.h"

namespace op {

using Clock = std::chrono::steady_clock;

const char* DlStateName(DlState s) {
    switch (s) {
        case DlState::Queued: return "Queued";
        case DlState::Downloading: return "Downloading";
        case DlState::Paused: return "Paused";
        case DlState::Verifying: return "Verifying";
        case DlState::Completed: return "Completed";
        case DlState::Failed: return "Failed";
        case DlState::Cancelled: return "Cancelled";
    }
    return "?";
}

static DlState StateFromName(const std::string& s) {
    for (DlState st : {DlState::Queued, DlState::Downloading, DlState::Paused, DlState::Verifying, DlState::Completed, DlState::Failed, DlState::Cancelled})
        if (s == DlStateName(st)) return st;
    return DlState::Failed;
}

DownloadManager::DownloadManager(IHttpClient* http, const std::string& stateDir, const DlConfig& cfg)
    : http_(http), stateDir_(stateDir), cfg_(cfg) {
    cfg_.maxConcurrent = std::max(1, std::min(4, cfg_.maxConcurrent));
}

DownloadManager::~DownloadManager() { Stop(); }

std::string DownloadManager::PartPath(const DlTask& t) const { return t.destPath + ".part"; }

DownloadManager::Entry* DownloadManager::Find(int id) {
    for (auto& e : entries_) if (e.t.id == id) return &e;
    return nullptr;
}
const DownloadManager::Entry* DownloadManager::Find(int id) const {
    for (auto& e : entries_) if (e.t.id == id) return &e;
    return nullptr;
}

// ---------- persistence ----------
void DownloadManager::Save() {      // caller holds mu_
    Json arr = Json::MakeArray();
    for (auto& e : entries_) {
        const DlTask& t = e.t;
        Json o = Json::MakeObject(), urls = Json::MakeArray();
        for (auto& u : t.spec.urls) urls.Push(Json::MakeString(u));
        o.Set("id", Json::MakeInt(t.id)).Set("title_id", Json::MakeString(t.spec.titleId)).Set("game_title", Json::MakeString(t.spec.gameTitle))
         .Set("version", Json::MakeString(t.spec.version)).Set("filename", Json::MakeString(t.spec.filename))
         .Set("sha256", Json::MakeString(t.spec.sha256)).Set("required_base", Json::MakeString(t.spec.requiredBaseVersion))
         .Set("urls", urls).Set("size", Json::MakeInt(t.spec.size)).Set("state", Json::MakeString(DlStateName(t.state)))
         .Set("done", Json::MakeInt(t.done)).Set("total", Json::MakeInt(t.total)).Set("error", Json::MakeString(t.error))
         .Set("note", Json::MakeString(t.note)).Set("url_index", Json::MakeInt(t.urlIndex))
         .Set("verify", Json::MakeInt((int)t.verify)).Set("pkg", Json::MakeInt((int)t.pkg)).Set("pkg_message", Json::MakeString(t.pkgMessage))
         .Set("dest", Json::MakeString(t.destPath)).Set("added", Json::MakeInt(t.addedAt)).Set("finished", Json::MakeInt(t.finishedAt));
        arr.Push(o);
    }
    Json root = Json::MakeObject();
    root.Set("next_id", Json::MakeInt(nextId_)).Set("downloads", arr);
    MakeDirs(stateDir_);
    WriteFileAtomic(JoinPath(stateDir_, "downloads.json"), root.Dump(true));
    lastSave_ = NowSeconds();
}

void DownloadManager::Load() {
    std::lock_guard<std::mutex> lk(mu_);
    entries_.clear();
    std::string text, err; Json j;
    if (!ReadFile(JoinPath(stateDir_, "downloads.json"), &text) || !Json::Parse(text, j, err)) return;
    nextId_ = std::max<int>(1, (int)j["next_id"].Int(1));
    for (auto& o : j["downloads"].Items()) {
        Entry e; DlTask& t = e.t;
        t.id = (int)o["id"].Int();
        t.spec.titleId = o["title_id"].Str(); t.spec.gameTitle = SanitizeText(o["game_title"].Str(), 200);
        t.spec.version = o["version"].Str(); t.spec.filename = o["filename"].Str();
        t.spec.sha256 = o["sha256"].Str(); t.spec.requiredBaseVersion = o["required_base"].Str();
        for (auto& u : o["urls"].Items()) t.spec.urls.push_back(u.Str());
        t.spec.size = o["size"].Int(-1);
        // The persisted file is local but still re-validated before it is used for any path or URL.
        if (!IsValidTitleId(t.spec.titleId) || !IsSafeFilename(t.spec.filename) || t.spec.urls.empty() || t.id <= 0) continue;
        t.state = StateFromName(o["state"].Str());
        t.done = o["done"].Int(); t.total = o["total"].Int(-1); t.error = o["error"].Str(); t.note = o["note"].Str();
        t.urlIndex = (int)o["url_index"].Int();
        t.verify = (VerifyResult)o["verify"].Int(); t.pkg = (PkgCheck)o["pkg"].Int(); t.pkgMessage = o["pkg_message"].Str();
        t.destPath = JoinPath(JoinPath(cfg_.downloadDir, t.spec.titleId), t.spec.filename);
        t.addedAt = o["added"].Int(); t.finishedAt = o["finished"].Int();
        if (t.state == DlState::Completed) {
            if (!FileExists(t.destPath)) continue;                 // file was removed outside the app
        } else if (t.state == DlState::Queued || t.state == DlState::Downloading || t.state == DlState::Verifying) {
            t.state = DlState::Paused;                             // never auto-resume network activity at startup
            t.note = "Paused when Open Patch closed. Choose Resume to continue.";
        }
        if (t.state != DlState::Completed) { int64_t ps = FileSize(PartPath(t)); t.done = ps > 0 ? ps : 0; }
        entries_.push_back(std::move(e));
        nextId_ = std::max(nextId_, t.id + 1);
    }
}

// ---------- public control ----------
int DownloadManager::Add(const DownloadSpec& spec, std::string* err) {
    if (!IsValidTitleId(spec.titleId)) { *err = "Invalid title ID"; return -1; }
    if (!IsSafeFilename(spec.filename)) { *err = "Unsafe or invalid file name"; return -1; }
    if (!IsValidVersion(spec.version)) { *err = "Invalid version"; return -1; }
    if (!spec.sha256.empty() && !IsValidSha256(spec.sha256)) { *err = "Invalid checksum"; return -1; }
    if (spec.urls.empty()) { *err = "No download link"; return -1; }
    for (auto& u : spec.urls) { std::string e; if (!ParseUrl(u, nullptr, &e)) { *err = e; return -1; } }
    std::lock_guard<std::mutex> lk(mu_);
    if (cfg_.downloadDir.empty()) { *err = "No download folder is configured"; return -1; }
    for (auto& e : entries_) {
        const DlTask& t = e.t;
        bool live = t.state != DlState::Failed && t.state != DlState::Cancelled;
        if (live && t.spec.titleId == spec.titleId && t.spec.version == spec.version) { *err = "This update is already in the download list"; return -1; }
    }
    Entry e; DlTask& t = e.t;
    t.id = nextId_++; t.spec = spec;
    for (auto& c : t.spec.sha256) c = (char)tolower((unsigned char)c);
    t.total = spec.size; t.addedAt = NowSeconds();
    t.destPath = JoinPath(JoinPath(cfg_.downloadDir, spec.titleId), spec.filename);
    t.state = DlState::Queued;
    entries_.push_back(std::move(e));
    Save();
    cv_.notify_all();
    return t.id;
}

bool DownloadManager::Pause(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id); if (!e) return false;
    if (e->t.state == DlState::Queued) { e->t.state = DlState::Paused; e->t.speedBps = 0; Save(); return true; }
    if (e->t.state == DlState::Downloading) { e->ctl->req = 1; return true; }
    return false;
}

bool DownloadManager::Resume(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id);
    if (!e || e->t.state != DlState::Paused) return false;
    e->t.state = DlState::Queued; e->t.note.clear(); e->ctl->req = 0; Save();
    cv_.notify_all();
    return true;
}

bool DownloadManager::Cancel(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id); if (!e) return false;
    DlState s = e->t.state;
    if (s == DlState::Downloading || s == DlState::Verifying) { e->ctl->req = 2; return true; }
    if (s == DlState::Completed || s == DlState::Cancelled) return false;
    RemoveFile(PartPath(e->t));
    e->t.state = DlState::Cancelled; e->t.done = 0; e->t.speedBps = 0; e->t.error.clear();
    Save();
    return true;
}

bool DownloadManager::Retry(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id);
    if (!e || (e->t.state != DlState::Failed && e->t.state != DlState::Cancelled)) return false;
    e->t.state = DlState::Queued; e->t.error.clear(); e->t.note.clear(); e->t.attempt = 0; e->t.urlIndex = 0;
    e->t.verify = VerifyResult::NotChecked; e->t.pkg = PkgCheck::NotChecked; e->ctl->req = 0;
    int64_t ps = FileSize(PartPath(e->t)); e->t.done = ps > 0 ? ps : 0;
    Save(); cv_.notify_all();
    return true;
}

bool DownloadManager::Remove(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id); if (!e) return false;
    DlState s = e->t.state;
    if (s == DlState::Downloading || s == DlState::Verifying || s == DlState::Queued) return false;
    if (s != DlState::Completed) RemoveFile(PartPath(e->t));
    entries_.erase(entries_.begin() + (e - &entries_[0]));
    Save();
    return true;
}

bool DownloadManager::DeleteFile(int id) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id);
    if (!e || e->t.state != DlState::Completed) return false;
    RemoveFile(e->t.destPath);
    entries_.erase(entries_.begin() + (e - &entries_[0]));
    Save();
    return true;
}

std::vector<DlTask> DownloadManager::Snapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<DlTask> v;
    for (auto& e : entries_) v.push_back(e.t);
    return v;
}

bool DownloadManager::Get(int id, DlTask* out) const {
    std::lock_guard<std::mutex> lk(mu_);
    const Entry* e = Find(id);
    if (!e) return false;
    *out = e->t; return true;
}

int DownloadManager::ActiveCount() const {
    std::lock_guard<std::mutex> lk(mu_);
    int n = 0;
    for (auto& e : entries_) if (e.t.state == DlState::Downloading || e.t.state == DlState::Verifying) n++;
    return n;
}

void DownloadManager::SetConfig(const DlConfig& c) {
    std::lock_guard<std::mutex> lk(mu_);
    cfg_ = c; cfg_.maxConcurrent = std::max(1, std::min(4, c.maxConcurrent));
    cv_.notify_all();
}

// ---------- workers ----------
void DownloadManager::Start() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!workers_.empty()) return;
    stop_ = false;
    for (int i = 0; i < 4; i++) workers_.emplace_back([this] { Worker(); });
}

void DownloadManager::Stop() {
    std::vector<Thread> w;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (workers_.empty()) return;
        stop_ = true;
        for (auto& e : entries_) if (e.t.state == DlState::Downloading || e.t.state == DlState::Verifying) e.ctl->req = 1;
        w.swap(workers_);
        cv_.notify_all();
    }
    for (auto& t : w) if (t.joinable()) t.join();
    std::lock_guard<std::mutex> lk(mu_);
    Save();
}

void DownloadManager::Worker() {
    std::unique_lock<std::mutex> lk(mu_);
    for (;;) {
        int pick = -1;
        cv_.wait(lk, [&] {
            if (stop_) return true;
            int active = 0;
            for (auto& e : entries_) if (e.t.state == DlState::Downloading || e.t.state == DlState::Verifying) active++;
            if (active >= cfg_.maxConcurrent) return false;
            for (auto& e : entries_) if (e.t.state == DlState::Queued) { pick = e.t.id; return true; }
            return false;
        });
        if (stop_) return;
        Entry* e = Find(pick);
        if (!e) continue;
        e->t.state = DlState::Downloading;       // claim before unlocking so no other worker takes it
        e->ctl->req = 0; e->t.error.clear();
        lk.unlock();
        Run(pick);
        lk.lock();
        cv_.notify_all();
    }
}

bool DownloadManager::SleepInterruptible(int ms, const std::shared_ptr<Ctl>& ctl) {
    for (int waited = 0; waited < ms; waited += 25) {
        if (ctl->req.load()) return false;
        { std::lock_guard<std::mutex> lk(mu_); if (stop_) return false; }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return true;
}

void DownloadManager::Finish(int id, DlState st, const std::string& err) {
    std::lock_guard<std::mutex> lk(mu_);
    Entry* e = Find(id); if (!e) return;
    e->t.state = st; e->t.error = err; e->t.speedBps = 0; e->t.etaSec = -1;
    if (st == DlState::Completed || st == DlState::Failed || st == DlState::Cancelled) e->t.finishedAt = NowSeconds();
    Save();
}

// One transfer attempt against one URL. Appends to the .part file. Returns true when the body arrived completely.
bool DownloadManager::Attempt(int id, const std::string& url, int64_t* resumeFrom, HttpResponse* respOut, std::shared_ptr<Ctl> ctl, const DlConfig& cfg) {
    std::string part, declaredErr;
    int64_t declared = -1;
    { std::lock_guard<std::mutex> lk(mu_); Entry* e = Find(id); part = PartPath(e->t); declared = e->t.spec.size; }
    FILE* fp = nullptr;
    int64_t written = 0, total = -1;
    auto t0 = Clock::now(), lastTick = t0;
    int64_t lastBytes = 0;
    bool badSize = false;

    HttpRequest rq;
    rq.url = url; rq.rangeStart = *resumeFrom; rq.verifyTls = cfg.verifyTls;
    rq.onHeaders = [&](const HttpResponse& r) {
        int64_t base;
        if (r.status == 206) { base = *resumeFrom; fp = fopen(part.c_str(), "ab"); }
        else if (r.status == 200) {
            base = 0; fp = fopen(part.c_str(), "wb");
            if (*resumeFrom > 0) { std::lock_guard<std::mutex> lk(mu_); if (Entry* e = Find(id)) e->t.note = "The server does not support resuming, so the download restarted."; }
        } else return false;
        if (!fp) return false;
        setvbuf(fp, nullptr, _IOFBF, 256 * 1024);
        written = base;
        total = r.totalLength >= 0 ? r.totalLength : (r.contentLength >= 0 ? base + r.contentLength : -1);
        if (declared >= 0 && total >= 0 && declared != total) { badSize = true; declaredErr = "Size mismatch: server reports " + FormatBytes(total) + " but the repository says " + FormatBytes(declared); return false; }
        std::lock_guard<std::mutex> lk(mu_);
        if (Entry* e = Find(id)) { e->t.total = total >= 0 ? total : declared; e->t.done = base; }
        lastBytes = base;
        return true;
    };
    ByteSink sink = [&](const uint8_t* d, size_t n) {
        if (ctl->req.load() || !fp) return false;
        if (fwrite(d, 1, n, fp) != n) return false;
        written += (int64_t)n;
        auto now = Clock::now();
        double dt = std::chrono::duration<double>(now - lastTick).count();
        if (dt >= 0.5) {
            double inst = (written - lastBytes) / dt;
            std::lock_guard<std::mutex> lk(mu_);
            if (Entry* e = Find(id)) {
                e->t.speedBps = e->t.speedBps <= 0 ? inst : e->t.speedBps * 0.7 + inst * 0.3;
                e->t.done = written;
                int64_t tot = e->t.total;
                e->t.etaSec = (tot > 0 && e->t.speedBps > 1) ? (int64_t)((tot - written) / e->t.speedBps) : -1;
            }
            lastTick = now; lastBytes = written;
        } else {
            std::lock_guard<std::mutex> lk(mu_);
            if (Entry* e = Find(id)) e->t.done = written;
        }
        return true;
    };

    HttpResponse resp = http_->Get(rq, sink);
    bool writeFailed = false;
    if (fp) { writeFailed = fflush(fp) != 0; fclose(fp); }
    int64_t ps = FileSize(part); *resumeFrom = ps > 0 ? ps : 0;
    if (badSize) { resp.error = declaredErr; resp.transient = false; resp.status = resp.status ? resp.status : 200; }
    else if (fp && !ctl->req.load() && resp.error.empty() && (resp.status == 200 || resp.status == 206)) {
        if (writeFailed || (total >= 0 && written != total)) { resp.error = writeFailed ? "Could not write to the download folder (disk full?)" : "The connection ended before the file was complete"; resp.transient = !writeFailed; }
    } else if (!fp && resp.error.empty() && (resp.status == 200 || resp.status == 206)) {
        resp.error = "Could not create the download file. Check the download folder."; resp.transient = false;
    } else if (resp.error.empty() && resp.status != 200 && resp.status != 206) {
        resp.error = DescribeHttpStatus(resp.status);
        resp.transient = resp.transient || resp.status == 408 || resp.status == 429 || resp.status >= 500 || resp.status == 0;
    }
    *respOut = resp;
    return resp.error.empty() && (resp.status == 200 || resp.status == 206) && !ctl->req.load();
}

void DownloadManager::Run(int id) {
    DlConfig cfg; std::shared_ptr<Ctl> ctl; DlTask t;
    { std::lock_guard<std::mutex> lk(mu_); Entry* e = Find(id); if (!e) return; cfg = cfg_; ctl = e->ctl; t = e->t; }
    const std::string part = PartPath(t);
    std::string dir = t.destPath.substr(0, t.destPath.rfind('/'));
    auto handleControl = [&]() -> bool {          // returns true if the task was paused/cancelled and Run must exit
        int r = ctl->req.load();
        { std::lock_guard<std::mutex> lk(mu_); if (stop_ && r == 0) r = 1; }
        if (r == 1) { Finish(id, DlState::Paused, ""); return true; }
        if (r == 2) { RemoveFile(part); { std::lock_guard<std::mutex> lk(mu_); if (Entry* e = Find(id)) e->t.done = 0; } Finish(id, DlState::Cancelled, ""); return true; }
        return false;
    };
    if (!MakeDirs(dir)) { Finish(id, DlState::Failed, "Cannot create the download folder: " + dir); return; }

    int64_t resume = FileSize(part); if (resume < 0) resume = 0;
    if (t.spec.size >= 0 && resume > t.spec.size) { RemoveFile(part); resume = 0; }
    if (cfg.freeSpace && t.spec.size > 0) {
        int64_t freeB = cfg.freeSpace(dir);
        if (freeB >= 0 && freeB < t.spec.size - resume) { Finish(id, DlState::Failed, "Not enough free space: need " + FormatBytes(t.spec.size - resume) + ", have " + FormatBytes(freeB)); return; }
    }

    const int n = (int)t.spec.urls.size();
    std::vector<bool> dead(n, false);
    int urlIdx = t.urlIndex % n, tries = 0;
    bool restarted416 = false;
    std::string lastErr;

    for (;;) {
        if (handleControl()) return;
        int alive = 0; for (bool d : dead) if (!d) alive++;
        if (!alive) { Finish(id, DlState::Failed, lastErr.empty() ? "All download links failed" : lastErr); return; }
        while (dead[urlIdx]) urlIdx = (urlIdx + 1) % n;
        { std::lock_guard<std::mutex> lk(mu_); if (Entry* e = Find(id)) { e->t.urlIndex = urlIdx; e->t.attempt = tries; } }

        HttpResponse resp;
        bool ok = Attempt(id, t.spec.urls[urlIdx], &resume, &resp, ctl, cfg);
        if (handleControl()) return;

        if (!ok) {
            lastErr = resp.error;
            if (n > 1) lastErr += " (link " + std::to_string(urlIdx + 1) + " of " + std::to_string(n) + ")";
            if (resp.status == 416 && resume > 0 && !restarted416) { RemoveFile(part); resume = 0; restarted416 = true; continue; }
            if (resp.transient) {
                if (++tries > cfg.maxRetries) { dead[urlIdx] = true; tries = 0; resume = 0; RemoveFile(part); urlIdx = (urlIdx + 1) % n; continue; }
                int delay = cfg.retryBaseDelayMs << (tries - 1);
                { std::lock_guard<std::mutex> lk(mu_); if (Entry* e = Find(id)) e->t.note = "Retrying in " + std::to_string(delay / 1000) + "s: " + resp.error; }
                if (!SleepInterruptible(delay, ctl)) continue;       // loop head handles pause/cancel
                continue;
            }
            dead[urlIdx] = true; tries = 0; RemoveFile(part); resume = 0; urlIdx = (urlIdx + 1) % n;
            continue;
        }

        // ---- verify ----
        { std::lock_guard<std::mutex> lk(mu_); if (Entry* e = Find(id)) { e->t.state = DlState::Verifying; if (e->t.note.rfind("Retrying", 0) == 0) e->t.note.clear(); e->t.speedBps = 0; } }
        bool bad = false; std::string why;
        VerifyResult vr = VerifyResult::NoChecksum;
        if (!t.spec.sha256.empty()) {
            std::string err;
            std::string got = Sha256::HexOfFile(part, &err, [](void* c) { return ((Ctl*)c)->req.load() != 0; }, ctl.get());
            if (handleControl()) return;
            if (got.empty()) { bad = true; why = "Could not read the file to verify it"; }
            else if (got != t.spec.sha256) { bad = true; vr = VerifyResult::Mismatch; why = "Checksum mismatch: the file does not match the repository's SHA-256 (expected " + t.spec.sha256.substr(0, 12) + "..., got " + got.substr(0, 12) + "...)"; }
            else vr = VerifyResult::Verified;
        }
        PkgInfo pi;
        if (!bad) {
            pi = InspectPackage(part, t.spec.titleId);
            if (pi.result == PkgCheck::NotAPackage || pi.result == PkgCheck::WrongTitle) { bad = true; why = pi.message; }
        }
        if (bad) {                                   // try the next mirror before giving up
            lastErr = why;
            { std::lock_guard<std::mutex> lk(mu_); if (Entry* e = Find(id)) { e->t.verify = vr; e->t.pkg = pi.result; e->t.pkgMessage = pi.message; e->t.state = DlState::Downloading; } }
            dead[urlIdx] = true; tries = 0; RemoveFile(part); resume = 0; urlIdx = (urlIdx + 1) % n;
            continue;
        }
        RemoveFile(t.destPath);
        if (!RenameFile(part, t.destPath)) { Finish(id, DlState::Failed, "Could not move the finished file into place"); return; }
        int64_t sz = FileSize(t.destPath);
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (Entry* e = Find(id)) { e->t.done = e->t.total = sz; e->t.verify = vr; e->t.pkg = pi.result; e->t.pkgMessage = pi.message; if (e->t.note.rfind("Retrying", 0) == 0) e->t.note.clear(); }
        }
        Finish(id, DlState::Completed, "");
        return;
    }
}

}  // namespace op
