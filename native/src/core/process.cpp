#include "pd/process.hpp"

#include <chrono>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace pd {
namespace {
struct LineSplitter {
    std::string buf;
    void feed(const char* d, size_t n, const std::function<void(const std::string&)>& cb) {
        for (size_t i = 0; i < n; ++i) {
            if (d[i] == '\n' || d[i] == '\r') {
                if (!buf.empty()) cb(buf);
                buf.clear();
            } else {
                buf += d[i];
            }
        }
    }
    void flush(const std::function<void(const std::string&)>& cb) {
        if (!buf.empty()) cb(buf);
        buf.clear();
    }
};
using Clock = std::chrono::steady_clock;
}  // namespace

#ifdef _WIN32
namespace {
std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}
// Quoting rules of CommandLineToArgvW.
std::wstring quote(const std::wstring& a) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slashes;
        } else {
            if (c == L'"') out.append(slashes + 1, L'\\');
            slashes = 0;
        }
        out += c;
    }
    out.append(slashes, L'\\');
    return out + L"\"";
}
}  // namespace

ProcessResult runProcess(const std::vector<std::string>& argv,
                         const std::function<void(const std::string&, bool)>& onLine,
                         const std::atomic<bool>* cancel, int timeoutSec) {
    ProcessResult r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE outR{}, outW{}, errR{}, errW{};
    if (!CreatePipe(&outR, &outW, &sa, 0)) return r;
    if (!CreatePipe(&errR, &errW, &sa, 0)) {
        CloseHandle(outR);
        CloseHandle(outW);
        return r;
    }
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd;
    for (const auto& a : argv) cmd += (cmd.empty() ? L"" : L" ") + quote(widen(a));

    // Only these two handles are inherited, so parallel jobs do not keep each other's pipes open.
    HANDLE inherit[2] = {outW, errW};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> attrs(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());
    InitializeProcThreadAttributeList(list, 1, 0, &size);
    UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr);

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdOutput = outW;
    si.StartupInfo.hStdError = errW;
    si.lpAttributeList = list;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                                   nullptr, nullptr, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(list);
    CloseHandle(outW);
    CloseHandle(errW);
    if (!ok) {
        CloseHandle(outR);
        CloseHandle(errR);
        return r;
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    r.launched = true;

    std::mutex lineMutex;
    auto reader = [&](HANDLE h, bool isErr) {
        LineSplitter split;
        auto cb = [&](const std::string& l) {
            std::lock_guard<std::mutex> lock(lineMutex);
            onLine(l, isErr);
        };
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n) split.feed(buf, n, cb);
        split.flush(cb);
    };
    std::thread t1(reader, outR, false), t2(reader, errR, true);
    const auto start = Clock::now();
    while (WaitForSingleObject(pi.hProcess, 100) == WAIT_TIMEOUT) {
        r.cancelled = cancel && *cancel;
        r.timedOut = timeoutSec > 0 && Clock::now() - start > std::chrono::seconds(timeoutSec);
        if (r.cancelled || r.timedOut) break;
    }
    DWORD code = 1;
    if (!r.cancelled && !r.timedOut) GetExitCodeProcess(pi.hProcess, &code);
    TerminateJobObject(job, 1);  // also reaps stray grandchildren holding the pipes
    t1.join();
    t2.join();
    r.exitCode = static_cast<int>(code);
    CloseHandle(job);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(outR);
    CloseHandle(errR);
    return r;
}
#else
ProcessResult runProcess(const std::vector<std::string>& argv,
                         const std::function<void(const std::string&, bool)>& onLine,
                         const std::atomic<bool>* cancel, int timeoutSec) {
    ProcessResult r;
    int out[2], err[2];
    if (argv.empty() || pipe(out) || pipe(err)) return r;
    std::vector<char*> args;
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        dup2(out[1], 1);
        dup2(err[1], 2);
        close(out[0]);
        close(err[0]);
        execvp(args[0], args.data());
        _exit(127);
    }
    close(out[1]);
    close(err[1]);
    if (pid < 0) {
        close(out[0]);
        close(err[0]);
        return r;
    }
    r.launched = true;
    pollfd fds[2] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
    LineSplitter split[2];
    const auto start = Clock::now();
    int open = 2;
    while (open > 0) {
        r.cancelled = cancel && *cancel;
        r.timedOut = timeoutSec > 0 && Clock::now() - start > std::chrono::seconds(timeoutSec);
        if (r.cancelled || r.timedOut) {
            kill(-pid, SIGKILL);
            break;
        }
        if (poll(fds, 2, 100) <= 0) continue;
        for (int i = 0; i < 2; ++i) {
            if (!(fds[i].revents & (POLLIN | POLLHUP))) continue;
            char buf[4096];
            const ssize_t n = read(fds[i].fd, buf, sizeof(buf));
            auto cb = [&](const std::string& l) { onLine(l, i == 1); };
            if (n > 0) {
                split[i].feed(buf, static_cast<size_t>(n), cb);
            } else {
                split[i].flush(cb);
                fds[i].fd = -1;
                --open;
            }
        }
    }
    close(out[0]);
    close(err[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    r.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    if (r.exitCode == 127) r.launched = false;
    return r;
}
#endif
}  // namespace pd
