#include "pd/controller.hpp"

#include <algorithm>
#include <stdexcept>

namespace pd {
using nlohmann::json;

struct Controller::Task {
    TransferControl ctl;  // ctl.cancel stops both engines
    MediaProgress media;
    std::thread thread;
    std::atomic<bool> finished{false};
    bool ok = false;
    std::string error;
    fs::path finalPath;
    long long lastDone = -1;
};

namespace {
const char* kSecretMask = "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2";

std::string S(const json& j, const char* k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : ""; }
long long N(const json& j, const char* k, long long fallback = 0) {
    return j.contains(k) && j[k].is_number() ? j[k].get<long long>() : fallback;
}
bool B(const json& j, const char* k) { return j.contains(k) && j[k].is_boolean() && j[k].get<bool>(); }
bool isActive(const std::string& s) { return s == "downloading" || s == "processing"; }
bool isPending(const std::string& s) { return s == "waiting" || isActive(s); }

json transferToJson(const TransferState& t) {
    json segments = json::array();
    for (const auto& s : t.segments) segments.push_back({s.start, s.end, s.done});
    return {{"total", t.total}, {"etag", t.etag}, {"lastModified", t.lastModified}, {"segments", segments}};
}
TransferState transferFromJson(const json& j) {
    TransferState t;
    if (!j.is_object()) return t;
    t.total = N(j, "total", -1);
    t.etag = S(j, "etag");
    t.lastModified = S(j, "lastModified");
    for (const auto& s : j.value("segments", json::array()))
        t.segments.push_back({s[0].get<long long>(), s[1].get<long long>(), s[2].get<long long>()});
    return t;
}
}  // namespace

Controller::Controller(Host& host, fs::path dataDir, fs::path appDir, std::string downloads, Sink send)
    : host_(host), dataDir_(std::move(dataDir)), appDir_(std::move(appDir)), send_(std::move(send)),
      profile_(dataDir_ / "profile.json") {
    const json defaults = defaultSettings(downloads, fromPath(dataDir_ / "temp"));
    const json stored = loadJson(dataDir_ / "settings.json");
    settings_ = mergeSettings(defaults, stored.is_object() ? stored : json::object());
    limiter_.setRate(N(settings_["connection"], "speedLimitKBs") * 1024);

    const json list = loadJson(dataDir_ / "downloads.json");
    if (list.is_array()) {
        for (const auto& d : list) {
            if (!d.is_object() || !d.contains("id")) continue;
            Job job;
            job.d = d;
            if (isPending(S(d, "status"))) job.d["status"] = "paused";
            job.d["speed"] = 0;
            job.d["eta"] = -1;
            jobs_.push_back(std::move(job));
        }
    }
}

Controller::~Controller() { shutdown(); }

void Controller::shutdown() {
    closing_ = true;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        for (auto& j : jobs_)
            if (j.task) {
                if (isActive(S(j.d, "status"))) j.d["status"] = "paused";
                j.task->ctl.cancel = true;
            }
    }
    for (auto& w : workers_)
        if (w.thread.joinable()) w.thread.join();
    workers_.clear();
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    bool hadTasks = false;
    for (auto& j : jobs_)
        if (j.task) {
            if (j.task->thread.joinable()) j.task->thread.join();
            reap(j);
            hadTasks = true;
        }
    if (hadTasks || unsaved_) persist();
    if (dialed_) host_.hangup();
    dialed_ = false;
}

// ---------------------------------------------------------------- IPC plumbing
void Controller::reply(long long id, const json& result) {
    send_(json{{"v", 1}, {"id", id}, {"ok", true}, {"result", result}}.dump(-1, ' ', false, json::error_handler_t::replace));
}
void Controller::fail(long long id, const std::string& message) {
    const std::string code = message == "already_registered" || message == "not_registered" ? message : "error";
    send_(json{{"v", 1}, {"id", id}, {"ok", false}, {"error", {{"code", code}, {"message", message}}}}
              .dump(-1, ' ', false, json::error_handler_t::replace));
}
void Controller::event(const std::string& name, const json& data) {
    send_(json{{"v", 1}, {"event", name}, {"data", data}}.dump(-1, ' ', false, json::error_handler_t::replace));
}

