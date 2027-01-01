"""Base class for CurveCast plugins.

Each plugin runs as a child process of CurveCast:
  - CC_RUNTIME_DIR env var points to the shared runtime dir (/tmp/cc)
  - Reads frames from   $CC_RUNTIME_DIR/frame.jpg   (updated at 1fps)
  - Reads config from   $CC_RUNTIME_DIR/config.json
  - Appends events to   $CC_RUNTIME_DIR/events.jsonl (CurveCast tails it)
  - Writes subtitles to $CC_RUNTIME_DIR/subtitle.txt  (ffmpeg drawtext:reload=1)

Event types (write via self.emit()):
  subtitle     {"type":"subtitle","text":"Hello","duration_ms":3000}
  overlay      {"type":"overlay","text":"Scene: coding","position":"tr","ttl_ms":5000}
  config_patch {"type":"config_patch","patch":{"camera":{"zoom":1.5}}}
  alert        {"type":"alert","level":"info","message":"Motion detected"}
  frame_desc   {"type":"frame_desc","description":"..."}
  stats        {"type":"stats","fps":29.5,"bitrate_kbps":4480,"dropped":0}
"""
import json
import os
import sys
import time
import threading
from pathlib import Path

RUNTIME_DIR = Path(os.environ.get("CC_RUNTIME_DIR", "/tmp/cc"))
EVENTS_FILE  = RUNTIME_DIR / "events.jsonl"
SUBTITLE_FILE = RUNTIME_DIR / "subtitle.txt"
FRAME_FILE   = RUNTIME_DIR / "frame.jpg"
CONFIG_FILE  = RUNTIME_DIR / "config.json"


class Plugin:
    """Subclass this, implement run(), call self.emit() / self.set_subtitle()."""

    def __init__(self):
        RUNTIME_DIR.mkdir(parents=True, exist_ok=True)
        # Ensure subtitle file exists (ffmpeg drawtext requires it).
        if not SUBTITLE_FILE.exists():
            SUBTITLE_FILE.write_text("")
        self._subtitle_timer: threading.Timer | None = None

    # ── Public API ──────────────────────────────────────────────────────────

    def emit(self, event: dict):
        """Append a JSON event to the shared event bus."""
        try:
            with EVENTS_FILE.open("a") as f:
                f.write(json.dumps(event) + "\n")
        except Exception as e:
            print(f"[plugin] emit error: {e}", file=sys.stderr)

    def set_subtitle(self, text: str, duration_ms: int = 3000):
        """Write subtitle text to the file that ffmpeg drawtext reads."""
        if self._subtitle_timer:
            self._subtitle_timer.cancel()
        SUBTITLE_FILE.write_text(text)
        self.emit({"type": "subtitle", "text": text, "duration_ms": duration_ms})
        # Auto-clear after duration.
        self._subtitle_timer = threading.Timer(
            duration_ms / 1000.0, lambda: SUBTITLE_FILE.write_text(""))
        self._subtitle_timer.daemon = True
        self._subtitle_timer.start()

    def patch_config(self, patch: dict):
        """Tell CurveCast to apply a live config patch (zoom, overlay, etc.)."""
        self.emit({"type": "config_patch", "patch": patch})

    def overlay(self, text: str, position: str = "tr", ttl_ms: int = 5000):
        """Show a temporary text overlay on the preview UI."""
        self.emit({"type": "overlay", "text": text, "position": position, "ttl_ms": ttl_ms})

    def get_config(self) -> dict:
        try:
            return json.loads(CONFIG_FILE.read_text())
        except Exception:
            return {}

    def get_frame_path(self) -> Path:
        return FRAME_FILE

    def wait_for_frame(self, timeout: float = 10.0) -> bool:
        """Block until frame.jpg exists. Returns False on timeout."""
        deadline = time.time() + timeout
        while not FRAME_FILE.exists():
            if time.time() > deadline:
                return False
            time.sleep(0.5)
        return True

    def run(self):
        """Override this. Called once; run your main loop here."""
        raise NotImplementedError

    def start(self):
        """Entry point called by __main__ in each plugin file."""
        try:
            self.run()
        except KeyboardInterrupt:
            pass
        except Exception as e:
            self.emit({"type": "alert", "level": "error",
                       "message": f"{self.__class__.__name__}: {e}"})
            raise
