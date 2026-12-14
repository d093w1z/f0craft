# Experiment 06: Practice loop and grounded tutor (Phase 5 exit gate)

Gate (spec §9, P5):
- the deterministic verifier confirms 100% of AI-generated harmonica tabs match their target pitches
- a full end-to-end practice loop is saved to `f0craft.sqlite`

```sh
cmake --build build                                   # f0craft-rt and jam_probe
ollama pull huihui_ai/qwen3.5-abliterated:9b          # or set F0CRAFT_TUTOR_MODEL
pytest experiments/06-practice-loop -s                 # gate with 5 lessons
python experiments/06-practice-loop/test_practice_loop_gate.py --lessons 10 [--model NAME]

uv run python -m api.main             # f0craft-api on http://127.0.0.1:8000, data in ~/.local/share/f0craft
./build/engine-rt/f0craft-rt          # engine
(cd ui && npm run dev)                # Practice panel under the jam controls
```

## Last run

| criterion | result | bound |
|---|---|---|
| delivered drill tabs that sound their target pitch (10 lessons, 9b model) | 120/120 | 100% |
| model's raw first attempt, before verification | 120/120 correct, 0 retries, 0 drills rejected | reported |
| lessons with at least one drill | 10/10 (28 drills) | all |
| self-played take, calibrated on the graph loop (5.3 ms) | 12/12 notes, timing +7.3 ms, pitch RMS 2.9 ¢ steady / 7.7 ¢ bent, score 98 | ≥ 90%, ±25 ms |
| `f0craft.sqlite` | WAL; 1 song, 11 tracks, 10 sessions, 10 lessons, 1 hardware profile, no orphans | as expected |

The 9b model averaged 61 s per lesson on the RTX 3050 with ComfyUI loaded; the whole gate took 630 s.
A 2-lesson run with the 4B model also passed (72/72 tabs on the first try).

## How the gate runs

Every step goes through the real processes, the same way the UI drives them:

1. The gate synthesizes a twelve-note tune in C on holes 4–6, with one whole-step bend on 3 draw, as a WAV. It writes the same notes as a MIDI file.
2. It starts `api.main` on a free port with an empty data directory and imports the MIDI file.
3. It starts `f0craft-rt --no-connect` with `jam_probe delay 0` looping its output back into its mic, calibrates on that loop, and jams the WAV. The engine hears its own playback as the student and sends a `session_take` when the jam stops.
4. The harmonica take is posted to `/sessions`, followed by N−1 altered copies of it, each with one note dropped, pushed 30–40 ms early or late, and detuned. That way the lessons cover different problems.
5. One lesson is requested per session through `/tutor/lesson`, cycling difficulty 1–5. Each lesson is read back from `/lessons/{id}`.
6. The gate opens `f0craft.sqlite` read-only and checks it: WAL mode, 1 song, the reference plus each take and each drill as tracks, N sessions, N lessons, 1 hardware profile, and no lesson without its session.

The tab check in step 5 is independent of the tutor's own check. For every drill note the API stored, it computes what that hole, breath and bend sounds on a Richter harp, which must equal the note's pitch. The pitch must also be one of the reference melody's notes. Every lesson must deliver at least one drill. The self-played take must score at least 90% note accuracy with mean timing within ±25 ms. This checks the calibration compensation and the scorer, not the student.

## Tutor (`core/tutor`)

- **Grounded prompt.** It gives the song title and tempo, the full layout of the harp in the chosen key, the focus phrase with the correct tabs and what happened to each note, and the take's summary. The focus phrase is the 8-note window with the most missed, late or out-of-tune notes.
- **Constrained output.** The request to Ollama carries a JSON schema. The schema's `note` field is an enum of the song's note names, and `tab` is an enum of the real tab tokens for those notes. Before the enums, the 4B model spelled tabs out in words ("Minus two double sharp") and got 0 of 18 right in three attempts. With them, both models are right on the first attempt in the runs so far. The enums don't stop the model pairing a real tab with the wrong note; the verifier catches that.
- **Verify, retry, drop.** Every drill note is checked with `core.harmonica.verify_tab`. Errors go back to the model in plain words ("-3 plays B4, not A4 (use -3'')") for up to three attempts. Drills that still fail are dropped. A drill that passes is built into a UMDS track and checked again with `verify_track` before it ships.
- **Drill tempo.** The song's tempo × (0.5 + 0.1 × difficulty), so difficulty 1 is 60% speed.
- **Models.** Both models run on the RTX 3050 next to ComfyUI. `qwen3.5-abliterated:9b` (the default) writes slightly better feedback and takes 45–80 s per lesson. `:4B` takes about 35–60 s.

## API (`api/`)

- **Server.** FastAPI on 127.0.0.1 only. CORS allows localhost origins only.
- **Database.** `f0craft.sqlite` in WAL mode, using the spec §5 schema with these differences:
  - `tracks` are keyed by `(song_id, track_id)`.
  - Songs store metadata and global analysis in `document_payload`.
  - An `import_jobs` table holds audio analysis jobs.
- **Import.** UMDS and MIDI files return the song immediately. Audio runs the Phase 3 pipeline (Demucs, Basic Pitch, chords) as a background job, which the UI polls. A MIDI upload with `song_id` adds its parts to that song, for example a hand-made melody for an analysed recording.
- **Sessions.** A session scores the take against the chosen reference track and stores the take as a `user_take` track, with the report and the engine's latency compensation.
- **Calibration.** Stored per `device_uid` (input@rate/buffer). When the engine starts uncalibrated on a known setup, the UI sends the stored round trip to it with `set_calibration`.
