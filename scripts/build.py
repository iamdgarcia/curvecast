#!/usr/bin/env python3
"""Build CurveCast (C++) with whatever toolchain the machine has.

Preferred: zig c++ (pip install ziglang) -> static-ish, no system compiler.
Fallback:  g++ / clang++.
Usage: python scripts/build.py [--smoke] (extra args forwarded to the binary)
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = sorted((ROOT / "src").glob("*.cpp"))
OUT = ROOT / ("curvecast.exe" if os.name == "nt" else "curvecast")


def compile_cmd() -> list:
    pylibs = ROOT.parent.parent / "tools" / "pylibs"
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
    if zig == "zig":
        base = [sys.executable, "-m", "ziglang", "c++", "-O2", "-std=c++17"]
        if os.name == "nt":
            return base + ["-lws2_32"], env_pythonpath
        return base + ["-pthread"], env_pythonpath
    for cc in ("g++", "clang++"):
        try:
            subprocess.run([cc, "--version"], capture_output=True, check=True)
            cmd = [cc, "-std=c++17", "-O2", "-I", "vendor"]
            if os.name != "nt":
                cmd.append("-pthread")
            else:
                cmd += ["-lws2_32"]
            return cmd, env_pythonpath
        except (OSError, subprocess.CalledProcessError):
            continue
    sys.exit("no compiler found: pip install ziglang, or install g++/clang++")


def main() -> int:
    os.chdir(ROOT)
    cmd, env = compile_cmd()
    # zig c++ is a clang driver: sources + -o; include path for vendor/
    cmd = cmd + [str(p) for p in SRC] + ["-I", ".", "-I", "vendor", "-o", str(OUT)]
    print("BUILD:", " ".join(cmd))
    r = subprocess.run(cmd, env=env)
    if r.returncode != 0:
        return r.returncode
    print("built:", OUT)
    if len(sys.argv) > 1 and sys.argv[1] == "--run":
        return subprocess.run([str(OUT)] + sys.argv[2:]).returncode
    return 0


if __name__ == "__main__":
    sys.exit(main())
