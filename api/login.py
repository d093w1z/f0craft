"""The login between a computer and the server its library is on (spec §9, P12).

The server makes itself a certificate and a password once. Its code, shown by `./f0craft code`, is the
start of the certificate's SHA-256 and the password, so one paste proves both sides: the client checks
the certificate against the code before it sends the password. No certificate authority is needed.
Everything is in ~/.config/f0craft, apart from the data, so restoring a backup doesn't change the login.

    python -m api.login code | connect HOST[:PORT] | disconnect
"""

from __future__ import annotations

import base64
import getpass
import hashlib
import hmac
import http.client
import json
import os
import re
import secrets
import shutil
import ssl
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

PORT = 8000
CODE = re.compile(r"[a-z2-7]{32}")  # 80 bits of certificate, 80 of password


def config_dir() -> Path:
    return Path(os.environ.get("F0CRAFT_CONFIG", "~/.config/f0craft")).expanduser()


def data_dir() -> Path:
    return Path(os.environ.get("F0CRAFT_DATA", "~/.local/share/f0craft")).expanduser().absolute()


def _b32(b: bytes) -> str:
    return base64.b32encode(b).decode().lower()


def _private(path: Path, text: str) -> None:
    """Written whole or not at all, and readable by its owner only from the start."""
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    tmp = path.with_name(path.name + ".part")
    tmp.unlink(missing_ok=True)
    with os.fdopen(os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as f:
        f.write(text)
    tmp.rename(path)


@dataclass(frozen=True)
class ServerLogin:
    cert: Path  # certificate and key in one file
    password: str

    @property
    def code(self) -> str:
        pem = self.cert.read_text()
        der = ssl.PEM_cert_to_DER_cert(pem[pem.index("-----BEGIN CERTIFICATE"):])
        return _b32(hashlib.sha256(der).digest()[:10]) + self.password


def server_login() -> ServerLogin:
    """This computer's login as a server, made the first time."""
    cert, password = config_dir() / "server.pem", config_dir() / "server-password"
    if not cert.exists():
        pem = subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                              "-nodes", "-days", "36500", "-subj", "/CN=f0craft", "-keyout", "-", "-out", "-"],
                             check=True, capture_output=True, text=True).stdout
        _private(cert, pem)
    if not password.exists():
        _private(password, _b32(secrets.token_bytes(10)))
    if not re.fullmatch(r"[a-z2-7]{16}", p := password.read_text().strip()):
        raise ValueError(f"{password} is damaged: delete it, and a new code is made")
    return ServerLogin(cert, p)


class Away(Exception):
    """The server can't be used now; the message says why."""


@dataclass(frozen=True)
class Connection:
    host: str
    port: int
    code: str

    def open(self) -> http.client.HTTPSConnection:
        """A connection to the server the code was made on, or Away. Nothing is sent before that is sure."""
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        ctx.check_hostname, ctx.verify_mode = False, ssl.CERT_NONE  # checked against the code instead, below
        conn = http.client.HTTPSConnection(self.host, self.port, timeout=3, context=ctx)
        try:
            conn.connect()
            got = _b32(hashlib.sha256(conn.sock.getpeercert(binary_form=True)).digest()[:10])
        except (OSError, http.client.HTTPException) as e:
            conn.close()
            raise Away(f"The server {self.host} isn't answering.") from e
        if not hmac.compare_digest(got, self.code[:16]):
            conn.close()
            raise Away(f"{self.host} isn't the server this computer was connected to. Run ./f0craft connect again.")
        return conn

    @property
    def headers(self) -> dict[str, str]:
        return {"Authorization": f"Bearer {self.code[16:]}"}


def connection() -> Connection | None:
    """The server this computer's library is on, if it isn't here."""
    try:
        return Connection(**json.loads((config_dir() / "connection.json").read_text()))
    except FileNotFoundError:
        return None


def connect(address: str, code: str) -> Connection:
    host, _, port = address.removeprefix("https://").rstrip("/").partition(":")
    code = re.sub(r"[\s-]", "", code).lower()
    if not host or not (port or "0").isdigit():
        raise ValueError(f"not an address: {address}")
    if not CODE.fullmatch(code):
        raise ValueError("that is not a code. Run ./f0craft code on the server to see it.")
    c = Connection(host, int(port or PORT), code)
    conn = c.open()
    try:
        conn.request("GET", "/api/v1/songs", headers=c.headers)
        status = conn.getresponse().status
    except (OSError, http.client.HTTPException) as e:
        raise Away(f"{host} stopped answering: {e}") from e
    finally:
        conn.close()
    if status != 200:
        raise ValueError("the server didn't accept the code" if status == 401 else f"the server answered {status}")
    shutil.rmtree(data_dir() / "server-cache", ignore_errors=True)  # copies from another server
    _private(config_dir() / "connection.json", json.dumps({"host": c.host, "port": c.port, "code": c.code}))
    return c


def main() -> None:
    cmd, *rest = sys.argv[1:] or [""]
    try:
        if cmd == "code" and not rest:
            print("-".join(re.findall("....", server_login().code)))
        elif cmd == "connect" and len(rest) == 1:
            c = connect(rest[0], getpass.getpass("Code (./f0craft code on the server shows it): ") if sys.stdin.isatty() else sys.stdin.readline())
            print(f"Connected. Start F0Craft again: its library is now the one on {c.host}.\n"
                  f"The library that was on this computer stays in {data_dir()}.")
        elif cmd == "disconnect" and not rest:
            (config_dir() / "connection.json").unlink(missing_ok=True)
            shutil.rmtree(data_dir() / "server-cache", ignore_errors=True)
            print("Start F0Craft again: its library is now the one on this computer.")
        else:
            sys.exit("usage: ./f0craft code | connect HOST[:PORT] | disconnect")
    except (ValueError, OSError, Away, subprocess.CalledProcessError) as e:
        sys.exit(f"f0craft: {e}")


if __name__ == "__main__":
    main()
