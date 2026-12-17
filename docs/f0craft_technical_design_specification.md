# F0Craft — Complete Technical Design Specification

**Document ID:** `F0C-SPEC-001`  
**Version:** 1.0  
**Target Deployment:** Linux Workstation (Real-Time Audio/DSP Engine & Local UI) + Homelab Server (Library, Persistence, Offline Analysis & AI Orchestration)  
**Core Stack:** C++20 / JUCE, Python 3.11+ (Essentia, librosa, aubio, Basic Pitch, FastAPI), React + TypeScript, SQLite  

---

## 1. System Overview & Architectural Boundaries

**F0Craft** is an independent, local-first music-learning, practice, and performance platform. It ingests local audio files, USB MIDI streams, microphone input, and MusicXML scores, normalizes all musical data into a unified uncertainty-aware event schema, and provides real-time feedback alongside a grounded AI music tutor.

### 1.1 Architectural Principles
1. **Strict Real-Time Isolation:** All live audio I/O, MIDI capture, fundamental frequency ($f_0$) pitch tracking, and clock synchronization execute in deterministic, lock-free C++ threads (`f0craft-rt`). Python, SQLite, HTTP/REST, and LLM calls never execute inside or block the audio callback.
2. **Uncertainty-First Data Model:** No algorithmic transcription or chord estimate is treated as absolute ground truth. Every derived musical event carries a confidence score, source identifier, and algorithm tag, allowing human corrections and multiple model hypotheses to coexist.
3. **Sample-Clock Anchoring:** All live timing comparisons (playhead vs. MIDI/mic input) are referenced to the audio hardware sample counter (`sample_index / sample_rate`), compensated by calibrated round-trip interface latency.
4. **Decoupled Discovery:** External services (e.g., Spotify) are restricted to metadata lookup and external playback links; zero audio analysis depends on external streaming APIs.

### 1.2 Subsystem Topology

```text
+-----------------------------------------------------------------------------------+
|                        LINUX WORKSTATION (LOW-LATENCY NODE)                       |
|                                                                                   |
|  +-----------------------+     Lock-Free SPSC      +---------------------------+  |
|  |     f0craft-rt        | ----------------------> |        f0craft-ui         |  |
|  |  - PipeWire / JACK    |   Local WebSocket (60Hz)|    - React + TypeScript   |  |
|  |  - MIDI Capture       | <---------------------- |    - Piano Roll / Tabs    |  |
|  |  - YIN/aubio DSP      |   Control Commands      |    - Live Pitch/Bend UI   |  |
|  |  - Reference Playback |                         |    - Jam Sync Transport   |  |
|  +-----------+-----------+                         +-------------+-------------+  |
+--------------|---------------------------------------------------|----------------+
               | Session Telemetry (Async Post-Session)            | REST / WS
               v                                                   v
+-----------------------------------------------------------------------------------+
|                      HOMELAB / LOCAL BACKEND (CONTROL NODE)                       |
|                                                                                   |
|  +-----------------------+     +-----------------------+     +-----------------+  |
|  |     f0craft-api       | <-> |     f0craft-core      |     |  F0Craft Tutor  |  |
|  |   - FastAPI Gateway   |     | - Essentia / librosa  |     | - Grounded LLM  |  |
|  |   - Library CRUD      |     | - Chordino / BasicPitch|    | - Lesson Gen    |  |
|  |   - Calibration Store |     | - Optional Demucs     |     | - Drill Builder |  |
|  +-----------+-----------+     +-----------+-----------+     +--------+--------+  |
|              |                             |                          |           |
|              +-----------------------------+--------------------------+           |
|                                            v                                      |
|                              +---------------------------+                        |
|                              |      f0craft.sqlite       |                        |
|                              |  (WAL Mode + JSON1 Ext)   |                        |
|                              +---------------------------+                        |
+-----------------------------------------------------------------------------------+
```

---

## 2. Unified Musical Data Schema (UMDS v1.0)

Every song, imported score, recorded take, and live analysis artifact serializes to the **F0Craft Unified Musical Data Schema (UMDS)** (exported locally with the `.f0c` JSON extension).

