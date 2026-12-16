# Plan: phases 11 to 17, with an Android app

**Status: draft.** Nothing here is in the specification's phase table until it is agreed.
P1 to P10 are built; P6 still waits for guitar and keyboard recordings.

## Summary

- **Live playing on a phone is feasible,** and the app should do it with no server and no network.
  The engine's pitch, chord and take code is portable C++; only its audio and MIDI layer is Linux's.
- **Song analysis is feasible in two ways.** The full analysis runs on your own server and the phone
  shows the result: the same quality as now. Tempo, key, chords and notes can also run on the phone.
  Separating a song into stems on the phone works on a strong one, but takes about 2 GB of memory.
- **Order:** P11, P13, P14, P15, P12, P16, P17. The phone app is useful from P15 on.

## Is it feasible?

### Live playing

| Question | Finding |
| :-- | :-- |
| Is a phone fast enough? | Yes. Tracking 16 s of guitar takes 0.22 s on one core of the workstation, about 1.4 % of real time. A phone core several times slower would still be mostly idle. |
| Is Android's audio delay a problem? | Less than it seems. You hear your own instrument directly, so the delay only has to be known and steady, and the engine already calibrates it. Google measured 20 ms there and back with every recommendation followed, 26 ms in shared mode, and 205 ms without low-latency mode [1]. It doesn't name the device and says results vary greatly. |
| Can the mic be used without the phone's voice processing? | Android has an "unprocessed" input, without effects or automatic gain. It can be very quiet [2], so the level gate, fixed at -45 dBFS today, must be set from the room. |
| Do MIDI keyboards work? | Yes, through Android's native MIDI interface [3]. |
| What has to be written? | An audio and MIDI layer beside `JackEngine`, the part of `f0craft_rt.cpp` that drives it, and a phone interface. The trackers need only aubio, for its FFT and YIN. |

What could spoil it, and can only be settled on a real phone:

