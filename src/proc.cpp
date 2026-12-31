// proc.cpp — see proc.h. Kept deliberately small; the daemon only needs:
// spawn, poll, wait-with-timeout, terminate, stderr lines, stdin writes.
#include "proc.h"
#include <chrono>
#include <cerrno>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

struct Impl {
    HANDLE proc = nullptr;
    HANDLE stdin_w = nullptr;
    HANDLE err_r = nullptr;
};

static void close_handle(HANDLE& h) {
    if (h) { CloseHandle(h); h = nullptr; }
}

Proc* Proc::spawn(const std::vector<std::string>& argv, bool want_stdin,
                  const std::string& cwd) {
    std::string cmd;
    for (size_t i = 0; i < argv.size(); ++i) {
        if (i) cmd += " ";
        cmd += argv[i]; // our args never contain spaces or quotes except paths we control
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_r = nullptr, in_w = nullptr, err_r = nullptr, err_w = nullptr;
    if (want_stdin && !CreatePipe(&in_r, &in_w, &sa, 0)) return nullptr;
    if (!CreatePipe(&err_r, &err_w, &sa, 0)) { close_handle(in_r); close_handle(in_w); return nullptr; }

    PROCESS_INFORMATION pi{};
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = want_stdin ? in_r : GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = err_w;
    // ffmpeg writes to stderr regardless; give it a closed/null stdout
    HANDLE null_f = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa,
                                OPEN_EXISTING, 0, nullptr);
    si.hStdOutput = null_f;

    BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr,
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    if (null_f) CloseHandle(null_f);
    close_handle(in_r);
    close_handle(err_w); // parent keeps only the read end
    if (!ok) {
        close_handle(in_w);
        close_handle(err_r);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return nullptr;
    }
    CloseHandle(pi.hThread);
    Proc* p = new Proc();
    p->impl = new Impl{pi.hProcess, want_stdin ? in_w : nullptr, err_r};
    p->pid = (long)pi.dwProcessId;
    return p;
}

bool Proc::running() {
    Impl* m = (Impl*)impl;
    return WaitForSingleObject(m->proc, 0) == WAIT_TIMEOUT;
}

bool Proc::wait_exit(int timeout_ms) {
    Impl* m = (Impl*)impl;
    return WaitForSingleObject(m->proc, timeout_ms) != WAIT_TIMEOUT;
}

void Proc::terminate() {
    Impl* m = (Impl*)impl;
    TerminateProcess(m->proc, 1);
}

void Proc::kill_hard() {
    // ffmpeg spawns no children; TerminateProcess is already the hard stop.
    terminate();
}

bool Proc::read_err_line(std::string& line) {
    Impl* m = (Impl*)impl;
    line.clear();
    char ch;
    DWORD n = 0;
    while (ReadFile(m->err_r, &ch, 1, &n, nullptr) && n == 1) {
        if (ch == '\n') return true;
        if (ch != '\r') line += ch;
    }
    return !line.empty(); // EOF with partial line
}

void Proc::write_stdin(const std::string& bytes) {
    Impl* m = (Impl*)impl;
    if (!m->stdin_w) return;
    DWORD written = 0;
    WriteFile(m->stdin_w, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
}

void Proc::close_stdin() {
    Impl* m = (Impl*)impl;
    close_handle(m->stdin_w);
}

Proc::~Proc() {
    if (!impl) return;
    Impl* m = (Impl*)impl;
    close_handle(m->proc);
    close_handle(m->stdin_w);
    close_handle(m->err_r);
    delete m;
}

#else
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>

struct Impl {
    pid_t pid = -1;
    int stdin_w = -1;
    int err_r = -1;
    bool exited = false;
};

Proc* Proc::spawn(const std::vector<std::string>& argv, bool want_stdin,
                  const std::string& cwd) {
    int in_pipe[2] = {-1, -1}, err_pipe[2] = {-1, -1};
    if (want_stdin && pipe(in_pipe) != 0) return nullptr;
    if (pipe(err_pipe) != 0) {
        if (want_stdin) { close(in_pipe[0]); close(in_pipe[1]); }
        return nullptr;
    }
    std::vector<char*> cargs;
    for (const auto& a : argv) cargs.push_back(const_cast<char*>(a.c_str()));
    cargs.push_back(nullptr);

    std::string chdir_to = cwd;
    pid_t pid = fork();
    if (pid < 0) return nullptr;
    if (pid == 0) {
        if (!chdir_to.empty()) {
            if (chdir(chdir_to.c_str()) != 0) _exit(126);
        }
        dup2(err_pipe[1], STDERR_FILENO);
        close(err_pipe[0]); close(err_pipe[1]);
        if (want_stdin) {
            dup2(in_pipe[0], STDIN_FILENO);
            close(in_pipe[0]); close(in_pipe[1]);
        } else {
            int devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        }
        int devnull_w = open("/dev/null", O_WRONLY);
        if (devnull_w >= 0) { dup2(devnull_w, STDOUT_FILENO); close(devnull_w); }
        execvp(cargs[0], cargs.data());
        _exit(127);
    }
    close(in_pipe[0]);
    close(err_pipe[1]);
    fcntl(err_pipe[0], F_SETFL, O_NONBLOCK); // avoid blocking reads in wait paths
    Proc* p = new Proc();
    Impl* m = new Impl{pid, want_stdin ? in_pipe[1] : -1, err_pipe[0], false};
    p->impl = m;
    p->pid = (long)pid;
    return p;
}

bool Proc::running() {
    Impl* m = (Impl*)impl;
    if (m->exited) return false;
    int st;
    pid_t r = waitpid(m->pid, &st, WNOHANG);
    if (r == m->pid) { m->exited = true; return false; }
    return r == 0;
}

bool Proc::wait_exit(int timeout_ms) {
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (!running()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return !running();
}

void Proc::terminate() {
    Impl* m = (Impl*)impl;
    ::kill(m->pid, SIGTERM);
}

void Proc::kill_hard() {
    Impl* m = (Impl*)impl;
    ::kill(m->pid, SIGKILL);
}

bool Proc::read_err_line(std::string& line) {
    Impl* m = (Impl*)impl;
    line.clear();
    char ch;
    // nonblocking fd: EAGAIN spins politely; EOF returns false
    while (true) {
        ssize_t n = ::read(m->err_r, &ch, 1);
        if (n == 1) {
            if (ch == '\n') return true;
            if (ch != '\r') line += ch;
            continue;
        }
        if (n == 0) return !line.empty();        // pipe closed (process gone)
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (!line.empty()) return true;      // flush partial line
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            continue;
        }
        return !line.empty();                    // real error: stop reading
    }
}

void Proc::write_stdin(const std::string& bytes) {
    Impl* m = (Impl*)impl;
    if (m->stdin_w < 0) return;
    size_t off = 0;
    while (off < bytes.size()) {
        ssize_t n = ::write(m->stdin_w, bytes.data() + off, bytes.size() - off);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

void Proc::close_stdin() {
    Impl* m = (Impl*)impl;
    if (m->stdin_w >= 0) { close(m->stdin_w); m->stdin_w = -1; }
}

Proc::~Proc() {
    if (!impl) return;
    Impl* m = (Impl*)impl;
    if (m->stdin_w >= 0) close(m->stdin_w);
    if (m->err_r >= 0) close(m->err_r);
    delete m;
}
#endif