### 2.1 Canonical JSON Structure

```json
{
  "schema_version": "1.0.0",
  "generator": "f0craft-core",
  "song_id": "uuid-v4-string",
  "metadata": {
    "title": "Autumn Leaves",
    "artist": "Joseph Kosma",
    "duration_sec": 180.5,
    "source_type": "audio_file",
    "source_uri": "/library/audio/autumn_leaves.flac",
    "sample_rate": 48000,
    "audio_offset_sec": 0.042,
    "tuning_a4_hz": 440.0
  },
  "global_analysis": {
    "tempo": {
      "bpm": 120.0,
      "confidence": 0.94,
      "source": "essentia_rhythm_extractor_2013"
    },
    "key": {
      "root": "G",
      "mode": "minor",
      "confidence": 0.89,
      "source": "essentia_key_edma"
    },
    "time_signature": {
      "numerator": 4,
      "denominator": 4,
      "confidence": 0.98,
      "source": "manual_override"
    }
  },
  "tracks": [
    {
      "track_id": "track_melody_01",
      "role": "melody",
      "instrument": "harmonica_diatonic_C",
      "provenance": "human_verified",
      "sections": [
        {
          "section_id": "sec_01",
          "label": "intro",
          "start_sec": 0.0,
          "end_sec": 15.2,
          "confidence": 0.82,
          "source": "essentia_scluster"
        }
      ],
      "beats": [
        {
          "time_sec": 0.5,
          "beat_number": 1,
          "is_downbeat": true,
          "confidence": 0.96,
          "source": "librosa_beat_track"
        }
      ],
      "chords": [
        {
          "chord_id": "ch_01",
          "symbol": "Cm7",
          "root": "C",
          "quality": "min7",
          "bass": "C",
          "start_sec": 15.2,
          "end_sec": 17.2,
          "confidence": 0.88,
          "source": "chordino_nnls",
          "alternatives": [
            { "symbol": "Eb6", "confidence": 0.61, "source": "chordino_nnls" }
          ]
        }
      ],
      "notes": [
        {
          "note_id": "n_0001",
          "pitch_midi": 69,
          "cents_offset": -18.5,
          "start_sec": 15.25,
          "duration_sec": 0.65,
          "velocity": 84,
          "confidence": 0.91,
          "source": "mic_yinfft",
          "pitch_contour": [
            { "t_offset_sec": 0.0, "freq_hz": 440.0, "cents": 0.0 },
            { "t_offset_sec": 0.3, "freq_hz": 415.3, "cents": -100.0 }
          ],
          "instrument_meta": {
            "instrument": "harmonica_diatonic_C",
            "hole": 3,
            "breath": "draw",
            "bend_semitones": -1,
            "articulation": "smooth_bend"
          }
        }
      ]
    }
  ]
}
```

### 2.2 Schema Invariants
* **Multi-Track Coexistence:** A single `song_id` holds multiple `tracks` (e.g., `raw_basic_pitch`, `demucs_vocals_basic_pitch`, `human_verified`, `user_take_2026_12_14`). The UI and scoring engine compare any `user_take` track against any `reference` track.
* **Pitch Representation:** Standard MIDI note numbers (`0–127`, where `69 = A4`) represent the nominal target or nearest equal-tempered pitch. `cents_offset` (`-50.0` to `+50.0` for standard tuning, or up to `-300.0` for sustained harmonica bends) captures microtonal deviation.
* **Pitch Contours:** Continuous trajectories (`pitch_contour`) are stored at ~20–50 Hz resolution only for monophonic expressive instruments (harmonica, voice) and omitted (`null`) for discrete MIDI events.

---

## 3. Subsystem Specifications

### 3.1 Real-Time Audio & MIDI Engine (`f0craft-rt`, C++20 / JUCE)

