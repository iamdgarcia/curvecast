// engine.cpp
#include "engine.h"
#include "pipeline.h"
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;

// ─── PreviewSession ──────────────────────────────────────────────────────────

PreviewSession::PreviewSession(const std::string& base,
                               const std::string& runtime,
                               const std::string& ffmpeg)
    : base_(base), runtime_(runtime), ffmpeg_(ffmpeg) {}

PreviewSession::~PreviewSession() { stop(); }

void PreviewSession::start(const json& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    if (proc_ && proc_->running()) return;
    std::error_code ec;
    fs::create_directories(base_ + "/live", ec);
    fs::create_directories(runtime_, ec);
    std::string hls = base_ + "/live/preview.m3u8";
    auto args = pipeline::preview_command(cfg["camera"], cfg["audio"], hls, ffmpeg_);
    delete proc_; proc_ = Proc::spawn(args, false);
    start_extractor(cfg);
}

void PreviewSession::start_extractor(const json& cfg) {
    // 1-fps JPEG snapshot for plugins: camera → /tmp/cc/frame.jpg (overwrite)
    stop_extractor();
    std::string out = runtime_ + "/frame.jpg";
    std::string dev = cfg["camera"].value("device", "/dev/video0");
    int fps = cfg["camera"].value("fps", 30);
    int w = cfg["camera"].value("width", 1280);
    int h = cfg["camera"].value("height", 720);
    std::vector<std::string> args = {
        ffmpeg_, "-hide_banner", "-loglevel", "error", "-nostdin",
        "-f", "v4l2", "-framerate", std::to_string(fps),
        "-video_size", std::to_string(w)+"x"+std::to_string(h),
        "-i", dev,
        "-vf", "fps=1,scale=640:360",
        "-f", "image2", "-update", "1", "-y", out};
    xproc_ = Proc::spawn(args, false);
}

void PreviewSession::stop_extractor() {
    if (xproc_) { xproc_->terminate(); delete xproc_; xproc_ = nullptr; }
}

void PreviewSession::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    stop_extractor();
    if (proc_) { proc_->terminate(); delete proc_; proc_ = nullptr; }
}

bool PreviewSession::running() const {
    std::lock_guard<std::mutex> lk(mu_);
    return proc_ && proc_->running();
}

// ─── Session ──────────────────────────────────────────────────────────────
#include <chrono>
#include <ctime>

Session::Session(const std::string& base_dir, const std::string& ffmpeg)
    : base_(base_dir), ffmpeg_(ffmpeg.empty() ? "ffmpeg" : ffmpeg) {}

std::string Session::sanitize(const std::string& s) {
    // ffmpeg stderr may carry locale bytes; JSON must be valid UTF-8.
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out += (c < 0x20 && c != '\t') ? ' ' : (char)c;
    for (auto& c : out)
        if ((unsigned char)c > 0x7e) c = '?';
    return out;
}

std::string Session::stream_key(const json& cfg) {
    std::string best;
    for (const auto& o : pipeline::enabled_outputs(cfg)) {
        std::string k = o.value("key", "");
        if (k.size() > best.size()) best = k;
    }
    return best;
}

void Session::monitor_loop(Proc* p, std::vector<std::string> secrets) {
    std::string line;
    while (p->read_err_line(line)) {
        if (line.empty()) continue;
        std::lock_guard<std::mutex> lk(mu_);
        tail_.push_back(sanitize(pipeline::redact(line, secrets)));
        if (tail_.size() > 20) tail_.pop_front();
    }
    // process exited: if we were live, surface it honestly (seg error first:
    // the model thread sets error+failed before the encoder starves and dies)
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ == "live") {
        state_ = "error";
        error_ = (processor_ && processor_->failed && !processor_->error.empty())
                     ? processor_->error
                     : "encoder exited (see diagnostics)";
    }
}

