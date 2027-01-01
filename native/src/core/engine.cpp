#include "pd/engine.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cstdlib>
#include <thread>

namespace pd {
using Clock = std::chrono::steady_clock;

void RateLimiter::consume(long long bytes, const std::atomic<bool>& cancel) {
    const long long r = rate_;
    if (r <= 0) return;
    Clock::time_point until;
    {
        std::lock_guard<std::mutex> lock(m_);
        next_ = std::max(next_, Clock::now()) +
                std::chrono::microseconds(bytes * 1000000 / r);
        until = next_;
    }
    while (!cancel && rate_ > 0 && Clock::now() < until)
        std::this_thread::sleep_for(std::min<Clock::duration>(until - Clock::now(), std::chrono::milliseconds(50)));
}

TransferState TransferControl::snapshot() const {
    std::lock_guard<std::mutex> lock(m);
    TransferState s = meta;
    for (size_t i = 0; i < s.segments.size() && i < live.size(); ++i) s.segments[i].done = *live[i];
    return s;
}

namespace {

struct Easy {
    CURL* h = curl_easy_init();
    ~Easy() {
        if (h) curl_easy_cleanup(h);
    }
};

int abortCb(void* p, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return *static_cast<const std::atomic<bool>*>(p) ? 1 : 0;
}

void configure(CURL* h, const std::string& url, const NetConfig& n, const std::atomic<bool>& cancel) {
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 10L);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "http,https,ftp,ftps");
    curl_easy_setopt(h, CURLOPT_REDIR_PROTOCOLS_STR, "http,https,ftp,ftps");
#endif
    curl_easy_setopt(h, CURLOPT_USERAGENT, n.userAgent.c_str());
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, static_cast<long>(n.connectTimeoutSec));
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, abortCb);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(&cancel));

    if (n.proxyMode == "direct") {
        curl_easy_setopt(h, CURLOPT_PROXY, "");  // also ignores *_proxy env vars
    } else {
        long type = CURLPROXY_HTTP;
        if (n.proxyMode == "socks4") type = CURLPROXY_SOCKS4;
        else if (n.proxyMode == "socks4a") type = CURLPROXY_SOCKS4A;
        else if (n.proxyMode == "socks5") type = CURLPROXY_SOCKS5;
        else if (n.proxyMode == "socks5h") type = CURLPROXY_SOCKS5_HOSTNAME;
        curl_easy_setopt(h, CURLOPT_PROXY, n.proxyHost.c_str());
        curl_easy_setopt(h, CURLOPT_PROXYPORT, static_cast<long>(n.proxyPort));
        curl_easy_setopt(h, CURLOPT_PROXYTYPE, type);
        curl_easy_setopt(h, CURLOPT_NOPROXY, n.proxyBypass.c_str());
        if (!n.proxyUser.empty()) {
            curl_easy_setopt(h, CURLOPT_PROXYUSERNAME, n.proxyUser.c_str());
            curl_easy_setopt(h, CURLOPT_PROXYPASSWORD, n.proxyPassword.c_str());
        }
    }
    // libcurl does not forward these credentials to other hosts on redirect.
    if (!n.siteUser.empty()) {
        curl_easy_setopt(h, CURLOPT_USERNAME, n.siteUser.c_str());
        curl_easy_setopt(h, CURLOPT_PASSWORD, n.sitePassword.c_str());
    }
    if (!n.cookiesFile.empty()) curl_easy_setopt(h, CURLOPT_COOKIEFILE, n.cookiesFile.c_str());
}

std::string headerValue(const std::string& line, const char* name) {
    const size_t len = std::char_traits<char>::length(name);
    if (line.size() <= len || toLower(line.substr(0, len)) != name) return "";
    return trim(line.substr(len));
}

struct ProbeCtx {
    ProbeResult r;
    long long rangeTotal = -1, length = -1;
};