- phone mics may be weak on low notes (a guitar's low E is 82 Hz);
- the speaker leaks into the mic, so playing along needs wired headphones;
- Bluetooth headphones add a long delay that can change, so the app must warn and recalibrate;
- how well MIDI and audio clocks line up, which the sample-clock rule depends on.

### Song analysis

Measured here on one minute of solo piano, using four CPU cores and no graphics card:

| Step | Workstation | On a phone |
| :-- | --: | :-- |
| Tempo, key, chords, sections | 6 s | Feasible. Chordino is C++. Tempo and key need Essentia's C++ library or a replacement. |
| Notes (Basic Pitch) | 1 s | Feasible: a 0.84 MB Android version exists, agreeing with the original at 0.98 F1. Published speed is 4.4 ms per 2 s of audio on a Pixel 8a; a Galaxy S26 figure on the same page is far slower and not explained [4]. |
| Vocal notes (pYIN) | 13 s | Too slow as it is. The live voice tracker is about 20 times faster and could replace it; its quality on separated vocals is untested. |
| Stems (Demucs) | 25 s | Feasible on strong phones: 21 s per minute of audio and 1.93 GiB of memory on a Galaxy S23 Ultra [5]. |

A 4-minute song would need about 1.5 minutes for stems on that phone. The desktop then runs a
second model to part guitar from piano, which would roughly double it. Both are estimates from a
60 s test; a hot phone will be slower.

**Recommendation:** the server first (P16), then tempo, key, chords and notes on the phone (P17).
Stems on the phone are an option for phones with at least 8 GB of memory, not a promise.
The Python pipeline itself should not be moved to the phone: its two environments take 7.8 GB here.

### Licences and installing

- aubio and Chordino are GPL and Essentia is AGPL. This is no obstacle for your own use. If you give
  the app to others, its source must be offered under a compatible licence, or these parts replaced.
  Check this before any release.
- Android is starting to require registered developers for apps from outside the Play Store: since
  30 September 2026 in Brazil, Indonesia, Singapore and Thailand, and elsewhere from 2027. A free
  account covers up to 50 devices [6]. Installing over USB is reported to stay exempt [7].

## What the app should do

Lesson apps such as Yousician and Simply Guitar judge your playing; Moises splits songs and finds
chords but doesn't grade you [8]. F0Craft already does both on the desktop, so the phone app should
keep them together, offline, for any instrument.

"Have" means the engine or API does it today and the phone needs a screen or a port.

### Required (P14 and P15)

| Feature | Today |
| :-- | :-- |
| Live pitch, note name and cents, readable from a music stand | Have |
| Tuner for any instrument, with guitar strings and reference pitch (A4) | Partly: tracking yes, tuner screen no |
| Live chords from the mic | Have |
| Instrument choice: guitar, voice, piano, harmonica with bends and holes, others | Have |
| USB MIDI keyboard, with pitch bend and sustain | Have |
| Metronome, count-in and tap tempo | Have |
| Play along with a song or part: loop a section, 0.5x to 1.25x at the same pitch | Have |
| Score and report for each take, early and late notes shown | Have, in Python: needs a port |
| Record a take and hear it back | Partly: notes are kept, not the sound |
| Delay calibration, kept per headphone and mic; warning on Bluetooth | Partly |
| Room-level check, with a warning for hum | Partly: in the recorder script |
| Works offline; screen stays on; calls and other apps pause a take without losing it | New |
| Clear microphone permission, and no audio leaves the phone except to your own server | New |
| Large text, high contrast, meaning never by colour alone | Have on desktop |

### Good to have (P16 and P17)

| Feature | Today |
| :-- | :-- |
| Song library and takes shared with the desktop, kept for offline use | New |
| Import from the phone's files or its share menu: audio, MIDI, MusicXML | Have on desktop |
| Send a song for analysis, with progress and a notification | Have, without the notification |
| Chords, sections and tablature scrolling with the song | Have on desktop |
| Mute or turn down a part (needs stems) | Partly: crossfade between recording and part |
| Progress and tutor drills (drills are written on the server, played offline) | Have on desktop |
| Transpose and capo | New |
| Bluetooth MIDI; USB audio interfaces | New |
| Tablet layout | New |
| Phone as a second screen or remote for the desktop engine | New |
| Practice reminders and weekly goal | New |

### Left out

- Editing arrangements on the phone: too small a screen; the desktop does it.
- Hearing your instrument through the phone with effects: the one use that needs very low delay.
- Accounts, social features, a song shop, and streaming services as a source of audio.
- The language model on the phone. iPhone, until Android has proved itself.

## How it is built

```text
 Phone                                              Server (P12) or workstation
 +------------------------------------------+       +-------------------------+
 | Kotlin + Compose: Live, Songs, Practice, |       | f0craft-api             |
 |   Progress, Setup                        | HTTPS | library, takes, files   |
 | Local SQLite and files  <- works alone   |<----->| full analysis, tutor    |
 | -------------- JNI --------------------- | sync  +-------------------------+
 | f0craft core (C++, shared with desktop): |
 |   trackers, takes, scorer, calibration   |
 | Oboe audio + native MIDI (Android only)  |
 +------------------------------------------+
```

- **One core, two front ends.** The audio layer gets an Android version beside the JACK one. All
  pitch, chord and take code stays shared, so a fix reaches both.
- **The scorer moves to C++,** used by both, with the Python one kept as the reference until they
  agree on every stored take. Otherwise the same take could score differently on each.
- **Native screens, not the desktop page in a browser view.** The desktop interface is laid out for
  a wide window and talks to a separate engine process. The live drawing code is small to rewrite.
- **The same rules hold:** no allocation, locks or file access in the audio callback; everything
  timed by the sample counter; every note keeps its confidence and source (UMDS).
- **Sync is simple because takes never change:** they are only added. If a song was edited in two
  places, both copies are kept and you choose.
- **Android 10 or later,** proposed, for the native MIDI interface.

## The phases

| Phase | Deliverable | Done when |
| :-- | :-- | :-- |
| **P11 Install and start** | Top-level README; one command starts engine, API and interface; backup and restore; tests run automatically once there is a remote | A fresh clone plays the demo song by following only the README. A restored backup has every song, take and calibration |
| **P12 Two machines** | API, database and analysis on the Proxmox server; login; audio sent as files rather than local paths | The practice loop works with the API on the server. Requests without a login are refused. Live playing goes on if the server stops, and takes made meanwhile arrive later |
| **P13 Daily reliability** | Long sessions, devices unplugged, plain errors instead of crashes (a second engine on a taken port crashes today) | Two hours with no dropouts and no lost take. Unplugging and replugging a mic or keyboard recovers without a restart |
| **P14 Engine on the phone** | Shared core split from JACK; Android audio and MIDI; C++ scorer; a bare test app | On your phone: the P6 and P8 recordings give the same notes and chords as the desktop; scores match Python's within 0.1; calibration within ±5 ms; pitch on screen in under 100 ms; 30 minutes with no dropouts |
| **P15 Live app** | Everything under Required | In aeroplane mode: tune, play along with the demo song, get a score, hear it back. A call during a take loses nothing. P6's limits hold for takes made through the phone's own mic |
| **P16 Songs and sync** | Library, import, analysis on the server, progress, drills | A song shared to the phone is analysed on the server and playable offline. Takes made offline on both devices all appear on both, none twice |
| **P17 Analysis on the phone** | Tempo, key, chords and notes with no server; stems optional | On the P3 test songs: tempo within ±2 %, chords at least 80 %. A 4-minute song in under 2 minutes without stems. The app stays usable and marks results as "quick" |

Why this order:

1. **P11 and P13 first:** they help you now, and P13's fixes are in the code P14 splits.
2. **P14 before any design work.** It is short and answers the open questions. If the phone's mic or
   timing fails, we learn it before building an app.
3. **P12 only before P16,** which is the first phase that needs it.

## Risks

| Risk | What we do |
| :-- | :-- |
| Phones differ widely in delay and mic | Your phone is the reference; others are checked with the calibration screen |
| Phone mic too weak for low notes | Measured in P14; a USB or headset mic is the way out |
| Server reachable from outside the home | Login, and access through a private network (VPN), never an open port |
| Heat and battery on long sessions or analysis | Measure in P14; analyse only when charging, if needed |
| Two scorers drift apart | One C++ scorer, checked against the stored takes |

## Needed from you

1. Phone model and Android version.
2. Is the app only for you, or will others get it? This decides the licence question.
3. How you would play with it: wired headphones, phone speaker or Bluetooth.

## Sources

1. [Google: low-latency audio with Oboe](https://developer.android.com/games/sdk/oboe/low-latency-audio)
2. [Android NDK audio reference](https://developer.android.com/ndk/reference/group/audio)
3. [Android native MIDI](https://developer.android.com/ndk/guides/audio/midi)
4. [Basic Pitch for LiteRT](https://huggingface.co/litert-community/Basic-Pitch-LiteRT)
5. [HTDemucs for Android](https://huggingface.co/soniqo/HTDemucs-Android)
6. [Android developer verification](https://developer.android.com/developer-verification)
7. [Installing over USB (press report)](https://www.androidauthority.com/how-to-bypass-android-developer-verification-sideloading-rules-3718002/)
8. [Comparison of guitar apps (press)](https://aitoolsbakery.com/blog/best-ai-guitar-apps/)

Workstation times were measured on 16 December 2026 on an i7-11800H; the licence notes and the
Android 10 minimum are from general knowledge and need checking in P14.