#### Responsibilities
1. Interface directly with Linux **PipeWire / JACK** (fallback ALSA) at `48000 Hz`, buffer size `128` or `256` samples (`2.67 ms` to `5.33 ms` hardware buffer).
2. Capture USB MIDI events (`noteOn`, `noteOff`, `pitchWheel`, `cc`) with sample-accurate timestamps.
3. Run monophonic DSP $f_0$ pitch tracking on live microphone input.
4. Play multi-track reference audio (backing track + optional metronome click) synchronized to the master sample clock.
5. Stream state telemetry to `f0craft-ui` via an embedded local WebSocket server (`ws://127.0.0.1:9001/stream`).

#### Threading & Concurrency Model
* **Thread 1: Audio/MIDI Real-Time Callback (`SCHED_FIFO`)**
  * Reads input mic buffer (`float*`), pushes samples into a lock-free Single-Producer Single-Consumer (`SPSC`) ring buffer for the DSP worker, mixes reference playback stems into the output buffer, and increments `atomic<uint64_t> master_sample_clock`.
  * **Forbidden operations:** `malloc`/`new`, `std::mutex`, file I/O, logging, syscalls.
* **Thread 2: DSP Pitch & Feature Worker**
  * Pops overlapping frames (`2048` samples, hop size `256` samples = `5.33 ms` hop at 48 kHz) from the SPSC ring buffer.
  * Executes the DSP pipeline (Section 3.2) and pushes `TelemetryFrame` structs into an outbound SPSC queue.
* **Thread 3: IPC & Session Recorder Thread**
  * Drains the outbound queue at `60 Hz`, serializes compact binary/JSON frames to connected WebSocket clients, and appends raw MIDI + pitch events to an in-memory pre-allocated session buffer for post-session persistence.

#### Latency Calibration Procedure
Before Jam Sync or timed scoring, `f0craft-rt` executes a one-time acoustic loopback test:
1. Engine emits a `1 kHz` impulse burst at `master_sample_clock = T_0`.
2. Microphone captures the acoustic reflection at `master_sample_clock = T_1`.
3. `round_trip_latency_samples = T_1 - T_0`.
4. All subsequent microphone event timestamps are adjusted by `-round_trip_latency_samples` before comparison against the reference timeline.

---

### 3.2 Harmonica DSP & Bend-Tracking Pipeline (`f0craft-rt` / `f0craft-core`)

Standard note detectors snap frequencies to the nearest semitone, destroying bend and vibrato telemetry. F0Craft's harmonica DSP module preserves continuous $f_0$ frequency curves and maps them to instrument mechanics.

#### Signal Processing Chain (per 2048-sample frame)
1. **DC Offset Removal & Pre-Emphasis:** High-pass filter at `80 Hz`.
2. **Bandpass Filtering:** 4th-order Butterworth bandpass (`180 Hz – 3800 Hz`) to suppress breath wind noise (`<150 Hz`) and upper reed overtones (`>4 kHz`) that cause octave-jumping errors.
3. **RMS & Spectral Flux Gate:** Silence frames below `-45 dBFS` (configurable noise floor) to prevent pitch hallucination during breath pauses.
4. **Pitch Estimation (`aubio` `yinfft`):** Computes fundamental frequency $f_0$ and periodicity confidence $c \in [0, 1]$. Frames with $c < 0.75$ are marked unpitched/noisy.
5. **Median Smoothing (3-frame window):** Removes single-frame octave glitches without smearing fast bend transitions.

#### Vibrato vs. Intentional Bend Classifier
Over a sliding `250 ms` analysis window of MIDI-fractional pitch values $p(t) = 69 + 12 \log_2(f_0(t) / f_{A4})$:
* **Net Pitch Displacement ($\Delta p_{net}$):** $|p(t_{end}) - p(t_{start})|$.
* **Zero-Crossing Rate of Derivative ($\dot{p}(t)$):** Counts direction reversals around the window mean.
* **Classification Rules:**
  * **Stable Note:** $\max |p(t) - \bar{p}| \le 0.25$ semitones ($\pm 25$ cents).
  * **Vibrato:** $\Delta p_{net} < 0.30$ semitones AND oscillation rate between `4 Hz – 8 Hz` with peak-to-peak amplitude `0.25 – 0.80` semitones.
  * **Intentional Bend:** Monotonic pitch shift where $|\Delta p_{net}| \ge 0.65$ semitones sustained for $\ge 120\text{ ms}$.

