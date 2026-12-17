#!/usr/bin/env bash
# Starts an image and asks it for what a phone would: server/check.sh IMAGE [full]
# full: with the full analysis, which needs 5 GB of disk and 10 minutes.
set -euo pipefail
full=$([[ ${2:-} == full ]] && echo 1 || echo 0)
id=$(docker run -d -p 127.0.0.1::8000 -e F0CRAFT_ANALYSIS="$full" "$1")
trap 'docker rm -fv "$id" >/dev/null' EXIT
url=https://$(docker port "$id" 8000/tcp)/api/v1
for _ in {1..1500}; do curl -sk -o /dev/null "$url/sync" && break; sleep 1; done
code=$(docker exec "$id" ./f0craft code | tr -d -- -)
[[ $(curl -sk -o /dev/null -w '%{http_code}' "$url/sync") == 401 ]] || { echo "it answers without the login" >&2; exit 1; }
curl -skf -H "Authorization: Bearer ${code:16}" "$url/sync" | grep -q '"songs"'
docker exec "$id" sh -c 'ffmpeg -v error -f lavfi -i "sine=440:d=12" /tmp/a.wav && .venv/bin/python -m core.analysis.pipeline /tmp/a.wav -o /tmp/a.f0c && grep -q tempo /tmp/a.f0c
    .venv/bin/python -c "from core.analysis.pipeline import *; import vamp; assert \"nnls-chroma:chordino\" in vamp.list_plugins()"'
if [[ $full == 1 ]]; then
    docker exec "$id" test -f /data/analysis/installed || { docker logs "$id"; exit 1; }
    docker exec "$id" .venv/bin/python -c "
from core.schema.umds import load
assert any(t.notes for t in load('/tmp/a.f0c').tracks), 'no notes were found'"
fi
docker exec "$id" ./f0craft backup /tmp/b.zip
echo "$1 works"
