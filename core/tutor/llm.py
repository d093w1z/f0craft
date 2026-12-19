"""Local LLM client: Ollama's chat API with a JSON-schema constrained answer.

    F0CRAFT_OLLAMA_URL   (default http://127.0.0.1:11434)
    F0CRAFT_TUTOR_MODEL  (default huihui_ai/qwen3.5-abliterated:9b)
"""

from __future__ import annotations

import json
import os
import urllib.error
import urllib.request

OLLAMA_URL = os.environ.get("F0CRAFT_OLLAMA_URL", "http://127.0.0.1:11434")
MODEL = os.environ.get("F0CRAFT_TUTOR_MODEL", "huihui_ai/qwen3.5-abliterated:9b")


class Unavailable(Exception):
    """No language model to ask; the message says what to do."""


def chat(messages: list[dict], schema: dict, model: str | None = None, timeout: float = 900) -> str:
    body = {"model": model or MODEL, "messages": messages, "stream": False, "format": schema, "think": False,
            "options": {"temperature": 0.3}}
    req = urllib.request.Request(f"{OLLAMA_URL}/api/chat", data=json.dumps(body).encode(),
                                 headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.loads(r.read())["message"]["content"]
    except urllib.error.HTTPError as e:
        if e.code == 404:
            raise Unavailable(f"The tutor's language model is missing. On the computer with Ollama, run: ollama pull {body['model']}") from e
        raise Unavailable(f"The tutor's language model failed: Ollama answered {e.code}.") from e
    except OSError as e:
        raise Unavailable("The tutor needs Ollama, which isn't running or can't be reached from F0Craft's library.") from e
