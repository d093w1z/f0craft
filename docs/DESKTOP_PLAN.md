# Plan: F0Craft as one desktop application

Draft of 19 December 2026. D0, the proof of D1 and the web app's interface (D6, brought forward) are built; the rest is a plan, checked again against the code on 20 December 2026 (section 5a).

**Recommendation:** first take the waits out of today's app (D0). Then build a native desktop app on JUCE and Tracktion Engine, one program with no browser and no separate engine (D1 to D7), with a go or no-go decision after a small proof (D1). The web Studio stays usable until the new app does everything it does.

## 1. Why it feels slow

Measured on the development computer on 19 December 2026, before D0. The waits come from preparing whole files before the first sound, not from drawing and hardly from the connection to the engine.

| What you do | Time today | Why |
|---|---|---|
| First Play at a new speed, 3:05 song at 75 % | **30 s** (35 s at 50 %) | The whole song is remade at that speed before anything plays. Kept on disk afterwards |
| First Play after correcting a note | 2 to 4 s | The part is made into a sound file first |
| Play, with count-in at 100 BPM | 2.4 s | One bar of clicks, on by default |
| Open a song | 0.5 to 1 s | 3 to 9 MB are sent, about 80 % of it pitch curves |
| Save a correction | 0.3 to 0.4 s, then the song loads again | The same |
| Play a key on a MIDI keyboard | **no sound at all** | There are no instruments |
| Drawing while scrolling or playing | 60 frames a second | Not a problem |
| Click on Play until the engine has the command | 11 ms | Not a problem |
| A key pressed until it is on the screen | 13 to 14 ms | Not a problem |
| A note sung until it is on the screen | 37 to 42 ms | Mostly hearing enough of the note to name it |
| Sound out and back in through the USB headset | 43 ms | Mostly the headset. The engine's own buffer is 5.3 ms |

The time stretcher that takes 30 s for a whole file needs 0.3 ms for each 5.3 ms of sound when run while playing: about 6 % of one processor core, and 0.7 ms at worst. So **speed can change while the music plays**, as it does in a DAW.

A rewrite alone would therefore not cure the slowness; the first stage should. The reason for a native app is the rest of what a DAW does: instruments, plugins, recording, clips and a mixer all sit in the audio engine, and a browser tab is a poor front for them.

## 2. What a DAW user expects

| Expected | Today | Stage |
|---|---|---|
| Change speed while playing | **Yes**, since D0 | D0 |
| One application, one icon, one window | Engine, server and browser tab | D1 |
| New empty project | No, only import | D2b |
| Several tracks seen together | One part at a time | D2b |
| Drag in audio and MIDI files | Yes, but each becomes a new song | D2b |
| Undo for everything, autosave, recovery after a crash | Undo for the notes of one part | D2b |
| Clips: move, split, trim, duplicate, loop | No | D3 |
| Right-click menus | Notes, sections, songs and takes, since D0 | D3 everywhere |
| Copy, cut, paste, duplicate, select all | Only Alt-drag | D3 |
| Draw, resize and quantize notes, velocity | Draw, move, resize and snap; no quantize, no velocity lane | D3 |
| Shortcuts that can be changed | Fixed | D3 |
| Separate a recording and turn it into MIDI | At import, whole song only | D4, also for a selected stretch |
| Export a part of it | A stretch or all of it, one part or all, MIDI only | D4 for any tracks as MIDI, audio, score or tab |
| Play instruments from a keyboard | Only in the proof | D2a, a simple one; D5 the rest |
| Volume, pan, mute, solo, effects | One crossfader | D5 |
| Plugins (VST3, LV2) | No | D5 |
| Record audio and MIDI to a track | Takes are kept as notes for scoring | D5 |
| Automation, tempo changes | No | D5 |
| Practise with feedback, takes, coach, tab | **Yes; this is what F0Craft adds** | D6 |

F0Craft won't match the breadth of FL Studio or Ableton Live, which large teams have built over decades. It should match them in response and dependability, and in the actions above. Its reason to exist is the last row: load any tune, get notes or a tab for your instrument, play it, and see how you did.

## 3. Latency targets

Each stage is tested against these. A stage that misses one is not finished.

| Action | Target |
|---|---|
| Play until sound, count-in off | under 150 ms in D0, under 50 ms from D1 |
| New speed until it is heard | under 100 ms |
| MIDI key until sound, wired audio at 128 samples | under 15 ms |
| Any click or drag until it is drawn | under 33 ms |
| Open a song or project | under 200 ms |
| Undo, paste or move 1,000 notes | under 50 ms |
| Sound drop-outs in two hours, buffer of 256 | none |

