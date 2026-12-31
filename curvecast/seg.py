"""Background removal for the camera feed (optional, mediapipe).

Camera frames are captured by a helper FFmpeg into raw RGB, a mediapipe
selfie-segmentation model splits person from background, and the composited
frame (person over blur / solid / gradient / image) is written to the
encoder's stdin. CPU-only, ~720p30 is comfortable on a laptop.
"""
import subprocess
import threading

import numpy as np


class BgUnavailable(Exception):
    """mediapipe/opencv not installed."""


def composite(img, mask, mode, color_rgb=(26, 34, 51), image_rgb=None):
    """img: HxWx3 RGB uint8, mask: HxW float 0..1 (1 = person). Pure numpy
    (blur/image need cv2, guaranteed present when mediapipe is)."""
    import cv2

    m = np.clip(mask, 0.0, 1.0)[..., None]
    if mode == "blur":
        bg = cv2.GaussianBlur(img, (0, 0), 21)
    elif mode == "image" and image_rgb is not None:
        bg = cv2.resize(image_rgb, (img.shape[1], img.shape[0]),
                        interpolation=cv2.INTER_AREA)
    elif mode == "gradient":
        f = np.linspace(1.0, 0.2, img.shape[0], dtype=np.float32)[:, None, None]
        bg = np.clip(np.float32(color_rgb)[None, None, :] * f,
                     0, 255).astype(np.uint8)
        bg = np.repeat(bg, img.shape[1], axis=1)
    else:  # "color"
        bg = np.empty_like(img)
        bg[:] = np.uint8(color_rgb)
    return (img * m + bg * (1.0 - m)).astype(np.uint8)


class CameraProcessor(threading.Thread):
    """Reads camera RGB frames from the capture FFmpeg, composites the chosen
    background, feeds the encoder stdin. Daemon thread; one instance per
    live session."""

    def __init__(self, capture_argv, sink, width, height, mode,
                 color_rgb=(26, 34, 51), image_rgb=None):
        super().__init__(daemon=True)
        self.capture_argv = capture_argv
        self.sink = sink                      # encoder stdin (binary)
        self.w, self.h = width, height
        self.frame = width * height * 3
        self.mode = mode
        self.color_rgb = color_rgb
        self.image_rgb = image_rgb
        self.error = None
        self._stop = threading.Event()

    def stop(self):
        self._stop.set()

    def run(self):
        try:
            import mediapipe
            import cv2
        except ImportError as e:
            self.error = f"background removal needs mediapipe+opencv: {e}"
            return
        seg = mediapipe.solutions.selfie_segmentation.SelfieSegmentation(
            model_selection=1)
        proc = subprocess.Popen(self.capture_argv, stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL)
        try:
            while not self._stop.is_set():
                buf = proc.stdout.read(self.frame)
                if not buf or len(buf) < self.frame:
                    break
                if not self.run_frame(seg, cv2, buf):
                    break
        finally:
            self._stop.set()
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()

    # one frame in, one frame out; False = pipe closed, stop the thread
    def run_frame(self, seg, cv2, buf):
        img = np.frombuffer(buf, np.uint8).reshape(self.h, self.w, 3)
        res = seg.process(img)
        if res is not None and getattr(res, "segmentation_mask", None) is not None:
            mask = cv2.GaussianBlur(res.segmentation_mask, (5, 5), 0)
        else:
            mask = np.ones((self.h, self.w), np.float32)   # no mask -> person
        out = composite(img, mask, self.mode, self.color_rgb, self.image_rgb)
        try:
            self.sink.write(out.tobytes())
            return True
        except (BrokenPipeError, ValueError):
            return False
