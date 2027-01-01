#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "pd/engine.hpp"
#include "pd/host.hpp"
#include "pd/media.hpp"
#include "pd/store.hpp"

// Owns settings, profile, job list and queue. Speaks the JSON IPC contract in docs/IPC.md.
namespace pd {
class Controller {
public:
    // `send` must be thread-safe: slow requests reply from worker threads.
    using Sink = std::function<void(const std::string&)>;
    Controller(Host& host, fs::path dataDir, fs::path appDir, std::string downloadsDir, Sink send);
    ~Controller();

    void handle(const std::string& message);  // call from the UI thread
    void tick();                              // call every ~500 ms from the UI thread
    void setQueueRunning(bool run);           // also used by the tray menu
    bool registered() const { return profile_.registered(); }
    bool queueRunning() const;
    int activeCount() const;
    nlohmann::json settings() const;  // secrets still protected
    void shutdown();

private:
    struct Task;
    struct Job {
        nlohmann::json d;
        std::shared_ptr<Task> task;
        bool removed = false, removeFiles = false;
    };
    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> finished;
    };

    nlohmann::json dispatch(const std::string& method, const nlohmann::json& p);
    void runAsync(long long id, std::function<nlohmann::json()> fn);
    void reply(long long id, const nlohmann::json& result);
    void fail(long long id, const std::string& message);
    void event(const std::string& name, const nlohmann::json& data);
    void emitState();

    nlohmann::json inspect(const std::string& url);
    nlohmann::json saveSettings(const nlohmann::json& incoming);
    nlohmann::json publicSettings() const;
    nlohmann::json stateJson();
    std::string keepSecret(const std::string& incoming, const std::string& stored) const;
    NetConfig netFor(const std::string& url, const nlohmann::json& settings) const;

    void add(const nlohmann::json& p);
    void start(Job& job);
    void reap(Job& job);
    void interrupt(Job& job, const char* status);
    void cleanup(Job& job);
    void persist();
    fs::path categoryDir(const std::string& category) const;
    std::string classify(const std::string& filename) const;

    Host& host_;
    fs::path dataDir_, appDir_;
    Sink send_;
    ProfileStore profile_;
    nlohmann::json settings_;
    std::vector<Job> jobs_;
    std::vector<Worker> workers_;
    RateLimiter limiter_;
    mutable std::recursive_mutex mutex_;
    std::atomic<bool> closing_{false};
    bool queueRunning_ = false, dialed_ = false, blocked_ = false, dirty_ = true, unsaved_ = false;
    long long lastTick_ = 0, lastPersist_ = 0, lastAdapterCheck_ = 0;
};
}  // namespace pd