size_t probeHeader(char* data, size_t size, size_t n, void* p) {
    auto* c = static_cast<ProbeCtx*>(p);
    const std::string line(data, size * n);
    if (line.rfind("HTTP/", 0) == 0) {  // new response (redirect chain): reset
        c->r.filename.clear();
        c->r.etag.clear();
        c->r.lastModified.clear();
        c->rangeTotal = c->length = -1;
    }
    std::string v;
    if (!(v = headerValue(line, "content-range:")).empty()) {
        const auto slash = v.find('/');
        if (slash != std::string::npos && v.substr(slash + 1) != "*")
            c->rangeTotal = std::strtoll(v.c_str() + slash + 1, nullptr, 10);
    } else if (!(v = headerValue(line, "content-length:")).empty()) {
        c->length = std::strtoll(v.c_str(), nullptr, 10);
    } else if (!(v = headerValue(line, "etag:")).empty()) {
        c->r.etag = v;
    } else if (!(v = headerValue(line, "last-modified:")).empty()) {
        c->r.lastModified = v;
    } else if (!(v = headerValue(line, "content-disposition:")).empty()) {
        const std::string low = toLower(v);
        auto pos = low.find("filename*=");
        if (pos != std::string::npos) {
            std::string f = v.substr(pos + 10);
            f = f.substr(0, f.find(';'));
            const auto q = f.rfind('\'');
            c->r.filename = percentDecode(q == std::string::npos ? f : f.substr(q + 1));
        } else if ((pos = low.find("filename=")) != std::string::npos) {
            std::string f = v.substr(pos + 9);
            if (!f.empty() && f[0] == '"') f = f.substr(1, f.find('"', 1) - 1);
            else f = f.substr(0, f.find(';'));
            c->r.filename = trim(f);
        }
    }
    return size * n;
}

size_t stopBody(char*, size_t, size_t, void* p) {
    *static_cast<bool*>(p) = true;
    return 0;  // headers are enough
}

struct SegCtx {
    CURL* h;
    FILE* f;
    long long need;  // -1 unknown
    bool expect206;
    std::atomic<long long>* segDone;
    TransferControl* ctl;
    RateLimiter* limiter;
    bool badStatus = false, writeError = false;
};

size_t segWrite(char* data, size_t size, size_t n, void* p) {
    auto* c = static_cast<SegCtx*>(p);
    const size_t bytes = size * n;
    if (c->ctl->cancel) return 0;
    if (c->expect206) {
        long code = 0;
        curl_easy_getinfo(c->h, CURLINFO_RESPONSE_CODE, &code);
        if (code != 206) {
            c->badStatus = true;
            return 0;
        }
    }
    size_t take = bytes;
    if (c->need >= 0) take = static_cast<size_t>(std::min<long long>(static_cast<long long>(bytes), c->need - *c->segDone));
    if (take && std::fwrite(data, 1, take, c->f) != take) {
        c->writeError = true;
        return 0;
    }
    *c->segDone += static_cast<long long>(take);
    c->ctl->done += static_cast<long long>(take);
    c->limiter->consume(static_cast<long long>(take), c->ctl->cancel);
    return take;  // a short count ends the transfer once the segment is full
}

