# Experiment 03: Offline song analysis (Phase 3 exit gate)

Gate (spec §9, P3): every steady-tempo song's BPM within ±2 %, duration-weighted chord
accuracy ≥ 80 % (MIREX majmin), and every output a valid UMDS `.f0c`.

```sh
sudo pacman -S fluidsynth soundfont-fluid ffmpeg       # test-set rendering and decoding
uv sync
uv venv -p 3.11 .venv-basic-pitch && VIRTUAL_ENV=.venv-basic-pitch uv pip sync core/analysis/basic-pitch.txt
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
land → novelty sections → Basic Pitch notes (`raw_basic_pitch` track).

Basic Pitch 0.4 needs TensorFlow < 2.15.1, which has no Python 3.12 wheels. It therefore runs
from its own 3.11 environment as a subprocess (`core/analysis/basic_pitch_worker.py`). Point
`F0CRAFT_BASIC_PITCH_PYTHON` at that environment's interpreter to use one elsewhere. Without
it, the pipeline skips notes and says so on stderr. Basic Pitch reports pitch bends one bin
(+33 c) sharp: a 440 Hz sine comes back as +1. The pipeline subtracts that bin
(`BP_BEND_OFFSET_BINS`).

The metrical-level check works like this. If chord changes sit more than about 4.5 beats
apart, the tracker has counted subdivisions, so the song is re-tracked at a change every
4 beats. The tracker's own reading is kept in `tempo.alternatives`. A song that really
changes chord every two bars would come out at half tempo.

Last run: BPM within 1 % on all eight songs; chords 93.1 %. Note F1 (onset within 50 ms,
same pitch) is reported but not gated, because the spec's P3 gate has no note criterion.
It ranges from 47 % to 84 % per song.

Known weak spots (not gated):
- **ballad_72 chords, 68 %.** Its G7 is voiced B3–D4–F4–G4 with no bass, so the chroma reads
  Bm/Dm. A rootless first inversion is genuinely ambiguous to a bass-less template matcher.
- **Key on jazz_100 and minor_90** comes out as G instead of C, and C major instead of A minor
  (relative major).
- **Basic Pitch misses most bass notes.** On pop and rock it found about 80 of the 224
  acoustic-bass notes, losing or merging the repeated low notes (bass F1 14–17 %). Piano F1
  is 74–84 %. The spec's remedy is to run it on Demucs-separated stems.
