// engine.h — live session lifecycle: owns the FFmpeg processes, reports
// honest status. One session at a time.
#pragma once
#include <deque>
#include <thread>
#include <mutex>
#include <string>
#include <vector>
#include "vendor/json.hpp"
#include "proc.h"
#include "seg.h"

using json = nlohmann::json;

// Lightweight always-on preview: camera → HLS only, no encode targets.
// Also runs a 1-fps frame extractor so plugins can read frames.
class PreviewSession {
public:
    explicit PreviewSession(const std::string& base_dir,
                            const std::string& runtime_dir,
                            const std::string& ffmpeg);
    ~PreviewSession();
    void start(const json& cfg);  // idempotent
    void stop();                  // idempotent
    bool running() const;
private:
    void start_extractor(const json& cfg);
    void stop_extractor();
    std::string base_, runtime_, ffmpeg_;
    mutable std::mutex mu_;
    Proc* proc_  = nullptr;   // HLS preview
    Proc* xproc_ = nullptr;   // frame extractor
};

class Session {
public:
    explicit Session(const std::string& base_dir, const std::string& ffmpeg);

    // Uses cfg (already overridden+saved by the caller). Returns false and
    // sets a human-readable error when nothing to run or spawn fails.
    bool start(const json& cfg);
    bool stop();
    json status();        // state/error/scene/background/uptime/outputs/tail
    bool running();

    std::string last_error() const;

private:
    void monitor_loop(Proc* p, std::vector<std::string> secrets);
    void teardown();
    std::string stream_key(const json& cfg);
    static std::string sanitize(const std::string& s); // keep JSON UTF-8 happy

    std::string base_;     // runtime dir (recordings/, live/)
    std::string ffmpeg_;
    std::mutex mu_;
    std::string state_ = "idle";   // idle | live | error
    std::string error_;
    std::string scene_, mode_;
    json outputs_ = json::array();  // platform names active in current session
    long started_at_ = 0;          // unix seconds
    Proc* proc_ = nullptr;         // encoder
    Proc* vproc_ = nullptr;        // virtual-camera writer (v4l2loopback)
    Proc* bgproc_ = nullptr;       // background video decoder
    seg::SegProcessor* processor_ = nullptr;
    std::thread* monitor_ = nullptr;
    std::deque<std::string> tail_;
};
