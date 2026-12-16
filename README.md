# F0Craft

Learn and practise music with your own instrument: guitar, voice, piano, harmonica and others, through
a microphone or a MIDI keyboard. F0Craft shows your pitch or chords as you play, plays songs to play
along with at any speed from half to 1.25x, scores your takes and makes exercises from what went
wrong. Everything runs on your own computer.

## Install

You need Linux with PipeWire, and the packages below. F0Craft is developed on Arch.

Arch, EndeavourOS and Manjaro:

    sudo pacman -S --needed git uv nodejs npm gcc pkgconf aubio alsa-lib pipewire-jack ffmpeg rubberband

Ubuntu 24.04:

    sudo apt install git g++ pkg-config libaubio-dev libasound2-dev libjack-jackd2-dev pipewire-jack ffmpeg rubberband-cli

and also [uv](https://docs.astral.sh/uv/getting-started/installation/) and
[Node.js](https://nodejs.org/en/download) 22.12 or later, which Ubuntu 24.04 lacks or has too old.

Then, in the folder where you want F0Craft (`REPOSITORY` is this repository's address):

    git clone REPOSITORY f0craft
    cd f0craft
    ./f0craft

The first start downloads and builds for a few minutes. Then the browser opens at
<http://127.0.0.1:8000>. Press Ctrl+C in the terminal to stop.

## First song

1. Open **Studio** at the top and press **Add the demo song**.
2. Press the play button, or Space. You hear the tune and see its notes go by.
3. To be scored, choose your instrument at the top. In **Setup**, choose the microphone or connect a
   MIDI keyboard, and calibrate once. Then play along in the Studio.

## Optional

**Analysing recordings.** Without this, a song you import as audio gets tempo, key, sections and
simple chords. With it, also the notes of each part and better chords. It downloads about 7 GB; an
NVIDIA graphics card makes it about ten times faster.

    ./f0craft setup --analysis

**Tutor.** Exercises are written by a language model on your computer. Install
[Ollama](https://ollama.com/download), fetch a model and name it when you start:

    ollama pull MODEL
    F0CRAFT_TUTOR_MODEL=MODEL ./f0craft

## Your data

Songs, takes, lessons and calibrations are in `~/.local/share/f0craft`. A backup can be made while
F0Craft runs; stop it before you restore.

    ./f0craft backup                  # to your home folder, or name a file
    ./f0craft restore BACKUP.zip      # what it replaces is kept beside it

## If something is wrong

| You see | Do this |
| :-- | :-- |
| `missing: ...` | Install the packages above |
| `port 8000 is in use` | It is already running: open <http://127.0.0.1:8000>, or stop the other one |
| No sound, or "No microphone connected" | Choose the devices in **Setup**; check that PipeWire runs: `systemctl --user status pipewire` |
| You unplugged the microphone or keyboard | Plug it back in: it is used again within a second or two, also in the middle of a song |
| "The take is kept" | Nothing is lost: it is scored when F0Craft runs again |
| Notes count as late although they weren't | Calibrate again in **Setup**: each pair of microphone and output has its own delay |

## For developers

    ./f0craft test      # engine, API and interface
    ./f0craft help      # commands and settings

- [Specification](docs/f0craft_technical_design_specification.md): design, data format, phases and their
  exit criteria. [Phases 11 to 17](docs/ANDROID_AND_NEXT_PHASES.md): the plan ahead, with the Android app.
- `engine-rt/` is the live audio engine (C++), `core/` analysis, scoring and tutor, `api/` the library
  and server, `ui/` the interface.
- `experiments/` has a check for each phase's exit criteria, with a README each. They need
  more: a sound font, PipeWire, public recordings. Run one with `.venv/bin/python -m pytest -rs experiments/02-harmonica-pitch`.
