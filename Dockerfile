# F0Craft's server: the library, its login and the analysis of recordings. How to run it: compose.yaml.
FROM debian:trixie-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ git libboost-dev ca-certificates
COPY --from=ghcr.io/astral-sh/uv:0.13.13 /uv /usr/local/bin/
ENV UV_PYTHON_INSTALL_DIR=/opt/python UV_LINK_MODE=copy UV_COMPILE_BYTECODE=1
WORKDIR /app
COPY f0craft ./
RUN ./f0craft chordino /opt/vamp
COPY pyproject.toml uv.lock .python-version ./
RUN uv sync --locked --no-dev

FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends ffmpeg rubberband-cli openssl ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /usr/local/bin/uv /usr/local/bin/
COPY --from=build /opt /opt
COPY --from=build /app /app
COPY . /app
WORKDIR /app
# Everything that must last is in /data. The library is a folder inside it, so that restoring a backup can swap it.
ENV HOME=/data F0CRAFT_DATA=/data/library F0CRAFT_CONFIG=/data/login VAMP_PATH=/opt/vamp F0CRAFT_ML_PYTHON=/data/analysis/bin/python PYTHONUNBUFFERED=1
RUN useradd --uid 1000 --home-dir /data --no-create-home f0craft && install -d -o f0craft /data
USER f0craft
VOLUME /data
EXPOSE 8000
# 401: it runs, and wants the login.
HEALTHCHECK --start-period=30m --interval=1m --timeout=5s CMD ["/app/.venv/bin/python", "-c", "import http.client, ssl; c = http.client.HTTPSConnection('127.0.0.1', 8000, context=ssl._create_unverified_context()); c.request('GET', '/'); assert c.getresponse().status == 401"]
CMD ["server/start.sh"]