bool Session::start(const json& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    if (proc_ && proc_->running()) return false;

    std::string mode = cfg["background"].value("mode", "none");
    std::string scene = cfg.value("scene", "camera");
    json outputs = pipeline::enabled_outputs(cfg);
    bool record = cfg["record"].value("enabled", false);

    if (outputs.empty() && !record) {
        state_ = "error";
        error_ = "no destinations enabled and recording off: nothing to run";
        return false;
    }
    std::string model_path = cfg["background"].value(
        "model_path", "models/selfie_segmentation_landscape.onnx");
    std::string virtual_cam = cfg["background"].value("virtual_camera", "");
    if (mode != "none" && mode != "key" && !seg::supported(model_path)) {
        state_ = "error";
        error_ = "background removal unavailable: needs onnxruntime (set "
                 "CURVECAST_ORT_LIB) and the model at " + model_path;
        return false;
    }

    std::error_code ec;
    fs::create_directories(base_ + "/recordings", ec);
    fs::create_directories(base_ + "/live", ec);

    std::string record_path, hls_path = base_ + "/live/preview.m3u8";
    if (record) {
        std::time_t t = std::time(nullptr);
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "rec-%Y%m%d-%H%M%S.mp4",
                      std::localtime(&t));
        record_path = base_ + "/recordings/" + stamp;
    }

    std::vector<std::string> secrets;
    outputs_ = json::array();
    static const char* PNAMES[] = {"twitch","youtube","kick","substack","custom"};
    for (const char* n : PNAMES)
        if (cfg["outputs"].contains(n) && cfg["outputs"][n].value("enabled",false)
            && !cfg["outputs"][n].value("url",std::string()).empty())
            outputs_.push_back(n);
    if (record) outputs_.push_back("record");
    for (const auto& o : outputs) secrets.push_back(o.value("key", ""));

    // Ensure subtitle file exists so drawtext doesn't error on first run
    { std::ofstream sf("/tmp/cc/subtitle.txt"); }
    json ov = cfg.contains("overlay") ? cfg["overlay"] : json::object();
    auto args = pipeline::build_command(
        scene, cfg["camera"], cfg["screen"], cfg["audio"], cfg["pip"],
        cfg["video"], outputs, record_path, hls_path, "none", ffmpeg_, "pulse", ov);

    Proc* p = Proc::spawn(args, mode != "none");
    if (!p) {
        state_ = "error";
        error_ = "could not spawn ffmpeg (" + ffmpeg_ + "): is it installed?";
        return false;
    }

    // background removal chain: capture proc -> SegProcessor -> encoder stdin
    // (+ optional v4l2loopback writer so any app sees the processed camera)
    seg::SegProcessor* processor = nullptr;
    Proc* vproc = nullptr;
    Proc* bgproc = nullptr;
    if (mode != "none") {
        auto cap_args = pipeline::capture_command(cfg["camera"], ffmpeg_);
        Proc* cap = Proc::spawn(cap_args, false, "", true);
        if (!cap) {
            delete p;
            state_ = "error";
            error_ = "could not spawn capture ffmpeg";
            return false;
        }
        if (!virtual_cam.empty()) {
            auto vargs = std::vector<std::string>{
                ffmpeg_, "-hide_banner", "-loglevel", "error", "-nostdin",
                "-f", "rawvideo", "-pix_fmt", "rgb24",
                "-s", std::to_string(cfg["camera"]["width"].get<int>()) + "x" +
                       std::to_string(cfg["camera"]["height"].get<int>()),
                "-r", std::to_string(cfg["camera"]["fps"].get<int>()),
                "-i", "-", "-pix_fmt", "yuv420p", "-f", "v4l2", virtual_cam};
            vproc = Proc::spawn(vargs, true);
            if (!vproc) {
                cap->terminate();
                delete cap;
                delete p;
                state_ = "error";
                error_ = "could not open virtual camera " + virtual_cam +
                         " (v4l2loopback loaded? modprobe v4l2loopback)";
                return false;
            }
        }
        if (mode == "video") {
            std::string vpath = cfg["background"].value("video", std::string(""));
            if (vpath.empty()) {
                cap->terminate(); delete cap; delete p;
                state_ = "error";
                error_ = "background.video is empty";
                return false;
            }
            auto bargs = std::vector<std::string>{
                ffmpeg_, "-hide_banner", "-loglevel", "error", "-nostdin",
                "-stream_loop", "-1", "-i", vpath,
                "-vf", "scale=" + std::to_string(cfg["camera"]["width"].get<int>()) +
                       ":" + std::to_string(cfg["camera"]["height"].get<int>()),
                "-f", "rawvideo", "-pix_fmt", "rgb24", "-"};
            bgproc = Proc::spawn(bargs, false, "", true);
            if (!bgproc) {
                cap->terminate(); delete cap; delete p;
                state_ = "error";
                error_ = "could not open background video " + vpath;
                return false;
            }
        }
        seg::BgParams bp;
        bp.mode = mode;
        std::string hex = cfg["background"].value("color", std::string("#1a2233"));
        if (hex.size() == 7 && hex[0] == '#')
            for (int i = 0; i < 3; ++i)
                bp.color[i] = (unsigned char)std::stoi(hex.substr(1 + i * 2, 2),
                                                        nullptr, 16);
        std::string khex = cfg["background"].value("key_color", std::string("#00b140"));
        if (khex.size() == 7 && khex[0] == '#')
            for (int i = 0; i < 3; ++i)
                bp.key[i] = (unsigned char)std::stoi(khex.substr(1 + i * 2, 2),
                                                     nullptr, 16);
        bp.key_tol = cfg["background"].value("key_tolerance", 60);
        bp.every_n = cfg["background"].value("every_n", 1);
        bp.image_path = cfg["background"].value("image", std::string(""));
        processor = new seg::SegProcessor(
            cap, p, vproc, cfg["camera"]["width"].get<int>(),
            cfg["camera"]["height"].get<int>(), model_path, bp, bgproc);
        processor->start();
    }

    delete proc_;
    proc_ = p;
    vproc_ = vproc;
    bgproc_ = bgproc;
    processor_ = processor;
    if (monitor_) { monitor_->detach(); delete monitor_; }
    monitor_ = new std::thread([this, p, secrets] { monitor_loop(p, secrets); });

    scene_ = scene;
    mode_ = "none";
    started_at_ = (long)std::time(nullptr);
    state_ = "live";
    error_.clear();
    return true;
}

