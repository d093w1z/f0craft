# P14: the engine on Android

The phone runs the desktop's C++ engine: same trackers, takes, calibration and JSON protocol. Only the
audio layer differs (`engine-rt/src/audio/aaudio_engine.*`), and scoring is in C++
(`engine-rt/src/scoring/`), because the phone has no Python.

| Exit criterion | How it is checked | Result |
| :--- | :--- | :--- |
| Same notes and chords as on the desktop | `same_results.py build/android` | **Passed** on the phone: 2,731 notes and 1,586 s of chords, all the same |
| Scores within 0.1 of the Python scorer | the same command; on the desktop, `core/scoring/test_cpp_scorer.py` | **Passed** on the phone: 1,494 takes, no difference |
| Round trip calibrated within 5 ms | test app, "Measure the delay": five measurements, new audio streams each time | **Passed:** 64.3 to 66.1 ms, 1.9 ms apart |
| Pitch on screen in under 100 ms | test app, "Sound to screen" | **Passed:** typically 78 ms, at most 94 ms, 15 of 15 beeps (120 Hz screen, battery saver off) |
| 30 minutes with no dropouts | test app, "30 minutes without dropouts" | **Not passed yet:** 28 minutes clean, then the speaker stopped once for 24 ms (1,152 samples; 17 December 2026, cause unknown). It was counted, and the mic was back in line about 5 s later |

Already checked on the desktop:

- The phone's build of aubio gives the same 2,731 notes and 1,586 seconds of chords as the system's
  (`same_results.py build/bundled`), over a sample of the recordings of P6 and P8.
- The C++ scorer gives the same reports as the Python one, on about 2,200 random takes and the 10
  takes stored so far.
- `aaudio_engine_test` runs the Android audio code against a pretend phone: dropouts, a mic that
  delivers late, clocks that disagree, MIDI times and headphones plugged in.

"Sound to screen" counts from when the system says the speaker played the beep until the next screen
frame after the app knew the pitch. The screen's own lighting-up time is not in it.

Found on the phone (OnePlus CPH2585, Android 16):

- The mic is read in 16 bits. Asked for floating point, the phone gave a slow path: 20 ms at a time
  instead of 2 ms.
- The phone doesn't time its mic on the fast path, only its speaker (30 ms). MIDI is placed by the
  speaker's time there, and the round trip is measured with beeps as on the desktop.
- A dropout doesn't always move the stream's counter on, so the system's own dropout count is
  watched too.
- The unprocessed mic is quiet: the beeps came in at -41 dB, just over the trackers' -45 dB gate, so
  some were missed and the rest recognised late. 18 dB is now added; a quiet room is then at -58 dB.
- Battery saver holds the screen at 60 Hz: 113 ms typically and 142 ms at most, before the gain.
- Of the delay, about 36 ms is the speaker and mic, 16 ms the tracker, 11 ms getting to the app (95%
  under 19) and 8 ms one screen frame at 120 Hz. The app reports the parts for each beep.
- The tracker took 32 ms to recognise a new note, and first read some wrong. It now gives YIN its frame
  newest sample first: 16 ms, with the same accuracy on the public voice and guitar recordings
  (octave errors 1.0% and 2.6%, scores 76 and 90). Notes are also placed closer to where they start:
  within 11 ms on test tones, where they were 8 to 20 ms late. The desktop gains the same.
- The first reading or two of a beep can still be wrong (an A read as 529, then 469 Hz), for about
  10 to 20 ms on the screen. The times above are to the right pitch.
- Not measured again with battery saver on, where the screen adds about 12 ms.
- Over Bluetooth headphones the system reports a round trip of about 315 ms, and the mic can't hear
  the beeps to measure it. The two beep checks need the phone's speaker.

## Building

Needs a JDK, Gradle and the Android SDK (platform 36, build tools 36.0.0, NDK 28.2.13676358, CMake
3.31.6), with `JAVA_HOME` and `ANDROID_HOME` set.

```bash
(cd android && gradle :app:assembleDebug)      # the test app
cmake -S . -B build/android -G Ninja -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
  -DCMAKE_TOOLCHAIN_FILE=$ANDROID_HOME/ndk/28.2.13676358/build/cmake/android.toolchain.cmake
ninja -C build/android                         # the analysers, for same_results.py
```

## On the phone

Connect it with USB debugging on. The cable is needed for the first two lines only:

```bash
python experiments/14-android/same_results.py build/android          # installs nothing
adb install -r android/app/build/outputs/apk/debug/app-debug.apk     # the test app
```

Then use the app's three buttons, in a quiet room with the volume at about half. It writes what it
finds on the screen and into a file, to be read whenever the phone is connected again:

```bash
adb shell cat /sdcard/Android/data/f0craft.live/files/results.txt
```

`adb uninstall f0craft.live` removes the app.