#### Richter-Tuning Hole & Bend Lookup Resolver
Parameterized by harmonica key (e.g., `C` major Richter tuning):
* Maps detected $(f_0, \text{cents\_offset})$ to candidate `(hole, breath, bend_depth)` tuples.
* **Disambiguation:** Where enharmonic equivalents exist (e.g., `Hole 2 Draw` = `G4` vs. `Hole 3 Blow` = `G4` on a C harp), the resolver ranks candidates using:
  1. Active lesson/song expected tab position (if in guided mode).
  2. Continuity with the immediately preceding hole (`|hole_curr - hole_prev| <= 1`).
  3. Bend capability (if a downward bend occurs immediately after `G4`, it resolves unambiguously to `Hole 2 Draw`, as `Hole 3 Blow` cannot bend down).

---

### 3.3 Offline Audio Analysis Pipeline (`f0craft-core`, Python)

Executed asynchronously when importing new audio files (`WAV`, `FLAC`, `MP3`, `OGG`).

#### Processing Stages
1. **Canonical Decoding & Normalization:** Decode via `ffmpeg` / `soundfile` to mono `44100 Hz` 32-bit float PCM (retaining stereo original for playback). Measure integrated LUFS and compute `audio_offset_sec` (leading silence trim point).
2. **Optional Stem Separation (Benchmark/Complex Mix Mode):** Run `demucs` (`htdemucs`, FP16 on RTX 3050) to split `vocals`, `drums`, `bass`, `other`.
3. **Parallel Feature Extraction:**
   * **Tempo & Beats:** `essentia.standard.RhythmExtractor2013` + `librosa.beat.beat_track` (cross-validated; if BPM differs by $>2\%$, flag half/double-time ambiguity in metadata).
   * **Key & Scale:** `essentia.standard.KeyExtractor` (`edma` profile).
   * **Chords:** `Chordino` (via `vamp` host) on harmonic/other stems (or full mix if stems unavailable).
   * **Structure Segmentation:** `essentia.standard.SCluster` / spectral novelty boundary detection.
   * **Note Transcription:** Spotify `Basic Pitch` (`ICASSP 2022` model) executed on isolated melodic/harmonic stems with pitch-bend estimation enabled.
4. **UMDS Assembly & Storage:** Merge outputs into a canonical UMDS JSON document, validate against Pydantic models, and commit to SQLite.

---

### 3.4 Performance Scoring & Comparison Engine (`f0craft-core`)

Compares a recorded `user_take` track against a `reference` track (either strict timing mode for Jam Sync or dynamic time-warped mode for free-tempo practice).

#### Alignment Modes
1. **Strict Timeline Mode (Jam Along):** Events are aligned directly via calibrated `start_sec`.
2. **Dynamic Time Warping (DTW) Mode (Self-Paced Practice):** Pitch-class/onset sequences are aligned using DTW to evaluate note accuracy and relative rhythm without penalizing slower practice tempos.

#### Scoring Metrics
* **Note Precision & Recall:** Matched if $|\text{pitch}_{user} - \text{pitch}_{ref}| == 0$ and $|\text{start}_{user} - \text{start}_{ref}| \le \text{tolerance\_ms}$ (default `75 ms` for MIDI, `120 ms` for harmonica).
* **Timing Error ($\mu_{timing}, \sigma_{timing}$):** Mean signed offset (identifies rushing vs. dragging) and standard deviation in milliseconds.
* **Intonation / Bend Accuracy (Harmonica):** Root-mean-square cents error across sustained note plateaus and bend targets (passing threshold: $\le \pm 25\text{ cents}$ steady, $\le \pm 30\text{ cents}$ bent).
* **Composite Session Score ($0–100$):** Weighted sum (`40%` note accuracy, `30%` timing precision, `30%` intonation/bend accuracy for wind instruments; `50%` note accuracy, `50%` timing/velocity for MIDI).

---

### 3.5 AI Music Tutor (`f0craft-core/tutor`, Python / FastAPI)

