#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace pd {
struct ProcessResult {
    bool launched = false, cancelled = false, timedOut = false;
    int exitCode = -1;
};
// Runs argv[0] without a shell. Lines from stdout/stderr are delivered as UTF-8.
// Cancel or timeout kills the whole process tree (yt-dlp + ffmpeg + deno).
ProcessResult runProcess(const std::vector<std::string>& argv,
                         const std::function<void(const std::string&, bool isError)>& onLine,
                         const std::atomic<bool>* cancel = nullptr, int timeoutSec = 0);
}  // namespace pd
