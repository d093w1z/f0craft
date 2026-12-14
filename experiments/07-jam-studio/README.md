# P7: Jam Along Studio

Play along at 0.5x to 1.25x with the pitch kept, and see each note called early, on time or late
as you play it.

How it fits together:

- `core/stretch.py` renders the song at the chosen speed: ffmpeg decodes it, then RubberBand's R3
  engine stretches it. `POST /api/v1/stretch {audio_path, rate}` caches one file per source file
  and rate in the data directory.
- `start_jam` takes `playback_rate` with the stretched file. The region, BPM and drill length stay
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
| 0.5 | 12 / 12 | 0.7 | 3.7 | 1.0 |
| 0.75 | 12 / 12 | 3.0 | 5.5 | 1.0 |
| 1.0 | 12 / 12 | 7.3 | 7.3 | 1.0 |
| 1.25 | 12 / 12 | 5.0 | 9.2 | 1.0 |

All four rates are within 5 ms of the expected onset, so the gate passes. Two runs gave identical
numbers. The 7 ms at 1x is the pitch tracker's detection delay: it is a fixed time as played, so
in song time it scales with the rate. `python -m core.stretch` checks the stretch itself: it keeps
pitch within 5 cents and length within 1%.
