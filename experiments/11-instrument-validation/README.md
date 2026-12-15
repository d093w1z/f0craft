# P6: Guitar, voice and keyboard through the mic

The harmonica was checked on a real recording in P2. This does the same for the other
single-note instruments, using the engine's own settings for each (`pitch_analyze.cpp`).

## Gate

Per instrument, on real recordings:

- steady notes: at least 95 % of frames within ±25 cents of the pitch in the recording, which is
  read separately with an FFT. The player's own intonation is reported, not judged;
- octave errors: under 2 % of pitched frames;
- a clean take of a tune scores at least 90. It is scored in self-paced mode.

**P6 is not passed yet.** What real recordings show so far:

| | Steady notes (95 %) | Octave errors (2 %) | Clean tune (90) |
| :-- | --: | --: | :-- |
| Guitar, own take | **98.3 %** | **0.8 %** | open: the tune recorded was played unevenly, with a wrong note, and scores 60 |
| Voice, 40 public clips (vocadito) | **96.4 %** | **1.1 %** | open: the clips are free singing, not takes of a tune |
| Keyboard | open | open | open: loud 50 Hz hum in the recording, to be made again |

    python experiments/record.py keyboard          # through the mic, not MIDI; also guitar, voice --low A2
    python experiments/11-instrument-validation/pitch_recordings.py   # own takes
    python experiments/datasets.py                                    # public ones: once, about 1.2 GB
    python experiments/11-instrument-validation/public_notes.py

`pytest experiments/11-instrument-validation -s` also runs the takes on sampled instruments.
Electric guitar, voice and piano pass.

## Found on real recordings

**Ringing strings (fixed).** Two notes sounding together repeat at a common, longer period, and
the tracker reported that low pitch: nearly all octave errors in GuitarSet's solos went down, not
up. Now, when little sounds at the pitch found, its multiples are compared and the one whose
harmonics are strongest is used (`PitchTracker::sounding_multiple`). Over guitarists 3 to 5, who
were not used to set it, octave errors fell from 7.4 % to 3.0 % and notes found rose from 80 % to
84 % (F1). Those solos let strings ring far more than the gate's takes do. In the guitar take
above, octave errors fell from 3.9 % to 0.8 %.

**Uncertain frames in singing (fixed).** Asking for a confidence of 0.9 rather than 0.75 halved
voice's octave errors, from 2.2 % to 1.1 %. Half the clips would have led to the same choice as
the other half.

**Splitting sung words into notes (open).** Scored against notes marked by hand, our takes of the
vocadito clips get 67. A second person's notes get 82. Too many notes are made, mostly where a
syllable glides.

**The guitar's low E (open, seen on samples only).** On the sampled nylon and steel guitars it is
mostly tracked an octave up; those two cases are marked as expected failures. On the one real
guitar recorded it is right 93 % of the time. A stricter YIN threshold fixes it but raised octave
errors across instruments from 1.4 % to 2.9 %.

**Hum (recorder warns).** Mains hum louder than the engine's -45 dBFS gate is tracked as a note
between the notes, and over quiet ones.
