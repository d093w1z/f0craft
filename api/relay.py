"""What runs in f0craft-api's place on a computer whose library is on a server (spec §9, P12).

The page and the engine talk to 127.0.0.1 as always. Requests go on to the server with the login, which
the browser never sees. What has to work without the server is done or kept here: the page, calibration
(it belongs to this computer's devices), the sound of a part, changing the speed, and a copy of every
answer and recording fetched so far. Takes wait in the engine until the server has stored them.
"""

from __future__ import annotations

import hashlib
import http.client
import json
import shutil
import tempfile
import threading
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from fastapi import FastAPI, HTTPException, Request, Response
from starlette.concurrency import run_in_threadpool

from api import main
from api.login import Away, Connection

PASSED_ON = ("content-type", "content-disposition")


def write_whole(path: Path, body: bytes) -> None:
    tmp = path.with_name(f"{path.name}.{uuid.uuid4().hex}.part")
    tmp.write_bytes(body)
    tmp.rename(path)


def create_relay(data: Path, server: Connection) -> FastAPI:
    # ponytail: the copies are never cleared while connected; drop the oldest if they get too big
    cache = data / "server-cache"
    answers, audio, files = cache / "answers", cache / "audio", cache / "files"
    for d in (answers, audio, files):
        d.mkdir(parents=True, exist_ok=True)
    away: list = [0.0, ""]  # until when not to ask again, and why: each try costs 3 s if the server is off
    fetching = threading.Lock()  # ponytail: one recording at a time; per song if that is ever slow
    ahead = ThreadPoolExecutor(max_workers=1)

    def ask(method: str, path: str, headers: dict | None = None, body=None, into: Path | None = None) -> tuple[int, dict, bytes]:
        """The server's answer (written to `into` if it is a 200), or Away."""
        if time.monotonic() < away[0]:
            raise Away(away[1])
        try:
            conn = server.open()
            try:
                conn.sock.settimeout(60 if method == "GET" else 900)  # a lesson takes minutes
                conn.request(method, path, body=body, headers=(headers or {}) | server.headers)
                r = conn.getresponse()
                if r.status == 401:  # not passed on: the page gives up on a take after a 4xx
                    raise Away(f"{server.host} no longer accepts this computer's code. Run ./f0craft connect again.")
                head = {k: v for k, v in r.getheaders() if k.lower() in PASSED_ON}
                if not into or r.status != 200:
                    return r.status, head, r.read()
                tmp = into.with_name(into.name + ".part")
                with tmp.open("wb") as f:
                    shutil.copyfileobj(r, f)
                if tmp.stat().st_size != int(r.getheader("content-length") or -1):  # copyfileobj takes a cut-off for the end
                    raise Away(f"{server.host} stopped in the middle of a recording.")
                tmp.rename(into)
                return 200, head, b""
            except (OSError, http.client.HTTPException) as e:
                raise Away(f"The server {server.host} stopped answering.") from e
            finally:
                conn.close()
        except Away as e:
            away[:] = [time.monotonic() + 3, str(e)]
            raise

    def get(path: str) -> Response:
        """A GET's answer, or the last one if the server is away: the header then says why."""
        copy = answers / hashlib.sha256(path.encode()).hexdigest()[:32]
        try:
            status, head, body = ask("GET", path)
        except Away as e:
            if not copy.exists():
                raise
            return Response(copy.read_bytes(), media_type="application/json", headers={"X-F0Craft-Away": str(e)})
        if status == 200 and path == "/api/v1/songs":  # the engine plays files on this computer
            songs = json.loads(body)
            for s in songs:
                if s["audio_path"]:
                    s["audio_path"] = str(audio / f"{uuid.UUID(s['song_id'])}{Path(s['audio_path']).suffix}")
            body = json.dumps(songs).encode()
        if status == 200 and "json" in head.get("content-type", "") and not path.startswith("/api/v1/jobs"):
            write_whole(copy, body)
        return Response(body, status, head)

    def recording(path: Path) -> None:
        """Makes sure a recording named in the song list is here."""
        with fetching:
            if not path.exists():
                status, _, body = ask("GET", f"/api/v1/songs/{path.stem}/audio", into=path)
                if status != 200:
                    raise HTTPException(status, f"the server has no recording of this song: {body[:200].decode(errors='replace')}")

    def fetch_ahead(song_id: str) -> None:
        """A song that was opened is likely to be played, perhaps when the server is away."""
        try:
            songs = json.loads(get("/api/v1/songs").body)
            if p := next((s["audio_path"] for s in songs if s["song_id"] == song_id), None):
                recording(Path(p))
        except (Away, HTTPException, OSError):
            pass  # Play fetches it, and says what is wrong

    app = FastAPI(title="f0craft relay", docs_url=None, redoc_url=None, openapi_url=None)
    main.only_this_computer(app)
    main.calibration_routes(app, data / "f0craft.sqlite")

    @app.exception_handler(Away)
    def unavailable(request: Request, e: Away):
        return Response(json.dumps({"detail": str(e)}), 503, media_type="application/json")

    @app.get("/api/v1/songs/{song_id}")
    def song(song_id: uuid.UUID):
        r = get(f"/api/v1/songs/{song_id}")
        if r.status_code == 200:
            ahead.submit(fetch_ahead, str(song_id))
        return r

    @app.post("/api/v1/songs/{song_id}/tracks/{track_id}/guide")
    def guide(song_id: uuid.UUID, track_id: str):
        r = get(f"/api/v1/songs/{song_id}")
        if r.status_code != 200:
            return r
        track = next((t for t in json.loads(r.body)["tracks"] if t["track_id"] == track_id), None)
        if not track:
            raise HTTPException(404, "track not found")
        return {"audio_path": main.guide_file(files, json.dumps(track))}

    @app.post("/api/v1/stretch")
    def stretch(body: main.StretchIn):
        path = Path(body.audio_path)
        if path.parent == audio:
            recording(path)
        return {"audio_path": main.stretched_file(files, body.audio_path, body.rate)}

    @app.api_route("/api/v1/{path:path}", methods=["GET", "POST", "PUT", "PATCH", "DELETE"])
    async def pass_on(request: Request, path: str):
        raw = request.scope["raw_path"].decode() + (f"?{q}" if (q := request.scope["query_string"].decode()) else "")
        if request.method == "GET":
            return await run_in_threadpool(get, raw)
        with tempfile.SpooledTemporaryFile(max_size=1 << 23) as f:  # an imported recording can be big
            async for chunk in request.stream():
                f.write(chunk)
            headers = {"Content-Length": str(f.tell())}
            if ct := request.headers.get("content-type"):
                headers["Content-Type"] = ct
            f.seek(0)
            status, head, body = await run_in_threadpool(ask, request.method, raw, headers, f)
        if request.method == "DELETE" and status == 200 and path.startswith("songs/"):
            for p in audio.glob(f"{uuid.UUID(path[6:])}.*"):  # its recording, kept here
                p.unlink(missing_ok=True)
        return Response(body, status, head)

    main.serve_page(app)
    return app
