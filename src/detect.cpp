// detect.cpp — easy camera connection = we scan, the user picks.
// All parsers degrade gracefully when the tool is missing.
// shortcut: popen has no timeout; v4l2-ctl/pactl/xrandr are local and fast,
// but a wedged USB device could hang a scan. Upgrade to Proc+timeout if seen.
#include "detect.h"
#include <cstdio>
#include <filesystem>
#include <regex>
#include <set>
#include <string>

namespace fs = std::filesystem;

namespace detect {

static std::string run(const char* cmd) {
#ifdef _WIN32
    FILE* f = _popen(cmd, "r");
#else
    FILE* f = popen(cmd, "r");
#endif
    if (!f) return "";
    std::string out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
#ifdef _WIN32
    _pclose(f);
#else
    pclose(f);
#endif
    return out;
}

json list_cameras() {
    json cams = json::array();
#ifdef _WIN32
    // The service targets Ubuntu; on other platforms return an empty scan
    // so the panel still renders and --smoke stays useful.
    return cams;
#else
    std::set<std::string> devices;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/dev", ec))
        if (e.path().string().rfind("/dev/video", 0) == 0)
            devices.insert(e.path().string());
    for (const auto& d : devices) {
        json cam = {{"device", d}, {"formats", json::array()}};
        std::string out = run(("v4l2-ctl -d " + d + " --list-formats-ext 2>/dev/null").c_str());
        std::regex size(R"((\d{3,4})x(\d{3,4}))");
        std::set<std::string> seen;
        auto begin = std::sregex_iterator(out.begin(), out.end(), size);
        for (auto it = begin; it != std::sregex_iterator(); ++it)
            seen.insert(it->str());
        for (const auto& s : seen) cam["formats"].push_back(s);
        cams.push_back(cam);
    }
    return cams;
#endif
}

json list_audio() {
    json srcs = json::array();
#ifdef _WIN32
    return srcs;
#else
    std::string out = run("pactl list short sources 2>/dev/null");
    size_t start = 0;
    while (start < out.size()) {
        size_t end = out.find('\n', start);
        if (end == std::string::npos) end = out.size();
        std::string line = out.substr(start, end - start);
        start = end + 1;
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        std::string name = line.substr(t1 + 1,
                                       (t2 == std::string::npos ? line.size() : t2) - (t1 + 1));
        if (name.empty()) continue;
        srcs.push_back({{"device", name},
                        {"monitor", name.size() > 8 &&
                                    name.rfind(".monitor") == name.size() - 8}});
    }
    return srcs;
#endif
}

json screen_geometry() {
#ifdef _WIN32
    return nullptr;
#else
    std::string out = run("xrandr --current 2>/dev/null");
    std::smatch m;
    std::regex re(R"(current\s+(\d+)\s*x\s*(\d+))");
    if (std::regex_search(out, m, re))
        return {{"width", std::stoi(m[1])}, {"height", std::stoi(m[2])}};
    return nullptr;
#endif
}

json scan_all() {
    json s;
    s["cameras"] = list_cameras();
    s["audio"] = list_audio();
    json screen = screen_geometry();
    s["screen"] = screen.is_null() ? nullptr : screen;
    return s;
}

} // namespace detect