void Controller::runAsync(long long id, std::function<json()> fn) {
    auto finished = std::make_shared<std::atomic<bool>>(false);
    workers_.push_back({std::thread([this, id, fn = std::move(fn), finished] {
                            try {
                                reply(id, fn());
                            } catch (const std::exception& e) {
                                fail(id, e.what());
                            }
                            *finished = true;
                        }),
                        finished});
}

void Controller::handle(const std::string& message) {
    const json m = json::parse(message, nullptr, false);
    if (!m.is_object() || !m.contains("id") || !m["id"].is_number_integer()) return;
    const long long id = m["id"].get<long long>();
    const std::string method = S(m, "method");
    const json p = m.contains("params") && m["params"].is_object() ? m["params"] : json::object();
    try {
        if (N(m, "v") != 1) throw std::runtime_error("Versión de IPC no compatible");
        if (method != "app.bootstrap" && method != "profile.register" && !profile_.registered())
            throw std::runtime_error("not_registered");

        // Slow calls run off the UI thread.
        if (method == "jobs.inspect") return runAsync(id, [this, url = S(p, "url")] { return inspect(url); });
        if (method == "tools.status") {
            const json c = settings()["connection"];
            const Tools t = resolveTools(appDir_, S(c, "ytDlpPath"), S(c, "ffmpegPath"));
            return runAsync(id, [this, t] { return toolStatus(t, &closing_); });
        }
        if (method == "proxy.test") {
            json s = settings();
            json proxy = p.value("proxy", json::object());
            if (proxy.contains("password"))
                proxy["password"] = keepSecret(S(proxy, "password"), S(s["proxy"], "password"));
            s = mergeSettings(s, {{"proxy", proxy}});
            return runAsync(id, [this, s] {
                const std::string url = S(s["proxy"], "testUrl");
                std::string body, type, error;
                const long long t0 = nowMs();
                if (!fetchSmall(url, netFor(url, s), 4 * 1024 * 1024, body, type, error, &closing_))
                    throw std::runtime_error("Falló la conexión: " + error);
                return json{{"ms", nowMs() - t0}, {"bytes", body.size()}};
            });
        }
        if (method == "dialup.connect" || method == "dialup.disconnect") {
            const bool connect = method == "dialup.connect";
            return runAsync(id, [this, connect, entry = S(p, "entry")] {
                if (connect) {
                    const std::string err = host_.dial(entry);
                    if (!err.empty()) throw std::runtime_error(err);
                } else {
                    host_.hangup();
                }
                return json{{"connected", connect}};
            });
        }
        if (method == "queue.start") {
            const json net = settings()["network"];
            if (B(net, "dialupEnabled") && !S(net, "dialupEntry").empty()) {
                return runAsync(id, [this, entry = S(net, "dialupEntry")] {
                    const std::string err = host_.dial(entry);
                    if (!err.empty()) throw std::runtime_error("No se pudo marcar: " + err);
                    std::lock_guard<std::recursive_mutex> lock(mutex_);
                    dialed_ = true;
                    setQueueRunning(true);
                    return json{{"queueRunning", queueRunning_}};
                });
            }
        }
        reply(id, dispatch(method, p));
    } catch (const std::exception& e) {
        fail(id, e.what());
    }
}

