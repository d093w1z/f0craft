# F0Craft

Learn and practise music with your own instrument: guitar, voice, piano, harmonica and others, through
a microphone or a MIDI keyboard. F0Craft shows your pitch or chords as you play, plays songs to play
along with at any speed from half to 1.25x, scores your takes and makes exercises from what went
wrong. Everything runs on your own computer, or on it and a server of yours.

## Desktop app

Studio, Live and Setup in a window of its own. On Linux, download `F0Craft-VERSION-x86_64.AppImage` from the
[latest release](https://github.com/d093w1z/f0craft/releases/latest), then make it runnable and start it:

    chmod +x F0Craft-*.AppImage
    ./F0Craft-*.AppImage

Check the download against `SHA256SUMS` on the same page (`sha256sum -c --ignore-missing SHA256SUMS`). Once a day
the app looks whether a newer version exists and says so; Setup turns that off. To build it yourself, see
[Building the desktop app](#building-the-desktop-app).

## Install

You need Linux with PipeWire, and the packages below. F0Craft is developed on Arch.

Arch, EndeavourOS and Manjaro:

    sudo pacman -S --needed git uv nodejs npm gcc pkgconf aubio alsa-lib pipewire-jack ffmpeg rubberband

Ubuntu 24.04:

    sudo apt install git g++ pkg-config libaubio-dev libasound2-dev libjack-jackd2-dev pipewire-jack ffmpeg librubberband-dev

and also [uv](https://docs.astral.sh/uv/getting-started/installation/) and
[Node.js](https://nodejs.org/en/download) 22.12 or later, which Ubuntu 24.04 lacks or has too old.

Then, in the folder where you want F0Craft:

    git clone https://github.com/d093w1z/f0craft.git
    cd f0craft
    ./f0craft

The first start downloads and builds for a few minutes. Then the browser opens at
<http://127.0.0.1:8000>. Press Ctrl+C in the terminal to stop.

## Building the desktop app

The browser version stays. Do the steps above first, as the desktop app uses the same library and analysis. Build it once, which can take
a good while and about 2 GB of disk:

    sudo pacman -S --needed cmake ninja libxrandr libxinerama libxcursor libxi   # Arch
    sudo apt install cmake ninja-build libsqlite3-dev libx11-dev libxext-dev libxrandr-dev libxinerama-dev \
      libxcursor-dev libxi-dev libfreetype-dev libfontconfig1-dev                # Ubuntu

    cmake -S desktop -B build-desktop -G Ninja && ninja -C build-desktop
    build-desktop/f0craft-desktop

## First song

1. Open **Studio** at the top and press **Add the demo song**.
2. Press the play button, or Space. You hear the tune and see its notes go by.
3. To be scored, choose your instrument at the top. In **Setup**, choose the microphone or connect a
   MIDI keyboard, and calibrate once. Then play along in the Studio.

The note you play is named on the piano roll as you play it, and lit on its keys. Over the song's notes it leaves
gold where it was right, an outline where it was right in another octave, and grey where it was another note. Wear
headphones: otherwise the microphone hears the song too. A piano works through the microphone one note at a time;
for chords, choose **Chords on guitar or piano**.

## Optional

**Analysing recordings.** Without this, a song you import as audio gets tempo, key, sections and
simple chords. With it, also the notes of each part and better chords. It downloads about 7 GB; an
NVIDIA graphics card makes it about ten times faster. On Ubuntu and Debian it also needs `libboost-dev`, on
Arch `boost`.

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

## Library on a server

Songs, takes and the analysis of recordings can be on a computer that is always on, while you play on
this one. If the server is off, you can still play the songs you opened before; your takes are kept and
scored when it is back.

**1. On the server,** with [Docker](https://docs.docker.com/engine/install/): copy
[compose.yaml](compose.yaml) to a folder there, and in that folder

    docker compose up -d                          # starts it, also after every restart of the computer
    docker compose exec f0craft ./f0craft code    # the code your devices connect with

Keep the code secret: it is the login. To update later: `docker compose pull && docker compose up -d`.
(Without Docker: see [below](#the-server-without-docker).)

**2. Move your library, if you have one.** On your computer, with F0Craft running or not:

    ./f0craft backup library.zip

Copy the file to the folder on the server, and there

    docker compose stop
    docker compose run --rm -v ./library.zip:/library.zip:ro f0craft ./f0craft restore /library.zip
    docker compose up -d

**3. On your computer,** with F0Craft stopped. It asks for the code:

    ./f0craft connect SERVER        # its name or address; SERVER:PORT if not 8000
    ./f0craft

**4. On your phone:** Setup, Your server. See [On your phone](#on-your-phone).

From then on, make backups on the server:

    docker compose exec f0craft ./f0craft backup /tmp/library.zip && docker compose cp f0craft:/tmp/library.zip .

`./f0craft disconnect` goes back to the library on your computer,
which is left as it was.

- **Analysis:** set `F0CRAFT_ANALYSIS: 1` in `compose.yaml` and run `docker compose up -d`. It downloads what
  finds the notes of each part, about 3 GB, and runs on the processor: minutes for each song.
- **Tutor:** set `F0CRAFT_OLLAMA_URL` there to a computer that runs Ollama and accepts connections.
- **From outside your home:** use a VPN such as WireGuard. Don't open the port to the internet.

### The server without Docker

On Debian, Ubuntu or Arch. Install [uv](https://docs.astral.sh/uv/getting-started/installation/) and, on
Debian and Ubuntu:

    sudo apt install git g++ ffmpeg openssl

Get F0Craft as above. `./f0craft serve` starts it, and `./f0craft code`, `backup` and `restore` work as above
without `docker compose exec f0craft`. `./f0craft setup --server --analysis` adds the full analysis. To update:
`git pull`, then start it again.

To start it with the server, save this as `/etc/systemd/system/f0craft.service`, with your user name and
folder, and run `sudo systemctl enable --now f0craft`:

    [Unit]
    Description=F0Craft library
    Wants=network-online.target
    After=network-online.target

    [Service]
    User=YOU
    Environment=PATH=/home/YOU/.local/bin:/usr/local/bin:/usr/bin:/bin
    ExecStart=/home/YOU/f0craft/f0craft serve
    Restart=on-failure

    [Install]
    WantedBy=multi-user.target

## On your phone

The Android app has the tuner, metronome, takes with their sound, and playing along with scoring. It needs
Android 10 and nothing else. Get the APK from [Releases](https://github.com/d093w1z/f0craft/releases); Android
asks once whether your browser may install apps.

Connected to your server (Setup, Your server: its address and code), it also

- shares songs and takes with your computer, both ways, for playing without a connection too;
- sends recordings you add or share to it to be analysed, and plays along with them;
- asks the tutor for exercises from your last take of a song. Your server needs Ollama for that.

Away from home, the phone needs the same VPN as your computer. Without it everything on the phone still works,
and is sent later.

## If something is wrong

| You see | Do this |
| :-- | :-- |
| `missing: ...` | Install the packages above |
| `port 8000 is in use` | It is already running: open <http://127.0.0.1:8000>, or stop the other one |
| No sound, or "No microphone connected" | Choose the devices in **Setup**; check that PipeWire runs: `systemctl --user status pipewire` |
| You unplugged the microphone or keyboard | Plug it back in: it is used again within a second or two, also in the middle of a song |
| "The server ... isn't answering" | Check that it is on and F0Craft runs there (`docker compose ps`). The page carries on by itself |
| "... isn't the server ..." | It was set up again: get its code there, and connect again |
| "The take is kept" | Nothing is lost: it is scored when F0Craft runs again |
| Notes count as late although they weren't | Calibrate again in **Setup**: each pair of microphone and output has its own delay |

## For developers

    ./f0craft test      # engine, API and interface
    ./f0craft help      # commands and settings

- [Specification](docs/f0craft_technical_design_specification.md): design, data format, phases and their
  exit criteria. [Phases 11 to 17](docs/ANDROID_AND_NEXT_PHASES.md): the plan ahead, with the Android app.
- [Publishing a version](docs/RELEASING.md): the app and the server's image.
- `engine-rt/` is the live audio engine (C++), `core/` analysis, scoring and tutor, `api/` the library
  and server, `ui/` the interface, `android/` the phone app, `desktop/` the desktop app.
- `experiments/` has a check for each phase's exit criteria, with a README each. They need
  more: a sound font, PipeWire, public recordings. Run one with `.venv/bin/python -m pytest -rs experiments/02-harmonica-pitch`.

## Licence

F0Craft is free software under the [GNU Affero General Public License](LICENSE), version 3 or later: you may
use, change and share it, and whoever gets your version, or uses it over a network, must be able to get its
source under the same licence. It comes without any warranty.
