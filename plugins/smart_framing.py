#!/usr/bin/env python3
"""
smart_framing — face-detection auto pan/zoom.

Reads the 1-fps JPEG frame, detects the largest face with OpenCV,
and emits a config_patch to keep the subject centred and well-framed.
Uses a gentle low-pass filter so movements are smooth, not jerky.

Requirements: opencv-python
  pip install opencv-python-headless
"""
import sys, os, time
sys.path.insert(0, os.path.dirname(__file__))
from base import Plugin, FRAME_FILE

import cv2
import numpy as np

# Cascade file bundled with opencv-python.
CASCADE_PATH = cv2.data.haarcascades + "haarcascade_frontalface_alt2.xml"

TARGET_FACE_RATIO = 0.30   # target: face occupies ~30% of frame height
MIN_ZOOM  = 1.0
MAX_ZOOM  = 2.5
SMOOTHING = 0.15           # EMA alpha — lower = smoother but slower


class SmartFraming(Plugin):

    def run(self):
        try:
            detector = cv2.CascadeClassifier(CASCADE_PATH)
            if detector.empty():
                raise RuntimeError("cascade file not found")
        except Exception as e:
            self.emit({"type": "alert", "level": "error",
                       "message": f"smart_framing: {e}. "
                                  "Install opencv: pip install opencv-python-headless"})
            return

        self.emit({"type": "alert", "level": "info",
                   "message": "Smart Framing active — face tracking enabled"})

        if not self.wait_for_frame(timeout=15):
            return

        zoom  = 1.0
        pan_x = 0.0
        pan_y = 0.0
        no_face_count = 0

        while True:
            time.sleep(1.2)   # slightly slower than frame update rate
            if not FRAME_FILE.exists():
                continue

            try:
                img = cv2.imread(str(FRAME_FILE))
                if img is None:
                    continue
            except Exception:
                continue

            h, w = img.shape[:2]
            gray = cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
            faces = detector.detectMultiScale(
                gray, scaleFactor=1.1, minNeighbors=5,
                minSize=(30, 30), flags=cv2.CASCADE_SCALE_IMAGE)

            if len(faces) == 0:
                no_face_count += 1
                if no_face_count > 5:
                    # Slowly return to default framing.
                    zoom  = zoom  + SMOOTHING * (1.0  - zoom)
                    pan_x = pan_x + SMOOTHING * (0.0  - pan_x)
                    pan_y = pan_y + SMOOTHING * (0.0  - pan_y)
                    self.patch_config({"camera": {
                        "zoom":  round(zoom, 3),
                        "pan_x": round(pan_x, 3),
                        "pan_y": round(pan_y, 3)}})
                continue
            no_face_count = 0

            # Largest face wins.
            fx, fy, fw, fh = max(faces, key=lambda r: r[2] * r[3])
            # Face centre relative to frame, in [-1, 1].
            cx = (fx + fw / 2) / w * 2 - 1
            cy = (fy + fh / 2) / h * 2 - 1

            # Desired zoom so face takes TARGET_FACE_RATIO of frame height.
            desired_zoom = min(MAX_ZOOM, max(MIN_ZOOM, fh / (h * TARGET_FACE_RATIO)))

            # Smooth with EMA.
            zoom  = zoom  + SMOOTHING * (desired_zoom - zoom)
            pan_x = pan_x + SMOOTHING * (cx           - pan_x)
            pan_y = pan_y + SMOOTHING * (cy           - pan_y)

            self.patch_config({"camera": {
                "zoom":  round(zoom, 3),
                "pan_x": round(pan_x, 3),
                "pan_y": round(pan_y, 3)}})


if __name__ == "__main__":
    SmartFraming().start()