The F0Craft AI Music Tutor operates strictly as a **grounded pedagogical layer** over verified UMDS JSON and session evaluation reports.

#### Guardrails Against Hallucination
* The LLM never receives raw audio and never invents chord progressions or tabs from song titles alone.
* Every prompt injects:
  1. Relevant slice of the verified UMDS track (chords, notes, sections, instrument metadata).
  2. Latest `PerformanceReport` JSON (specific missed notes, rushing/dragging trends, bend intonation errors).
  3. Instrument constraints (e.g., Richter-tuned C harmonica hole layout, missing notes in first position without overblows).
* Generated exercises and arrangements are output as structured UMDS JSON validated by a deterministic music-theory verifier (checking that every generated harmonica tab hole/bend actually produces the claimed MIDI pitch) before reaching `f0craft-ui`.

---

## 4. IPC & API Specifications

### 4.1 Real-Time WebSocket Protocol (`f0craft-rt <-> f0craft-ui`)

Transport: `ws://127.0.0.1:9001/stream`  
Rate: `60 Hz` (`16.67 ms` tick) during active capture/playback.

#### Server -> Client (`TelemetryFrame` JSON)
```json
{
  "type": "telemetry",
  "sample_clock": 1440000,
  "song_time_sec": 30.0,
  "transport_state": "playing",
  "audio_input": {
    "rms_db": -22.4,
    "pitched": true,
    "freq_hz": 415.8,
    "midi_float": 68.02,
    "cents_offset": 2.1,
    "confidence": 0.94,
    "harmonica": {
      "key": "C",
      "hole": 3,
      "breath": "draw",
      "bend_semitones": -1,
      "state": "bend_hold"
    }
  },
  "active_midi_notes": [
    { "note": 60, "velocity": 92, "held_ms": 340 }
  ]
}
```

#### Client -> Server (`CommandMessage` JSON)
```json
{
  "type": "command",
  "action": "start_jam",
  "params": {
    "song_id": "uuid-v4-string",
    "loop_start_sec": 15.2,
    "loop_end_sec": 30.4,
    "playback_rate": 0.85,
    "harmonica_key": "C",
    "metronome_enabled": true
  }
}
```

### 4.2 Backend REST API (`f0craft-api`, FastAPI)

| Method | Endpoint | Description |
| :--- | :--- | :--- |
| `POST` | `/api/v1/songs/import` | Upload audio/MIDI/MusicXML/`.f0c`; enqueues offline analysis job. |
| `GET` | `/api/v1/songs/{song_id}` | Retrieve full UMDS JSON (all tracks, chords, notes, metadata). |
| `PATCH` | `/api/v1/songs/{song_id}/tracks/{track_id}` | Save human-corrected notes/chords (`provenance: "human_verified"`). |
| `POST` | `/api/v1/sessions` | Submit completed `user_take` UMDS + raw telemetry from `f0craft-rt` for scoring. |
| `GET` | `/api/v1/sessions/{session_id}/report` | Retrieve note-by-note error breakdown, timing drift, and bend accuracy. |
| `POST` | `/api/v1/tutor/lesson` | Generate grounded arrangement, drills, and targeted feedback from a `session_id`. |
| `PUT` | `/api/v1/hardware/calibration` | Store/retrieve `input_latency_offset_ms` per audio interface ID. Stays on the computer with the interface. |
| `GET` | `/api/v1/songs/{song_id}/audio` | The song's recording as a file. |

On a server (`./f0craft serve`) the API is HTTPS only and every request needs `Authorization: Bearer <password>`. A workstation reaches it through a relay on `127.0.0.1` (`api/relay.py`), which holds the login and keeps copies for when the server is away.

---

## 5. Database Schema (`f0craft.sqlite`)

SQLite runs in `WAL` (Write-Ahead Logging) mode with `JSON1` enabled for flexible querying over UMDS payloads.

