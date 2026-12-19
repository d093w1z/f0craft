# P7: Jam Along Studio

Play along at 0.5x to 1.25x with the pitch kept, and see each note called early, on time or late
as you play it.

How it fits together:

- The engine stretches the song while it plays (`engine-rt/src/audio/jam_stream.cpp`): a thread keeps
  up to 0.7 s ahead of the audio callback with RubberBand's R3 engine, and plays the notes of a part
  by a plain synth at that speed. The callback only copies. Until 19 December 2026 the whole song
  was made into a file first, which took 30 s for three minutes of music.
- `start_jam` takes `playback_rate` with the recording as it is; `set_speed {playback_rate}` changes it
  while it plays, 70 ms after the command and without a gap. What was played until then is handed in as
  a take of its own (reason `speed`), and the next one says where it began (`jam.start_sec`).
  `prepare {audio_path}` reads a recording before it is played. The region, BPM and drill length stay
  in song units, and the engine converts them. `song_time_sec`, the jam's `elapsed_sec`, the
  pitch frames' `aligned_song_time_sec`, each held key's `song_time_sec`, and the takes all
  stay on the song's own timeline. Scoring is unchanged.
- The UI has a Speed picker next to Play; drills use it too (a drill is a click track, so
  nothing needs stretching). The timing indicator compares each new note with the part's note
  of the same pitch nearest it. It reports the difference in played milliseconds, and counts
  ±30 ms as on time, the same as the take report.

## Gate

    pytest experiments/07-jam-studio -s

The gate runs its own f0craft-rt under another JACK name and port, so a live engine can keep
running. It plays the P5 harmonica tune at 0.5, 0.75, 1 and 1.25 through a JACK loop into the
engine's mic, after calibrating on that loop.

| Rate | Notes heard | Median onset (song ms) | Expected (rate x 1x) | Note accuracy |
| ---: | ---: | ---: | ---: | ---: |
| 0.5 | 12 / 12 | -0.7 | -2.5 | 1.0 |
| 0.75 | 12 / 12 | -3.0 | -3.8 | 1.0 |
| 1.0 | 12 / 12 | -5.0 | -5.0 | 1.0 |
| 1.25 | 12 / 12 | -8.3 | -6.3 | 1.0 |

All four rates are within 5 ms of the expected onset, so the gate passes (run of 19 December 2026,
stretched while playing). The pitch tracker's offset at 1x is a fixed time as played, so in song time
it scales with the rate. `jam_stream_test` checks the stretching itself: the pitch is kept, and clicks
are within 8 ms of their places to the end of a three-minute song and round a loop.
`live_session_test` changes the speed while playing, and looks for gaps.