json Controller::dispatch(const std::string& method, const json& p) {
    // These open modal dialogs or shell windows: never hold the lock across them.
    if (method == "dialog.pickFolder") return {{"path", host_.pickFolder(S(p, "current"))}};
    if (method == "dialog.pickFile") return {{"path", host_.pickFile()}};
    if (method == "settings.save") return saveSettings(p.value("settings", json::object()));
    if (method == "net.adapters") return {{"dialup", host_.dialupEntries()}, {"tunnels", host_.tunnelAdapters()}};
    if (method == "jobs.open" || method == "jobs.reveal") {
        std::string path;
        {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            for (const auto& j : jobs_)
                if (S(j.d, "id") == S(p, "id")) path = S(j.d, "path");
        }
        std::error_code ec;
        if (path.empty() || !fs::exists(toPath(path), ec)) {
            if (method == "jobs.open") throw std::runtime_error("El archivo todavía no existe o fue movido");
            path = fromPath(toPath(S(settings()["save"], "baseDir")));
            if (!host_.openPath(path)) throw std::runtime_error("No se pudo abrir la carpeta");
        } else if (!(method == "jobs.open" ? host_.openPath(path) : host_.revealPath(path))) {
            throw std::runtime_error("Windows no pudo abrir el archivo");
        }
        return json::object();
    }

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (method == "app.bootstrap") {
        const bool reg = profile_.registered();
        json r = {{"registered", reg},
                  {"profile", reg ? profile_.profile() : json(nullptr)},
                  {"host", {{"native", true}, {"version", "1.0.0"}, {"backdropMode", host_.backdropMode()}}},
                  {"settings", publicSettings()},
                  {"state", stateJson()}};
        return r;
    }
    if (method == "profile.register") return {{"profile", profile_.registerUser(S(p, "username"))}};

    auto forIds = [&](const std::function<void(Job&)>& fn) {
        const json ids = p.value("ids", json::array());
        for (auto& j : jobs_)
            if (!j.removed && std::find(ids.begin(), ids.end(), j.d["id"]) != ids.end()) fn(j);
    };

    if (method == "jobs.add") {
        add(p);
    } else if (method == "jobs.resume") {
        forIds([](Job& j) {
            const std::string s = S(j.d, "status");
            if (!isActive(s) && s != "completed") j.d["status"] = "waiting";
        });
    } else if (method == "jobs.pause") {
        forIds([&](Job& j) {
            if (isPending(S(j.d, "status"))) interrupt(j, "paused");
        });
    } else if (method == "jobs.stop") {
        forIds([&](Job& j) {
            const std::string s = S(j.d, "status");
            if (isPending(s) || s == "paused") interrupt(j, "stopped");
        });
    } else if (method == "jobs.stopAll") {
        queueRunning_ = false;
        for (auto& j : jobs_)
            if (isPending(S(j.d, "status"))) interrupt(j, "stopped");
    } else if (method == "jobs.delete" || method == "jobs.deleteCompleted") {
        const bool files = B(p, "deleteFiles");
        auto mark = [&](Job& j) {
            j.removed = true;
            j.removeFiles = files;
            if (j.task) j.task->ctl.cancel = true;
            else cleanup(j);
        };
        if (method == "jobs.delete") forIds(mark);
        else
            for (auto& j : jobs_)
                if (S(j.d, "status") == "completed") mark(j);
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const Job& j) { return j.removed && !j.task; }),
                    jobs_.end());
    } else if (method == "jobs.setQueue") {
        const long long q = std::max<long long>(0, std::min<long long>(2, N(p, "queue")));
        forIds([&](Job& j) {
            j.d["queue"] = q;
            if (queueRunning_ && q > 0 && S(j.d, "status") == "stopped") j.d["status"] = "waiting";
        });
    } else if (method == "jobs.redownload") {
        forIds([&](Job& j) {
            if (j.task || isPending(S(j.d, "status"))) return;
            cleanup(j);
            j.d["transfer"] = json::object();
            j.d["done"] = 0;
            j.d["path"] = "";
            j.d["error"] = "";
            j.d["status"] = "waiting";
        });
    } else if (method == "queue.start") {
        setQueueRunning(true);
    } else if (method == "queue.stop") {
        setQueueRunning(false);
    } else {
        throw std::runtime_error("Método desconocido: " + method);
    }
    persist();
    emitState();
    return {{"queueRunning", queueRunning_}};
}

// ---------------------------------------------------------------- settings
json Controller::settings() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return settings_;
}

bool Controller::queueRunning() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return queueRunning_;
}

int Controller::activeCount() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return static_cast<int>(std::count_if(jobs_.begin(), jobs_.end(), [](const Job& j) { return j.task != nullptr; }));
}

json Controller::publicSettings() const {
    json s = settings_;
    auto mask = [](json& o) {
        if (!S(o, "password").empty()) o["password"] = kSecretMask;
    };
    mask(s["proxy"]);
    for (auto& site : s["network"]["sites"]) mask(site);
    return s;
}

// Returns the protected form: unchanged if the UI sent the mask back.
std::string Controller::keepSecret(const std::string& incoming, const std::string& stored) const {
    if (incoming == kSecretMask) return stored;
    return incoming.empty() ? "" : host_.protect(incoming);
}

