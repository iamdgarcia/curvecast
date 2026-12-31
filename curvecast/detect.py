"""Hardware discovery: V4L2 cameras, PulseAudio sources, X11 screen size.

Easy camera connection = we scan, the user picks. All parsers degrade
gracefully when the tool is missing (still list /dev/video*).
"""
import glob
import re
import subprocess


def _run(cmd, timeout=5):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return r.stdout or ""
    except (OSError, subprocess.TimeoutExpired):
        return ""


def list_cameras():
    """[{"device": "/dev/video0", "formats": ["1280x720@30", ...]}]"""
    cams = []
    for dev in sorted(glob.glob("/dev/video*")):
        cam = {"device": dev, "formats": []}
        out = _run(["v4l2-ctl", "-d", dev, "--list-formats-ext"])
        seen = set()
        for m in re.finditer(r"(\d{3,4})x(\d{3,4})", out):
            size = f"{m.group(1)}x{m.group(2)}"
            if size not in seen:
                seen.add(size)
                cam["formats"].append(size)
        cams.append(cam)
    return cams


def list_audio():
    """pactl sources; `.monitor` entries capture desktop audio (useful to
    stream game/app sound). [{"device": name, "monitor": bool}]"""
    out = _run(["pactl", "list", "short", "sources"])
    srcs = []
    for line in out.splitlines():
        parts = line.split("\t")
        if len(parts) >= 2 and parts[1]:
            srcs.append({"device": parts[1], "monitor": parts[1].endswith(".monitor")})
    return srcs


def screen_geometry():
    """(w, h) of the X screen via xrandr, or None when unavailable."""
    out = _run(["xrandr", "--current"])
    m = re.search(r"current\s+(\d+)\s*x\s*(\d+)", out)
    return (int(m.group(1)), int(m.group(2))) if m else None
