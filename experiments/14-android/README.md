# P14: the engine on Android

The phone runs the desktop's C++ engine: same trackers, takes, calibration and JSON protocol. Only the
audio layer differs (`engine-rt/src/audio/aaudio_engine.*`), and scoring is in C++
(`engine-rt/src/scoring/`), because the phone has no Python.

| Exit criterion | How it is checked | Result |
| :--- | :--- | :--- |
| Same notes and chords as on the desktop | `same_results.py build/android` | phone: not run yet |
| Scores within 0.1 of the Python scorer | the same command; on the desktop, `core/scoring/test_cpp_scorer.py` | phone: not run yet |
| Round trip calibrated within 5 ms | test app, "Measure the delay": five measurements, new audio streams each time | not run yet |
| Pitch on screen in under 100 ms | test app, "Sound to screen" | not run yet |
| 30 minutes with no dropouts | test app, "30 minutes without dropouts" | not run yet |

Already checked on the desktop:

- The phone's build of aubio gives the same 2,731 notes and 1,586 seconds of chords as the system's
  (`same_results.py build/bundled`), over a sample of the recordings of P6 and P8.
- The C++ scorer gives the same reports as the Python one, on about 2,200 random takes and the 10
  takes stored so far.
- `aaudio_engine_test` runs the Android audio code against a pretend phone: dropouts, a mic that
  delivers late, clocks that disagree, MIDI times and headphones plugged in.

"Sound to screen" counts from when the system says the speaker played the beep until the next screen
frame after the app knew the pitch. The screen's own lighting-up time is not in it.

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
