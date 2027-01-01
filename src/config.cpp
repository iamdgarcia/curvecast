// config.cpp
#include "config.h"
#include <fstream>
#include "pipeline.h"

namespace config {

json defaults() {
    json d = json::parse(DEFAULTS_JSON);
    d["outputs"] = pipeline::DEFAULT_OUTPUTS;
    return d;
}

json merge(const json& base, const json& extra) {
    json out = base;
    if (extra.is_null()) return out;
    for (auto it = extra.begin(); it != extra.end(); ++it) {
        if (it.value().is_object() && out.contains(it.key()) &&
            out[it.key()].is_object())
            out[it.key()] = merge(out[it.key()], it.value());
        else
            out[it.key()] = it.value();
    }
    return out;
}

json load(const std::string& path) {
    json d = defaults();
    std::ifstream f(path);
    if (!f) return d;
    try {
        json stored;
        f >> stored;
        return merge(d, stored);
    } catch (const json::exception&) {
        return d; // corrupt config file: run on defaults rather than dying
    }
}

void save(const std::string& path, const json& cfg) {
    std::ofstream f(path);
    f << cfg.dump(2) << "\n";
}

json public_view(const json& cfg) {
    json d = cfg;
    for (auto it = d["outputs"].begin(); it != d["outputs"].end(); ++it) {
        bool has = it.value().contains("key") && !it.value()["key"].get<std::string>().empty();
        it.value()["has_key"] = has;
        it.value().erase("key");
    }
    return d;
}

void apply_overrides(json& cfg, const json& ov) {
    if (ov.is_null()) return;
    json outputs = nullptr;
    if (ov.contains("outputs")) {
        outputs = ov.at("outputs");
        json copy = ov;
        copy.erase("outputs");
        cfg = merge(cfg, copy);
    } else {
        cfg = merge(cfg, ov);
    }
    if (outputs.is_object()) {
        for (auto it = outputs.begin(); it != outputs.end(); ++it) {
            if (!cfg["outputs"].contains(it.key())) continue;
            json& stored = cfg["outputs"][it.key()];
            const json& o = it.value();
            if (o.contains("key")) stored["key"] = o["key"]; // set or clear
            if (o.contains("enabled")) stored["enabled"] = o["enabled"];
            if (o.contains("url")) stored["url"] = o["url"];
        }
    }
}

// Kept in one place so the default file stays reviewable in the repo.
const char* DEFAULTS_JSON = R"json({
  "scene": "camera",
  "camera": {"device": "/dev/video0", "width": 1280, "height": 720, "fps": 30,
             "zoom": 1.0, "pan_x": 0.0, "pan_y": 0.0},
  "screen": {"display": ":0.0", "width": 1920, "height": 1080, "fps": 30},
  "audio": {"device": "default", "volume": 1.0, "mic_volume": 1.0},
  "pip": {"position": "br", "width": 480, "margin": 24},
  "background": {"mode": "none", "color": "#1a2233", "image": "", "video": "",
            "key_color": "#00b140", "key_tolerance": 60, "every_n": 1,
            "model_path": "models/selfie_segmentation_landscape.onnx",
            "virtual_camera": ""},
  "overlay": {"text": "", "font_size": 48, "color": "white",
               "position": "bl", "logo": ""},
  "subtitles": {"enabled": false, "model": "base", "language": "auto",
                "font_size": 36, "color": "white", "outline": true},
  "video": {"encoder": "libx264", "bitrate_k": 4500, "preset": "veryfast",
            "gop": 60, "vaapi_device": "/dev/dri/renderD128"},
  "record": {"enabled": true}
})json";

} // namespace config