json Controller::saveSettings(const json& incoming) {
    json next;
    {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        json patch = incoming;
        if (patch.contains("proxy") && patch["proxy"].contains("password"))
            patch["proxy"]["password"] = keepSecret(S(patch["proxy"], "password"), S(settings_["proxy"], "password"));
        if (patch.contains("network") && patch["network"].contains("sites")) {
            for (auto& site : patch["network"]["sites"]) {
                std::string old;
                for (const auto& o : settings_["network"]["sites"])
                    if (S(o, "host") == toLower(trim(S(site, "host"))) && S(o, "username") == S(site, "username"))
                        old = S(o, "password");
                site["password"] = keepSecret(S(site, "password"), old);
            }
        }
        next = mergeSettings(settings_, patch);
        for (const char* dir : {"baseDir", "tempDir"}) {
            const fs::path d = toPath(S(next["save"], dir));
            std::error_code ec;
            if (!d.is_absolute()) throw std::runtime_error("Las carpetas deben ser rutas absolutas");
            fs::create_directories(d, ec);
            if (ec) throw std::runtime_error("No se puede crear la carpeta: " + fromPath(d));
        }
        saveJson(dataDir_ / "settings.json", next);
        settings_ = next;
        limiter_.setRate(N(settings_["connection"], "speedLimitKBs") * 1024);
        dirty_ = true;
        lastAdapterCheck_ = 0;
    }
    const auto warnings = host_.applySettings(next);
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return {{"settings", publicSettings()}, {"warnings", warnings}, {"backdropMode", host_.backdropMode()}};
}

NetConfig Controller::netFor(const std::string& url, const json& s) const {
    NetConfig n;
    const json& p = s["proxy"];
    const json& c = s["connection"];
    n.userAgent = S(c, "userAgent");
    n.connectTimeoutSec = static_cast<int>(N(c, "connectTimeoutSec", 20));
    n.proxyMode = S(p, "mode");
    if (n.proxyMode == "system") {
        const ProxyEndpoint e = host_.systemProxy(url);
        n.proxyMode = e.mode;
        n.proxyHost = e.host;
        n.proxyPort = e.port;
    } else if (n.proxyMode != "direct") {
        n.proxyHost = S(p, "host");
        n.proxyPort = static_cast<int>(N(p, "port"));
        n.proxyUser = S(p, "username");
        n.proxyPassword = host_.unprotect(S(p, "password"));
        if (n.proxyHost.empty()) throw std::runtime_error("Falta el servidor proxy en Opciones > Proxy / SOCKS");
    }
    n.proxyBypass = S(p, "bypass");
    Url u;
    if (parseUrl(url, u)) {
        for (const auto& site : s["network"]["sites"]) {
            if (!hostMatches(u.host, S(site, "host"))) continue;
            n.siteUser = S(site, "username");
            n.sitePassword = host_.unprotect(S(site, "password"));
            n.cookiesFile = S(site, "cookiesFile");
            break;
        }
    }
    return n;
}

// ---------------------------------------------------------------- jobs
std::string Controller::classify(const std::string& filename) const {
    const std::string ext = extensionOf(filename);
    for (const char* cat : {"compressed", "documents", "music", "programs", "video"}) {
        const auto words = splitWords(S(settings_["fileTypes"], cat));
        if (std::find(words.begin(), words.end(), ext) != words.end()) return cat;
    }
    return "general";
}

fs::path Controller::categoryDir(const std::string& category) const {
    const json& save = settings_["save"];
    const fs::path base = toPath(S(save, "baseDir"));
    const std::string folder = S(save["folders"], category.c_str());
    if (folder.empty()) return base;
    const fs::path f = toPath(folder);
    return f.is_absolute() ? f : base / f;
}

json Controller::inspect(const std::string& url) {
    Url u;
    if (!parseUrl(url, u)) throw std::runtime_error("Pegue una URL completa http, https o ftp");
    const json s = settings();
    const NetConfig net = netFor(url, s);
    const Tools tools = resolveTools(appDir_, S(s["connection"], "ytDlpPath"), S(s["connection"], "ffmpegPath"));

    bool media = false;
    for (const auto& h : splitWords(S(s["fileTypes"], "mediaHosts"))) media = media || hostMatches(u.host, h);

    json direct;
    if (!media) {
        const ProbeResult r = probe(url, net, closing_);
        if (!r.ok) throw std::runtime_error(r.error);
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        direct = {{"kind", "direct"}, {"url", url}, {"filename", r.filename}, {"size", r.size},
                  {"resumable", r.ranges}, {"category", classify(r.filename)}, {"warning", ""}};
        if (r.contentType.rfind("text/html", 0) != 0) return direct;
    }

    json info;
    std::string error;
    if (!inspectMedia(tools, url, net, info, error, &closing_)) {
        if (media) throw std::runtime_error(error);
        direct["warning"] = "La URL devuelve una página web, no un archivo. yt-dlp: " + error;
        return direct;
    }
    info["url"] = url;
    const std::string thumb = S(info, "thumbnail");
    info["thumbnail"] = "";
    std::string body, type, err;
    Url t;
    // Fetched here (not by the WebView) so it goes through the configured proxy.
    if (parseUrl(thumb, t) && fetchSmall(thumb, net, 3 * 1024 * 1024, body, type, err, &closing_) && type.rfind("image/", 0) == 0)
        info["thumbnail"] = "data:" + type + ";base64," + base64(body);
    return info;
}

