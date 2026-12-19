# From any tune to a tab: plan

A proposal, not yet in the specification. It takes what is useful from [Harp2Tab](https://harp2tab.com/), a web app
that turns a recording, a file or live playing into harmonica tab, and makes it work for every instrument F0Craft knows.
What that app does is taken from its home page and from using the app, on 19 December 2026.

## What it has, and what F0Craft has

| Feature there | F0Craft today | Plan |
| :-- | :-- | :-- |
| Record from the microphone; the tab builds as you play | Live notes and takes, but only over a song that exists (the phone also keeps takes without one) | **P19** |
| Upload audio and get tab | Have: parts separated and transcribed, tab lane for harmonica and guitar | - |
| MIDI import, choose the track | Have; MusicXML too | - |
| Best harp key found for a recording | On the phone only | **P18** |
| Show the tune for another key | Phone only; the server can already score it | **P18** |
| Notes that need a bend or can't be played are marked | Bends are written; a red × for the rest | **P18**, with a count and a way out |
| Piano roll editor, playback, metronome, loop | Have, with speed as well | - |
| List editor: retype a hole, change a length | No | **P20** |
| Export as text, CSV, MIDI, MusicXML, JSON | MIDI only (.f0c files can be imported, not exported) | **P20** |
| Overblows and overdraws | No | **P21** |
| 12-hole chromatic harmonica | No | **P21** |
| Android app | Have | - |

F0Craft also has what its page doesn't mention: scores, exercises, progress, chords, other instruments, and your own server.

Left out: accounts and payment, and export as WAV, MP3 or OGG (nobody has asked for it; MIDI covers other programs).

The screens, theirs and ours, are compared in [UI_REVIEW.md](UI_REVIEW.md). Its small repairs come before P18.

## Phases

The order is by use for playing along with an imported song, smallest first.

### P18: The song fits the instrument

In the Studio: move the part by octaves and the song by half steps, with the notes, tab and chords shown as they will be
played. F0Craft suggests the octave, the harmonica key that needs the fewest bends, and a capo for guitar, and says how many
notes can't be played.

- *On screen:* a "Fit to my instrument" panel: each part with a play button, each harmonica key with notes out of reach and bends.
- *Reuses:* the phone's rules (`bestOctave`, `bestHarp`), and the server's `transpose` for scores and exercises.
- *New:* the recording itself moved to the new key by the engine, which already changes its speed with RubberBand.
- **Done when** a part sung an octave lower scores the same as at the written pitch; the suggestion equals the phone's for
  every demo song; the moved recording is within 5 cents.

### P19: Play it, and it is written down

A **New recording** button without a song: the roll starts empty and fills with what you play, by microphone or MIDI, with
the click if you want it. Stop, and it is a song with a part to edit, practise and export. The sound is kept as its recording.

- *Reuses:* takes, the live notes on the roll, the editor. Takes without a song on the phone can become songs the same way.
- *New:* a recording that isn't tied to a song, in the engine's hand-over and the API; tempo from the click, or found.
- **Done when** a clean recorded tune is written down with at least 90 % of its notes right (voice: 85 %), and nothing is
  lost if the library is away when you stop.

### P20: A sheet to read, edit and take away

A **Sheet** view beside the roll: staff lines with the tab or note names for your instrument,
chords above. Click a note to retype its hole, fret or name, or its length. Print it, or save it as text, MusicXML, CSV or .f0c.

- *New:* rhythms rounded to what can be read, from readable to exact.
- *Reuses:* the tab rules, which already check that a tab sounds its note; the browser's own printing.
- **Done when** every export read back in gives the same notes; a retyped tab that can't be played is refused with the reason.

### P21: More harmonicas

Overblows and overdraws on the diatonic, as an option (most players don't use them), and the 12-hole chromatic with its slide.
This touches the engine, the API, the page and the phone, so it comes last.

- **Done when** every note of both layouts is written and checked correctly in all twelve keys, and real recordings pass the
  limits of P2.

## Open

- P14 to P16 still wait for checks on the phone. P18 to P20 don't depend on them.
- P17 (analysis on the phone itself) stays as planned, but is worth less now that the phone uses the server. It can go after P20.
