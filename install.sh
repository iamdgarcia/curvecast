#!/usr/bin/env bash
# CurveCast (C++ core) installer for Ubuntu 22.04 / 24.04
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo "== CurveCast install =="

if command -v apt-get >/dev/null 2>&1; then
  sudo apt-get update
  if [ -f /etc/os-release ] && grep -q "Ubuntu" /etc/os-release; then
    if command -v add-apt-repository >/dev/null 2>&1; then
      sudo add-apt-repository -y universe 2>/dev/null || true
      sudo apt-get update
    fi
  fi
  sudo apt-get install -y ffmpeg v4l-utils build-essential
fi

if [ ! -f "scripts/build.py" ]; then
  echo "Error: scripts/build.py not found in $SCRIPT_DIR" >&2
  exit 1
fi

# Build the single binary (httplib and nlohmann/json are vendored in vendor/)
python3 scripts/build.py

sudo cp curvecast /usr/local/bin/
sudo mkdir -p /opt/curvecast
[ -f config.json ] && sudo cp config.json /opt/curvecast/
sudo cp -r static /opt/curvecast/

echo
echo "Done. Start the control panel:"
echo "  curvecast --config /opt/curvecast/config.json"
echo "Then open http://127.0.0.1:8080"
# background removal runtime (onnxruntime, dlopen'd; the model is vendored):
# curl -sL https://github.com/microsoft/onnxruntime/releases/download/v1.20.1/onnxruntime-linux-x64-1.20.1.tgz | tar xz -C /opt/curvecast
# and export CURVECAST_ORT_LIB=/opt/curvecast/onnxruntime-linux-x64-1.20.1/lib/libonnxruntime.so.1
