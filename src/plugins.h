// plugins.h — plugin process lifecycle manager.
// Each plugin is a Python script in plugins/. The manager starts enabled ones,
// monitors them, and restarts on crash. Plugins communicate via:
//   - Read  /tmp/cc/frame.jpg     (1-fps JPEG from frame extractor)
//   - Write /tmp/cc/events.jsonl  (append JSON events; tailed by EventBus)
//   - Read  /tmp/cc/config.json   (current config snapshot)
#pragma once
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <map>
#include <mutex>
#include "vendor/json.hpp"

using json = nlohmann::json;

struct PluginInfo {
    std::string id;       // e.g. "whisper_subtitles"
    std::string label;    // human readable
    std::string path;     // absolute path to .py
    std::string description;
    bool enabled = false;
    pid_t pid = 0;
};

class PluginManager {
public:
    explicit PluginManager(const std::string& plugins_dir,
                           const std::string& runtime_dir);
    ~PluginManager();

    void start_enabled(const json& cfg);  // spawn all enabled plugins
    void stop_all();

    // Enable/disable a plugin by id. Returns false if id unknown.
    bool set_enabled(const std::string& id, bool on, const json& cfg);

    std::vector<PluginInfo> list() const;
    json list_json() const;

    // Write a config snapshot for plugins to read.
    void write_config(const json& cfg) const;

private:
    void spawn(PluginInfo& p, const json& cfg);
    void kill_plugin(PluginInfo& p);
    void monitor_loop();

    std::string plugins_dir_, runtime_dir_;
    mutable std::mutex mu_;
    std::map<std::string, PluginInfo> plugins_;
    std::thread monitor_thread_;
    std::atomic<bool> dead_{false};
};
