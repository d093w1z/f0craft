import os
import stat
from pathlib import Path

import pytest


def test_a_cancelled_import_kills_the_worker(tmp_path, monkeypatch):
    import core.analysis.pipeline as pipeline

    pid_file = tmp_path / "pid"
    worker = tmp_path / "python"  # stands in for the model environment's interpreter
    worker.write_text(f"#!/bin/sh\necho $$ > {pid_file}\nwhile true; do echo '@progress separating 0.1' >&2; sleep 0.05; done\n")
    worker.chmod(worker.stat().st_mode | stat.S_IEXEC)
    monkeypatch.setattr(pipeline, "ML_PYTHON", worker)

    class Stop(Exception):
        pass

    def report(stage, f):
        raise Stop

    with pytest.raises(Stop):
        pipeline.stem_note_tracks(Path("song.wav"), report=report)
    with pytest.raises(ProcessLookupError):
        os.kill(int(pid_file.read_text()), 0)
