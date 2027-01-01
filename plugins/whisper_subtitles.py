#!/usr/bin/env python3
"""
whisper_subtitles — real-time transcription plugin.

Reads audio from PulseAudio in 3-second chunks, transcribes with
faster-whisper (tiny model for low latency), writes subtitle text to
/tmp/cc/subtitle.txt which ffmpeg reads via drawtext:reload=1.

Requirements: faster-whisper, sounddevice or pyaudio
  pip install faster-whisper sounddevice
"""
import sys
import os
import time
import queue
import threading
import numpy as np

sys.path.insert(0, os.path.dirname(__file__))
from base import Plugin, RUNTIME_DIR, CONFIG_FILE

SAMPLE_RATE   = 16000   # whisper wants 16 kHz mono
CHUNK_SECS    = 3       # transcribe every N seconds
OVERLAP_SECS  = 0.5     # overlap to avoid clipping words at boundaries
MODEL_SIZE    = "tiny"  # tiny=~40ms on CPU, base=~120ms, small=~400ms


class WhisperSubtitles(Plugin):

    def run(self):
        # Lazy imports so the plugin only fails if actually enabled.
        try:
            from faster_whisper import WhisperModel
            import sounddevice as sd
        except ImportError as e:
            self.emit({"type": "alert", "level": "error",
                       "message": f"whisper_subtitles: missing dependency — {e}. "
                                  "Run: pip install faster-whisper sounddevice"})
            return

        cfg = self.get_config()
        model_size = cfg.get("subtitles", {}).get("model", MODEL_SIZE)
        language   = cfg.get("subtitles", {}).get("language", "auto")
        if language == "auto":
            language = None

        self.emit({"type": "alert", "level": "info",
                   "message": f"Loading whisper model '{model_size}'…"})
        model = WhisperModel(model_size, device="cpu",
                             compute_type="int8",
                             download_root=str(RUNTIME_DIR / "whisper_models"))
        self.emit({"type": "alert", "level": "info",
                   "message": "Whisper ready — live subtitles active"})

        audio_q: queue.Queue = queue.Queue()
        chunk_samples  = int(SAMPLE_RATE * CHUNK_SECS)
        overlap_samples = int(SAMPLE_RATE * OVERLAP_SECS)
        buffer = np.zeros(chunk_samples + overlap_samples, dtype=np.float32)

        def audio_callback(indata, frames, time_info, status):
            audio_q.put(indata[:, 0].copy())

        with sd.InputStream(samplerate=SAMPLE_RATE, channels=1,
                            dtype="float32", blocksize=4096,
                            callback=audio_callback):
            pos = 0
            while True:
                try:
                    chunk = audio_q.get(timeout=5)
                except queue.Empty:
                    continue

                # Fill rolling buffer.
                n = len(chunk)
                if pos + n >= len(buffer):
                    # Flush: transcribe what we have, keep overlap tail.
                    audio_to_transcribe = buffer[:pos].copy()
                    segments, info = model.transcribe(
                        audio_to_transcribe, language=language,
                        beam_size=1, vad_filter=True,
                        vad_parameters={"min_silence_duration_ms": 300})
                    text = " ".join(s.text.strip() for s in segments).strip()
                    if text:
                        font_size = cfg.get("subtitles", {}).get("font_size", 36)
                        self.set_subtitle(text, duration_ms=int(CHUNK_SECS * 1000 + 1500))
                        self.overlay(f"🎙 {text}", position="bl", ttl_ms=4000)
                    # Keep overlap so we don't clip words at boundary.
                    overlap = buffer[max(0, pos-overlap_samples):pos].copy()
                    buffer[:len(overlap)] = overlap
                    pos = len(overlap)
                else:
                    buffer[pos:pos+n] = chunk
                    pos += n


if __name__ == "__main__":
    WhisperSubtitles().start()
