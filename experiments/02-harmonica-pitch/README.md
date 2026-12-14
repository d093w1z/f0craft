# Experiment 02 — Harmonica pitch and bend tracking (Phase 2 exit gate)

Gate (spec §9, P2): steady notes within ±25 cents; draw bends (−1, −2 semitones)
classified within ±30 cents; < 2% octave-jump errors. "Within" means at least 95% of
scored frames. Frames within 32 ms of a note or segment boundary are not scored,
because the 2048-sample analysis window straddles the change there.

```sh
sudo pacman -S aubio                                   # once; cmake skips the tracker without it
cmake -S . -B build -G Ninja && cmake --build build
pytest experiments/02-harmonica-pitch -s               # gate on the synthetic phrase
python experiments/02-harmonica-pitch/test_harmonica_gate.py out   # same, keeps the WAV/JSON in out/
./build/experiments/02-harmonica-pitch/harmonica_analyze take.wav --key C --out frames.json
```

The pipeline is `PitchTracker` → `BendClassifier` → `RichterHarmonica`, run per 256-sample hop
exactly as the DSP worker will run it on live input:

- `PitchTracker`: 80 Hz high-pass → 180–3800 Hz band-pass → −45 dBFS gate → aubio YIN →
  0.75 confidence cut → 3-frame median.
- `BendClassifier`: labels each frame stable, vibrato, bend, transition or unpitched.
- `RichterHarmonica`: maps the pitch to hole, breath and bend depth.

`synth.py` generates the test phrase: all 20 natural reeds; vibrato at 4.5, 5.5 and 6.5 Hz;
draw bends on holes 1/2/3/4/6 at every available depth; breath rumble below 150 Hz; hiss;
a −60 dBFS noise floor; and low draw notes whose 2nd harmonic is louder than the fundamental.

Differences from the spec:

- **Pitch method:** aubio `yinfast`, not `yinfft`. aubio 0.4.9's yinfft reports confidence 0
  below ~1.3 kHz (most of a harmonica's range) and reads a 262 Hz sine ~12 cents sharp.
  `--method yinfft` still selects it.
- **Vibrato drift:** measured from a trend-plus-sinusoid fit, not window end-minus-start. A
  250 ms window holds only 1–2 vibrato cycles, so end-minus-start depends on phase.
- **Rule order:** vibrato is checked before stable, because a ±20 cent vibrato also satisfies
  the ±25 cent stable rule.
- **Bend hysteresis:** once a bend is detected it lasts while the pitch stays at the bent level.

Known limits:

- The synthetic signals are harmonic stacks, not a physical reed model. Real recordings are
  still needed.
- Silence gating uses RMS only; spectral flux is not implemented.
- No overblows or overdraws.
- The 180 Hz band-pass corner attenuates hole 1 on low harps (G harp 1 blow = 196 Hz; low F
  is below the corner).
