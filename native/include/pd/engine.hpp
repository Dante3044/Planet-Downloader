#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "pd/util.hpp"

// libcurl transfer layer: probing, multi-segment byte ranges, resume, rate limiting.
namespace pd {

struct NetConfig {
    std::string proxyMode = "direct";  // direct|http|socks4|socks4a|socks5|socks5h
    std::string proxyHost;
    int proxyPort = 0;
    std::string proxyUser, proxyPassword, proxyBypass;
    std::string userAgent = "PlanetDownloader/1.0";
    int connectTimeoutSec = 20;
    std::string siteUser, sitePassword, cookiesFile;
};

// Token bucket shared by every connection. rate 0 = unlimited.
class RateLimiter {
public:
    void setRate(long long bytesPerSec) { rate_ = bytesPerSec; }
    long long rate() const { return rate_; }
    void consume(long long bytes, const std::atomic<bool>& cancel);

private:
    std::atomic<long long> rate_{0};
    std::mutex m_;
    std::chrono::steady_clock::time_point next_{};
};

struct ProbeResult {
    bool ok = false;
    std::string error, filename, etag, lastModified, effectiveUrl, contentType;
    long long size = -1;
    bool ranges = false;
};
ProbeResult probe(const std::string& url, const NetConfig& net, const std::atomic<bool>& cancel);

struct Segment {
    long long start = 0, end = -1, done = 0;  // end inclusive, -1 = unknown length
};
struct TransferState {
    long long total = -1;
    std::string etag, lastModified;
    std::vector<Segment> segments;
};

// Shared between the download thread and the observer.
struct TransferControl {
    std::atomic<bool> cancel{false};
    std::atomic<long long> done{0}, total{-1};
    std::atomic<int> connections{0};
    std::atomic<bool> resumable{false};
    TransferState snapshot() const;

    mutable std::mutex m;
    TransferState meta;  // segments[i].done is refreshed from `live`
    std::vector<std::shared_ptr<std::atomic<long long>>> live;
};

struct DownloadOptions {
    int maxConnections = 8;
    long long minSegmentBytes = 1 << 20;
    int retries = 3;
    int retryDelaySec = 3;
};

// Blocking. Writes into `part`; `previous` enables resume. False + error on failure/cancel.
bool download(const std::string& url, const fs::path& part, const TransferState& previous,
              const NetConfig& net, const DownloadOptions& opt, RateLimiter& limiter,
              TransferControl& ctl, std::string& error);

// Small in-memory GET (thumbnails, proxy test).
bool fetchSmall(const std::string& url, const NetConfig& net, size_t maxBytes, std::string& body,
                std::string& contentType, std::string& error, const std::atomic<bool>* cancel = nullptr);
}  // namespace pd
