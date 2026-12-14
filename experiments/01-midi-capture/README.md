# Experiment 01 — MIDI capture (Phase 1 exit gate)

Gate (spec §9, P1): 0 dropped MIDI events over a 1,000-note stress test, timestamp
jitter < 5 ms, exact noteOn/noteOff duration and velocity.

```sh
uv sync && source .venv/bin/activate
cmake -S . -B build -G Ninja && cmake --build build
ctest --test-dir build --output-on-failure          # C++ unit tests
pytest -q                                           # schema, evaluator, loopback gate
pytest experiments/01-midi-capture -s               # gate only, prints stats
```

`midi_loopback_stress` starts a second ALSA sequencer client that stands in for a USB
device. It sends a polyphonic performance with pitch-wheel moves, in one of two modes:

- `--mode scheduled`: the events are timed by a kernel queue, so each captured timestamp
  can be checked against the time it was meant to arrive. This mode measures jitter.
- `--mode burst`: everything is sent at once. This mode checks for dropped events.

It writes `reference.f0c`, `take.f0c` and `stats.json` to `--out`.

Capture from a real keyboard:

```sh
./build/engine-rt/f0craft-midi-capture --list
./build/engine-rt/f0craft-midi-capture --seconds 30 --out take.f0c   # all hardware ports
python -m core.scoring.midi_evaluator reference.f0c take.f0c
```

Known limits:

- Timestamps come from the ALSA seq queue's monotonic timer, converted to frames at
  48 kHz. Phase 1 has no audio device, so the PCM hardware counter is not used yet.
  Phase 4 replaces this clock.
- The system timer here ticks at 1 kHz, which accounts for the ~0.5 ms measured jitter.
- The capture thread gets `SCHED_FIFO` only when the user has an rtprio limit. Without
  it, the thread runs at normal priority. On Arch:
  `sudo pacman -S realtime-privileges && sudo usermod -aG realtime $USER`, then log in
  again; `ulimit -r` should print 98.
- Control changes, including the sustain pedal, are not captured. Device hot-plug is
  not handled.
