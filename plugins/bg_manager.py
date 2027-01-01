#!/usr/bin/env python3
"""
bg_manager — LLM-driven background manager.

Listens for bg_suggestion events from llm_vision (via the events file),
maps scene keywords to background assets in the backgrounds/ folder,
and patches the config to switch virtual backgrounds automatically.

Also exposes a simple rule engine:
  - "office"   → blur or a curated office photo
  - "nature"   → nature background image
  - "studio"   → solid colour (#1a2233)
  - "space"    → space background
  - etc.

Place background images in <curvecast>/backgrounds/<name>.jpg

Requirements: none beyond base.py
"""
import sys, os, time, json
sys.path.insert(0, os.path.dirname(__file__))
from base import Plugin, RUNTIME_DIR, EVENTS_FILE
from pathlib import Path

BG_DIR = Path(__file__).parent.parent / "backgrounds"

BG_MAP = {
    "office":    {"mode": "blur"},
    "studio":    {"mode": "color",  "color": "#1a2233"},
    "minimal":   {"mode": "color",  "color": "#0d1117"},
    "nature":    {"mode": "image",  "image": str(BG_DIR / "nature.jpg")},
    "space":     {"mode": "image",  "image": str(BG_DIR / "space.jpg")},
    "beach":     {"mode": "image",  "image": str(BG_DIR / "beach.jpg")},
    "city":      {"mode": "image",  "image": str(BG_DIR / "city.jpg")},
    "library":   {"mode": "image",  "image": str(BG_DIR / "library.jpg")},
    "mountains": {"mode": "image",  "image": str(BG_DIR / "mountains.jpg")},
}

POLL_INTERVAL = 1.0
current_bg: str | None = None


class BgManager(Plugin):

    def run(self):
        self.emit({"type": "alert", "level": "info",
                   "message": "Background Manager active — watching for scene suggestions"})
        BG_DIR.mkdir(parents=True, exist_ok=True)

        if not EVENTS_FILE.exists():
            EVENTS_FILE.touch()

        # Tail the events file for bg_suggestion events.
        with EVENTS_FILE.open("r") as f:
            f.seek(0, 2)  # seek to end
            while True:
                line = f.readline()
                if not line:
                    time.sleep(POLL_INTERVAL)
                    continue
                line = line.strip()
                if not line:
                    continue
                try:
                    ev = json.loads(line)
                except json.JSONDecodeError:
                    continue

                if ev.get("type") != "bg_suggestion":
                    continue

                suggestion = ev.get("suggestion", "").lower()
                self._apply_suggestion(suggestion)

    def _apply_suggestion(self, suggestion: str):
        global current_bg
        if suggestion == current_bg:
            return  # no change

        bg_cfg = BG_MAP.get(suggestion)
        if not bg_cfg:
            return

        # If image mode, check the file exists; fall back to blur.
        if bg_cfg.get("mode") == "image":
            img_path = bg_cfg.get("image", "")
            if not Path(img_path).exists():
                bg_cfg = {"mode": "blur"}

        current_bg = suggestion
        self.patch_config({"background": bg_cfg})
        self.emit({"type": "alert", "level": "info",
                   "message": f"Background switched to: {suggestion} ({bg_cfg['mode']})"})


if __name__ == "__main__":
    BgManager().start()
