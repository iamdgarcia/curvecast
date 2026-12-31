# CurveCast

[![CI](https://github.com/iamdgarcia/curvecast/actions/workflows/ci.yml/badge.svg)](https://github.com/iamdgarcia/curvecast/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**What you get:** a lightweight live streaming and recording studio for Ubuntu.
One FFmpeg encode fanned out to Twitch, YouTube, Kick, Substack and any custom
RTMP at the same time. One-click camera detection, background removal so the
person stays in focus, local MP4 recording and a browser control panel with a
live preview. No Electron, no OBS, no heavy stack: Python stdlib plus FFmpeg.

**What you do:** install, run `python3 -m curvecast`, open
`http://127.0.0.1:8080`, pick your camera and platforms, press GO LIVE.

Part of [The Learning Curve](https://iamdgarcia.substack.com), the
engineering-first AI community by [@iamdgarcia](https://github.com/iamdgarcia).

Inspired by [midudev/midulive](https://github.com/midudev/midulive), the
native macOS app that streams to many platforms with one hardware encode.
CurveCast is the Linux take on the same idea.

---

## Why one encode matters

Typical multi-platform setups re-encode the same video once per platform.
Your CPU melts and your fans take over the audio. CurveCast encodes once and
lets the `tee` muxer fan the identical H.264/AAC stream out to every
destination at once, plus a local recording and an HLS preview. One encoder,
N sinks.

```
                  ┌─> [f=flv]  rtmp://live.twitch.tv/app/<key>
                  ├─> [f=flv]  rtmp://a.rtmp.youtube.com/live2/<key>
camera ─┐         ├─> [f=flv]  rtmps://…live-video.net/app/<key>   (Kick)
        ├─ ffmpeg ─┼─> [f=flv]  rtmp://global-live.mux.com:5252/app  (Substack)
screen ─┘  x264    │
audio  ─┘  + aac   ├─> [f=mp4]  recordings/rec-20260604-2103.mp4
                   └─> [f=hls]  local preview in the control panel
```

With background removal on, the camera enters the encoder as a processed
rawvideo pipe: a helper FFmpeg grabs the frames, a mediapipe
selfie-segmentation model cuts the person out, and the composited frame
(person over blur, studio color, gradient or your own image) is fed to the
same single encode.

## Install

Ubuntu 22.04 / 24.04:

```bash
./install.sh
# or by hand:
sudo apt-get install -y ffmpeg v4l-utils python3-pip
python3 -m pip install --user -e ".[bg]"   # the [bg] extra = mediapipe
```

## Quickstart

```bash
python3 -m curvecast
# open http://127.0.0.1:8080
```

1. Pick a scene: **Person only** (talking head, works great with background
   removal) or **Screen + camera** (camera PiP over your screen).
2. Press **Rescan devices**: cameras come from `/dev/video*` with their
   supported resolutions (via `v4l2-ctl`), audio inputs from PulseAudio
   (desktop audio monitors included).
3. Choose a background: keep it real, blur it, drop the person over a studio
   color, a gradient, or an image from disk.
4. Enable destinations and paste your stream keys. Keys are stored in your
   local `config.json` and are never sent back to the browser or any log.
5. Press **GO LIVE**. Watch the local HLS preview, which is byte-for-byte
   what your viewers see.

Useful flags:

```bash
python3 -m curvecast --list-cameras    # print cameras + audio + screen, exit
python3 -m curvecast --host 0.0.0.0    # expose the panel on your LAN
python3 -m curvecast --selftest        # run the offline test suite
```

Run it as a service with the bundled unit:

```bash
sudo cp curvecast.service /etc/systemd/system/
sudo systemctl enable --now curvecast
```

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

## Features

| Feature | How it works |
|---|---|
| Multi-platform streaming | FFmpeg `tee` muxer, one encode to N RTMP sinks, `onfail=ignore` so one dead platform never kills the rest |
| Substack live | RTMP ingest via MUX: generate a stream key in your dashboard, CurveCast fans the same encode to your publication and the Substack app |
| Easy camera connection | `/dev/video*` scan with supported formats from `v4l2-ctl`, resolution and fps pickers, rescan button |
| Background removal | mediapipe selfie segmentation on CPU: blur, solid studio color, vertical gradient, or your own image behind you |
| Recording | Same encode tee'd to a timestamped MP4, listed and downloadable from the panel |
| Live preview | Local HLS (2 s segments) played in the panel via hls.js |
| Control panel | Stdlib `http.server`, zero web dependencies, dark UI |
| Systemd service | Bundled unit for always-on studio machines |

## Honest limitations (v0.1)

- Screen capture uses `x11grab`. On Ubuntu that means an X11 session, or
  Wayland through XWayland windows. Native PipeWire portal capture is the
  roadmap item for full Wayland support.
- One encode means one quality everywhere. Per-platform bitrates need one
  encoder per output, which is exactly the cost CurveCast exists to avoid.
- Background removal is CPU-based (720p30 is comfortable on a laptop, 1080p30
  wants a decent one). It is an optional extra: without mediapipe everything
  else still works, and the panel refuses those modes with a clear message.
- The panel has no authentication. It binds to `127.0.0.1` by default; if you
  expose it with `--host 0.0.0.0`, do it on a trusted network.

## Development

```bash
python tests/test_pipeline.py   # offline unit tests for the FFmpeg builders
python -m curvecast --selftest  # same suite, from the installed package
```

The pipeline builders are pure functions (no subprocess, no I/O), so every
command CurveCast hands to FFmpeg is unit-tested without a camera.

## License

MIT. Built by [The Learning Curve](https://iamdgarcia.substack.com).
Inspired by [midudev/midulive](https://github.com/midudev/midulive).
