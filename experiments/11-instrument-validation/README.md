# P6: Guitar, voice and keyboard through the mic

The harmonica was checked on a real recording in P2. This does the same for the other
single-note instruments, using the engine's own settings for each (`pitch_analyze.cpp`).

## Gate

Per instrument, on real recordings:

- steady notes: at least 95 % of frames within ±25 cents of the pitch in the recording, which is
  read separately with an FFT. The player's own intonation is reported, not judged;
- octave errors: under 2 % of pitched frames;
- a clean take of a tune scores at least 90. It is scored in self-paced mode.

**Nothing is recorded yet, so P6 is not passed.** To record and score:

    python experiments/record.py guitar             # about 2 minutes each
    python experiments/record.py voice --low A2     # the lowest note you sing comfortably
    python experiments/record.py keyboard           # through the mic, not MIDI
    python experiments/11-instrument-validation/pitch_recordings.py

`pytest experiments/11-instrument-validation -s` runs the same takes on sampled instruments, to
show that the takes and the scorer work. Electric guitar, voice and piano pass.

## Found so far: the guitar's low E

On the sampled nylon and steel guitars the low E is mostly tracked an octave up, which alone
gives 12 to 14 % octave errors. Those two cases are marked as expected failures. The second
harmonic is so strong that YIN accepts half the true period.

Two fixes were tried on sampled guitars and not adopted:

- A stricter YIN threshold (0.05 rather than 0.15) fixes this note, but over five guitars, three
  pianos and other instruments, half of them with noise added, mean octave errors rose from
  1.4 % to 2.9 %.
- Taking twice the period when the signal repeats much better there fixes isolated low notes, but
  adds errors when strings ring into each other: typically 1 to 5 points.

Ringing strings are the larger weakness in any case: with notes overlapping by 0.1 s, sampled
guitars already had 2 to 44 % octave errors. Real recordings should decide which to fix.
