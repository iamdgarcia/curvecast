// plugins.cpp
#include "plugins.h"
#include <filesystem>
#include <fstream>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#include <chrono>

namespace fs = std::filesystem;

static const struct { const char* id; const char* label; const char* desc; } KNOWN[] = {
    {"whisper_subtitles", "Live Subtitles",
     "Transcribes mic audio with faster-whisper and burns subtitles into stream"},
    {"llm_vision",        "LLM Scene Vision",
     "Sends frames to ollama (moondream) for scene description and smart overlays"},
    {"smart_framing",     "Smart Framing",
     "Detects faces with OpenCV and auto pan/zooms to keep subject centred"},
    {"bg_manager",        "Smart Background",
     "Uses LLM scene context to pick or generate a fitting virtual background"},
};

PluginManager::PluginManager(const std::string& plugins_dir,
                             const std::string& runtime_dir)
    : plugins_dir_(plugins_dir), runtime_dir_(runtime_dir) {
    fs::create_directories(runtime_dir_);
    // Register all known plugins; mark enabled only if the .py exists.
    for (const auto& k : KNOWN) {
        PluginInfo p;
        p.id    = k.id;
        p.label = k.label;
        p.description = k.desc;
        p.path  = plugins_dir_ + "/" + k.id + ".py";
        p.enabled = false;
        plugins_[p.id] = p;
    }
    monitor_thread_ = std::thread(&PluginManager::monitor_loop, this);
}

PluginManager::~PluginManager() { stop_all(); dead_ = true; if (monitor_thread_.joinable()) monitor_thread_.join(); }

void PluginManager::spawn(PluginInfo& p, const json& cfg) {
    if (p.pid > 0) return;       // already running
    if (!fs::exists(p.path)) return;
    write_config(cfg);
    pid_t pid = fork();
    if (pid == 0) {
        // child: exec the plugin
        std::string rt = runtime_dir_;
        setenv("CC_RUNTIME_DIR", rt.c_str(), 1);
        execlp("python3", "python3", p.path.c_str(), nullptr);
        _exit(1);
    }
    p.pid = pid;
}

void PluginManager::kill_plugin(PluginInfo& p) {
    if (p.pid <= 0) return;
    kill(p.pid, SIGTERM);
    // Give it 2s to exit cleanly, then SIGKILL
    for (int i = 0; i < 20; ++i) {
        int status; pid_t r = waitpid(p.pid, &status, WNOHANG);
        if (r == p.pid || r < 0) { p.pid = 0; return; }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    kill(p.pid, SIGKILL);
    waitpid(p.pid, nullptr, 0);
    p.pid = 0;
}

void PluginManager::start_enabled(const json& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& [id, p] : plugins_)
        if (p.enabled) spawn(p, cfg);
}

void PluginManager::stop_all() {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& [id, p] : plugins_) kill_plugin(p);
}

bool PluginManager::set_enabled(const std::string& id, bool on, const json& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = plugins_.find(id);
    if (it == plugins_.end()) return false;
    it->second.enabled = on;
    if (on) spawn(it->second, cfg);
    else    kill_plugin(it->second);
    return true;
}

std::vector<PluginInfo> PluginManager::list() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<PluginInfo> v;
    for (const auto& [id, p] : plugins_) v.push_back(p);
    return v;
}

json PluginManager::list_json() const {
    json arr = json::array();
    for (const auto& p : list()) {
        arr.push_back({
            {"id", p.id}, {"label", p.label}, {"description", p.description},
            {"enabled", p.enabled}, {"running", p.pid > 0},
            {"available", fs::exists(p.path)}
        });
    }
    return arr;
}

void PluginManager::write_config(const json& cfg) const {
    std::ofstream f(runtime_dir_ + "/config.json");
    f << cfg.dump(2);
}

void PluginManager::monitor_loop() {
    // Reap dead children and restart enabled plugins.
    while (!dead_) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            for (auto& [id, p] : plugins_) {
                if (p.pid <= 0) continue;
                int status;
                if (waitpid(p.pid, &status, WNOHANG) == p.pid) {
                    p.pid = 0;
                    // Restart if still enabled — with backoff handled by sleep below.
                    if (p.enabled && fs::exists(p.path)) {
                        json cfg; // restart without config update — plugin reads the file
                        spawn(p, cfg);
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::seconds(3));
    }
}
