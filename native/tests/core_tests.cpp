#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>

#include <curl/curl.h>

#include "pd/controller.hpp"
#include "pd/process.hpp"

using namespace pd;
using nlohmann::json;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++failures;                                                          \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond << std::endl;    \
        }                                                                        \
    } while (0)

struct FakeHost : Host {
    std::vector<std::string> applySettings(const json&) override { return {}; }
    std::string backdropMode() override { return "opaque"; }
    std::string protect(const std::string& s) override { return "enc:" + s; }
    std::string unprotect(const std::string& s) override { return s.rfind("enc:", 0) == 0 ? s.substr(4) : s; }
    std::string pickFolder(const std::string&) override { return ""; }
    std::string pickFile() override { return ""; }
    bool openPath(const std::string&) override { return true; }
    bool revealPath(const std::string&) override { return true; }
    ProxyEndpoint systemProxy(const std::string&) override { return {}; }
    std::vector<std::string> dialupEntries() override { return {}; }
    std::string dial(const std::string&) override { return ""; }
    void hangup() override {}
    json tunnelAdapters() override { return json::array(); }
    void notify(const std::string&, const std::string&) override {}
};

static std::string env(const char* k) { return std::getenv(k) ? std::getenv(k) : ""; }
static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

int main() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    const fs::path root = fs::temp_directory_path() / ("pd-test-" + randomId());
    fs::create_directories(root);
    const std::string base = "http://127.0.0.1:" + env("PD_HTTP");
    const std::string expected = slurp(toPath(env("PD_EXPECTED")));
    CHECK(expected.size() > 1000000);

    // util
    CHECK(sanitizeFilename("../../a<b>.zip") == "_.._a_b_.zip");
    CHECK(sanitizeFilename("CON.txt") == "_CON.txt");
    CHECK(base64("Man") == "TWFu" && base64("Ma") == "TWE=" && base64("M") == "TQ==");
    Url u;
    CHECK(!parseUrl("file:///etc/passwd", u) && !parseUrl("--exec=x", u));
    CHECK(parseUrl("https://user@WWW.YouTube.com:443/watch?v=1", u) && hostMatches(u.host, "youtube.com"));
    CHECK(!hostMatches("notyoutube.com", "youtube.com"));

    NetConfig net;
    std::atomic<bool> never{false};
    DownloadOptions opt;
    opt.maxConnections = 8;
    opt.minSegmentBytes = 128 * 1024;
    opt.retries = 1;
    opt.retryDelaySec = 0;
    auto fetch = [&](const std::string& url, const NetConfig& n, const std::string& name) {
        RateLimiter lim;
        TransferControl ctl;
        std::string err;
        const bool ok = download(url, root / name, {}, n, opt, lim, ctl, err);
        if (!ok) std::cerr << name << ": " << err << std::endl;
        return ok && slurp(root / name) == expected;
    };

    // probe, segmented, non-range, auth, SOCKS5, FTP
    ProbeResult p = probe(base + "/named", net, never);
    CHECK(p.ok && p.ranges && p.size == static_cast<long long>(expected.size()));
    CHECK(p.filename == "_.._evil name.zip");
    CHECK(!probe(base + "/missing", net, never).ok);
    CHECK(fetch(base + "/file.bin", net, "seg.bin"));
    CHECK(fetch(base + "/noranges.bin", net, "plain.bin"));
    NetConfig auth = net;
    auth.siteUser = "ana";
    auth.sitePassword = "s3cret";
    CHECK(fetch(base + "/auth.bin", auth, "auth.bin"));
    CHECK(!probe(base + "/auth.bin", net, never).ok);
    NetConfig socks = net;
    socks.proxyMode = "socks5h";
    socks.proxyHost = "127.0.0.1";
    socks.proxyPort = std::stoi(env("PD_SOCKS"));
    socks.proxyUser = "u";
    socks.proxyPassword = "p";
    CHECK(fetch(base + "/file.bin", socks, "socks.bin"));
    socks.proxyPassword = "wrong";
    CHECK(!probe(base + "/file.bin", socks, never).ok);
    if (env("PD_FTP") != "0") CHECK(fetch("ftp://127.0.0.1:" + env("PD_FTP") + "/file.bin", net, "ftp.bin"));

    // rate limit + cancel + resume
    {
        RateLimiter lim;
        lim.setRate(1024 * 1024);
        TransferControl ctl;
        std::string err;
        std::thread stopper([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1200));
            ctl.cancel = true;
        });
        CHECK(!download(base + "/file.bin", root / "res.bin", {}, net, opt, lim, ctl, err));
        stopper.join();
        const TransferState saved = ctl.snapshot();
        const long long partial = ctl.done;
        CHECK(err == "cancelled" && partial > 300000 && partial < 2200000);
        RateLimiter fast;
        TransferControl again;
        CHECK(download(base + "/file.bin", root / "res.bin", saved, net, opt, fast, again, err));
        CHECK(slurp(root / "res.bin") == expected);
    }

    // settings merge / clamps
    {
        const json d = defaultSettings("/d", "/t");
        const json m = mergeSettings(d, {{"connection", {{"maxConnections", 999}}}, {"proxy", {{"mode", "bogus"}}},
                                         {"junk", 1}, {"general", {{"closeToTray", "yes"}}}});
        CHECK(m["connection"]["maxConnections"] == 32 && m["proxy"]["mode"] == "direct");
        CHECK(!m.contains("junk") && m["general"]["closeToTray"] == true);
    }

    // controller: registration guard, queue, IPC, persistence
    {
        FakeHost host;
        std::vector<json> out;
        std::mutex om;
        const fs::path data = root / "data";
        const std::string dl = fromPath(root / "Downloads");
        auto make = [&] {
            return std::make_unique<Controller>(host, data, root, dl, [&](const std::string& s) {
                std::lock_guard<std::mutex> l(om);
                out.push_back(json::parse(s));
            });
        };
        int next = 0;
        auto call = [&](Controller& c, const std::string& method, json params) {
            const int id = ++next;
            c.handle(json{{"v", 1}, {"id", id}, {"method", method}, {"params", params}}.dump());
            for (int i = 0; i < 400; ++i) {
                {
                    std::lock_guard<std::mutex> l(om);
                    for (auto& m : out)
                        if (m.value("id", -1) == id) return m;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            return json{{"ok", false}};
        };
        auto jobs = [&](Controller& c) { return call(c, "app.bootstrap", json::object())["result"]["state"]["jobs"]; };
        auto pump = [&](Controller& c, const std::string& status, size_t count) {
            for (int i = 0; i < 300; ++i) {
                c.tick();
                size_t n = 0;
                for (auto& j : jobs(c)) n += j["status"] == status;
                if (n >= count) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
            std::cerr << "state: " << jobs(c).dump() << std::endl;
            return false;
        };

        auto c = make();
        CHECK(call(*c, "jobs.add", {{"url", base + "/file.bin"}})["error"]["code"] == "not_registered");
        CHECK(call(*c, "profile.register", {{"username", "Vale"}})["ok"] == true);
        CHECK(call(*c, "profile.register", {{"username", "Otro"}})["error"]["code"] == "already_registered");

        CHECK(call(*c, "settings.save", {{"settings", {{"connection", {{"minSegmentKB", 128}}},
                   {"proxy", {{"password", "hunter2"}}}}}})["ok"] == true);
        CHECK(c->settings()["proxy"]["password"] == "enc:hunter2");
        json shown = call(*c, "app.bootstrap", json::object())["result"]["settings"];
        CHECK(shown["proxy"]["password"] != "enc:hunter2");
        CHECK(call(*c, "settings.save", {{"settings", shown}})["ok"] == true);
        CHECK(c->settings()["proxy"]["password"] == "enc:hunter2");

        call(*c, "jobs.add", {{"url", base + "/file.bin"}, {"filename", "a.zip"}, {"startNow", true}});
        call(*c, "jobs.add", {{"url", base + "/file.bin"}, {"filename", "a.zip"}, {"queue", 1}});
        CHECK(pump(*c, "completed", 1));
        CHECK(!c->queueRunning());
        CHECK(call(*c, "queue.start", json::object())["ok"] == true);
        CHECK(pump(*c, "completed", 2));
        CHECK(slurp(root / "Downloads" / "Compressed" / "a.zip") == expected);
        CHECK(slurp(root / "Downloads" / "Compressed" / "a (2).zip") == expected);

        // pause survives a restart, then resumes
        call(*c, "settings.save", {{"settings", {{"connection", {{"maxConnections", 1}}}}}});
        call(*c, "jobs.add", {{"url", base + "/slow.bin"}, {"filename", "slow.pdf"}, {"startNow", true}});
        c->tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const std::string slowId = jobs(*c)[0]["id"];
        call(*c, "jobs.pause", {{"ids", {slowId}}});
        c.reset();
        c = make();
        CHECK(c->registered());
        CHECK(jobs(*c)[0]["status"] == "paused" && jobs(*c)[0]["done"].get<long long>() > 0);
        call(*c, "jobs.resume", {{"ids", {slowId}}});
        CHECK(pump(*c, "completed", 3));
        CHECK(slurp(root / "Downloads" / "Documents" / "slow.pdf") == expected);

        call(*c, "jobs.delete", {{"ids", {slowId}}, {"deleteFiles", true}});
        CHECK(!fs::exists(root / "Downloads" / "Documents" / "slow.pdf"));
        call(*c, "jobs.deleteCompleted", {{"deleteFiles", false}});
        CHECK(jobs(*c).empty());
        CHECK(fs::exists(root / "Downloads" / "Compressed" / "a.zip"));
        CHECK(call(*c, "proxy.test", {{"proxy", {{"mode", "direct"}, {"testUrl", base + "/missing"}}}})["ok"] == false);

#ifndef _WIN32
        // media pipeline against a stand-in yt-dlp (no internet required)
        const fs::path fake = root / "yt-dlp";
        std::ofstream(fake) << R"(#!/usr/bin/env python3
import sys, json, os
a = sys.argv[1:]
if "-J" in a:
    print(json.dumps({"title":"Clip","duration":61,"formats":[{"vcodec":"vp9","height":2160,"acodec":"none"},
        {"vcodec":"h264","height":720,"acodec":"none"},{"vcodec":"none","acodec":"opus"}]}))
    sys.exit()
out = os.path.join(a[a.index("-P")+1], "Clip [x].mp3" if "-x" in a else "Clip [x].mp4")
print("PD|50|100|NA|1000|1", flush=True)
print("PDPP|started", flush=True)
open(out, "w").write("media")
print("PDFILE|" + out)
)";
        fs::permissions(fake, fs::perms::owner_all);
        call(*c, "settings.save", {{"settings", {{"connection", {{"ytDlpPath", fromPath(fake)}}}}}});
        const json info = call(*c, "jobs.inspect", {{"url", "https://www.youtube.com/watch?v=x"}})["result"];
        CHECK(info["kind"] == "media" && info["hasVideo"] == true && info["videoHeights"] == json({2160, 720}) && info["audioFormats"].size() == 3);
        call(*c, "jobs.add", {{"url", "https://youtu.be/x"}, {"kind", "media"}, {"mode", "audio"},
                              {"audioFormat", "mp3"}, {"filename", "Clip"}, {"startNow", true}});
        CHECK(pump(*c, "completed", 1));
        CHECK(fs::exists(root / "Downloads" / "Music" / "Clip [x].mp3"));
#endif
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    curl_global_cleanup();
    std::cout << (failures ? "FAILED " + std::to_string(failures) : std::string("ALL CORE TESTS PASSED")) << std::endl;
    return failures ? 1 : 0;
}
