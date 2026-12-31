#!/usr/bin/env python3
"""Build CurveCast (C++) with whatever toolchain the machine has.

Preferred: zig c++ (pip install ziglang) -> static-ish, no system compiler.
Fallback:  g++ / clang++.
onnxruntime headers (when found) enable the background-removal module; the
ort library itself is dlopen'd at runtime, so the binary keeps no link deps.
Usage: python scripts/build.py [--no-bg] [--run ...]
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = sorted((ROOT / "src").glob("*.cpp"))
OUT = ROOT / ("curvecast.exe" if os.name == "nt" else "curvecast")


def pylibs_path() -> Path:
    return ROOT.parent.parent / "tools" / "pylibs"


def ort_include() -> str:
    """onnxruntime C API headers (header-only use; lib is dlopen'd at runtime)."""
    import glob
    cands = [os.environ.get("ORT_INCLUDE", "")]
    cands += glob.glob(str(ROOT.parent.parent / "tools" / "ort" /
                           "onnxruntime-linux-x64-*" / "include"))
    for c in cands:
        if c and (Path(c) / "onnxruntime_c_api.h").exists():
            return c
    return ""


def compile_cmd():
    pylibs = pylibs_path()
    env_pythonpath = os.environ.copy()
    if pylibs.is_dir():
        env_pythonpath["PYTHONPATH"] = str(pylibs) + os.pathsep + \
            env_pythonpath.get("PYTHONPATH", "")
    zig = "zig" if pylibs.joinpath("ziglang").is_dir() else ""
    if not zig:
        # ziglang installed globally instead?
        r = subprocess.run([sys.executable, "-m", "ziglang", "version"],
                           capture_output=True)
        zig = "zig" if r.returncode == 0 else ""
    bg = "--no-bg" not in sys.argv
    inc = ort_include()
    if bg and not inc:
        print("NOTE: onnxruntime headers not found; building WITHOUT background"
              " removal (set ORT_INCLUDE to enable)")
        bg = False
    if zig == "zig":
        base = [sys.executable, "-m", "ziglang", "c++", "-O2", "-std=c++17"]
        if bg:
            base += ["-DCC_BG", "-I", inc]
        if os.name == "nt":
            return base + ["-lws2_32"], env_pythonpath, bg
        return base + ["-pthread"], env_pythonpath, bg
    for cc in ("g++", "clang++"):
        try:
            subprocess.run([cc, "--version"], capture_output=True, check=True)
            cmd = [cc, "-std=c++17", "-O2", "-I", "."]
            if bg:
                cmd += ["-DCC_BG", "-I", inc]
            if os.name != "nt":
                cmd.append("-pthread")
            else:
                cmd += ["-lws2_32"]
            return cmd, env_pythonpath, bg
        except (OSError, subprocess.CalledProcessError):
            continue
    sys.exit("no compiler found: pip install ziglang, or install g++/clang++")


def main() -> int:
    os.chdir(ROOT)
    cmd, env, bg = compile_cmd()
    # zig c++ is a clang driver: sources + -o; include path for vendor/
    cmd = cmd + [str(p) for p in SRC] + ["-I", ".", "-I", "vendor", "-o", str(OUT)]
    print("BUILD:", " ".join(cmd))
    r = subprocess.run(cmd, env=env)
    if r.returncode != 0:
        return r.returncode
    print("built:", OUT, "(background removal:", "yes" if bg else "no", ")")
    if bg and os.name == "nt":
        # keep the ort dll next to the binary so it loads without env vars
        dll = pylibs_path() / "onnxruntime" / "capi" / "onnxruntime.dll"
        if dll.exists():
            shutil.copy2(dll, ROOT / "onnxruntime.dll")
            print("copied onnxruntime.dll next to the binary")
    if len(sys.argv) > 1 and sys.argv[1] == "--run":
        return subprocess.run([str(OUT)] + sys.argv[2:]).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