Bluetooth and some USB headsets add delay that no program can remove. The app should show the measured delay and say so.

## 4. The technology

| Choice | For | Against | Verdict |
|---|---|---|---|
| Keep the web app and remove the waits | Least work | Still three pieces; every DAW function would be built in our engine, then again in the browser | First step, not the end |
| Our engine and web page in a desktop shell (Electron or Tauri) | One icon, keeps the interface | Still no clips, plugins, mixer or recording. Tauri's web view on Linux has known graphics problems; Electron is large but predictable | Fallback if D1 fails |
| **JUCE 9 and Tracktion Engine** | Tracks, clips, tempo, live stretching, plugin hosting, recording, automation, undo and export exist already; C++20 like our engine; Linux, Windows and macOS | A new interface has to be written, as Tracktion brings none; on Linux JUCE runs through X11 | **Recommended** |
| JUCE with our own engine grown into a DAW | Full control | We would write what Tracktion already has | No |

**Licences:** Tracktion Engine is GPLv3 and JUCE 9 is AGPLv3, or either commercially. Both fit our AGPL-3.0-or-later. The VST3 kit is MIT since 2025.

**It can be done:** MAGDA, an open-source DAW by one developer on Tracktion Engine, went from 0.1 to 0.20 during 2026. Users also report trouble with plugin scanning on Windows, so that risk is real.

### How it fits together

- **One program:** window, audio, project and our own C++ parts (pitch and chord trackers, harmonica logic) linked in. No sockets between them.
- **Analysis and scoring stay in Python, as a helper started only when needed:** separating voices, notes from audio, scoring a take, the coach. The large models (about 7 GB) are downloaded on request. A crash in the helper can't stop the music.
- **The library stays:** the same SQLite file and song format, so songs, takes and server sync carry on. A project refers to songs in it.
- **The Android app stays** as it is and shares the C++ parts.
- **The rules stay:** no allocation, locks, files or Python in the audio callback; times from the sample clock; every analysed note keeps its confidence, source and algorithm.

Two things D1 has to prove, because Tracktion wasn't made for them:

- our note details (confidence, source, algorithm, cents) survive copy, split, undo and saving when attached to its notes;
- its audio callback passes our no-allocation, no-lock rule. Where it doesn't, the exception is written down and you decide.

## 5. Stages

Each ends with a check; the next one starts only when it passes.

**D0. No more waiting in today's app.** Stretch while playing, on a worker thread that keeps ahead of the audio callback. Send songs without pitch curves where they aren't needed. A right-click menu for notes and songs. Export of the selected stretch as MIDI.
*Check:* the D0 targets of section 3, with a 3:05 recording at 50 to 125 %. The stretching code is C++ and can be tried again in D1 beside Tracktion's own.

*Built on 19 December 2026:*

| | Before | Now | Target |
|---|---|---|---|
| New speed, 3:05 recording | 30 s, and only before Play | **takes over 70 ms after the command, while playing, without a gap** | 100 ms |
| Play until the song runs, count-in off | 0.1 to 0.3 s, or 2 to 4 s after a correction | **122 to 133 ms**, also after a correction | 150 ms |
| Open a song (the eight in the library) | 0.5 to 1 s | **2 to 143 ms** for the API's answer | 200 ms |

Measured from command to engine, so the 5 ms of the buffer and the sound card's own delay come on top. The first Play within a moment of opening a song also waits until its recording is read, 0.25 s for this one. Right-click menus are on notes, sections, songs and takes; the loop or a section can be exported as MIDI. A change of speed ends the take and starts another, so that each is scored at one speed. The phone app still plays a recording at its own speed only.

**D1. Proof.** A window that opens one imported song from the library, shows all its parts, plays it at any speed, makes sound from a MIDI key and draws your pitch on the roll.
*Check:* targets met with 10,000 notes at 60 frames a second; the two proofs above; a package built on GitHub starts on a clean Linux. **Then decide: go on, or take the fallback.**

*Built on 19 December 2026, in `desktop/`.* Measured without a sound card: a thread asks for 128 samples every 2.7 ms, as the card would. What the sound card adds comes on top; for the USB headset here, PipeWire reports 32 ms in and out together.

