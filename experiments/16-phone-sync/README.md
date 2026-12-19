# P16: Songs and takes shared with the phone

## Gate

| Exit criterion | How it is checked | Result |
| :-- | :-- | :-- |
| A song shared to the phone is analysed on the server and playable offline | the app's own sync code against a real server | **Passed** on the computer; not yet tried on a phone |
| Takes made offline on both devices all appear on both, none twice | the same, with two pretend phones and a desktop | **Passed** on the computer; not yet tried on a phone |
| Exercises asked for on one phone come to the other, fit the key and octave that were played, and don't count as progress in the song | the same, with a stand-in for the language model | **Passed** on the computer; not yet tried on a phone |

```sh
. ~/android-tools/env.sh     # or any JAVA_HOME and ANDROID_HOME
pytest experiments/16-phone-sync     # about a minute
```

## How it works

The phone asks `GET /api/v1/sync` what the server has, then sends and fetches what is missing: when the
app opens, after each scored take, and every minute. Never while something plays or records.

- **None twice:** a take has one id from the engine on, and the server stores an id once. A song's id on
  the phone comes from its file, so the same file is the same song on every phone.
- **Takes in another key or octave** are sent with the number of half steps, so that the server compares
  them with the part as it was played.
- **A song corrected on the desktop** has another `revision`, and is fetched again.
- **Exercises** are written on the server, which takes minutes. If the connection ends meanwhile, they come
  with the next comparison. The phone works out the level itself, by the rule in `core/progress.py`.
- **Recordings** come as 48 kHz WAV made by the server's ffmpeg, as for the analysis. Another decoder could
  leave a different silence at the start, and every note would be early or late. They wait for Wi-Fi.
- **Deleting** is for one device only. The phone remembers it, and offers the song to be fetched again.

## Limits

- Takes without a song, and the sound of any take, stay on the phone.
- In another key or at another speed the phone plays the parts that were found, not the recording.
- A recording takes 11 MB a minute on the phone.
- Nothing is sent or fetched while the app is closed.
