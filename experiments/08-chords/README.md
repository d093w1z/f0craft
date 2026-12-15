# P8: Chords from the mic

`f0craft-rt` names the chord being played on a guitar or piano: live, and as a take scored
against the song's chord lane.

- `engine-rt/src/dsp/chord_tracker.{hpp,cpp}` takes 171 ms frames, one every 43 ms. Each is split
  into notes, and the notes are matched to nine qualities on twelve roots, or to no chord. The
  live label and the finished take both prefer staying on a chord to changing it.
- The take is a UMDS track with a chord lane and no notes. Each chord keeps its confidence and
  the runner-up.
- `core/scoring/chord_scorer.py` counts a chord as played when the right triad sounds for at
  least half of its length. The score is 70 % time on the right chord and 30 % timing.

## Gate

    cmake --build build
    pytest experiments/08-chords -s

The spec asks for at least 80 % of strummed and held chords right. **P8 passes, on public
recordings of real players**; no recordings were made for this project.

    python experiments/datasets.py                  # once, about 1.7 GB
    python experiments/08-chords/public_chords.py

| Right triad, by how long the whole chord sounds | at least 0.25 s | **0.5 s (the gate)** | 1 s | 1.5 s |
| :-- | --: | --: | --: | --: |
| Guitar: six players accompanying (GuitarSet) | 81 % | **86.6 %** of 1163 | 94 % | 96 % |
| Piano: Disklavier performances (Saarland Music Data) | 88 % | **91.0 %** of 2340 | 92 % | 92 % |

- "Strummed and held" is read as: all of the chord's notes sound together for half a second. That
  line was drawn after seeing how results depend on it, hence the other columns. GuitarSet's
  players often damp or thin out chords; over every chord on their lead sheets, sounding in full
  or not, far fewer are named.
- Two constants (the lean to plain major and minor, the cost of a change) were set on guitarists
  0 to 2. Before that the gate stood at 80.6 % for guitar and 88.9 % for piano. On the
  players not used for the choice, guitarists 3 to 5 went from 77.5 % to 85.1 %.
- To check your own playing: `python experiments/record.py guitar-chords` (or `piano-chords`), then
  `python experiments/08-chords/chord_recordings.py`.

Sampled instruments, as a regression check:

| Right triad | nylon guitar | steel guitar | clean electric | grand piano | bright piano | electric piano |
| :-- | --: | --: | --: | --: | --: | --: |
| FluidR3 | 100 % | 100 % | 95 % | 88 % | 88 % | 94 % |
| Second font | 100 % | 100 % | 98 % | 86 % | 97 % | 98 % |

- The live label is right 103 to 225 ms after the strum (median per instrument).
- Eight chords played through the running engine come back as a take scoring 93.

## Limits

- Only major, minor, 7, maj7, m7, sus2, sus4, dim and aug are recognised; basses are not named.
- Single notes can be taken for chords: a guitar melody whose notes ring into each other was
  called a chord 43 % of the time with one font and 8 % with the other.
- Chord changes are timed in 43 ms steps, so the report calls a chord on time within 100 ms.