| | Measured | Target |
|---|---|---|
| Play until sound, 10 parts with 10,000 notes | 1 to 3 ms | 50 ms |
| New speed until it is heard, 50 to 125 % | 10 ms, the limit of the measurement; no gap, and what is heard stays within 30 ms of the line | 100 ms |
| MIDI key until sound | under 1 ms inside the app; not yet tried with a real keyboard | 15 ms |
| Drawing, 10,000 notes, playing | 99 pictures a second, 1 ms each, 4 ms at worst; on a virtual screen | 60 a second |
| Open 10,000 notes, or the largest song in the library | 63 ms, 142 ms | 200 ms |
| Paste, undo 1,000 notes | 2 ms, 3 ms | 50 ms |
| One block of 10 parts | 0.2 ms, 0.5 ms at worst, of 2.7 ms | |
| A note into the microphone until its pitch is known | at most 21 ms | |

**Note details:** confidence, source, algorithm, cents and pitch curves survive copy, split, undo, and saving and reading back.

**The sound callback does not pass our rule.** Clang's RealtimeSanitizer finds 131 places, all in Tracktion or JUCE; our own microphone callback has none.

- *Locks:* in every block: its lists of devices, the cache it reads recordings from, the simple synth. They are held briefly, and no block came late in these tests, but a lock can make one late when the computer is busy.
- *Memory:* playing a recording, changing its speed, and silence ask for none. Starting notes does, about four times a note: 660 times in 3 s of ten parts. So do Play and opening a song.
- *Files:* recordings are read through a cache filled by another thread.

Removing all of this would mean rewriting the core of Tracktion. The suggested exception: Tracktion and JUCE may do this; our own code in the callback may not; and D5's two hours without drop-outs stays the condition. f0craft-rt keeps the rule unchanged.

**Changed in Tracktion:** it stretches with RubberBand's finer engine, as f0craft-rt does, and one line that Clang can't compile.

**Package:** one 72 MB AppImage, built on Ubuntu 24.04. It starts on a Debian 13 that has none of our libraries, only what every desktop brings. Rehearsed on this computer in containers; `.github/workflows/desktop.yml` does the same on GitHub once it is pushed.

**Not proven here:** the build on GitHub itself, how it sounds, a real keyboard, Wayland and screen scaling, and the long run without drop-outs.

**The web app's interface, brought forward from D6.** The desktop app now has the web app's Studio, Live and Setup, with the same layout, names, colours and keys, so there is one app to learn and D2 to D5 grow out of it.

*Built on 19 December 2026.* How it fits together for now:

- **Sound** comes from our own engine (`engine-rt`), linked into the program, so the rule for the sound callback holds without an exception. Tracktion is used only by the proof until D2 needs its tracks and clips. Playing sounds from a MIDI key, which the proof could do, waits for that too; the web app has no such sounds either.
- **The library** is read straight from its file. Importing, scoring, saving and the coach go through the Python server, which the app starts if none is running and stops again with itself.
- **The package** therefore opens, plays and follows songs by itself, but needs the server for the rest. Bringing Python along belongs to D7.

| | Measured | Target |
|---|---|---|
| Open a song of five parts and 777 notes | 160 to 195 ms | 200 ms |
| Drawing while playing | 99 pictures a second, 2 to 3 ms each, on a virtual screen | 60 a second |

*Open:* how it sounds, a real MIDI keyboard, and D6's check, the same take scored the same in both apps. Both ask the same server for the score.

### 5a. Where it stands against the goal

The goal: the web app as one desktop program, good enough to be used as a DAW. The first half is done, and its sound is confirmed on real hardware. The second half needs a change underneath, not only more functions:

| Needed for a DAW | Today | So |
|---|---|---|
| A document with many tracks and clips | The window's model holds one open song and one part of it; the editor changes a copy of that part's notes | The Tracktion Edit of D1's `studio.cpp` becomes the document |
| One engine that plays all of it | f0craft-rt's engine plays one recording and one part, with a plain synth | Tracktion plays. Our engine only listens: pitch, chords, takes, calibration |
| Both on one clock | Each opens its own sound card connection | One connection; our engine is a second listener on it, as `heard.hpp` was in D1 |
| An arrange view and a mixer | Neither | New views; the piano roll, theme and controls stay |
| Each action once, for button, menu and key | Actions are written where they are used | One list of actions that all three read |
| Import, separation and export without a terminal | Needs the repository's Python | Fetched on request, in D7 |

The order changes for that reason: **D2a, one engine, is new and comes first.** Every later stage would otherwise be built on a player that has to be thrown away. Plugins stay out of the first release.

**The audio rule, looked at again (20 December 2026).** What matters is that no block of sound is ever late. "Never allocate, lock or read files in the callback" is the usual way to get there, and a sound one: each of these can take far longer than a block lasts, and only now and then, so tests miss it. But it is a means. A short lock that is almost never waited for does no harm, and engines in wide use have some. So in the desktop app:

