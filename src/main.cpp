// main.cpp — CLI: serve | --list-cameras | --selftest | --smoke.
#include <cstdio>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <string>
#include "config.h"
#include "detect.h"
#include "engine.h"
#include "pipeline.h"
#include "server.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
static std::string exe_dir() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path().string();
}
#else
#include <unistd.h>
static std::string exe_dir() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return ".";
    buf[n] = 0;
    return std::filesystem::path(buf).parent_path().string();
}
#endif

namespace fs = std::filesystem;

// ---- offline unit tests (pure builders; run: curvecast --selftest) --------
static int CHECKS = 0, FAILED = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++CHECKS;                                                       \
        if (!(cond)) {                                                  \
            ++FAILED;                                                   \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

static bool contains(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s) return true;
    return false;
}

static bool has_substr(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x.find(s) != std::string::npos) return true;
    return false;
}

static void test_tee_spec() {
    json outs = json::array();
    outs.push_back(json{{"url", "rtmp://a/app"}, {"key", "K1"}});
    outs.push_back(json{{"url", "rtmp://b/app"}, {"key", "K2"}});
    std::string spec = pipeline::tee_spec(outs, "/r/x.mp4", "/l/p.m3u8");
    CHECK(spec == "[f=flv:onfail=ignore]rtmp://a/app/K1|"
                  "[f=flv:onfail=ignore]rtmp://b/app/K2|[f=mp4]/r/x.mp4|"
                  "[f=hls:hls_time=2:hls_list_size=5:hls_flags=delete_segments]/l/p.m3u8");
}

static void test_filters() {
    json cam = {{"device", "/dev/video0"}, {"width", 1280}, {"height", 720}, {"fps", 30}};
    json scr = {{"display", ":0.0"}, {"width", 1920}, {"height", 1080}, {"fps", 30}};
    json pip = {{"position", "br"}, {"width", 480}, {"margin", 24}};
    CHECK(pipeline::video_filter("camera", cam, scr, pip) ==
          "[0:v]scale=1280:720,format=yuv420p[v]");
    std::string f = pipeline::video_filter("screen+cam", cam, scr, pip);
    CHECK(f.find("[0:v]scale=480:-2[cam];") == 0);
    CHECK(f.find("[scr][cam]overlay=W-w-24:H-h-24[o];[o]format=yuv420p[v]") !=
          std::string::npos);
    pip["position"] = "tl";
    CHECK(pipeline::video_filter("screen+cam", cam, scr, pip).find("overlay=24:24[") !=
          std::string::npos);
    // vaapi tail swaps yuv420p for nv12+hwupload
    CHECK(pipeline::video_filter("camera", cam, scr, pip, "h264_vaapi") ==
          "[0:v]scale=1280:720,format=nv12,hwupload[v]");
}

static void test_command_shapes() {
    json cam = {{"device", "/dev/video0"}, {"width", 1280}, {"height", 720}, {"fps", 30}};
    json scr = {{"display", ":0.0"}, {"width", 1920}, {"height", 1080}, {"fps", 30}};
    json audio = {{"device", "default"}};
    json pip = {{"position", "br"}, {"width", 480}, {"margin", 24}};
    json video = {{"encoder", "libx264"}, {"bitrate_k", 4500}, {"preset", "veryfast"}, {"gop", 60}};
    json outs = json::array();
    outs.push_back(json{{"url", "rtmp://a/app"}, {"key", "K1"}});

    auto args = pipeline::build_command("camera", cam, scr, audio, pip, video,
                                        outs, "", "", "none");
    CHECK(contains(args, "v4l2") && contains(args, "/dev/video0"));
    CHECK(!contains(args, "x11grab"));
    for (size_t i = 0; i + 1 < args.size(); ++i)
        if (args[i] == "-map" && args[i + 1] == "[v]") { CHECK(args[i + 3] == "1:a"); }

    auto args2 = pipeline::build_command("screen+cam", cam, scr, audio, pip,
                                         video, outs, "", "", "none");
    CHECK(contains(args2, "x11grab") && contains(args2, ":0.0"));
    for (size_t i = 0; i + 1 < args2.size(); ++i)
        if (args2[i] == "-map" && args2[i + 1] == "[v]") { CHECK(args2[i + 3] == "2:a"); }

    // background mode on: camera enters via the rawvideo pipe
    auto args3 = pipeline::build_command("camera", cam, scr, audio, pip, video,
                                         outs, "", "", "blur");
    CHECK(contains(args3, "rawvideo") && contains(args3, "-"));
    CHECK(!contains(args3, "v4l2"));
    // vaapi: hardware encoder, no x264, nv12+hwupload in the filter
    json vvaapi = video;
    vvaapi["encoder"] = "h264_vaapi";
    auto args4 = pipeline::build_command("camera", cam, scr, audio, pip,
                                         vvaapi, outs, "", "", "none");
    CHECK(contains(args4, "h264_vaapi") && !contains(args4, "libx264"));
    CHECK(contains(args4, "-init_hw_device"));
    CHECK(has_substr(args4, "format=nv12,hwupload[v]"));
    CHECK(!has_substr(args4, "format=yuv420p"));
}

