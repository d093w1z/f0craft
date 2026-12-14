# P9: Song study and arrangement editor

"Edit this part" under the transport opens the part you play along with on a timeline:

- sections and chords above a piano roll;
- the harmonica tab for each note under the roll for a harp in the chosen key, or a six-line guitar
  tab at the position nearest the nut.

How notes look:

- **Pale gold:** notes the analysis was unsure of.
- **Blue:** notes you changed.
- **× in the tab lane:** a pitch the harp can't play without an overblow.

What you can do:

- Double-click to add a note, a chord (G, Am7, D/F#) or a section.
- Drag a note to move it, or drag its right edge to resize it.
- Arrow keys nudge the selected note, Delete removes it, and Ctrl+Z undoes.

Moves snap to sixteenth notes when the song has a tempo, and to 50 ms when it doesn't.

Saving sends the part through `PATCH /api/v1/songs/{id}/tracks/{track}`, which marks it
`human_verified`. Untouched notes and chords keep their `source` and `confidence`, as the
uncertainty-first rule asks. Anything edited becomes `source: "human_edit"` at confidence 1. A
note whose pitch changes loses its measured `cents_offset`, `pitch_contour` and
`instrument_meta`, which described the old pitch.

## Gate

    pytest experiments/09-song-editor -s

The gate makes the six edits the editor makes and sends them the way the editor does. It checks:

- Four schema-breaking edits are refused with 422, and the part is unchanged afterwards.
- The saved part is `human_verified` and stored exactly as sent.
- The nine untouched notes keep their source, and the three edited notes are marked as edits.
- A take of the edited part scores 1.0 against it.
- A lesson whose drill uses the added B♭4 (−3′) passes the tutor's verifier with no drill rejected.
  The verifier only accepts notes that are in the reference part, so this shows the lesson was
  built from the edited version.

Result: PASS. The editor itself was driven in headless Firefox, with real pointer and key input,
through the same six edits and a save.
