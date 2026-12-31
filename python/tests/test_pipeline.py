"""Offline tests for the FFmpeg builders. Run: python tests/test_pipeline.py
(no ffmpeg, no camera, no numpy needed). Also runnable by pytest."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from curvecast import pipeline  # noqa: E402

CAM = {"device": "/dev/video0", "width": 1280, "height": 720, "fps": 30}
SCR = {"display": ":0.0", "width": 1920, "height": 1080, "fps": 30}
AUD = {"device": "default"}
PIP = {"position": "br", "width": 480, "margin": 24}
VID = {"bitrate_k": 4500, "preset": "veryfast", "gop": 60}
OUT = [{"url": "rtmp://a/app", "key": "K1"}, {"url": "rtmp://b/app", "key": "K2"}]


def test_tee_spec():
    spec = pipeline.tee_spec(OUT, record_path="/r/x.mp4", hls_path="/l/p.m3u8")
    parts = spec.split("|")
    assert len(parts) == 4, parts
    assert parts[0].startswith("[f=flv:onfail=ignore]rtmp://a/app/K1")
    assert parts[2] == "[f=mp4]/r/x.mp4"
    assert parts[3].startswith("[f=hls:hls_time=2") and parts[3].endswith("/l/p.m3u8")


def test_pip_positions():
    assert pipeline.PIP_POS["br"].format(m=24) == "W-w-24:H-h-24"
    assert pipeline.PIP_POS["tl"].format(m=10) == "10:10"
    assert pipeline.PIP_POS["tr"].format(m=16) == "W-w-16:16"


def test_filter_camera_only():
    f = pipeline.video_filter("camera", CAM, SCR, PIP)
    assert f == "[0:v]scale=1280:720,format=yuv420p[v]"


def test_filter_screen_cam():
    f = pipeline.video_filter("screen+cam", CAM, SCR, PIP)
    assert f.startswith("[0:v]scale=480:-2[cam];")
    assert "[scr][cam]overlay=W-w-24:H-h-24[v]" in f


def test_command_camera_no_bg():
    args = pipeline.build_command("camera", CAM, SCR, AUD, PIP, VID, OUT,
                                  background_mode="none")
    assert "v4l2" in args and "/dev/video0" in args
    assert "x11grab" not in args
    i = args.index("-map")
    assert args[i + 1] == "[v]" and args[i + 3] == "1:a"
    assert args[-1].count("[f=flv") == 2


def test_command_screen_cam_no_bg():
    args = pipeline.build_command("screen+cam", CAM, SCR, AUD, PIP, VID, OUT,
                                  background_mode="none")
    assert "x11grab" in args and ":0.0" in args
    i = args.index("-map")
    assert args[i + 3] == "2:a"


def test_command_bg_uses_pipe():
    args = pipeline.build_command("camera", CAM, SCR, AUD, PIP, VID, OUT,
                                  background_mode="blur")
    assert args[args.index("-i") + 1] == "-"          # stdin rawvideo input
    assert "v4l2" not in args                          # camera enters via pipe
    i = args.index("-map")
    assert args[i + 3] == "1:a"


def test_capture_command():
    args = pipeline.capture_command(CAM)
    assert args[args.index("-i") + 1] == "/dev/video0"
    assert "rawvideo" in args and args[-1] == "-"


def test_encoder_args():
    e = pipeline.encoder_args(VID)
    assert e[e.index("-b:v") + 1] == "4500k"
    assert e[e.index("-bufsize") + 1] == "9000k"
    assert e[e.index("-preset") + 1] == "veryfast"


def test_redact():
    line = "rtmp://live.twitch.tv/app/secret_key_123 failed"
    assert pipeline.redact(line, "secret_key_123") == "rtmp://live.twitch.tv/app/*** failed"
    assert pipeline.redact("clean", "") == "clean"


def test_substack_platform_defaults():
    sub = pipeline.DEFAULT_OUTPUTS["substack"]
    assert sub["url"].startswith("rtmp://global-live.mux.com")
    assert sub["enabled"] is False and sub["key"] == ""
    cfg = {"outputs": {"substack": {"enabled": True,
                                    "url": sub["url"], "key": "S"}}}
    outs = pipeline.enabled_outputs(cfg)
    assert len(outs) == 1 and outs[0]["key"] == "S"
    spec = pipeline.tee_spec(outs)
    assert spec.startswith("[f=flv:onfail=ignore]rtmp://global-live.mux.com:5252/app/S")


def test_config_tri_state_keys():
    from curvecast.config import Config
    import json, tempfile, os
    d = tempfile.mkdtemp()
    p = os.path.join(d, "config.json")
    with open(p, "w") as f:
        json.dump({"outputs": {"twitch": {"enabled": True, "key": "OLD"}}}, f)
    cfg = Config(p)
    assert cfg.public()["outputs"]["twitch"]["has_key"] is True
    cfg.apply_overrides({"outputs": {"twitch": {"enabled": True}}})
    assert cfg["outputs"]["twitch"]["key"] == "OLD"        # absent = keep
    cfg.apply_overrides({"outputs": {"twitch": {"key": ""}}})
    assert cfg["outputs"]["twitch"]["key"] == ""           # "" = clear
    cfg.apply_overrides({"outputs": {"twitch": {"key": "NEW"}}})
    assert cfg["outputs"]["twitch"]["key"] == "NEW"        # value = set
    assert "key" not in cfg.public()["outputs"]["twitch"]


def main():
    tests = [(n, f) for n, f in sorted(globals().items()) if n.startswith("test_")]
    failed = 0
    for name, fn in tests:
        try:
            fn()
            print(f"  PASS {name}")
        except AssertionError as e:
            failed += 1
            print(f"  FAIL {name}: {e}")
    print(f"{len(tests) - failed}/{len(tests)} tests passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
