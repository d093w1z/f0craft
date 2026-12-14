# Experiment 03: Offline song analysis (Phase 3 exit gate)

Gate (spec §9, P3): every steady-tempo song's BPM within ±2 %, duration-weighted chord
accuracy ≥ 80 % (MIREX majmin), and every output a valid UMDS `.f0c`.

```sh
sudo pacman -S fluidsynth soundfont-fluid ffmpeg       # test-set rendering and decoding
uv sync
uv venv -p 3.11 .venv-ml && VIRTUAL_ENV=.venv-ml uv pip sync core/analysis/ml-env.txt   # Demucs + Basic Pitch
# Chordino (nnls-chroma Vamp plugin), built into ~/vamp; no root needed
git clone https://github.com/vamp-plugins/vamp-plugin-sdk && git clone https://github.com/c4dm/nnls-chroma
cd nnls-chroma && g++ -std=c++11 -O3 -fPIC -shared -I../vamp-plugin-sdk -I../vamp-plugin-sdk/src/vamp-sdk/ext \
  plugins.cpp NNLSBase.cpp NNLSChroma.cpp Chordino.cpp chromamethods.cpp Tuning.cpp viterbi.cpp nnls.c \
  ../vamp-plugin-sdk/src/vamp-sdk/{PluginAdapter,RealTime,FFT}.cpp -Wl,--version-script=vamp-plugin.map \
  -o nnls-chroma.so && mkdir -p ~/vamp && cp nnls-chroma.so nnls-chroma.cat nnls-chroma.n3 ~/vamp/ && cd ..
pytest experiments/03-song-analysis -s                 # renders the set, runs the gate
python experiments/03-song-analysis/test_song_analysis_gate.py out   # same, keeps WAV/MIDI/truth/.f0c
python -m core.analysis.pipeline song.flac -o song.f0c
```

`make_testset.py` renders eight General MIDI piano songs through fluidsynth. Together they
cover 60–160 BPM, 3/4 and 4/4, minor keys, 7th chords, two changes per bar, and an arpeggiated
ballad with no bass. Each song gets a `.truth.json` with its beats and Harte chord labels.
Note timing is jittered by ±4 ms and velocities are humanised.

Pipeline (`core/analysis/pipeline.py`): Essentia RhythmExtractor2013, cross-checked by
librosa → Essentia key (edma) → Demucs (htdemucs) stem separation → Basic Pitch on each pitched
stem → metrical-level check → chords on the bass + other stems (the mix without stems) by
Chordino → meter from where chord changes land → novelty sections (kernel ~6.5 s at any tempo).

Chordino gives labels and boundaries but no confidence. Each chord's confidence is how strongly
the beat-synchronous treble/bass CQT chroma (24 triad templates) supports its triad, and that
model's best other triad is kept as the alternative. Without the plugin the pipeline uses those
templates with Viterbi smoothing for the chords themselves, and says so on stderr.
Each stem becomes its own track: `demucs_bass_basic_pitch`, `demucs_other_basic_pitch` and
`demucs_vocals_basic_pitch`. Drums are not transcribed, and a stem more than 40 dB below the
mix is treated as leakage and skipped.

Both models run in a separate Python 3.11 environment (`.venv-ml`), as a subprocess
(`core/analysis/transcription_worker.py`). Basic Pitch 0.4 needs TensorFlow < 2.15.1, which
has no Python 3.12 wheels. Set `F0CRAFT_ML_PYTHON` to use an environment elsewhere. Without
one, the pipeline skips stems and notes and says so on stderr.

Demucs uses the GPU when it can. If the GPU runs out of memory (it has 4 GB and is shared,
for example with ComfyUI), it falls back to the CPU and says so on stderr. That takes about
10 times as long.

Basic Pitch reports pitch bends one bin (+33 c) sharp: a 440 Hz sine comes back as +1. The
pipeline subtracts that bin (`BP_BEND_OFFSET_BINS`).

The metrical-level check always reads the template chords, which are fitted to the beats:
Chordino's segments are not, and no count of them in beats separated the double-counted ballad
from slow_60 (6.4 and 6.1 beats). If chord changes sit more than about 4.5 beats
apart, the tracker has counted subdivisions, so the song is re-tracked at a change every
4 beats. The tracker's own reading is kept in `tempo.alternatives`. A song that really
changes chord every two bars would come out at half tempo. The check only runs when the chords
average at least 0.5 confidence: on a dense real mix (a one-chord riff song with drums) weak
chords had made it halve a correct 146 BPM.

Last run: BPM within 1 % on all eight songs; chords 95.2 % with Chordino, 93.6 % with the
template fallback (93.1 % on the full mix). Chordino's gain is ballad_72, 69 % → 81 %; it is
0.5–3 points behind the templates on the other seven. On a real rock mix (a B riff with A,
C#m7 and E over a B bass) the templates held one B for 122 s; Chordino follows the riff bar by
bar. Note F1 (onset within 50 ms,
same pitch) is reported but not gated, because the spec's P3 gate has no note criterion.
The truth is the test MIDI minus the percussion channel.

| song | mix only | stems | | song | mix only | stems |
|---|---|---|---|---|---|---|
| pop_120 | 66.1 % | 81.5 % | | rock_140 | 67.1 % | 85.6 % |
| ballad_72 | 83.7 % | 84.2 % | | slow_60 | 58.4 % | 52.0 % |
| jazz_100 | 78.0 % | 76.3 % | | fast_160 | 69.0 % | 87.0 % |
| minor_90 | 72.9 % | 69.7 % | | waltz_150 | 76.1 % | 82.2 % |

Stems raise the average from 71.4 % to 77.3 %. Most of the gain is on songs with drums, which
Basic Pitch otherwise reads as notes. Songs without drums lose 2–6 points to separation
artifacts.

Known weak spots (not gated):
- **ballad_72 chords, 81 % (68 % with templates).** Its G7 is voiced B3–D4–F4–G4 with no bass,
  so it reads partly as Bm/Dm. A rootless first inversion is genuinely ambiguous without a bass.
- **Key on jazz_100 and minor_90** comes out as G instead of C, and C major instead of A minor
  (relative major).
- **Notes on slow_60 score only 52 %,** and bass F1 is 45–75 % even on the separated stem.