void Controller::add(const json& p) {
    const std::string url = S(p, "url");
    Url u;
    if (!parseUrl(url, u)) throw std::runtime_error("URL no válida");
    const bool media = S(p, "kind") == "media";
    const std::string mode = S(p, "mode") == "audio" ? "audio" : "video";
    const std::string name = sanitizeFilename(S(p, "filename").empty() ? u.path.substr(u.path.rfind('/') + 1)
                                                                        : S(p, "filename"));
    std::string category = S(p, "category");
    if (category.empty() || !settings_["save"]["folders"].contains(category))
        category = media ? (mode == "audio" ? "music" : "video") : classify(name);

    const std::string id = randomId();
    const bool now = B(p, "startNow");
    const long long queue = std::max<long long>(0, std::min<long long>(2, N(p, "queue")));
    Job job;
    job.d = {{"id", id}, {"url", url}, {"name", name}, {"kind", media ? "media" : "direct"}, {"mode", mode},
             {"height", N(p, "height", 1080)}, {"container", S(p, "container")}, {"audioFormat", S(p, "audioFormat")},
             {"category", category}, {"queue", queue},
             {"status", now || (queueRunning_ && queue > 0) ? "waiting" : "stopped"},
             {"size", N(p, "size", -1)}, {"done", 0}, {"speed", 0}, {"eta", -1}, {"createdAt", nowMs()},
             {"detail", ""}, {"error", ""}, {"path", ""}, {"transfer", json::object()},
             {"workDir", fromPath(toPath(S(settings_["save"], "tempDir")) / ("job-" + id))}};
    jobs_.insert(jobs_.begin(), std::move(job));
}

void Controller::start(Job& job) {
    auto task = std::make_shared<Task>();
    const json d = job.d;
    const json c = settings_["connection"];
    const json s = settings_;
    const fs::path workDir = toPath(S(d, "workDir"));
    const fs::path destDir = categoryDir(S(d, "category"));
    const bool overwrite = S(settings_["save"], "conflict") == "overwrite";
    const long long rate = limiter_.rate() / std::max(1, activeCount() + 1);
    const TransferState previous = transferFromJson(d.value("transfer", json::object()));
    task->ctl.done = N(d, "done");
    task->ctl.total = N(d, "size", -1);
    job.d["status"] = "downloading";
    job.d["error"] = "";

    Task* t = task.get();
    task->thread = std::thread([this, t, d, c, s, workDir, destDir, overwrite, rate, previous] {
        try {
            const std::string url = S(d, "url");
            const NetConfig net = netFor(url, s);
            if (S(d, "kind") == "media") {
                MediaRequest r;
                r.url = url;
                r.mode = S(d, "mode");
                r.container = S(d, "container");
                r.audioFormat = S(d, "audioFormat");
                r.height = static_cast<int>(N(d, "height", 1080));
                r.workDir = workDir;
                fs::path out;
                const Tools tools = resolveTools(appDir_, S(c, "ytDlpPath"), S(c, "ffmpegPath"));
                if (downloadMedia(tools, r, net, rate, t->media, t->ctl.cancel, out, t->error)) {
                    t->finalPath = moveFile(out, destDir / out.filename(), overwrite);
                    t->ok = true;
                }
            } else {
                DownloadOptions o;
                o.maxConnections = static_cast<int>(N(c, "maxConnections", 8));
                o.minSegmentBytes = N(c, "minSegmentKB", 1024) * 1024;
                o.retries = static_cast<int>(N(c, "retries", 3));
                o.retryDelaySec = static_cast<int>(N(c, "retryDelaySec", 3));
                const fs::path part = workDir / toPath(S(d, "name") + ".part");
                if (download(url, part, previous, net, o, limiter_, t->ctl, t->error)) {
                    t->finalPath = moveFile(part, destDir / toPath(S(d, "name")), overwrite);
                    t->ok = true;
                }
            }
            if (t->ok) {
                std::error_code ec;
                fs::remove_all(workDir, ec);
            }
        } catch (const std::exception& e) {
            t->ok = false;
            t->error = e.what();
        }
        t->finished = true;
    });
    job.task = task;
}