```sql
CREATE TABLE songs (
    song_id TEXT PRIMARY KEY,
    title TEXT NOT NULL,
    artist TEXT,
    duration_sec REAL NOT NULL,
    source_type TEXT NOT NULL,
    audio_path TEXT,
    tuning_a4_hz REAL DEFAULT 440.0,
    bpm REAL,
    musical_key TEXT,
    time_signature TEXT,
    created_at TEXT NOT NULL
);

CREATE TABLE tracks (
    track_id TEXT PRIMARY KEY,
    song_id TEXT NOT NULL REFERENCES songs(song_id) ON DELETE CASCADE,
    role TEXT NOT NULL,             -- 'melody', 'chords', 'rhythm', 'user_take'
    instrument TEXT NOT NULL,       -- 'piano', 'harmonica_diatonic_C', 'full_mix'
    provenance TEXT NOT NULL,       -- 'algorithmic', 'human_verified', 'live_capture'
    algorithm TEXT,                 -- 'basic_pitch', 'chordino', 'mic_yinfft', 'usb_midi'
    umds_payload JSON NOT NULL,     -- Full track events (sections, beats, chords, notes)
    created_at TEXT NOT NULL
);

CREATE TABLE practice_sessions (
    session_id TEXT PRIMARY KEY,
    song_id TEXT NOT NULL REFERENCES songs(song_id),
    reference_track_id TEXT NOT NULL REFERENCES tracks(track_id),
    user_track_id TEXT NOT NULL REFERENCES tracks(track_id),
    mode TEXT NOT NULL,             -- 'jam_sync', 'dtw_practice', 'free_play'
    playback_rate REAL DEFAULT 1.0,
    composite_score REAL NOT NULL,
    note_accuracy REAL NOT NULL,
    timing_error_ms REAL NOT NULL,
    intonation_error_cents REAL,
    report_payload JSON NOT NULL,   -- Detailed per-note evaluation
    created_at TEXT NOT NULL
);

CREATE TABLE lessons (
    lesson_id TEXT PRIMARY KEY,
    song_id TEXT NOT NULL REFERENCES songs(song_id),
    session_id TEXT REFERENCES practice_sessions(session_id),
    target_instrument TEXT NOT NULL,
    difficulty_level INTEGER NOT NULL,
    lesson_payload JSON NOT NULL,   -- Explanation + validated UMDS exercise tracks
    created_at TEXT NOT NULL
);

CREATE TABLE hardware_profiles (
    device_uid TEXT PRIMARY KEY,
    device_name TEXT NOT NULL,
    sample_rate INTEGER NOT NULL,
    buffer_size INTEGER NOT NULL,
    input_latency_offset_ms REAL NOT NULL,
    calibrated_at TEXT NOT NULL
);
```

---

## 6. Frontend Application Architecture (`f0craft-ui`, React + TypeScript)

### 6.1 Core Views & Components
1. **Instrument Lab (Prototype 1 View):**
   * **MIDI Virtual Keyboard:** 37-to-88 key canvas highlighting active notes, velocity intensity, and expected vs. played overlays.
   * **Harmonica Pitch & Bend Scope:** Scrolling `60 FPS` HTML5 `<canvas>` plot showing continuous cents deviation (`-250` to `+50` cents) against target hole/bend lanes (`Blow`, `Draw`, `-1/2`, `-1`, `-1 1/2`), with visual color coding for stable vs. vibrato vs. bend states.
2. **Song Study & Arrangement Editor:**
   * Synchronized multi-lane timeline (Waveform, Section markers, Chord track, Piano Roll, Harmonica Tablature).
   * Interactive note/chord editor allowing the user to fix transcription errors and promote a track to `human_verified`.
3. **Jam Along Studio:**
   * A/B loop selector, tempo time-stretching (`0.5x – 1.25x` pitch-preserved via JUCE `RubberBand` integration), countdown bar, and live timing-error indicator (`Early / On-Time / Late`).
4. **AI Tutor Drawer:**
   * Displays post-session diagnostics, playable drill snippets (rendered directly into the Piano Roll / Harmonica Tab view), and progressive difficulty milestones.

---

## 7. Repository Layout

