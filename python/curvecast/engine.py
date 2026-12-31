"""Live session lifecycle: build the FFmpeg pipeline, own its processes,
report honest status. One session at a time."""
import time
from collections import deque
from pathlib import Path

from . import pipeline
from .config import Config


def hex_to_rgb(s):
    s = (s or "").lstrip("#")
    if len(s) == 6:
        return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))
    return (26, 34, 51)


class Session:
    def __init__(self, cfg: Config, base_dir: Path):
        self.cfg = cfg
        self.base = Path(base_dir)
        self.state = "idle"          # idle | live | error
        self.started_at = None
        self.error = None
        self.proc = None             # encoder FFmpeg
        self.processor = None        # seg.CameraProcessor or None
        self.tail = deque(maxlen=20)
        self.scene = None
        self.mode = None

    @property
    def running(self):
        return self.proc is not None and self.proc.poll() is None

    def _bg_image(self):
        path = self.cfg["background"].get("image") or ""
        if self.cfg["background"]["mode"] == "image" and path:
            import cv2
            img = cv2.imread(path, cv2.IMREAD_COLOR)
            if img is not None:
                return cv2.cvtColor(img, cv2.COLOR_BGR2RGB)
        return None

    def start(self):
        if self.running:
            return False
        cfg = self.cfg
        mode = cfg["background"]["mode"]
        scene = cfg["scene"]
        outputs = pipeline.enabled_outputs(cfg)
        record = cfg["record"].get("enabled")
        has_dests = bool(outputs)

        if not has_dests and not record:
            self.state, self.error = "error", "no destinations enabled and recording off: nothing to run"
            return False

        rec_dir = self.base / "recordings"
        rec_dir.mkdir(parents=True, exist_ok=True)
        live_dir = self.base / "live"
        live_dir.mkdir(parents=True, exist_ok=True)
        record_path = str(rec_dir / (time.strftime("rec-%Y%m%d-%H%M%S") + ".mp4")) \
            if record else None
        hls_path = str(live_dir / "preview.m3u8")

        args = pipeline.build_command(
            scene, cfg["camera"], cfg["screen"], cfg["audio"], cfg["pip"],
            cfg["video"], outputs, record_path, hls_path, background_mode=mode)
        self.proc = None
        self.processor = None
        try:
            if mode != "none":
                # capture chain feeds raw frames to the encoder stdin
                from .seg import CameraProcessor, BgUnavailable
                try:
                    import mediapipe  # noqa: F401
                except ImportError:
                    raise BgUnavailable(
                        "background removal needs mediapipe: pip install mediapipe")
                enc = _spawn(args, stdin=True)
                cap_args = pipeline.capture_command(cfg["camera"])
                self.processor = CameraProcessor(
                    cap_args, enc.stdin, cfg["camera"]["width"],
                    cfg["camera"]["height"], mode,
                    color_rgb=hex_to_rgb(cfg["background"].get("color")),
                    image_rgb=self._bg_image())
                self.processor.start()
                self.proc = enc
                if self.processor.error:
                    raise RuntimeError(self.processor.error)
            else:
                self.proc = _spawn(args, stdin=False)
        except (OSError, RuntimeError, ImportError) as e:
            self.state, self.error = "error", str(e)
            self._teardown()
            return False

        self.scene, self.mode = scene, mode
        self.started_at = time.time()
        self.state, self.error = "live", None
        self._monitor()
        return True

    def _monitor(self):
        import threading
        def watch():
            p, key = self.proc, self._stream_key()
            for line in iter(p.stderr.readline, ""):
                self.tail.append(pipeline.redact(line.rstrip(), key))
            if p.poll() is not None and self.state == "live":
                self.state = "error"
                self.error = "encoder exited (see diagnostics)"
        threading.Thread(target=watch, daemon=True).start()

    def _stream_key(self):
        keys = [o.get("key") for o in pipeline.enabled_outputs(self.cfg)]
        return max(keys, key=len) if keys else ""

    def stop(self):
        if not self.running and self.state == "idle":
            return False
        self._teardown()
        self.state, self.started_at = "idle", None
        return True

    def _teardown(self):
        if self.processor:
            self.processor.stop()
            self.processor = None
        if self.proc:
            try:
                self.proc.terminate()
                self.proc.wait(timeout=4)
            except Exception:
                try:
                    self.proc.kill()
                except Exception:
                    pass
            self.proc = None

    def status(self):
        return {
            "state": self.state,
            "error": self.error,
            "scene": self.scene,
            "background": self.mode,
            "uptime_s": int(time.time() - self.started_at) if self.started_at else 0,
            "diagnostics": list(self.tail)[-8:],
            "recording": self.cfg["record"].get("enabled", False),
            "outputs": [n for n in ("twitch", "youtube", "kick", "substack", "custom")
                        if self.cfg["outputs"].get(n, {}).get("enabled")],
        }


def _spawn(args, stdin):
    import subprocess
    return subprocess.Popen(
        args,
        stdin=subprocess.PIPE if stdin else subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        text=True,
    )
