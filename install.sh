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
# background removal runtime (onnxruntime, dlopen'd; the model is vendored):
# curl -sL https://github.com/microsoft/onnxruntime/releases/download/v1.20.1/onnxruntime-linux-x64-1.20.1.tgz | tar xz -C /opt/curvecast
# and export CURVECAST_ORT_LIB=/opt/curvecast/onnxruntime-linux-x64-1.20.1/lib/libonnxruntime.so.1