```text
f0craft/
├── engine-rt/                  # C++20 / JUCE real-time audio, MIDI & yinfft DSP (f0craft-rt)
├── core/                       # Python analysis pipeline, DTW scorer & Richter mapper (f0craft-core)
│   ├── schema/                 # UMDS v1.0 Pydantic models & .f0c JSON validators
│   └── tutor/                  # Grounded LLM prompt builders & tab verifiers
├── api/                        # FastAPI server & SQLite WAL persistence (f0craft-api)
├── ui/                         # React + TypeScript piano roll & bend scope (f0craft-ui)
├── experiments/                # P1–P5 validation scripts & benchmarks
│   ├── 01-midi-capture/
│   ├── 02-harmonica-pitch/
│   ├── 03-song-analysis/
│   ├── 04-audio-to-midi/
│   └── 05-jam-sync/
└── test-data/                  # Reference MIDI, harmonica takes & ground-truth JSON
```

---

## 8. Hardware & Deployment Topology

| Node | Hardware | Assigned Workloads |
| :--- | :--- | :--- |
| **Workstation (Linux)** | Intel i7-11800H, RTX 3050 (4 GB), 16 GB RAM, USB MIDI Keyboard, Audio Interface/Mic | • `f0craft-rt` (C++/JUCE native binary)<br>• PipeWire/JACK low-latency audio routing<br>• `f0craft-ui` (local browser / desktop wrapper)<br>• GPU-accelerated `Basic Pitch` & `Demucs` inference |
| **Homelab Server (Proxmox)** | Lenovo M710 Tiny | • `f0craft-api` (FastAPI backend service)<br>• `f0craft.sqlite` database & FLAC/MIDI file storage<br>• CPU offline analysis jobs (`Essentia`, `librosa`, `Chordino`)<br>• F0Craft AI Tutor orchestration |

*Note: During Phase 1–5 prototyping, all services run locally on the Linux workstation via `localhost` to eliminate network variables before splitting storage/API duties to Proxmox.*

---

## 9. Phased Implementation & Acceptance Gates