- *Required:* no late block. `speed_test` and `soak_test` measure it, and D5's two hours decide.
- *Our own code in the callback* keeps to the rule, as it costs little there. An exception needs a reason and a measurement.
- *Tracktion and JUCE* are judged by the measurement alone (D1 counted 131 places that lock or allocate). One that makes a block late is fixed or avoided; the others stay.

f0craft-rt, which the web and phone apps use, already keeps the rule everywhere, so nothing changes there.

### 5b. The stages from here

**D2a. One engine.** Tracktion plays songs, parts, clicks and keys; our engine listens on the same sound card connection. Nothing looks different, except that a MIDI keyboard now makes sound.
*Check:* the same playing gets the same take, within 5 ms, as with the engine of today, at half and full speed; a note from a key within 15 ms; play, speed and opening a song within section 3.

*Built on 21 December 2026.* With 10 parts and 10,000 notes: opened in 44 ms, sound 3 ms after Play, slowest block 0.7 of 2.7 ms. Takes lie within 5 ms at half and full speed, also after a loop. The microphone and output are used by JACK, and one that was unplugged should be taken again when it is back. *Still to be tried by hand:* playing along, a real keyboard, unplugging. Samples the sound card loses aren't counted any more, which D5's long run needs.

**D2b. Projects.** New empty project, audio and MIDI tracks side by side, drag in files, mute, solo and volume, undo for everything, autosave, recovery. A library song opens as before, to practise; "Make a project from this song" copies it.
*Check:* the program is killed while editing and loses at most the last 10 seconds.

**D3. Arrange and edit.** Clips: move, trim, split, duplicate, loop. The piano roll edits any MIDI clip. Clipboard, quantize, velocities, right-click menus everywhere, shortcuts that can be changed.
*Check:* 30 everyday actions, each by menu and by key.

**D4. Import and export.** Right-click a clip: "Separate into parts" or "Turn into MIDI", whole or a stretch. Export any stretch and any tracks as MIDI, WAV, FLAC, MusicXML or tab.
*Check:* 8 bars of 2 tracks exported in each format and read back, starting on the right beat.

**D5. Sound.** Mixer, instruments, effects, recording, automation, tempo changes; then plugins, which the first release can do without.
*Check:* a recorded take lies within 2 ms of the beat after calibration; a plugin that crashes during the scan doesn't take the app with it; two hours without drop-outs.

**D6. Practise in a project.** What the web Studio has is built for library songs. Left: follow, score and keep takes against any MIDI track of a project. Then phases P18 to P21 of [TAB_PLAN.md](TAB_PLAN.md).
*Check:* the same take gets the same score for the song and for a project made from it.

**D7. Release.** The analysis fetched on request from inside the app; AppImage and Windows installer; macOS if someone can test it. The web Studio is retired; the server stays for sync.
*Check:* installed, a recording imported and the first note heard, on a clean computer without a terminal.

## 6. Risks

| Risk | What we do |
|---|---|
| The new interface is by far the largest piece; the 4,300 lines of web interface can't be reused | D1 shows the real pace before we commit |
| Two apps to keep up for a while | After D1 the web Studio gets repairs only |
| Plugins crash | Scan in a separate process; keep a block list |
| Screen scaling and Wayland on Linux | Tried in D1 on this computer |
| It becomes a weak DAW instead of a strong practice app | Import, notes and export come before effects and plugins |

## 7. To decide

1. **Right-click on a note:** a menu, as in most programs, or delete, as in FL Studio. Planned: a menu, with an "as in FL Studio" setting.
2. **Windows:** from D1, or at D7. Planned: at D7, as nothing has been built there yet.
3. **Plugins in the first release:** planned no; built-in instruments first.

## Sources

- Tracktion Engine: https://github.com/Tracktion/tracktion_engine/
- JUCE and its licence: https://github.com/juce-framework/JUCE, https://forum.juce.com/t/juce-9-is-available-now/69175
- MAGDA: https://www.kvraudio.com/forum/viewtopic.php?p=9226385
- VST3 licence: https://librearts.org/2025/11/steinberg-relicenses-vst3-and-asio/
- Tauri graphics on Linux: https://v2.tauri.app/develop/debug/linux-graphics/
- FL Studio piano roll: https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/pianoroll_menu.htm
- Ableton Live, separating and converting to MIDI: https://www.ableton.com/en/live-manual/12/stem-separation/, https://www.ableton.com/en/manual/converting-audio-to-midi/
