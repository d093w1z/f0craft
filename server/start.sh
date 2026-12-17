#!/usr/bin/env bash
# What the server's image runs. With F0CRAFT_ANALYSIS=1 it first installs what separates a recording into
# parts and finds their notes: about 3 GB, into /data, once for each version of it. It runs on the processor.
set -euo pipefail
cd /app
want=$(sha256sum core/analysis/ml-env.txt | cut -c1-16) at=/data/analysis
if [[ ${F0CRAFT_ANALYSIS:-0} == 1 && $(cat $at/installed 2>/dev/null) != "$want" ]]; then
    echo "Installing the full analysis. This can take a while; the server starts after it."
    # The downloads go beside what is made of them, so that they are linked there and not copied: half the space.
    export UV_PYTHON_INSTALL_DIR=/data/python UV_CACHE_DIR=/data/uv-cache UV_LINK_MODE=hardlink
    # Without the graphics card's libraries, which are most of the 7 GB.
    grep -vE '^(nvidia|cuda)-' core/analysis/ml-env.txt > /tmp/ml-env.txt
    if uv venv --quiet --clear -p 3.11 $at && uv pip sync --python $at/bin/python --torch-backend cpu /tmp/ml-env.txt; then echo "$want" > $at/installed
    else rm -rf $at; echo "That failed: recordings get tempo, key and chords only. It is tried again at the next start." >&2; fi
    rm -rf /data/uv-cache
fi
exec .venv/bin/python -m api.main --serve