// Copies the task's live numbers into the job and, once finished, settles its status.
void Controller::reap(Job& job) {
    Task& t = *job.task;
    const bool finished = t.finished;
    if (finished && t.thread.joinable()) t.thread.join();
    if (S(job.d, "kind") == "media") {
        if (t.media.total > 0) job.d["size"] = t.media.total.load();
        if (t.media.done > 0) job.d["done"] = t.media.done.load();
    } else {
        const TransferState state = t.ctl.snapshot();
        if (!state.segments.empty()) {
            job.d["transfer"] = transferToJson(state);
            job.d["done"] = t.ctl.done.load();
            job.d["size"] = state.total;
            job.d["resumable"] = t.ctl.resumable.load();
        }
    }
    if (!finished) return;
    job.d["speed"] = 0;
    job.d["eta"] = -1;
    job.d["detail"] = "";
    if (t.ok) {
        std::error_code ec;
        const auto size = fs::file_size(t.finalPath, ec);
        if (!ec) job.d["size"] = job.d["done"] = static_cast<long long>(size);
        job.d["status"] = "completed";
        job.d["path"] = fromPath(t.finalPath);
        job.d["name"] = fromPath(t.finalPath.filename());
#ifdef _WIN32
        // Mark-of-the-Web keeps SmartScreen / Office protected view active for downloaded files.
        if (FILE* mark = openFile(fs::path(t.finalPath.native() + L":Zone.Identifier"), "wb")) {
            std::fputs("[ZoneTransfer]\r\nZoneId=3\r\n", mark);
            std::fclose(mark);
        }
#endif
        if (!job.removed && B(settings_["general"], "notifyOnComplete"))
            host_.notify("Descarga completa", S(job.d, "name"));
    } else if (!t.ctl.cancel) {
        job.d["status"] = "error";
        job.d["error"] = t.error;
    }
    job.task.reset();
    if (job.removed) cleanup(job);
    dirty_ = unsaved_ = true;
}

void Controller::interrupt(Job& job, const char* status) {
    job.d["status"] = status;
    job.d["speed"] = 0;
    job.d["eta"] = -1;
    job.d["detail"] = "";
    if (job.task) job.task->ctl.cancel = true;
}

void Controller::cleanup(Job& job) {
    std::error_code ec;
    const fs::path work = toPath(S(job.d, "workDir"));
    // Only ever remove our own job-<id> folder.
    if (fromPath(work.filename()) == "job-" + S(job.d, "id")) fs::remove_all(work, ec);
    if (job.removed && job.removeFiles && !S(job.d, "path").empty()) {
        const fs::path file = toPath(S(job.d, "path"));
        if (fs::is_regular_file(file, ec)) fs::remove(file, ec);
    }
}

void Controller::setQueueRunning(bool run) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    queueRunning_ = run;
    for (auto& j : jobs_) {
        if (j.removed || N(j.d, "queue") == 0) continue;
        const std::string s = S(j.d, "status");
        if (run && (s == "paused" || s == "stopped" || s == "error")) j.d["status"] = "waiting";
        if (!run && isPending(s)) interrupt(j, "paused");
    }
    dirty_ = unsaved_ = true;
}

