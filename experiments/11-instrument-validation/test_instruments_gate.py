"""P6 gate: the pitch tracker and scorer on guitar, voice and a keyboard heard by the mic.

- test_sampled: the same takes record.py asks for, played by sampled instruments, so that the
  tracker's settings and this scorer are known to work before anyone records. Not the gate.
- test_real_recordings: the exit criterion. Skipped, not passed, until all three are recorded.
"""

import json
import shutil
import sys
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent)]

from pitch_recordings import ANALYZE, FOLDER, score_all  # noqa: E402
from record import plan, timed  # noqa: E402

FONT = Path("/usr/share/soundfonts/FluidR3_GM.sf2")
INSTRUMENTS = ("guitar", "voice", "keyboard")


@pytest.mark.skipif(not ANALYZE.exists() or not shutil.which("fluidsynth") or not FONT.exists(),
                    reason="needs the build, fluidsynth and the FluidR3 sound font")
@pytest.mark.parametrize("which, program", [  # General MIDI: nylon, steel and clean electric guitar, voice oohs, grand piano
    ("guitar", 27), ("voice", 53), ("keyboard", 0),
    *[pytest.param("guitar", p, marks=pytest.mark.xfail(reason="low E tracked an octave up: see README.md")) for p in (24, 25)]])
def test_sampled(which, program, tmp_path):
    import importlib.util  # 08's synth.py by path: 02 has one of the same name

    spec = importlib.util.spec_from_file_location("chord_synth", HERE.parent / "08-chords/synth.py")
    synth = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(synth)
    for take in plan(which):
        take = timed(take, 80)
        wav = tmp_path / f"{which}_{take['style']}.wav"
        synth.render([(a + 0.03, 0.8 * (b - a), n, 80) for n, a, b in take["cues"]], program, FONT, wav)
        wav.with_suffix(".json").write_text(json.dumps(take))
    r = score_all(tmp_path)[which]
    assert not r["fails"], r


def test_real_recordings():
    missing = [i for i in INSTRUMENTS if not all((FOLDER / f"{i}_{s}.json").exists() for s in ("steady", "tune"))]
    if missing:
        pytest.skip(f"not recorded yet: {', '.join(missing)} (experiments/record.py)")
    res = score_all(FOLDER)
    assert not any(r["fails"] for r in res.values()), res
