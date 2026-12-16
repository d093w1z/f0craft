# P13: Daily reliability

## Gate

- two hours with no dropouts and no lost take;
- unplugging and replugging a mic or keyboard recovers without a restart.

```sh
pytest experiments/13-reliability -s                                  # about 2 minutes
F0CRAFT_SOAK_MIN=120 pytest experiments/13-reliability -s -k soak     # the two hours
```

The engine runs on a PipeWire of its own in a temporary folder, so the tests can't touch the audio
system in use and can even restart theirs. `fake_device` stands in for a headset or a keyboard, and
ending it is pulling the plug. Real hardware is checked by hand: on 16 December 2026 a
real microphone and keyboard, unplugged and plugged back in, were picked up again by themselves.

**Passed on 16 December 2026.** In one looped take of 120 minutes, all 14,400 sung and 14,400 keyboard
notes were there, with no samples lost and nothing dropped. The take was 35 MB. The engine's memory went
from 399 to 927 MB, nearly all of it the recording, which it keeps until the jam ends.

## What was wrong, and is fixed

| Before | Now |
| :-- | :-- |
| A take went once to whichever tab was open: a closed tab, a reload or a stopped API lost it | The engine keeps every take, as a file in `takes-waiting`, until the interface says it is stored. The API stores a take once however often it is sent |
| A client 4 MB behind was dropped. A two-hour take is 25 MB, so takes over about 19 minutes could be lost | 64 MB |
| Stopping the engine in the middle of a song lost the take | It is kept |
| With the mic unplugged, another device stood in and stayed after the first came back | The first one is used again, unless you chose a device in Setup: then the engine waits for that one |
| The stand-in was given the first device's delay, which was also saved under its name | A delay belongs to the mic and output it was measured on. Measuring again once is needed, as the output is now part of the name |
| A keyboard pulled with a key down left the note sounding until the engine ended | The note ends |
| A PipeWire restart left the engine running but deaf, and stopping a song hung it | It hands in its take, starts itself again and waits for PipeWire |
| A second engine aborted with a core dump, as did a malformed message | "cannot listen on 127.0.0.1:9001: Address already in use"; the message is ignored |
| A period over 1024 samples overran a buffer in the audio callback, if PipeWire changed to one later | Handed on in pieces |

Dropouts are counted by the engine (`stats.lost_samples`: samples the sound card played or recorded
without it).

Not covered: if the engine itself crashes or the power goes during a song, the take being played is
lost. Those before it are safe.
