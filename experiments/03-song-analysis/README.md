# Experiment 03: Offline song analysis (Phase 3 exit gate)

Gate (spec §9, P3): every steady-tempo song's BPM within ±2 %, duration-weighted chord
accuracy ≥ 80 % (MIREX majmin), and every output a valid UMDS `.f0c`.

```sh
sudo pacman -S fluidsynth soundfont-fluid ffmpeg       # test-set rendering and decoding
uv sync
pytest experiments/03-song-analysis -s                 # renders the set, runs the gate
python experiments/03-song-analysis/test_song_analysis_gate.py out   # same, keeps WAV/MIDI/truth/.f0c
python -m core.analysis.pipeline song.flac -o song.f0c
```

`make_testset.py` renders eight General MIDI piano songs through fluidsynth. Together they
cover 60–160 BPM, 3/4 and 4/4, minor keys, 7th chords, two changes per bar, and an arpeggiated
ballad with no bass. Each song gets a `.truth.json` with its beats and Harte chord labels.
Note timing is jittered by ±4 ms and velocities are humanised.

Pipeline (`core/analysis/pipeline.py`): Essentia RhythmExtractor2013, cross-checked by
librosa → Essentia key (edma) → chords from beat-synchronous treble/bass CQT chroma with
24 templates and Viterbi smoothing → metrical-level check → meter from where chord changes
land → novelty sections.

The metrical-level check works like this. If chord changes sit more than about 4.5 beats
apart, the tracker has counted subdivisions, so the song is re-tracked at a change every
4 beats. The tracker's own reading is kept in `tempo.alternatives`. A song that really
changes chord every two bars would come out at half tempo.

Last run: BPM within 1 % on all eight songs; chords 93.1 %.

Known weak spots (not gated):
- **ballad_72 chords, 68 %.** Its G7 is voiced B3–D4–F4–G4 with no bass, so the chroma reads
  Bm/Dm. A rootless first inversion is genuinely ambiguous to a bass-less template matcher.
- **Key on jazz_100 and minor_90** comes out as G instead of C, and C major instead of A minor
  (relative major).
- **Note transcription is not done yet.** Basic Pitch needs Python ≤ 3.11 (it pins
  TensorFlow < 2.15.1), so it will run in its own environment as a subprocess.