| Phase | Milestone | Deliverable | Hard Exit Criteria (Go/No-Go) |
| :--- | :--- | :--- | :--- |
| **P1** | **Core Schema & MIDI Engine** | `f0craft-rt` MIDI capture + UMDS serializer + CLI/Canvas verifier | • `0` dropped MIDI events across 1,000-note stress test<br>• Timestamp jitter `< 5 ms`<br>• Accurate `noteOn`/`noteOff` duration & velocity |
| **P2** | **Harmonica DSP & Bend Tracker** | Bandpass + `yinfft` + vibrato/bend classifier + Richter hole mapper | • Steady notes within `±25 cents`<br>• Draw bends (`-1`, `-2` semitones) classified within `±30 cents`<br>• `< 2%` octave-jump errors on test recordings |
| **P3** | **Offline Analysis Pipeline** | `f0craft-core` worker (`Essentia`, `librosa`, `Chordino`, `Basic Pitch`) -> UMDS | • BPM accuracy within `±2%` on steady-tempo tracks<br>• Chord accuracy `≥ 80%` on clean acoustic/piano test set<br>• Validated UMDS `.f0c` JSON output |
| **P4** | **Jam Sync & Latency Calibration** | Loopback calibrator + sample-clock playback/capture sync + `f0craft-ui` | • Round-trip latency calibrated within `±5 ms`<br>• End-to-end MIDI visual feedback `< 30 ms`<br>• Pitch visual feedback `< 100 ms` |
| **P5** | **Scoring & Grounded AI Tutor** | DTW/strict evaluator + `f0craft-api` + verified lesson generator | • Deterministic verifier confirms `100%` of AI-generated harmonica tabs match target pitches<br>• Full end-to-end practice loop saved to `f0craft.sqlite` |
| **P6** | **Per-Instrument Validation** | Real recordings of guitar, voice and keyboard-through-mic run through the pitch tracker and scorer | • Steady notes within `±25 cents` per instrument<br>• `< 2%` octave errors<br>• A clean take of a reference scores `≥ 90`; for voice, the public children's songs (CSD) average `≥ 85` |
| **P7** | **Jam Along Studio** | Pitch-preserved tempo `0.5x–1.25x` (RubberBand, rendered off the audio thread) + live Early / On-time / Late indicator | • Stretched backing keeps pitch within `±5 cents` and length within `±1%`<br>• Takes at any rate land in song time within `±5 ms`<br>• Scoring a slowed take uses the song's own timeline |
| **P8** | **Chords from the Mic** | Polyphonic chord recognition for guitar and piano played acoustically | • Chord accuracy `≥ 80%` on strummed and held chords |
| **P9** | **Song Study & Arrangement Editor** | Multi-lane timeline (sections, chords, piano roll / tablature) + note and chord editor | • Every edit saved through `PATCH` validates as UMDS and marks the track `human_verified`<br>• Edited tracks score and drive lessons with no further changes |
| **P10** | **Progress & Milestones** | Per-song score history and progressive lesson difficulty | • Difficulty steps up after three sessions `≥ 85` and down after three `< 50`<br>• History matches the stored sessions exactly |
| **P11** | **Install & Start** | Top-level README, one command for engine, API and interface, backup and restore, automatic tests once there is a remote | • A fresh clone plays the demo song by following only the README<br>• A restored backup has every song, take and calibration |
| **P12** | **Two Machines** | `f0craft-api`, database and analysis on the homelab server, with a login; audio sent as files, not local paths | • The practice loop works with the API on the server<br>• Requests without a login are refused<br>• Live playing goes on if the server stops, and takes made meanwhile arrive later |
| **P13** | **Daily Reliability** | Long sessions, devices unplugged, plain errors instead of crashes | • Two hours with no dropouts and no lost take<br>• Unplugging and replugging a mic or keyboard recovers without a restart |
| **P14** | **Engine on Android** | Shared C++ core split from JACK; Android audio and MIDI; C++ scorer; a bare test app | • P6 and P8 recordings give the same notes and chords as on the desktop<br>• Scores match the Python scorer within `0.1`<br>• Round trip calibrated within `±5 ms`; pitch on screen `< 100 ms`<br>• 30 minutes with no dropouts |
| **P15** | **Android Live App** | Pitch, tuner, chords, metronome, play-along, scoring, takes heard back, USB MIDI; one app, whose other features are optional | • All of it works with no network<br>• A call during a take loses nothing<br>• P6's limits hold for takes through the phone's own mic |
| **P16** | **Songs & Sync on Android** | Library, import, analysis on the server, progress, drills | • A song shared to the phone is analysed on the server and playable offline<br>• Takes made offline on both devices all appear on both, none twice |
| **P17** | **Analysis on Android** | Tempo, key, chords and notes with no server, as an optional download; stems as another | • On the P3 test songs: tempo within `±2%`, chords `≥ 80%`<br>• A 4-minute song in under 2 minutes without stems<br>• Results are marked as quick analysis<br>• Without the downloads, or after removing them, the live app works as before |

P11 to P17 are built in the order P11, P13, P14, P15, P12, P16, P17. The reasons, the Android feature list and what is feasible on a phone are in `docs/ANDROID_AND_NEXT_PHASES.md`.

---

## 10. Risk Register & Mitigations

| Risk | Likelihood | Impact | Mitigation |
| :--- | :--- | :--- | :--- |
| **Octave jumping on bent harmonica reeds** | High | High | Apply `180 Hz – 3.8 kHz` Butterworth bandpass pre-filter, `yinfft` periodicity thresholding (`>0.75`), and 3-frame median smoothing. |
| **Chordino/Basic Pitch inaccuracy on dense mixes** | High | Medium | Retain confidence scores per event, allow manual track editing (`human_verified`), and optionally pre-separate stems via `htdemucs` on RTX 3050. |
| **PipeWire/PulseAudio buffer xruns or drift** | Medium | High | Target PipeWire JACK compatibility layer directly (`pw-jack`), lock audio thread memory, and anchor all timestamps to hardware sample counters. |
| **LLM hallucinating unplayable harmonica tabs** | Medium | Medium | Enforce strict JSON schema output from the LLM and pass all generated tabs through a deterministic Python Richter-tuning pitch validator before display. |