static void test_config_privacy() {
    json cfg = config::defaults();
    cfg["outputs"]["twitch"]["key"] = "OLD";
    json pub = config::public_view(cfg);
    CHECK(pub["outputs"]["twitch"]["has_key"] == true);
    CHECK(pub["outputs"]["twitch"].contains("key") == false);

    config::apply_overrides(cfg, json::parse(
        "{\"outputs\":{\"twitch\":{\"enabled\":true}}}"));
    CHECK(cfg["outputs"]["twitch"]["key"] == "OLD");      // absent = keep
    config::apply_overrides(cfg, json::parse(
        "{\"outputs\":{\"twitch\":{\"key\":\"\"}}}"));
    CHECK(cfg["outputs"]["twitch"]["key"] == "");         // "" = clear
    config::apply_overrides(cfg, json::parse(
        "{\"outputs\":{\"twitch\":{\"key\":\"NEW\"}}}"));
    CHECK(cfg["outputs"]["twitch"]["key"] == "NEW");      // value = set
}

static void test_redact() {
    CHECK(pipeline::redact("url/secret_key_123 failed", {"secret_key_123"}) ==
          "url/*** failed");
    CHECK(pipeline::redact("clean", {""}) == "clean");
}

static int selftest() {
    test_tee_spec();
    test_filters();
    test_command_shapes();
    test_config_privacy();
    test_redact();
    std::printf("%d/%d tests passed\n", CHECKS - FAILED, CHECKS);
    return FAILED == 0 ? 0 : 1;
}

// ---- smoke: lavfi fanout E2E (no camera; any OS with ffmpeg) --------------
static int smoke(const std::string& ffmpeg) {
    auto dir = fs::temp_directory_path() /
               ("curvecast-smoke-" + std::to_string((int)time(nullptr)));
    std::error_code ec;
    fs::create_directories(dir, ec);
    auto args = pipeline::build_smoke_command(ffmpeg, dir.string(), 6);
    std::printf("smoke: %s\n", dir.string().c_str());
    Proc* p = Proc::spawn(args, false, dir.string());
    if (!p) {
        std::printf("FAIL: could not spawn ffmpeg (is it on PATH?)\n");
        std::printf("cmd:");
        for (const auto& a : args) std::printf(" %s", a.c_str());
        std::printf("\n");
        return 1;
    }
    std::string line;
    while (p->read_err_line(line)) std::printf("  ffmpeg: %s\n", line.c_str());
    if (!p->wait_exit(20000)) {
        std::printf("FAIL: ffmpeg did not exit\n");
        p->kill_hard();
        delete p;
        return 1;
    }
    delete p;
    bool ok = true;
    for (const char* f : {"smoke-a.mp4", "smoke-b.mp4", "preview.m3u8"}) {
        std::error_code e2;
        auto sz = fs::exists(dir / f, e2) && !e2 ? fs::file_size(dir / f) : 0;
        std::printf("  %-14s %zu bytes\n", f, (size_t)sz);
        // m3u8 is a playlist (tiny); both mp4s must be real video (>10KB)
        if (sz < 100) ok = false;
        if (std::string(f).find(".mp4") != std::string::npos && sz < 10000) ok = false;
    }
    std::printf(ok ? "smoke OK\n" : "smoke FAILED\n");
    if (ok) fs::remove_all(dir, ec);
    return ok ? 0 : 1;
}

// ---- entry ----------------------------------------------------------------
static void usage() {
    std::printf(
        "curvecast v0.2.0 (C++)\n"
        "usage: curvecast [--config config.json] [--host 127.0.0.1] [--port 8080]\n"
        "                 [--ffmpeg path] [--list-cameras] [--selftest] [--smoke]\n");
}

int main(int argc, char** argv) {
    std::string config_path = "config.json";
    std::string host = "127.0.0.1";
    int port = 8080;
    std::string ffmpeg = "ffmpeg";
    bool list_cams = false, do_selftest = false, do_smoke = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&](const char* def) {
            return (i + 1 < argc) ? std::string(argv[++i]) : std::string(def);
        };
        if (a == "--config") config_path = next("config.json");
        else if (a == "--host") host = next("127.0.0.1");
        else if (a == "--port") port = std::stoi(next("8080"));
        else if (a == "--ffmpeg") ffmpeg = next("ffmpeg");
        else if (a == "--list-cameras") list_cams = true;
        else if (a == "--selftest") do_selftest = true;
        else if (a == "--smoke") do_smoke = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else { std::printf("unknown arg: %s\n", a.c_str()); usage(); return 2; }
    }

    if (do_selftest) return selftest();
    if (do_smoke) return smoke(ffmpeg);
    if (list_cams) {
        std::printf("%s\n", detect::scan_all().dump(2).c_str());
        return 0;
    }

    fs::path base = fs::absolute(fs::path(config_path)).parent_path();
    std::string static_dir = (fs::path(exe_dir()) / "static").string();
    if (!fs::exists(static_dir + "/index.html"))
        static_dir = (fs::current_path() / "static").string();
    Session session(base.string(), ffmpeg);
    return serve(host, port, config_path, base.string(), static_dir, ffmpeg,
                 session);
}
