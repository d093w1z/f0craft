"""Basic Pitch note transcription, run in its own Python 3.11 environment (Basic Pitch 0.4
pins TensorFlow < 2.15.1, which has no 3.12 wheels). The pipeline calls this as a subprocess:

    .venv-basic-pitch/bin/python core/analysis/basic_pitch_worker.py SONG.wav > notes.json

Prints one JSON list of notes: start/end seconds, MIDI pitch, mean frame activation (0..1)
and per-frame pitch bends in 1/3-semitone bins at 22050/256 frames per second.
Standard library + basic_pitch only: this file must not import project code.
"""

import contextlib
import json
import os
import sys

os.environ.setdefault("TF_CPP_MIN_LOG_LEVEL", "3")

from basic_pitch.inference import predict  # noqa: E402

with contextlib.redirect_stdout(sys.stderr):  # predict() prints progress; stdout carries the JSON
    _, _, events = predict(sys.argv[1])
json.dump([{"start": float(s), "end": float(e), "pitch": int(p), "amplitude": float(a),
            "bends": [int(b) for b in bends] if bends is not None else []}
           for s, e, p, a, bends in events], sys.stdout)
