"""Progressive lesson difficulty (spec §6.1.4 milestones, P10 gate).

Levels run 1 (easiest) to 5. Sessions are read oldest first: three in a row scoring 85 or more
move the level up one, three in a row under 50 move it down one, and either run starts again
after a move. Scores in between end both runs.

    python -m core.progress      # self-check
"""

from __future__ import annotations

START, LOWEST, HIGHEST = 2, 1, 5
UP_AT, DOWN_BELOW, RUN = 85.0, 50.0, 3


def difficulty(scores: list[float], start: int = START) -> dict:
    """The level after these composite scores (oldest first), and what moves it next."""
    level, ups, downs = start, 0, 0
    moves = []  # (index of the session that moved it, new level)
    for i, s in enumerate(scores):
        ups = ups + 1 if s >= UP_AT else 0
        downs = downs + 1 if s < DOWN_BELOW else 0
        if ups == RUN:
            if level < HIGHEST:
                level += 1
                moves.append((i, level))
            ups = 0
        elif downs == RUN:
            if level > LOWEST:
                level -= 1
                moves.append((i, level))
            downs = 0
    if level < HIGHEST:
        nxt = f"{RUN - ups} more at {UP_AT:.0f} or above to reach level {level + 1}"
    else:
        nxt = "the top level"
    return {"level": level, "moves": moves, "run_up": ups, "run_down": downs, "next": nxt}


if __name__ == "__main__":
    assert difficulty([])["level"] == START
    assert difficulty([90, 90, 90])["level"] == 3
    assert difficulty([90, 90, 80, 90, 90])["level"] == 2          # the run was broken
    assert difficulty([90] * 6)["level"] == 4
    assert difficulty([90] * 30)["level"] == 5                     # capped
    assert difficulty([40, 40, 40])["level"] == 1
    assert difficulty([40] * 9)["level"] == 1                      # floored
    assert difficulty([90, 90, 90, 40, 40, 40])["moves"] == [(2, 3), (5, 2)]
    assert difficulty([90, 90])["next"].startswith("1 more")
    print("ok")
