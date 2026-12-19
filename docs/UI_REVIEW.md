# The web interface, element by element

Reviewed on 19 December 2026 in Firefox at 1500x900, 1280x720, 1024x768 and 700x900, with test songs, five takes, drills and a
pretend engine; behaviour read from the code. Nobody was watched using it, contrast was not measured, and the phone app is not
covered. Compared with [Harp2Tab](https://harp2tab.com/app), used with a two-track MIDI file and a test tone.

**Good**: leave it. **Fix**: works, but costs time or misleads. **Broken**: gets in the way.

## Worst first

1. **Broken: on a 1024 wide window the piano roll is gone.** The inspector moves below it and leaves no height for a single row. At 1280x720
   the tab lane is below the edge, so a harmonica or guitar player doesn't see the tab.
2. **Broken: Space does not always play.** After a click on any button, Space presses that button again (Fit, Loop, a take).
3. **Broken: songs and takes can't be removed or renamed**, neither on the page nor in the API. The song list has no search.
4. **Fix: Tempo looks like the song's speed but only moves the click.** It is the first number a player reaches for; Speed is the
   one that slows the song. Nothing on the screen tells them apart.
5. **Fix: in drills the notes to play are nearly the same gold as "the right note".** The new live trail hardly shows there.
6. **Fix: no pause, and no way back a bar.** Stop returns to the start marker unless a setting elsewhere is changed.
7. **Fix: practising and editing share one screen.** Ten of the toolbar's controls only matter when correcting notes, and the
   inspector's list of editing keys fills a sixth of the width while playing.
8. **Fix: the lower panel keeps 250 pixels even when empty**, and is too low for what it does hold: the progress chart and the drills are cut off.

## Top bar

| Element | Verdict | Why, and what to do |
| :-- | :-- | :-- |
| Live, Studio, Setup | Good | Clear, with Alt+1 to 3 |
| Instrument | Fix | Always in reach, but locked while playing without saying so. Say "Stop to change" |
| Harmonica key | Fix | A list of 12 with no help in choosing. Show which keys suit the song (P18) |
| Commands, Ctrl K | Good | Everything by name. Rightly quiet |
| Latency | Fix | "62 ms" means nothing to a player. "Timing calibrated", or "Calibrate" when it isn't |
| Listening on ... | Good | Names the device and turns to a warning. Cut off at 1024 |

## Transport

| Element | Verdict | Why, and what to do |
| :-- | :-- | :-- |
| Play / Stop | Fix | Large and clear. Needs pause, and back or forward a bar |
| Loop | Fix | Grey until a stretch is dragged on the ruler, which only a tooltip says. Pressing it should loop the bars in view |
| Click, Count-in | Good | Clear on and off. Locked while playing; the click would be most useful then |
| Tempo, Tap | Fix | See 4. Put them with Click, as "Click at 100 BPM", and only when the click or count-in is on |
| Bar counter | Fix | Large, readable. One click changes the unit and a double-click types a position: nobody will find that |
| Recording / Part | Fix | "100 / 0" needs working out. A real slider with a name at each end |
| Speed | Fix | Drag up or down on a number box that looks like a button; the mouse wheel changes it by accident. Add - and + beside it, and 50, 75, 100 % |
| Timing | Fix | "At my own pace" is about the score, not the playing. Call it "Score" |
| Clear loop / start | Good | Appears only when needed |
| Note heard | Good | Now also on the roll. "On time" stays up after a later wrong note: clear it |
| Mic level | Good | Coloured zones |
| Clip light | Fix | 10 pixels wide, and must be clicked to clear. Write "Too loud" instead and let it fade |

## Songs

| Element | Verdict | Why, and what to do |
| :-- | :-- | :-- |
| Import a song | Good | Button, drop anywhere, several at once |
| Import progress | Good | Each stage named, other songs stay usable |
| Song list | Broken | See 3. Also sort by last played |
| Facts (key, tempo, meter) | Good | Honest about how sure each is |
| Export as MIDI | Fix | Two link-like buttons that wrap. One Export button with a short explanation of each format (P20) |
| Backing track path | Fix | Asks the user to type a file path. A file button, inside a menu |

## Arrangement

| Element | Verdict | Why, and what to do |
| :-- | :-- | :-- |
| Part list | Good | Shows count and colour. "Checked" on a score nobody checked: say "from the score" |
| Snap, Undo, Redo, Discard, Mark as checked | Fix | Right tools, but always there. Show them after pressing Edit |
| Zoom, Fit, Follow | Good | Follow says when it has switched itself off and offers the way back |
| Ruler | Fix | Drag to loop, click to start there: powerful and invisible. A hint until it was used once |
| Recording, sections, chords | Good | Sections are named "section_1", sources "musicxml" and "htdemucs+basic_pitch": use words |
| Piano roll | Fix | Clear, and paler where unsure. Notes 14 pixels high with 12 pixel text; hard to read from an instrument. The roll doesn't grow when there is room |
| Your playing on the roll | Good | But for 5, and two legends that both use gold |
| Tab lane | Fix | The thing a harmonica or guitar player reads, in 13 pixel type, farthest down. Put the tab on the notes |
| Editing notes by hand | Good | Move, copy, resize, undo history. A first note can't be chosen by keyboard |
| Inspector | Fix | Good for a chosen note. With none chosen it lists numbers and keys: hide it then |

## Lower panel

| Element | Verdict | Why, and what to do |
| :-- | :-- | :-- |
| Takes list | Fix | Only a time: no date, instrument or speed. The takes can't be heard again, as on the phone |
| Take report | Good | Score, notes, timing, pitch, and each note marked by shape as well as colour. A mark should lead to its note |
| Coach | Fix | Good drills. The tabs of the loaded drill are on screen three times |
| Progress | Good | But cut off, see 8 |

## Live and Setup

| Element | Verdict | Why, and what to do |
| :-- | :-- | :-- |
| Large note, pitch line, fretboard, holes, keys | Good | Readable across a room. The fretboard shows every place equally; mark the usual one |
| Calibrate | Good | Says what to do |
| Devices | Good | Engine, buffer and drops belong under "Details" |
| "Start the engine with ./build/..." | Broken | Out of date: `./f0craft` starts everything |
| Shortcuts | Fix | Good list, wrong place: open it with `?` from anywhere |
| Theme, size, when you stop | Good | |

**Everywhere:** buttons are 23 to 25 pixels high with 12 pixel text. That is at or just under the 24 pixels WCAG 2.2 asks for, and small for
someone holding an instrument. 32 pixels and 14 pixel text in the transport; the rest can stay.

## From Harp2Tab

Worth taking:

| Idea there | For F0Craft |
| :-- | :-- |
| **Notes carry the tab**, and each row is named by hole; blow, draw and bend have their own colours | A switch, Note names or Tab, on the roll, for guitar too. Blow and draw also by shape or sign, as colour already means the part |
| **A line dragged up hides unsure notes**, over a lane of confidence, with "62 of 62" | The best idea for transcribed songs, where stray notes are the main nuisance. Hidden, not deleted |
| **After import: choose the part, hear each one, and see the harps that suit it**, with notes out of reach and share of bends | A "Fit to my instrument" panel (P18), also reachable later; not a step everyone must pass |
| **List, Piano roll, Score** over the same notes | Roll and Sheet (P20) |
| **Score with the tab under the staff**, and a choice from Readable to Precise for the rhythm | In P20: played rhythms are unreadable without it |
| **A recording screen with four large buttons**, and Space written on its button | P19 |
| **Export window** with a line about each format | P20 |
| Back and forward a bar; octave and half step buttons for the chosen notes | Transport and inspector |
| Buttons that can't be used say why in their name ("Select a note first") | Everywhere |

Not worth taking: a list with 57 pixels per note (11 notes on a screen); a red Discard in the top corner; Export below the edge of the side
panel; white text on light cyan (about 2:1); harmonica only, no chords, no scores; a microphone check that, when it hears nothing, sets
the sensitivity to 0 % and goes on.

## What to do

**Step 1, small repairs: done on 19 December 2026.** Worst first 1 to 6 and 8, the wrong text in Setup, tab on the notes, larger
transport. While playing, the lower panel folds away and the tab lane stays in view: 19 rows and the tab at 1280x720 and 1024x768.
Pause and a bar back or forward end the take that was being played; under two seconds it isn't kept. The tables above say how it was before.
**Step 2, Practise and Edit (7): done on 19 December 2026.** Practising shows transport, roll, tab and your playing, and a click
changes nothing but the loop; Edit (or E) adds the tools and the inspector.
**Step 3:** hiding unsure notes (done on 19 December 2026, as a slider beside the part: the roll has no height to spare for another lane), then P18 to P20 with the ideas above. [DESKTOP_PLAN.md](DESKTOP_PLAN.md) says where those now belong.

**Done when** at 1280x720 and 1024x768 a harmonica player sees at least twelve rows and the tab while playing; Space plays or stops
wherever the mouse last clicked; and a song can be imported, slowed down, looped, played and removed without opening Setup or a tooltip.
