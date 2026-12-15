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

The spec asks for at least 80 % of strummed and held chords right. That is judged on real
recordings (`test_real_recordings`), which **do not exist yet, so P8 is not passed**:

    python experiments/record.py guitar-chords      # and piano-chords
    python experiments/08-chords/chord_recordings.py

Until then, two stand-ins run on sampled instruments:

| Right triad | nylon guitar | steel guitar | clean electric | grand piano | bright piano | electric piano |
| :-- | --: | --: | --: | --: | --: | --: |
| Font used for tuning | 100 % | 100 % | 93 % | 91 % | 86 % | 97 % |
| Second font | 100 % | 100 % | 98 % | 87 % | 98 % | 99 % |

The second font's results were seen while tuning, so it is not a fully independent check.

- The live label is right 119 to 225 ms after the strum (median per instrument).
- Eight chords played through the running engine come back as a take scoring 95.

## Limits

- Only major, minor, 7, maj7, m7, sus2, sus4, dim and aug are recognised; basses are not named.
- Single notes can be taken for chords: a guitar melody whose notes ring into each other was
  called a chord 34 % of the time with one font and 2 % with the other.
- Chord changes are timed in 43 ms steps, so the report calls a chord on time within 100 ms.
