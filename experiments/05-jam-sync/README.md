# Experiment 05: Jam sync and latency calibration (Phase 4 exit gate)

Gate (spec §9, P4):
- round-trip latency calibrated within ±5 ms
- end-to-end MIDI visual feedback under 30 ms
- pitch visual feedback under 100 ms

The visual-feedback bounds must hold for the 95th percentile, not just the mean.

```sh
sudo pacman -S pipewire-jack aubio firefox      # JACK API via PipeWire; headless browser for the gate
cmake -S . -B build -G Ninja && cmake --build build
(cd ui && npm install && npm run build)
pytest experiments/05-jam-sync -s                                     # gate on a virtual loopback
python experiments/05-jam-sync/test_jam_sync_gate.py --hardware       # + 5 calibrations on the real speaker/mic

./build/engine-rt/f0craft-rt          # live engine on ws://127.0.0.1:9001/stream
(cd ui && npm run dev)                # Instrument Lab at http://localhost:5173
```

## Last run

| criterion | result | bound |
|---|---|---|
| calibration through a known 4800-sample graph delay | measured +4800 exactly, spread 0 | ±5 ms |
| MIDI note-on → drawn (60 notes) | mean 13.4–14.4 ms, p95 18.4–20.7 ms | < 30 ms |
| tone onset → pitch drawn (30 tones) | mean 37–42 ms, p95 41.6–51.2 ms | < 100 ms |
| real hardware: 5 calibrations, C-Media USB headset, earcup on the mic | 35.5–36.8 ms (range 1.3 ms) | ±5 ms |

Hardware calibration (`--hardware`) needs a speaker and mic set up by hand, so it isn't
part of `pytest`. On the C-Media headset the measured round trip (about 36 ms) is about 20 ms
longer than the 16 ms the driver reports. That's the USB device's own buffering, which no
driver reports, and it's why calibration measures instead of trusting the driver.

The UI latches every note-on that arrives between two animation frames, so even a note
shorter than one frame is drawn. 100/100 15 ms notes were drawn, with p95 21.9 ms. Before
the latch, a browser stall longer than a note could drop it from the screen: 1 of 60 notes
was missed in one gate run.

## How the gate measures

- **Calibration.** `jam_probe delay N` is a JACK pass-through with a known delay, wired
  `f0craft-rt:out_L → delay → f0craft-rt:mic`. The round trip is measured with N = 0 and with
  N = 4800, and the difference must equal 4800. The N = 0 run reads 256 samples: one period,
  which the graph adds to any feedback loop.
- **MIDI.** `jam_probe midi` writes note-ons to an ALSA sequencer port, which PipeWire bridges
  into JACK the same way it does a USB keyboard. Each note's send time is logged.
- **Pitch.** `jam_probe tone` plays harmonica-like tones into the mic input. Each onset is
  timed as the wall time of the JACK period carrying its first sample.
- **Paint time.** The UI, in headless Firefox with `?probe=1`, sends a `paint_ack` with the
  wall time right after the animation frame that drew each note-on or pitch onset.

Not counted: USB transfer (about 1 ms), the audio input hardware latency (the calibrated round
trip covers it), and display scan-out after the frame is drawn (about one refresh).

## Engine (`engine-rt/src/audio`, `src/net`, `src/apps/f0craft_rt.cpp`)

- **JACK instead of JUCE.** The engine uses the JACK API through `pipewire-jack`. JUCE isn't
  installed, and JACK provides the same callback model.
- **Period size.** The engine requests a 256-sample period through `PIPEWIRE_LATENCY` unless
  you set one yourself.
- **Master sample clock.** It advances by the driver's frame counter, so an xrun skips clock
  values rather than shifting everything after it. PipeWire moves a node to another driver
  when its ports are connected; a step backwards or of more than a second is treated as one
  of these driver switches, and the clock continues by one period.
- **MIDI.** MIDI arrives as JACK MIDI, stamped with the period's start sample plus the event's
  offset. This replaces the kernel timestamps the Phase 1 capture tool uses.
- **Calibration** (spec §3.1). Five 1 kHz bursts. Each is found in the mic stream by its
  correlation envelope: a raw correlation of a pure tone repeats every 1 ms with nearly equal
  peaks. The first arrival within 6 dB of the strongest wins, which keeps a loud reflection
  from beating the direct path. The result is the median of the bursts heard; at least 3 of 5
  must be heard.
  - Pitch frames get `aligned_song_time_sec`: the song time at `sample − round_trip`.
  - Limit: a reflection less than 10 ms (the burst length) behind the direct path merges with
    it, and the error is bounded by the reflection's delay.
- **WebSocket server.** Hand-written, covering RFC 6455 text frames, ping and close. It binds
  to 127.0.0.1 only. A browser lets any web page open a socket to localhost, so a handshake
  carrying an Origin header must come from http(s)://localhost or 127.0.0.1.
- **Telemetry.** Sent at 60 Hz. A MIDI change or a pitched/unpitched change goes out
  immediately instead of waiting for the next tick.
- **Jam playback.** Loads the reference audio (anything aubio reads, resampled to the engine
  rate), loops between A and B, and optionally plays a click track with a one-bar count-in.
  `playback_rate` other than 1.0 is refused: pitch-preserving time-stretch (RubberBand in the
  spec) isn't built yet.

### Protocol additions to spec §4.1

`TelemetryFrame` additionally carries:
- `sample_rate`, and `epoch_us` (the wall time of `sample_clock`)
- `audio_input.sample_index` and `audio_input.aligned_song_time_sec`
- `active_midi_notes[].on_sample`
- `calibration`: `state`, `round_trip_ms`, `spread_ms`, `bursts_detected`, and the latency the
  driver reports
- `stats`: the period size and queue drops

Commands:
- `start_calibration`, `start_jam` (spec params plus `audio_path`, `bpm`, `beat_offset_sec`),
  `stop_jam` and `set_harmonica_key`
- `paint_ack`, which the engine relays to every client as `{"type": "paint_ack"}`

Every command is answered with `{"type": "command_result", "ok": ..., "detail": ...}`.