bool runSegment(const std::string& url, const fs::path& part, const Segment& seg, bool ranged, bool http,
                const std::string& validator, std::atomic<long long>& segDone, const NetConfig& net,
                const DownloadOptions& opt, RateLimiter& limiter, TransferControl& ctl, std::string& error) {
    const long long need = seg.end < 0 ? -1 : seg.end - seg.start + 1;
    int failures = 0;
    while (!ctl.cancel) {
        if (need >= 0 && segDone >= need) return true;
        if (!ranged) {  // cannot continue a non-range transfer: start over
            ctl.done -= segDone.load();
            segDone = 0;
        }
        const long long before = segDone;
        FILE* f = openFile(part, "r+b");
        if (!f || !seekTo(f, seg.start + segDone)) {
            if (f) std::fclose(f);
            error = "No se puede escribir el archivo temporal";
            return false;
        }
        std::setvbuf(f, nullptr, _IONBF, 0);  // persisted progress never exceeds what the OS holds

        Easy e;
        SegCtx ctx{e.h, f, need, false, &segDone, &ctl, &limiter};
        configure(e.h, url, net, ctl.cancel);
        curl_easy_setopt(e.h, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(e.h, CURLOPT_WRITEFUNCTION, segWrite);
        curl_easy_setopt(e.h, CURLOPT_WRITEDATA, &ctx);
        curl_slist* headers = nullptr;
        if (ranged) {
            const std::string range = std::to_string(seg.start + segDone) + "-" + std::to_string(seg.end);
            curl_easy_setopt(e.h, CURLOPT_RANGE, range.c_str());
            ctx.expect206 = http;
            if (!validator.empty()) {
                headers = curl_slist_append(headers, ("If-Range: " + validator).c_str());
                curl_easy_setopt(e.h, CURLOPT_HTTPHEADER, headers);
            }
        }
        ++ctl.connections;
        const CURLcode rc = curl_easy_perform(e.h);
        --ctl.connections;
        curl_slist_free_all(headers);
        std::fclose(f);

        if (ctl.cancel) break;
        if (need >= 0 && segDone >= need) return true;
        if (need < 0 && rc == CURLE_OK) return true;
        if (ctx.writeError) {
            error = "Error de escritura (¿disco lleno?)";
            return false;
        }
        if (ctx.badStatus) {
            error = "El servidor no respetó el rango (el archivo remoto cambió); use 'Volver a descargar'";
            return false;
        }
        long code = 0;
        curl_easy_getinfo(e.h, CURLINFO_RESPONSE_CODE, &code);
        if (segDone > before) failures = 0;
        if (++failures > opt.retries) {
            error = std::string(curl_easy_strerror(rc)) + (code ? " (código " + std::to_string(code) + ")" : "");
            return false;
        }
        for (int i = 0; i < opt.retryDelaySec * 20 && !ctl.cancel; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    error = "cancelled";
    return false;
}
}  // namespace

ProbeResult probe(const std::string& url, const NetConfig& net, const std::atomic<bool>& cancel) {
    Url u;
    ProbeCtx ctx;
    if (!parseUrl(url, u)) {
        ctx.r.error = "URL no válida (solo http, https, ftp, ftps)";
        return ctx.r;
    }
    const bool http = u.scheme[0] == 'h';
    Easy e;
    bool bodyStopped = false;
    configure(e.h, url, net, cancel);
    curl_easy_setopt(e.h, CURLOPT_HEADERFUNCTION, probeHeader);
    curl_easy_setopt(e.h, CURLOPT_HEADERDATA, &ctx);
    curl_easy_setopt(e.h, CURLOPT_WRITEFUNCTION, stopBody);
    curl_easy_setopt(e.h, CURLOPT_WRITEDATA, &bodyStopped);
    if (http) curl_easy_setopt(e.h, CURLOPT_RANGE, "0-0");
    else curl_easy_setopt(e.h, CURLOPT_NOBODY, 1L);

    const CURLcode rc = curl_easy_perform(e.h);
    long code = 0;
    curl_easy_getinfo(e.h, CURLINFO_RESPONSE_CODE, &code);
    if (rc != CURLE_OK && !(rc == CURLE_WRITE_ERROR && bodyStopped)) {
        ctx.r.error = curl_easy_strerror(rc);
        return ctx.r;
    }
    if (http && code == 416) {  // empty file
        ctx.r.size = 0;
    } else if (http && code >= 400) {
        ctx.r.error = "El servidor respondió " + std::to_string(code);
        return ctx.r;
    } else if (http) {
        ctx.r.ranges = code == 206 && ctx.rangeTotal >= 0;
        ctx.r.size = ctx.r.ranges ? ctx.rangeTotal : (code == 200 ? ctx.length : -1);
    } else {
        curl_off_t len = -1;
        curl_easy_getinfo(e.h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
        ctx.r.size = len;
        ctx.r.ranges = len > 0;
    }
    char* s = nullptr;
    curl_easy_getinfo(e.h, CURLINFO_EFFECTIVE_URL, &s);
    ctx.r.effectiveUrl = s ? s : url;
    s = nullptr;
    curl_easy_getinfo(e.h, CURLINFO_CONTENT_TYPE, &s);
    ctx.r.contentType = s ? toLower(s) : "";
    if (ctx.r.filename.empty()) {
        Url eff;
        if (parseUrl(ctx.r.effectiveUrl, eff)) ctx.r.filename = percentDecode(eff.path.substr(eff.path.rfind('/') + 1));
    }
    ctx.r.filename = sanitizeFilename(ctx.r.filename);
    ctx.r.ok = true;
    return ctx.r;
}

bool download(const std::string& url, const fs::path& part, const TransferState& previous,
              const NetConfig& net, const DownloadOptions& opt, RateLimiter& limiter,
              TransferControl& ctl, std::string& error) {
    const ProbeResult info = probe(url, net, ctl.cancel);
    if (ctl.cancel) {
        error = "cancelled";
        return false;
    }
    if (!info.ok) {
        error = info.error;
        return false;
    }
    Url u;
    parseUrl(url, u);
    const bool http = u.scheme[0] == 'h';
    std::error_code ec;

    TransferState st = previous;
    const bool sameFile = !st.segments.empty() && info.ranges && st.total == info.size && st.etag == info.etag &&
                          st.lastModified == info.lastModified && fs::exists(part, ec);
    if (!sameFile) {
        st = TransferState{info.size, info.etag, info.lastModified, {}};
        if (info.ranges && info.size > 0) {
            const long long count = std::max<long long>(
                1, std::min<long long>(opt.maxConnections, info.size / std::max<long long>(1, opt.minSegmentBytes)));
            const long long chunk = info.size / count;
            for (long long i = 0; i < count; ++i)
                st.segments.push_back({i * chunk, i == count - 1 ? info.size - 1 : (i + 1) * chunk - 1, 0});
        } else {
            st.segments.push_back({0, info.size > 0 ? info.size - 1 : -1, 0});
        }
        fs::create_directories(part.parent_path(), ec);
        FILE* f = openFile(part, "wb");
        if (!f) {
            error = "No se puede crear el archivo temporal";
            return false;
        }
        std::fclose(f);
        if (info.size > 0 && info.ranges) {
            fs::resize_file(part, static_cast<uintmax_t>(info.size), ec);
            if (ec) {
                error = "No hay espacio suficiente: " + ec.message();
                return false;
            }
        }
    }

    long long already = 0;
    {
        std::lock_guard<std::mutex> lock(ctl.m);
        ctl.meta = st;
        ctl.live.clear();
        for (const auto& s : st.segments) {
            ctl.live.push_back(std::make_shared<std::atomic<long long>>(s.done));
            already += s.done;
        }
    }
    ctl.done = already;
    ctl.total = st.total;
    ctl.resumable = info.ranges;
    if (st.total == 0) return true;

    // Weak ETags are not valid in If-Range.
    const std::string validator = !http ? "" : (!info.etag.empty() && info.etag.rfind("W/", 0) != 0 ? info.etag : info.lastModified);
    std::vector<std::thread> threads;
    std::mutex errorMutex;
    std::atomic<bool> ok{true};
    for (size_t i = 0; i < st.segments.size(); ++i) {
        threads.emplace_back([&, i] {
            std::string err;
            if (!runSegment(url, part, st.segments[i], info.ranges, http, validator, *ctl.live[i], net, opt,
                            limiter, ctl, err)) {
                ok = false;
                std::lock_guard<std::mutex> lock(errorMutex);
                if (error.empty() && err != "cancelled") error = err;
            }
        });
    }
    for (auto& t : threads) t.join();
    if (!ok && !ctl.cancel && info.ranges && st.segments.size() > 1) {
        ok = true;
        error.clear();
        for (size_t i = 0; i < st.segments.size() && ok; ++i)
            ok = runSegment(url, part, st.segments[i], true, http, validator, *ctl.live[i], net, opt, limiter, ctl, error);
    }
    if (ctl.cancel) {
        error = "cancelled";
        return false;
    }
    return ok;
}

bool fetchSmall(const std::string& url, const NetConfig& net, size_t maxBytes, std::string& body,
                std::string& contentType, std::string& error, const std::atomic<bool>* external) {
    const std::atomic<bool> never{false};
    const std::atomic<bool>& cancel = external ? *external : never;
    Easy e;
    struct Buf {
        std::string* out;
        size_t max;
    } buf{&body, maxBytes};
    configure(e.h, url, net, cancel);
    curl_easy_setopt(e.h, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(e.h, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(e.h, CURLOPT_WRITEDATA, &buf);
    curl_easy_setopt(e.h, CURLOPT_WRITEFUNCTION, +[](char* d, size_t s, size_t n, void* p) -> size_t {
        auto* b = static_cast<Buf*>(p);
        if (b->out->size() + s * n > b->max) return 0;
        b->out->append(d, s * n);
        return s * n;
    });
    const CURLcode rc = curl_easy_perform(e.h);
    if (rc != CURLE_OK) {
        error = curl_easy_strerror(rc);
        return false;
    }
    char* s = nullptr;
    curl_easy_getinfo(e.h, CURLINFO_CONTENT_TYPE, &s);
    contentType = s ? s : "";
    return true;
}
}  // namespace pd
