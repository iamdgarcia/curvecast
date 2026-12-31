"""Config load/save + defaults. Stream keys stay in the local config file and
never leave the server (the API masks them)."""
import json
from pathlib import Path

from .pipeline import DEFAULT_OUTPUTS

DEFAULTS = {
    "scene": "camera",                     # "camera" | "screen+cam"
    "camera": {"device": "/dev/video0", "width": 1280, "height": 720, "fps": 30},
    "screen": {"display": ":0.0", "width": 1920, "height": 1080, "fps": 30},
    "audio": {"device": "default"},
    "pip": {"position": "br", "width": 480, "margin": 24},
    "background": {"mode": "none", "color": "#1a2233", "image": ""},
    "video": {"bitrate_k": 4500, "preset": "veryfast", "gop": 60},
    "outputs": DEFAULT_OUTPUTS,
    "record": {"enabled": True},
}


def _merge(base, extra):
    out = dict(base)
    for k, v in (extra or {}).items():
        if isinstance(v, dict) and isinstance(out.get(k), dict):
            out[k] = _merge(out[k], v)
        else:
            out[k] = v
    return out


class Config:
    def __init__(self, path):
        self.path = Path(path)
        self.data = dict(DEFAULTS)
        self.load()

    def load(self):
        if self.path.exists():
            self.data = _merge(DEFAULTS, json.loads(self.path.read_text("utf-8")))
        return self

    def save(self):
        self.path.write_text(json.dumps(self.data, indent=2, ensure_ascii=False) + "\n",
                             "utf-8")
        return self

    # dict-style access for the builders
    def __getitem__(self, k):
        return self.data[k]

    def get(self, k, d=None):
        return self.data.get(k, d)

    def public(self):
        """Config safe for the UI: stream keys replaced by a has_key flag."""
        d = json.loads(json.dumps(self.data))
        for name, out in d["outputs"].items():
            out["has_key"] = bool(out.get("key"))
            out.pop("key", None)
        return d

    def apply_overrides(self, ov):
        """Merge start-request overrides. Key fields use tri-state:
        absent = keep stored, "" = clear, value = set."""
        outputs = (ov or {}).pop("outputs", None)
        self.data = _merge(self.data, ov or {})
        if outputs:
            for name, o in outputs.items():
                if name not in self.data["outputs"]:
                    continue
                stored = self.data["outputs"][name]
                if "key" in o:                      # explicit set/clear
                    stored["key"] = o["key"]
                stored["enabled"] = o.get("enabled", stored["enabled"])
                stored["url"] = o.get("url", stored["url"])
        return self
