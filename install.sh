#!/usr/bin/env bash
# CurveCast (C++ core) installer for Ubuntu 22.04 / 24.04
set -e
echo "== CurveCast install =="
sudo apt-get update
sudo apt-get install -y ffmpeg v4l-utils build-essential
# build the single binary (no dependencies beyond the C++ standard library;
# httplib and nlohmann/json are vendored in vendor/)
python3 scripts/build.py
sudo cp curvecast /usr/local/bin/
mkdir -p /opt/curvecast
sudo cp config.json /opt/curvecast/ 2>/dev/null || true
sudo cp -r static /opt/curvecast/
echo
echo "Done. Start the control panel:"
echo "  curvecast --config /opt/curvecast/config.json"
echo "Then open http://127.0.0.1:8080"
echo
echo "Optional: person-focus background removal still lives in the python/"
echo "reference implementation for now (python3 -m pip install ./python[bg])."
