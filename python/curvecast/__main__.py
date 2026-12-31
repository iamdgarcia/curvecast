"""python -m curvecast — control panel + CLI."""
import argparse
import sys
from pathlib import Path

from .config import Config
from .engine import Session


def main():
    ap = argparse.ArgumentParser(
        prog="curvecast",
        description="Lightweight multi-platform streaming studio for Ubuntu.")
    ap.add_argument("--config", default="config.json", help="config file path")
    ap.add_argument("--host", default="127.0.0.1",
                    help="bind address (0.0.0.0 to expose on your LAN)")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--list-cameras", action="store_true",
                    help="print detected cameras and audio sources, then exit")
    ap.add_argument("--selftest", action="store_true",
                    help="run the offline test suite, then exit")
    a = ap.parse_args()

    if a.selftest:
        import runpy
        runpy.run_path(str(Path(__file__).parent.parent / "tests" /
                           "test_pipeline.py"), run_name="__main__")
        return

    if a.list_cameras:
        from . import detect
        import json
        print(json.dumps({"cameras": detect.list_cameras(),
                          "audio": detect.list_audio(),
                          "screen": detect.screen_geometry()}, indent=2))
        return

    base = Path(a.config).resolve().parent
    cfg = Config(a.config)
    session = Session(cfg, base)
    from . import server
    try:
        server.serve(cfg, session, a.host, a.port)
    except KeyboardInterrupt:
        session.stop()
        print("\nstopped.")


if __name__ == "__main__":
    sys.exit(main())
