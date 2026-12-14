# P10: Progress and milestones

Each song gets a score history and a lesson level, from 1 to 5.

- `core/progress.py` sets the level. It starts at 2. Three song takes in a row scoring 85 or more
  move it up one, and three in a row under 50 move it down one. Either run starts again after a
  move, and any score in between ends both runs. Drill sessions are kept in the history but
  don't count toward the level, and don't break a run.
- `GET /api/v1/progress?song_id=` returns:
  - every session of the song, oldest first;
  - the level, the moves so far, and what moves it next;
  - the best score and the average of the last five takes.
- `POST /api/v1/tutor/lesson` without `difficulty_level` writes the lesson at the song's
  current level, and the response says which level it used.
- The Practice panel shows:
  - the level, the best score and the recent average;
  - a chart of the song's takes, with the 85 and 50 lines and a marker where the level moved;
  - a hover or focus tooltip for each take;
  - a table of every session.
  The Difficulty picker for new drills starts at the song's level.

## Gate

    pytest experiments/10-progress -s

The gate sends 23 sessions through the API and has it score them. The sequence climbs from
level 2 to 4, holds when a take scoring 83 breaks a run, and falls to the floor at 1. Two drill
sessions in between move nothing. After every session, three things must agree: the API's level,
`core.progress` run over f0craft.sqlite's own rows, and the expected value. The history must
match the database row for row. A final lesson, asked for without a difficulty, must be written
at level 1.

Result: PASS.
