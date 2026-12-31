"""Control panel server: stdlib http.server only.

Serves the UI, the JSON API, the local HLS preview and recordings.
Stream keys never leave this process: the API never echoes them back.
"""
import json
import mimetypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from . import detect
from .config import Config

STATIC = Path(__file__).resolve().parent.parent / "static"


class App:
    def __init__(self, cfg: Config, session):
        self.cfg = cfg
        self.session = session

    def api_state(self):
        return {"engine": self.session.status(), "config": self.cfg.public()}

    def api_scan(self):
        screen = detect.screen_geometry()
        return {"cameras": detect.list_cameras(),
                "audio": detect.list_audio(),
                "screen": {"width": screen[0], "height": screen[1]} if screen else None}


def make_handler(app: App):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):  # quiet
            pass

        # -- helpers ------------------------------------------------------
        def _json(self, code, obj):
            body = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def _body(self):
            n = int(self.headers.get("Content-Length") or 0)
            return json.loads(self.rfile.read(n) or b"{}")

        def _file(self, path: Path):
            if not path.is_file():
                return self._json(404, {"error": "not found"})
            ctype = mimetypes.guess_type(str(path))[0] or "application/octet-stream"
            body = path.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        # -- routes -------------------------------------------------------
        def do_GET(self):
            base = app.session.base
            if self.path == "/":
                return self._file(STATIC / "index.html")
            if self.path.startswith("/api/state"):
                return self._json(200, app.api_state())
            if self.path.startswith("/api/scan"):
                return self._json(200, app.api_scan())
            if self.path.startswith("/api/recordings"):
                recs = []
                d = base / "recordings"
                if d.is_dir():
                    for f in sorted(d.glob("*.mp4")):
                        recs.append({"name": f.name, "size_mb": round(f.stat().st_size / 1e6, 1)})
                return self._json(200, {"recordings": recs})
            if self.path.startswith("/recordings/"):
                name = Path(self.path).name
                return self._file(base / "recordings" / name)
            if self.path.startswith("/live/"):
                name = Path(self.path).name
                return self._file(base / "live" / name)
            return self._json(404, {"error": "not found"})

        def do_POST(self):
            if self.path == "/api/start":
                body = self._body()
                app.cfg.apply_overrides(body.get("config"))
                app.cfg.save()
                ok = app.session.start()
                return self._json(200 if ok else 409, app.api_state())
            if self.path == "/api/stop":
                app.session.stop()
                return self._json(200, app.api_state())
            return self._json(404, {"error": "not found"})

    return Handler


def serve(cfg: Config, session, host="127.0.0.1", port=8080):
    app = App(cfg, session)
    httpd = ThreadingHTTPServer((host, port), make_handler(app))
    print(f"CurveCast panel: http://{host}:{port}")
    httpd.serve_forever()
