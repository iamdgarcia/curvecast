"""FFmpeg command builders for CurveCast.

Pure functions: no subprocess, no I/O. Everything here is unit-tested in
tests/test_pipeline.py, so pipeline changes are provable without a camera.

The core idea (same as midulive, ported to Linux): ONE FFmpeg encode, fanned
out to N destinations with the `tee` muxer. One encoder, many RTMP servers,
plus a local recording and an HLS preview for the control panel.
"""

# Camera PiP position -> overlay expression (margin substituted at build time).
# W/H are the base (screen) size, w/h the overlay (camera) size.
PIP_POS = {
    "tl": "{m}:{m}",
    "tr": "W-w-{m}:{m}",
    "bl": "{m}:H-h-{m}",
    "br": "W-w-{m}:H-h-{m}",
}

# Well-known RTMP ingest endpoints (config defaults; all editable).
# Substack: ingest runs on MUX; the dashboard shows the exact server URL + a
# fresh stream key per stream (Create -> Live video -> Go live with stream key).
DEFAULT_OUTPUTS = {
    "twitch": {"enabled": False, "url": "rtmp://live.twitch.tv/app", "key": ""},
    "youtube": {"enabled": False, "url": "rtmp://a.rtmp.youtube.com/live2", "key": ""},
    "kick": {"enabled": False, "url": "rtmps://fa723fc1b171.global-contribute.live-video.net/app", "key": ""},
    "substack": {"enabled": False, "url": "rtmp://global-live.mux.com:5252/app", "key": ""},
    "custom": {"enabled": False, "url": "", "key": ""},
}


def rtmp_target(out):
    """Full RTMP URL for one destination (url + stream key)."""
    base = out["url"].rstrip("/")
    key = out.get("key", "")
    return f"{base}/{key}" if key else base


def tee_spec(outputs, record_path=None, hls_path=None):
    """Build the tee muxer spec: one encode -> N sinks.

    onfail=ignore keeps the stream alive when one platform hiccups.
    """
    specs = [f"[f=flv:onfail=ignore]{rtmp_target(o)}" for o in outputs]
    if record_path:
        specs.append(f"[f=mp4]{record_path}")
    if hls_path:
        specs.append(
            "[f=hls:hls_time=2:hls_list_size=5:hls_flags=delete_segments]" + hls_path
        )
    return "|".join(specs)


def enabled_outputs(cfg):
    outs = cfg["outputs"]
    return [outs[name] for name in ("twitch", "youtube", "kick", "substack", "custom")
            if name in outs and outs[name].get("enabled")
            and outs[name].get("url")]


def video_filter(scene, cam, screen, pip):
    """filter_complex for the chosen scene.

    Input 0 is always the camera (device or processed pipe), input 1 (when
    present) the screen grab. Audio is mapped separately.
    """
    if scene == "camera":
        return f"[0:v]scale={cam['width']}:{cam['height']},format=yuv420p[v]"
    pos = PIP_POS[pip["position"]].format(m=pip["margin"])
    return (
        f"[0:v]scale={pip['width']}:-2[cam];"
        f"[1:v]scale={screen['width']}:{screen['height']},format=yuv420p[scr];"
        f"[scr][cam]overlay={pos}[v]"
    )


def camera_input_args(cam):
    """Direct V4L2 capture (no background removal path)."""
    return ["-f", "v4l2",
            "-framerate", str(cam["fps"]),
            "-video_size", f"{cam['width']}x{cam['height']}",
            "-thread_queue_size", "512",
            "-i", cam["device"]]


def pipe_input_args(cam):
    """Processed-camera input: raw RGB frames fed by seg.CameraProcessor."""
    return ["-f", "rawvideo", "-pix_fmt", "rgb24",
            "-s", f"{cam['width']}x{cam['height']}",
            "-r", str(cam["fps"]),
            "-i", "-"]


def screen_input_args(screen):
    return ["-f", "x11grab",
            "-framerate", str(screen["fps"]),
            "-video_size", f"{screen['width']}x{screen['height']}",
            "-thread_queue_size", "512",
            "-i", screen["display"]]


def audio_input_args(audio):
    return ["-f", "pulse", "-thread_queue_size", "512", "-i", audio["device"]]


def encoder_args(video):
    br = video["bitrate_k"]
    return ["-c:v", "libx264", "-preset", video["preset"], "-tune", "zerolatency",
            "-b:v", f"{br}k", "-maxrate", f"{br}k", "-bufsize", f"{2 * br}k",
            "-g", str(video["gop"]), "-keyint_min", str(video["gop"]),
            "-sc_threshold", "0", "-pix_fmt", "yuv420p",
            "-c:a", "aac", "-b:a", "128k", "-ar", "44100", "-ac", "2"]


def build_command(scene, cam, screen, audio, pip, video,
                  outputs, record_path=None, hls_path=None,
                  background_mode="none", ffmpeg="ffmpeg"):
    """Full argv for the encoder FFmpeg.

    When background_mode != "none" input 0 is the processed camera pipe and
    seg.CameraProcessor must be feeding its stdin. Otherwise input 0 is the
    V4L2 device directly.
    """
    processed = background_mode != "none"
    args = [ffmpeg, "-hide_banner", "-loglevel", "warning", "-nostdin"]
    if processed:
        args += pipe_input_args(cam)
    else:
        args += camera_input_args(cam)
    if scene == "screen+cam":
        args += screen_input_args(screen)
    args += audio_input_args(audio)

    audio_idx = 2 if scene == "screen+cam" else 1
    args += ["-filter_complex", video_filter(scene, cam, screen, pip),
             "-map", "[v]", "-map", f"{audio_idx}:a"]
    args += encoder_args(video)
    args += ["-f", "tee", tee_spec(outputs, record_path, hls_path)]
    return args


def capture_command(cam, ffmpeg="ffmpeg"):
    """Capture-only FFmpeg that feeds raw RGB frames to the background
    removal processor (stdout)."""
    return [ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin",
            "-f", "v4l2",
            "-framerate", str(cam["fps"]),
            "-video_size", f"{cam['width']}x{cam['height']}",
            "-thread_queue_size", "512",
            "-i", cam["device"],
            "-vf", f"scale={cam['width']}:{cam['height']}",
            "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]


def redact(line, *secrets):
    """Mask stream keys in diagnostics. A key must never reach the UI/log."""
    for s in secrets:
        if s:
            line = line.replace(s, "***")
    return line
