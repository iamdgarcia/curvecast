// pipeline.h — pure FFmpeg command builders (no I/O, fully unit-tested).
// Ported 1:1 from the python/ reference (v0.1); additions: hardware VAAPI.
#pragma once
#include <string>
#include <vector>
#include "vendor/json.hpp"

using json = nlohmann::json;

namespace pipeline {

// Camera PiP position -> overlay expression template (W/H base, w/h overlay).
extern const char* PIP_POS[4]; // tl, tr, bl, br
extern json DEFAULT_OUTPUTS;

std::string rtmp_target(const json& out);

// One encode -> N sinks via the tee muxer. onfail=ignore keeps the stream
// alive when one platform hiccups.
std::string tee_spec(const json& outputs, const std::string& record_path,
                     const std::string& hls_path);

json enabled_outputs(const json& cfg);

std::string video_filter(const std::string& scene, const json& cam,
                         const json& screen, const json& pip,
                         const std::string& encoder = "libx264",
                         const json& overlay = json::object());

std::vector<std::string> camera_input_args(const json& cam);
std::vector<std::string> pipe_input_args(const json& cam);
std::vector<std::string> screen_input_args(const json& screen);
std::vector<std::string> audio_input_args(const json& audio,
                                          const std::string& source = "pulse");
std::vector<std::string> encoder_args(const json& video);

// Full argv for the encoder FFmpeg. bg_mode != "none" means input 0 is the
// processed camera pipe (seg module feeds stdin); otherwise the V4L2 device.
std::vector<std::string> build_command(const std::string& scene, const json& cam,
                                       const json& screen, const json& audio,
                                       const json& pip, const json& video,
                                       const json& outputs,
                                       const std::string& record_path,
                                       const std::string& hls_path,
                                       const std::string& bg_mode,
                                       const std::string& ffmpeg = "ffmpeg",
                                       const std::string& audio_source = "pulse",
                                       const json& overlay = json::object());

// Capture-only FFmpeg feeding raw RGB frames to the background remover.
// source: "v4l2" (device) or "lavfi" (synthetic, for --smoke-seg).
// Lightweight preview-only pipeline: camera → HLS, no encode quality targets.
std::vector<std::string> preview_command(const json& cam, const json& audio,
                                         const std::string& hls_path,
                                         const std::string& ffmpeg);

std::vector<std::string> capture_command(const json& cam,
                                         const std::string& ffmpeg = "ffmpeg",
                                         const std::string& source = "v4l2");

// --smoke: lavfi inputs (no camera needed) tee'd to two MP4s + HLS. Proves
// the whole fanout path on any machine with ffmpeg (CI included).
std::vector<std::string> build_smoke_command(const std::string& ffmpeg,
                                             const std::string& out_dir,
                                             int seconds = 6);

// Mask stream keys in diagnostics. A key must never reach the UI or logs.
std::string redact(std::string line, const std::vector<std::string>& secrets);

} // namespace pipeline