void Session::teardown() {
    if (processor_) {
        processor_->stop();          // joins + kills the capture proc
        if (!processor_->error.empty()) error_ = processor_->error;
        delete processor_;
        processor_ = nullptr;
    }
    if (vproc_) {
        if (vproc_->running()) {
            vproc_->terminate();
            vproc_->wait_exit(2000);
        }
        delete vproc_;
        vproc_ = nullptr;
    }
    if (bgproc_) {
        if (bgproc_->running()) {
            bgproc_->terminate();
            bgproc_->wait_exit(2000);
        }
        delete bgproc_;
        bgproc_ = nullptr;
    }
    if (proc_) {
        if (proc_->running()) {
            proc_->terminate();
            if (!proc_->wait_exit(4000)) proc_->kill_hard();
        }
        delete proc_;
        proc_ = nullptr;
    }
}

bool Session::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!proc_ || !proc_->running()) {
        state_ = "idle";
        started_at_ = 0;
        return false;
    }
    teardown();
    state_ = "idle";
    started_at_ = 0;
    outputs_ = json::array();
    return true;
}

bool Session::running() {
    std::lock_guard<std::mutex> lk(mu_);
    return proc_ && proc_->running();
}

json Session::status() {
    std::lock_guard<std::mutex> lk(mu_);
    json s;
    s["state"] = state_;
    s["error"] = error_.empty() ? nullptr : json(error_);
    s["scene"] = scene_.empty() ? nullptr : json(scene_);
    s["background"] = mode_.empty() ? nullptr : json(mode_);
    s["uptime_s"] = started_at_ ? (long)std::time(nullptr) - started_at_ : 0;
    s["outputs"] = outputs_;
    s["diagnostics"] = json::array();
    size_t from = tail_.size() > 8 ? tail_.size() - 8 : 0;
    for (size_t i = from; i < tail_.size(); ++i) s["diagnostics"].push_back(tail_[i]);
    return s;
}

std::string Session::last_error() const { return error_; }
