// pipeline.cpp — see pipeline.h. Same shapes as the python/ v0.1 builders so
// the offline test suites assert identical contracts in both languages.
#include "pipeline.h"
#include <sstream>

namespace pipeline {

// Camera PiP positions: tl, tr, bl, br ({m} = margin, W/H base, w/h overlay).
const char* PIP_POS[4] = {
    "{m}:{m}",          // tl
    "W-w-{m}:{m}",      // tr
    "{m}:H-h-{m}",      // bl
    "W-w-{m}:H-h-{m}",  // br
};

json DEFAULT_OUTPUTS = {
    {"twitch",  json{{"enabled", false}, {"url", "rtmp://live.twitch.tv/app"}, {"key", ""}}},
    {"youtube", json{{"enabled", false}, {"url", "rtmp://a.rtmp.youtube.com/live2"}, {"key", ""}}},
    {"kick",    json{{"enabled", false}, {"url", "rtmps://fa723fc1b171.global-contribute.live-video.net/app"}, {"key", ""}}},
    {"substack",json{{"enabled", false}, {"url", "rtmp://global-live.mux.com:5252/app"}, {"key", ""}}},
    {"custom",  json{{"enabled", false}, {"url", ""}, {"key", ""}}},
};

static const char* PLATFORMS[] = {"twitch", "youtube", "kick", "substack", "custom"};

static std::string replace_all(std::string s, const std::string& a, const std::string& b) {
    size_t p;
    while ((p = s.find(a)) != std::string::npos) s.replace(p, a.size(), b);
    return s;
}

std::string rtmp_target(const json& out) {
    std::string base = out.value("url", "");
    while (!base.empty() && base.back() == '/') base.pop_back();
    std::string key = out.value("key", "");
    return key.empty() ? base : base + "/" + key;
}

std::string tee_spec(const json& outputs, const std::string& record_path,
                     const std::string& hls_path) {
    std::ostringstream spec;
    bool first = true;
    auto sep = [&]() { if (!first) spec << "|"; first = false; };
    for (const auto& o : outputs) {
        sep();
        spec << "[f=flv:onfail=ignore]" << rtmp_target(o);
    }
    if (!record_path.empty()) { sep(); spec << "[f=mp4]" << record_path; }
    if (!hls_path.empty()) {
        sep();
        spec << "[f=hls:hls_time=2:hls_list_size=5:hls_flags=delete_segments]"
             << hls_path;
    }
    return spec.str();
}

json enabled_outputs(const json& cfg) {
    json outs = json::array();
    const json& all = cfg.at("outputs");
    for (const char* name : PLATFORMS) {
        if (all.contains(name) && all[name].value("enabled", false) &&
            !all[name].value("url", std::string()).empty())
            outs.push_back(all[name]);
    }
    return outs;
}

static int pip_index(const std::string& pos) {
    if (pos == "tl") return 0;
    if (pos == "tr") return 1;
    if (pos == "bl") return 2;
    return 3; // "br"
}

// Build crop filter string for zoom/pan (zoom≥1.0, pan_x/pan_y in [-1,1]).
static std::string crop_filter(const json& cam) {
    double zoom = cam.value("zoom", 1.0);
    if (zoom <= 1.0) return "";
    int w = cam.value("width", 1280), h = cam.value("height", 720);
    int cw = (int)(w / zoom) & ~1, ch = (int)(h / zoom) & ~1;
    double px = cam.value("pan_x", 0.0), py = cam.value("pan_y", 0.0);
    // pan_x/pan_y in [-1,1]: 0 = centre, 1 = rightmost/bottommost valid crop
    int max_ox = w - cw, max_oy = h - ch;
    int ox = (int)(max_ox * (px + 1.0) / 2.0) & ~1;
    int oy = (int)(max_oy * (py + 1.0) / 2.0) & ~1;
    return "crop=" + std::to_string(cw) + ":" + std::to_string(ch) +
           ":" + std::to_string(ox) + ":" + std::to_string(oy) + ",";
}

// Build drawtext chain for text overlay + optional logo.
static std::string overlay_filters(const json& ov, int w, int h) {
    std::string chain;
    std::string text = ov.value("text", "");
    if (!text.empty()) {
        // Escape single quotes in the text for ffmpeg filter syntax
        std::string escaped;
        for (char c : text)
            escaped += (c == '\'' ? "'\\\\''" : std::string(1, c));
        std::string pos = ov.value("position", "bl");
        std::string x = (pos == "tl" || pos == "bl") ? "10" : "w-text_w-10";
        std::string y = (pos == "tl" || pos == "tr") ? "10" : "h-text_h-10";
        int fs = ov.value("font_size", 48);
        std::string color = ov.value("color", "white");
        chain += ",drawtext=text='" + escaped + "':fontsize=" +
                 std::to_string(fs) + ":fontcolor=" + color +
                 ":x=" + x + ":y=" + y +
                 ":shadowcolor=black:shadowx=2:shadowy=2";
    }
    // subtitle file overlay — whisper sidecar writes /tmp/cc_subs.srt
    // drawtext with a textfile that updates each line
    // shortcut: file-based sub overlay; proper ASS overlay needs libass build
    return chain;
}

std::string video_filter(const std::string& scene, const json& cam,
                         const json& screen, const json& pip,
                         const std::string& encoder,
                         const json& overlay) {
    int w = cam.value("width", 1280), h = cam.value("height", 720);
    std::string crop = crop_filter(cam);
    std::string ov_chain = overlay_filters(overlay, w, h);
    const char* tail = encoder == "h264_vaapi" ? "format=nv12,hwupload[v]"
                                               : "format=yuv420p[v]";
    if (scene == "camera") {
        return "[0:v]" + crop + "scale=" + std::to_string(w) + ":" +
               std::to_string(h) + ov_chain + "," + tail;
    }
    std::string pos = replace_all(PIP_POS[pip_index(pip.value("position", "br"))],
                                  "{m}", std::to_string(pip.value("margin", 24)));
    return "[0:v]" + crop + "scale=" + std::to_string(pip.value("width", 480)) + ":-2[cam];"
           "[1:v]scale=" + std::to_string(screen.value("width", 1920)) + ":" +
           std::to_string(screen.value("height", 1080)) + "[scr];"
           "[scr][cam]overlay=" + pos + ov_chain + "[o];[o]" + tail;
}

static std::vector<std::string> concat(std::vector<std::string> a,
                                       std::vector<std::string> b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

std::vector<std::string> camera_input_args(const json& cam) {
    return {"-f", "v4l2",
            "-framerate", std::to_string(cam["fps"].get<int>()),
            "-video_size", std::to_string(cam["width"].get<int>()) + "x" +
                           std::to_string(cam["height"].get<int>()),
            "-thread_queue_size", "512",
            "-i", cam["device"].get<std::string>()};
}

std::vector<std::string> pipe_input_args(const json& cam) {
    return {"-f", "rawvideo", "-pix_fmt", "rgb24",
            "-s", std::to_string(cam["width"].get<int>()) + "x" +
                  std::to_string(cam["height"].get<int>()),
            "-r", std::to_string(cam["fps"].get<int>()),
            "-i", "-"};
}

std::vector<std::string> screen_input_args(const json& screen) {
    return {"-f", "x11grab",
            "-framerate", std::to_string(screen["fps"].get<int>()),
            "-video_size", std::to_string(screen["width"].get<int>()) + "x" +
                           std::to_string(screen["height"].get<int>()),
            "-thread_queue_size", "512",
            "-i", screen["display"].get<std::string>()};
}

std::vector<std::string> audio_input_args(const json& audio,
                                          const std::string& source) {
    if (source == "lavfi") {
        // synthetic audio for --smoke / --smoke-seg (no device needed),
        // bounded so the smoke run self-terminates
        return {"-f", "lavfi", "-i", "sine=frequency=440:duration=4"};
    }
    return {"-f", "pulse", "-thread_queue_size", "512",
            "-i", audio["device"].get<std::string>()};
}

std::vector<std::string> encoder_args(const json& video) {
    int br = video.value("bitrate_k", 4500);
    std::vector<std::string> args;
    if (video.value("encoder", "libx264") == "h264_vaapi") {
        // hardware encode: Intel/AMD iGPU. The real "fastest and lightest".
        args = {"-init_hw_device", "vaapi=va:" + video.value("vaapi_device",
                                                          std::string("/dev/dri/renderD128")),
                "-filter_hw_device", "va",
                "-c:v", "h264_vaapi",
                "-b:v", std::to_string(br) + "k",
                "-maxrate", std::to_string(br) + "k",
                "-bufsize", std::to_string(2 * br) + "k",
                "-g", std::to_string(video.value("gop", 60)),
                "-keyint_min", std::to_string(video.value("gop", 60)),
                "-sc_threshold", "0",
                "-c:a", "aac", "-b:a", "128k", "-ar", "44100", "-ac", "2"};
    } else {
        args = {"-c:v", "libx264", "-preset", video.value("preset", "veryfast"),
                "-tune", "zerolatency",
                "-b:v", std::to_string(br) + "k",
                "-maxrate", std::to_string(br) + "k",
                "-bufsize", std::to_string(2 * br) + "k",
                "-g", std::to_string(video.value("gop", 60)),
                "-keyint_min", std::to_string(video.value("gop", 60)),
                "-sc_threshold", "0", "-pix_fmt", "yuv420p",
                "-c:a", "aac", "-b:a", "128k", "-ar", "44100", "-ac", "2"};
    }
    return args;
}

std::vector<std::string> build_command(const std::string& scene, const json& cam,
                                       const json& screen, const json& audio,
                                       const json& pip, const json& video,
                                       const json& outputs,
                                       const std::string& record_path,
                                       const std::string& hls_path,
                                       const std::string& bg_mode,
                                       const std::string& ffmpeg,
                                       const std::string& audio_source,
                                       const json& overlay) {
    bool processed = bg_mode != "none";
    std::vector<std::string> args = {ffmpeg, "-hide_banner", "-loglevel",
                                     "warning", "-nostdin",
                                     // Enable ffmpeg progress output for stats
                                     "-progress", "pipe:2"};
    args = concat(args, processed ? pipe_input_args(cam) : camera_input_args(cam));
    if (scene == "screen+cam") args = concat(args, screen_input_args(screen));
    args = concat(args, audio_input_args(audio, audio_source));

    // Build filter chain: crop/zoom -> scene composite -> overlay -> subtitle
    std::string vf = video_filter(scene, cam, screen, pip,
                                  video.value("encoder", "libx264"), overlay);
    // Subtitle file overlay: whisper plugin writes /tmp/cc/subtitle.txt
    // drawtext reload=1 re-reads the file every frame — zero latency update
    vf += ",drawtext=textfile=/tmp/cc/subtitle.txt"
          ":reload=1:fontsize=42:fontcolor=white"
          ":x=(w-text_w)/2:y=h-text_h-40"
          ":shadowcolor=black@0.8:shadowx=2:shadowy=2"
          ":box=1:boxcolor=black@0.4:boxborderw=8";

    args.push_back("-filter_complex");
    args.push_back(vf);
    args.push_back("-map"); args.push_back("[v]");
    args.push_back("-map"); args.push_back(scene == "screen+cam" ? "2:a" : "1:a");
    args = concat(args, encoder_args(video));
    args.push_back("-f"); args.push_back("tee");
    args.push_back(tee_spec(outputs, record_path, hls_path));
    return args;
}

std::vector<std::string> capture_command(const json& cam,
                                         const std::string& ffmpeg,
                                         const std::string& source) {
    std::vector<std::string> args = {ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin"};
    if (source == "keytest") {
        // whole frame IS the chroma color: the key path replaces it everywhere
        args.push_back("-f");
        args.push_back("lavfi");
        args.push_back("-i");
        args.push_back("color=c=0x00b140:size=" +
                       std::to_string(cam["width"].get<int>()) + "x" +
                       std::to_string(cam["height"].get<int>()) + ":rate=" +
                       std::to_string(cam["fps"].get<int>()) + ":duration=4");
    } else if (source == "lavfi") {
        args.push_back("-f");
        args.push_back("lavfi");
        args.push_back("-i");
        // bounded source (duration is a filter option: input -t does not
        // reliably bound lavfi sources)
        args.push_back("testsrc2=size=" + std::to_string(cam["width"].get<int>()) + "x" +
                       std::to_string(cam["height"].get<int>()) + ":rate=" +
                       std::to_string(cam["fps"].get<int>()) + ":duration=4");
    } else {
        args.push_back("-f");
        args.push_back("v4l2");
        args.push_back("-framerate");
        args.push_back(std::to_string(cam["fps"].get<int>()));
        args.push_back("-video_size");
        args.push_back(std::to_string(cam["width"].get<int>()) + "x" +
                       std::to_string(cam["height"].get<int>()));
        args.push_back("-thread_queue_size");
        args.push_back("512");
        args.push_back("-i");
        args.push_back(cam["device"].get<std::string>());
    }
    args.push_back("-vf");
    args.push_back("scale=" + std::to_string(cam["width"].get<int>()) + ":" +
                   std::to_string(cam["height"].get<int>()));
    args.push_back("-f");
    args.push_back("rawvideo");
    args.push_back("-pix_fmt");
    args.push_back("rgb24");
    args.push_back("-");
    return args;
}

std::vector<std::string> build_smoke_command(const std::string& ffmpeg,
                                             const std::string& out_dir,
                                             int seconds) {
    // lavfi sources: no camera, no audio device, no OS dependencies.
    // Filenames are RELATIVE because the caller runs ffmpeg with cwd=out_dir:
    // Windows paths contain ':' and backslashes that the tee spec would eat.
    std::vector<std::string> args = {ffmpeg, "-hide_banner", "-loglevel",
                                     "warning", "-nostdin",
                                     "-f", "lavfi",
                                     "-i", "testsrc2=size=640x360:rate=15:duration=" +
                                         std::to_string(seconds),
                                     "-f", "lavfi",
                                     "-i", "sine=frequency=440:duration=" +
                                         std::to_string(seconds),
                                     "-filter_complex",
                                     "[0:v]scale=640:360,format=yuv420p[v]",
                                     "-map", "[v]", "-map", "1:a"};
    auto enc = encoder_args(json{{"bitrate_k", 800}, {"preset", "ultrafast"},
                                 {"gop", 30}, {"encoder", "libx264"}});
    args.insert(args.end(), enc.begin(), enc.end());
    args.push_back("-f");
    args.push_back("tee");
    // Two sinks + one preview: proves the multi-sink fanout, not just recording.
    args.push_back("[f=mp4]smoke-a.mp4|[f=mp4]smoke-b.mp4|[f=hls:hls_time=2:"
                   "hls_list_size=5:hls_flags=delete_segments]preview.m3u8");
    return args;
}

std::vector<std::string> preview_command(const json& cam, const json& audio,
                                         const std::string& hls_path,
                                         const std::string& ffmpeg) {
    // Low-latency, low-quality preview: ultrafast x264 at 1500k, HLS only.
    std::vector<std::string> args = {ffmpeg, "-hide_banner", "-loglevel", "warning",
        "-nostdin"};
    auto cam_args = camera_input_args(cam);
    args.insert(args.end(), cam_args.begin(), cam_args.end());
    auto aud_args = audio_input_args(audio, "default");
    args.insert(args.end(), aud_args.begin(), aud_args.end());
    int w = cam.value("width", 1280), h = cam.value("height", 720);
    args.insert(args.end(), {"-filter_complex",
        "[0:v]scale=" + std::to_string(w) + ":" + std::to_string(h) +
        ",format=yuv420p[v]",
        "-map", "[v]", "-map", "1:a",
        "-c:v", "libx264", "-preset", "ultrafast", "-tune", "zerolatency",
        "-b:v", "1500k", "-maxrate", "1500k", "-bufsize", "3000k",
        "-g", "30", "-keyint_min", "30", "-sc_threshold", "0",
        "-pix_fmt", "yuv420p",
        "-c:a", "aac", "-b:a", "64k", "-ar", "44100", "-ac", "2",
        "-f", "hls",
        "-hls_time", "1",
        "-hls_list_size", "3",
        "-hls_flags", "delete_segments+omit_endlist",
        hls_path});
    return args;
}

std::string redact(std::string line, const std::vector<std::string>& secrets) {
    for (const auto& s : secrets)
        if (!s.empty()) {
            size_t p;
            while ((p = line.find(s)) != std::string::npos)
                line.replace(p, s.size(), "***");
        }
    return line;
}

} // namespace pipeline
