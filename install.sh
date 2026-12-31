#!/usr/bin/env bash
# CurveCast installer for Ubuntu 22.04 / 24.04
set -e
echo "== CurveCast install =="
sudo apt-get update
sudo apt-get install -y ffmpeg v4l-utils python3-pip
python3 -m pip install --user -e ".[bg]" \
  || python3 -m pip install --user -e . \
  || echo "WARNING: could not install python deps, run: pip install numpy"
echo
echo "Done. Start the control panel:"
echo "  python3 -m curvecast"
echo "Then open http://127.0.0.1:8080"
echo "Background removal (optional extra): pip install mediapipe"
