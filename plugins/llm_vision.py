#!/usr/bin/env python3
"""
llm_vision — local LLM scene analysis plugin.

Every N seconds, sends the latest camera frame to ollama (moondream or
llava) and emits the scene description as an overlay + stores it for
other plugins (bg_manager, smart_framing) to consume.

Emitted events:
  frame_desc  — scene description (shown in UI sidebar)
  overlay     — brief label shown on preview (top-right, 8s)
  config_patch — auto-suggested background mode / zoom (if confidence high)

Requirements: ollama running with a vision model
  ollama pull moondream   (1.7 GB, fast)
  ollama pull llava       (4.7 GB, better quality)
"""
import sys, os, time, json, base64, subprocess
sys.path.insert(0, os.path.dirname(__file__))
from base import Plugin, RUNTIME_DIR, FRAME_FILE
from pathlib import Path
import urllib.request, urllib.error

OLLAMA_URL    = "http://localhost:11434/api/generate"
INTERVAL_SECS = 8     # how often to analyse a frame
LAST_DESC_FILE = RUNTIME_DIR / "last_scene.txt"

PROMPTS = {
    "describe": (
        "In one short sentence, describe what you see in this live stream frame. "
        "Focus on the person, activity, and environment. Be concise."
    ),
    "background": (
        "Look at this streaming frame. The person may have a virtual background. "
        "Suggest ONE word for an ideal virtual background for this scene "
        "(e.g. 'office', 'nature', 'studio', 'space', 'minimal'). "
        "Reply with only that one word."
    ),
    "zoom": (
        "Is the person's face well-framed in this image? "
        "Reply with JSON only: {\"zoom\": <1.0-2.5>, \"pan_x\": <-1.0 to 1.0>, \"pan_y\": <-1.0 to 1.0>} "
        "where zoom=1.0 means no zoom, pan values center the face. "
        "If face is well-framed already, reply {\"zoom\":1.0,\"pan_x\":0,\"pan_y\":0}."
    ),
}


def ollama_generate(model: str, prompt: str, image_b64: str) -> str:
    payload = json.dumps({
        "model": model,
        "prompt": prompt,
        "images": [image_b64],
        "stream": False,
        "options": {"temperature": 0.1, "num_predict": 100}
    }).encode()
    req = urllib.request.Request(OLLAMA_URL, data=payload,
                                  headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=15) as r:
            return json.loads(r.read())["response"].strip()
    except Exception as e:
        return f"error: {e}"


def pick_model() -> str | None:
    """Find the best available vision model in ollama."""
    try:
        with urllib.request.urlopen("http://localhost:11434/api/tags", timeout=3) as r:
            models = [m["name"] for m in json.loads(r.read()).get("models", [])]
        for preferred in ["moondream", "llava", "llava:7b", "bakllava"]:
            for m in models:
                if m.startswith(preferred):
                    return m
    except Exception:
        pass
    return None


class LLMVision(Plugin):

    def run(self):
        model = pick_model()
        if not model:
            self.emit({"type": "alert", "level": "warn",
                       "message": "llm_vision: no vision model found. "
                                  "Run: ollama pull moondream"})
            # Poll until a model appears.
            while not (model := pick_model()):
                time.sleep(30)

        self.emit({"type": "alert", "level": "info",
                   "message": f"LLM Vision active — using {model}"})

        if not self.wait_for_frame(timeout=15):
            self.emit({"type": "alert", "level": "warn",
                       "message": "llm_vision: camera frame not available"})
            return

        tick = 0
        while True:
            time.sleep(INTERVAL_SECS)
            if not FRAME_FILE.exists():
                continue

            try:
                img_b64 = base64.b64encode(FRAME_FILE.read_bytes()).decode()
            except Exception:
                continue

            # Alternate between tasks each interval to share inference time.
            task = ["describe", "background", "zoom"][tick % 3]
            tick += 1

            result = ollama_generate(model, PROMPTS[task], img_b64)
            if result.startswith("error:"):
                continue

            if task == "describe":
                LAST_DESC_FILE.write_text(result)
                self.emit({"type": "frame_desc", "description": result, "model": model})
                self.overlay(f"🤖 {result[:80]}", position="tr", ttl_ms=7000)

            elif task == "background":
                bg = result.lower().strip().split()[0] if result else ""
                valid_bgs = {"office", "nature", "studio", "space", "minimal",
                             "beach", "city", "library", "mountains"}
                if bg in valid_bgs:
                    self.emit({"type": "alert", "level": "info",
                               "message": f"LLM suggests background: {bg}"})
                    # Emit suggestion only — let user accept in UI.
                    self.emit({"type": "bg_suggestion", "suggestion": bg})

            elif task == "zoom":
                try:
                    # Extract JSON from response (model may add extra text).
                    start = result.find("{"); end = result.rfind("}") + 1
                    if start >= 0 and end > start:
                        d = json.loads(result[start:end])
                        zoom = max(1.0, min(3.0, float(d.get("zoom", 1.0))))
                        px   = max(-1.0, min(1.0, float(d.get("pan_x", 0))))
                        py   = max(-1.0, min(1.0, float(d.get("pan_y", 0))))
                        if zoom > 1.05 or abs(px) > 0.1 or abs(py) > 0.1:
                            self.patch_config({
                                "camera": {"zoom": round(zoom, 2),
                                           "pan_x": round(px, 2),
                                           "pan_y": round(py, 2)}
                            })
                except (json.JSONDecodeError, KeyError, ValueError):
                    pass


if __name__ == "__main__":
    LLMVision().start()
