// Download engine. Knows nothing about the UI. Thread-safe; progress is read via Snapshot().
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include "../core/thread.h"
#include <vector>

#include "http_client.h"
#include "pkg_check.h"

namespace op {

enum class DlState { Queued, Downloading, Paused, Verifying, Completed, Failed, Cancelled };
enum class VerifyResult { NotChecked, NoChecksum, Verified, Mismatch };

const char* DlStateName(DlState s);

struct DownloadSpec {
    std::string titleId, gameTitle, version, filename, sha256, requiredBaseVersion;
    std::vector<std::string> urls;      // primary first, then mirrors
    int64_t size = -1;                  // declared size, -1 unknown
};

struct DlTask {
    int id = 0;
    DownloadSpec spec;
    DlState state = DlState::Queued;
    int64_t done = 0, total = -1;
    double speedBps = 0;
    int64_t etaSec = -1;
    std::string error;
    std::string note;                   // non-fatal information, e.g. "Server ignored resume, restarted"
    int urlIndex = 0;
    int attempt = 0;
    VerifyResult verify = VerifyResult::NotChecked;
    PkgCheck pkg = PkgCheck::NotChecked;
    std::string pkgMessage, destPath;
    int64_t addedAt = 0, finishedAt = 0;
};

struct DlConfig {
    std::string downloadDir;
    int maxConcurrent = 2;              // 1..4
    int maxRetries = 3;                 // transient retries per URL before moving to the next mirror
    int retryBaseDelayMs = 2000;        // doubled each retry
    bool verifyTls = true;
    std::function<int64_t(const std::string& dir)> freeSpace;   // optional; returns bytes or -1 when unknown
};

class DownloadManager {
public:
    DownloadManager(IHttpClient* http, const std::string& stateDir, const DlConfig& cfg);
    ~DownloadManager();

    void Load();                                  // restores the persistent queue; unfinished items come back Paused
    void Start();                                 // launches worker threads
    void Stop();                                  // pauses running transfers, joins threads

    int Add(const DownloadSpec& spec, std::string* err);    // returns task id or -1
    bool Pause(int id);
    bool Resume(int id);
    bool Cancel(int id);                           // deletes the partial file and keeps a Cancelled entry
    bool Retry(int id);
    bool Remove(int id);                           // forget a finished/failed/cancelled entry (keeps completed files)
    bool DeleteFile(int id);                       // forget a Completed entry and delete its file

    std::vector<DlTask> Snapshot() const;
    bool Get(int id, DlTask* out) const;
    int ActiveCount() const;
    void SetConfig(const DlConfig& cfg);

private:
    struct Ctl { std::atomic<int> req{0}; };       // 0 none, 1 pause, 2 cancel
    struct Entry { DlTask t; std::shared_ptr<Ctl> ctl = std::make_shared<Ctl>(); };

    void Worker();
    void Run(int id);
    bool Attempt(int id, const std::string& url, int64_t* resumeFrom, HttpResponse* resp, std::shared_ptr<Ctl> ctl, const DlConfig& cfg);
    bool SleepInterruptible(int ms, const std::shared_ptr<Ctl>& ctl);
    void Finish(int id, DlState st, const std::string& err);
    void Save();
    Entry* Find(int id);
    const Entry* Find(int id) const;
    std::string PartPath(const DlTask& t) const;

    IHttpClient* http_;
    std::string stateDir_;
    DlConfig cfg_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<Entry> entries_;
    std::vector<Thread> workers_;
    bool stop_ = false;
    int nextId_ = 1;
    int64_t lastSave_ = 0;
};

}  // namespace op
