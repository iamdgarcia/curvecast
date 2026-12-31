# CurveCast

[![CI](https://github.com/iamdgarcia/curvecast/actions/workflows/ci.yml/badge.svg)](https://github.com/iamdgarcia/curvecast/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**What you get:** a lightweight live streaming and recording studio for Ubuntu
with a C++ core that builds to a single ~1.8 MB binary with zero runtime
dependencies (the web server and JSON libraries are vendored). One FFmpeg
encode fanned out to Twitch, YouTube, Kick, Substack and any custom RTMP at
the same time. One-click camera detection, optional hardware encoding via
VAAPI, local MP4 recording and a browser control panel with a live preview.

**What you do:** `python3 scripts/build.py`, run `./curvecast`, open
`http://127.0.0.1:8080`, pick your camera and platforms, press GO LIVE.

Part of [The Learning Curve](https://iamdgarcia.substack.com), the
engineering-first AI community by [@iamdgarcia](https://github.com/iamdgarcia).

Inspired by [midudev/midulive](https://github.com/midudev/midulive), the
native macOS app that streams to many platforms with one hardware encode.
CurveCast is the Linux take on the same idea.

## Why one encode, and why C++

Typical multi-platform setups re-encode the same video once per platform.
Your CPU melts and your fans take over the audio. CurveCast encodes once and
lets the `tee` muxer fan the identical stream out to every destination at
once, plus a local recording and an HLS preview. One encoder, N sinks.

Honest performance note: the video path was always FFmpeg (native code), so
stream quality and latency are identical in the C++ and python versions.
What the C++ core buys you is everything around the encode:

| | python v0.1 (`python/`) | C++ core v0.2 (this) |
|---|---|---|
| Deployed size | interpreter + numpy (+ mediapipe ~300 MB with background removal) | one 1.8 MB binary + index.html + config.json |
| Idle RAM | ~60 MB, ~300 MB with the segmentation model loaded | ~10 MB |
| Startup | ~1.5 s | instant |
| Dependencies | pip, venv | none (vendored httplib + nlohmann/json) |
| Hardware encode (VAAPI) | no | yes: `video.encoder = "h264_vaapi"` |
| Background removal | yes (mediapipe) | yes (native, onnxruntime dlopen'd at runtime, model vendored) |

VAAPI is the real speed lever: on any Intel/AMD iGPU the encode leaves the
CPU almost completely free. Set `"encoder": "h264_vaapi"` under `video` in
your config (device defaults to `/dev/dri/renderD128`).

```
                  ┌─> [f=flv]  rtmp://live.twitch.tv/app/<key>
                  ├─> [f=flv]  rtmp://a.rtmp.youtube.com/live2/<key>
camera ─┐         ├─> [f=flv]  rtmps://…live-video.net/app/<key>   (Kick)
        ├─ ffmpeg ─┼─> [f=flv]  rtmp://global-live.mux.com:5252/app  (Substack)
screen ─┘  x264    │
audio  ─┘  + aac   ├─> [f=mp4]  recordings/rec-20260604-2103.mp4
                   └─> [f=hls]  local preview in the control panel
```

## Install

Ubuntu 22.04 / 24.04:

```bash
./install.sh
# or by hand:
sudo apt-get install -y ffmpeg v4l-utils build-essential
python3 scripts/build.py     # builds ./curvecast with g++ (or zig if installed)
```

Any machine with a C++17 compiler can build it; `scripts/build.py` prefers
`zig c++` (`pip install ziglang`) and falls back to g++/clang++.

## Quickstart

```bash
./curvecast
# open http://127.0.0.1:8080
```

1. Pick a scene: **Person only** (talking head) or **Screen + camera**
   (camera PiP over your screen).
2. Press **Rescan devices**: cameras come from `/dev/video*` with their
   supported resolutions (via `v4l2-ctl`), audio inputs from PulseAudio
   (desktop audio monitors included).
3. Enable destinations and paste your stream keys. Keys are stored in your
   local `config.json` and are never sent back to the browser or any log.
4. Press **GO LIVE**. Watch the local HLS preview, which is byte-for-byte
   what your viewers see.

Useful flags:

```bash
./curvecast --list-cameras    # print cameras + audio + screen, exit
./curvecast --host 0.0.0.0    # expose the panel on your LAN
./curvecast --selftest        # offline unit tests for the FFmpeg builders
./curvecast --smoke           # end-to-end fanout with synthetic lavfi inputs
```

Run it as a service with the bundled unit:

```bash
sudo cp curvecast.service /etc/systemd/system/
sudo systemctl enable --now curvecast
```

## Features

| Feature | How it works |
|---|---|
| Multi-platform streaming | FFmpeg `tee` muxer, one encode to N RTMP sinks, `onfail=ignore` so one dead platform never kills the rest |
| Substack live | RTMP ingest via MUX: generate a stream key in your dashboard, CurveCast fans the same encode to your publication and the Substack app |
| Easy camera connection | `/dev/video*` scan with supported formats from `v4l2-ctl`, resolution and fps pickers, rescan button |
| Hardware encode | `h264_vaapi` encoder option: the encode runs on the iGPU, the CPU stays free |
| Recording | Same encode tee'd to a timestamped MP4, listed and downloadable from the panel |
| Live preview | Local HLS (2 s segments) played in the panel via hls.js |
| Control panel | Vendored cpp-httplib, zero web dependencies, dark UI |
| Systemd service | Bundled unit for always-on studio machines |

## Going live on Substack

Substack accepts external software through their RTMP integration (they ingest
through MUX, same as Streamyard or OBS do). The flow per the [official
guide](https://support.substack.com/hc/en-us/articles/32070353475860-Live-video-on-Substack-via-RTMP):

1. In your Substack desktop dashboard: **Create**, then **Live video**, then
   **Go live with stream key**. Generate the key (or schedule the stream).
2. Copy the **server URL** and **stream key** the dashboard shows you.
3. In CurveCast, enable the **Substack** destination, paste that server URL
   (the default `rtmp://global-live.mux.com:5252/app` is MUX's standard
   ingest; the dashboard value always wins) and the key.
4. Press **GO LIVE**. The stream appears at the top of your publication and in
   the Substack app, with notification emails handled by Substack.

Two things to know, straight from the guide: **Substack issues a fresh stream
key and server URL for every stream** (CurveCast keeps the last one saved, but
you will paste a new one each time), and portrait streaming (1080x1920) is a
separate setup CurveCast does not cover yet; use the normal landscape layout.

## Background removal (native) and the virtual camera

Pick a background mode in the panel: blur, studio color, gradient, your own
photo (JPG/PNG, decoded by a vendored stb_image), a looping video (decoded by
a helper ffmpeg), a physical green screen (chroma key, pure color math, no
model at all), or a solid #00FF00 matte for OBS to chroma-key into true
transparency. Everything composites before the single encode.

### Which segmentation model? (evaluated 31-dic)

| Model | Size | CPU/frame (640x360 -> model res, corporate laptop) | Verdict |
|---|---|---|---|
| **selfie-seg landscape** (shipped) | 0.46 MB | **~5-7 ms** (~150 fps headroom) | default: lightest that works |
| chroma key (physical green screen) | 0 MB | ~0 ms (color math) | the actual lightest option, no ML |
| mediapipe multiclass (hair/skin) | ~16 MB | ~15-25 ms | better hair edges, not worth it by default |
| MODNet matting | ~25 MB | ~30-80 ms | nicest alpha for post-production |
| YOLOv8n-seg | ~7 MB | ~20-40 ms + NMS/protos decode | **not recommended here**: instance masks + NMS complexity for a fixed single-person framing |

The model is vendored in `models/` (from
onnx-community/mediapipe_selfie_segmentation_landscape) and runs with
onnxruntime loaded at runtime (`dlopen`/`LoadLibrary`), so the binary keeps no
link-time dependency. `background.every_n` runs inference every N frames and
reuses the mask in between (2 halves the model cost, invisible at 30 fps).

Standalone mode (`curvecut`): the same engine without the panel, writing the
processed camera to a v4l2loopback virtual camera, so Substack Live in the
browser, Meet or OBS can pick "CurveCast Virtual Camera":

```bash
# one-time: load the loopback module
sudo modprobe v4l2loopback devices=1 video_nr=20 card_label="CurveCast Virtual Camera"

# onnxruntime runtime (only needed once, the model ships with the repo)
curl -sL https://github.com/microsoft/onnxruntime/releases/download/v1.20.1/onnxruntime-linux-x64-1.20.1.tgz | tar xz -C /opt/curvecast
export CURVECAST_ORT_LIB=/opt/curvecast/onnxruntime-linux-x64-1.20.1/lib/libonnxruntime.so.1

./curvecast --bg blur --virtual /dev/video20 --camera /dev/video0
```

CI runs this exact path end to end (synthetic camera, real model, real encode)
so a regression in the segmentation pipeline fails the build, not your live
stream. If onnxruntime or the model are missing, the panel says so honestly
instead of pretending.

## Honest limitations (v0.2)

- Screen capture uses `x11grab`. On Ubuntu that means an X11 session, or
  Wayland through XWayland windows. Native PipeWire portal capture is the
  roadmap item for full Wayland support.
- One encode means one quality everywhere. Per-platform bitrates need one
  encoder per output, which is exactly the cost CurveCast exists to avoid.
- Background removal runs on CPU (720p30 is comfortable on a laptop). The
  landscape model stretches its mask to portrait frames; a portrait model is
  a one-line model swap.
- The panel has no authentication. It binds to `127.0.0.1` by default; if you
  expose it with `--host 0.0.0.0`, do it on a trusted network.

## Development

```bash
python3 scripts/build.py
./curvecast --selftest          # 24 offline unit tests (builders, config, privacy)
./curvecast --smoke             # real ffmpeg fanout to 2 MP4 + HLS, no camera
python3 python/tests/test_pipeline.py   # python reference suite (same contracts)
```

CI runs all three on ubuntu-latest, plus a panel smoke (routes and the honest
409 when nothing is enabled). The pipeline builders are pure functions with no
I/O, so every command CurveCast hands to FFmpeg is unit-tested without a
camera.

## License

MIT. Built by [The Learning Curve](https://iamdgarcia.substack.com).
Inspired by [midudev/midulive](https://github.com/midudev/midulive).
