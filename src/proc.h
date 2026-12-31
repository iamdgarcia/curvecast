// proc.h — minimal OS process with stdin pipe + stderr line reading.
// Windows: CreateProcess + anonymous pipes. POSIX: fork/execvp + pipes.
#pragma once
#include <string>
#include <vector>

struct Proc {
    void* impl = nullptr;          // platform handle
    long pid = 0;

    static Proc* spawn(const std::vector<std::string>& argv, bool want_stdin,
                       const std::string& cwd = "", bool want_stdout = false);
    ~Proc();

    bool running();                // true while alive (poll, no block)
    bool wait_exit(int timeout_ms);// true if exited within timeout
    void terminate();              // polite first
    void kill_hard();              // after terminate timeout
    // Reads one stderr line (blocking until newline or EOF/0ms). Returns
    // false on EOF. Called from the monitor thread only.
    bool read_err_line(std::string& line);
    void write_stdin(const std::string& bytes);
    void close_stdin();
    // Blocking read from the child's stdout pipe (only when spawned with
    // want_stdout). Returns bytes read; 0 on EOF, -1 on error.
    long read_stdout(unsigned char* buf, size_t len);
};
