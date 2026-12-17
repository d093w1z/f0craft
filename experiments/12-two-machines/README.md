# P12: Two machines

## Gate

- the practice loop works with the API on the server;
- requests without a login are refused;
- live playing goes on if the server stops, and takes made meanwhile arrive later.

```sh
cmake --build build
pytest experiments/12-two-machines -s     # about 4 minutes; the loop needs PipeWire and Ollama, as P5's gate
```

The server and the workstation are separate processes here, with their own data and login folders, joined by TLS.

## How it works

```text
 Workstation                                        Server
 page -- 127.0.0.1 --> relay (api/relay.py) -- TLS --> f0craft-api --serve
   \-- 127.0.0.1 --> f0craft-rt (audio, MIDI)           database, recordings, analysis, tutor
```

| Question | Choice |
| :-- | :-- |
| Where is the page served? | On the workstation, as before: it must work without the server, and the engine only accepts pages from this computer |
| What is the login? | One code of 32 letters and digits: 80 bits of the server's certificate, then an 80-bit password. The client checks the certificate before it sends the password |
| Who knows it? | The relay. The browser doesn't, so another website can't use it; the relay refuses requests from other sites |
| How does the engine get a recording? | The relay fetches it as a file when the song is opened. It also renders parts and changes the speed itself |
| What works without the server? | Songs opened before, at any speed, calibration and everything live. Not: importing, saving edits, lessons |
| Where do takes wait? | In the engine (P13). The page sends each again until it is stored; its id makes sure that is once |
| Where are calibrations? | On the workstation: they belong to its microphone and output |

A refused login is passed on as 503, not 401: after a 4xx the page takes it that a take will never be
accepted, and puts it aside.

## Limits

- Copies of recordings are kept on the workstation for as long as it is connected, and never cleared.
- Takes are sent while the page is open, as on one machine.
- Scores of takes made without the server come when it is back.