void Controller::tick() {
    for (auto it = workers_.begin(); it != workers_.end();) {
        if (*it->finished) {
            it->thread.join();
            it = workers_.erase(it);
        } else {
            ++it;
        }
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const long long now = nowMs();
    const double seconds = lastTick_ ? std::max(0.05, (now - lastTick_) / 1000.0) : 0.5;
    lastTick_ = now;

    const std::string required = S(settings_["network"], "requiredAdapter");
    if (required.empty()) {
        blocked_ = false;
    } else if (now - lastAdapterCheck_ > 2000) {
        lastAdapterCheck_ = now;
        bool up = false;
        for (const auto& a : host_.tunnelAdapters()) up = up || (S(a, "name") == required && B(a, "up"));
        if (blocked_ != !up) {
            blocked_ = !up;
            dirty_ = true;
            if (blocked_) event("notice", {{"level", "warn"}, {"message", "Adaptador '" + required + "' desconectado: descargas en espera"}});
        }
    }

    for (auto& j : jobs_) {
        if (!j.task) continue;
        if (blocked_ && isActive(S(j.d, "status"))) interrupt(j, "waiting");
        Task& t = *j.task;
        reap(j);
        if (!j.task || !isActive(S(j.d, "status"))) continue;
        long long speed = 0, eta = -1;
        if (S(j.d, "kind") == "media") {
            speed = t.media.speed;
            eta = t.media.eta;
            j.d["status"] = t.media.processing ? "processing" : "downloading";
            j.d["detail"] = t.media.processing ? "ffmpeg: uniendo / convirtiendo" : "yt-dlp";
        } else {
            const long long done = t.ctl.done;
            if (t.lastDone >= 0) {
                const long long instant = static_cast<long long>(std::max<long long>(0, done - t.lastDone) / seconds);
                speed = (N(j.d, "speed") + instant * 2) / 3;
            }
            t.lastDone = done;
            if (speed > 0 && N(j.d, "size", -1) > 0) eta = (N(j.d, "size") - done) / speed;
            j.d["detail"] = std::to_string(t.ctl.connections.load()) + " conexiones activas";
        }
        j.d["speed"] = speed;
        j.d["eta"] = eta;
    }
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(), [](const Job& j) { return j.removed && !j.task; }),
                jobs_.end());

    // Schedule: manual starts first, then Q1, then Q2; oldest first.
    if (!blocked_) {
        std::vector<Job*> waiting;
        for (auto& j : jobs_)
            if (!j.removed && !j.task && S(j.d, "status") == "waiting") waiting.push_back(&j);
        std::sort(waiting.begin(), waiting.end(), [](const Job* a, const Job* b) {
            if (N(a->d, "queue") != N(b->d, "queue")) return N(a->d, "queue") < N(b->d, "queue");
            return N(a->d, "createdAt") < N(b->d, "createdAt");
        });
        int active = activeCount();
        for (Job* j : waiting) {
            if (active >= N(settings_["connection"], "maxConcurrent", 3)) break;
            start(*j);
            ++active;
            dirty_ = unsaved_ = true;
        }
    }

    if (queueRunning_ && std::none_of(jobs_.begin(), jobs_.end(), [](const Job& j) {
            return N(j.d, "queue") > 0 && (j.task || isPending(S(j.d, "status")));
        })) {
        queueRunning_ = false;
        dirty_ = true;
        if (dialed_ && B(settings_["network"], "dialupHangup")) {
            host_.hangup();
            dialed_ = false;
        }
    }

    const bool active = activeCount() > 0;
    if ((unsaved_ || active) && now - lastPersist_ > 2000) persist();
    if (dirty_ || active) emitState();
}

void Controller::persist() {
    json list = json::array();
    for (const auto& j : jobs_)
        if (!j.removed) list.push_back(j.d);
    try {
        saveJson(dataDir_ / "downloads.json", list);
        unsaved_ = false;
    } catch (const std::exception& e) {
        event("notice", {{"level", "error"}, {"message", e.what()}});
    }
    lastPersist_ = nowMs();
}

json Controller::stateJson() {
    json list = json::array();
    long long speed = 0;
    for (const auto& j : jobs_) {
        if (j.removed) continue;
        json v = j.d;
        v.erase("transfer");
        v.erase("workDir");
        speed += N(j.d, "speed");
        list.push_back(v);
    }
    std::error_code ec;
    fs::path dir = toPath(S(settings_["save"], "baseDir"));
    while (!dir.empty() && !fs::exists(dir, ec) && dir != dir.parent_path()) dir = dir.parent_path();
    const auto space = fs::space(dir, ec);
    return {{"jobs", list},
            {"queueRunning", queueRunning_},
            {"stats", {{"speed", speed}, {"freeBytes", ec ? -1 : static_cast<long long>(space.available)},
                       {"blocked", blocked_}}}};
}

void Controller::emitState() {
    event("state", stateJson());
    dirty_ = false;
}
}  // namespace pd
