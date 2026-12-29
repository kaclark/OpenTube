"""Exercise the compiled server with temporary instance settings and no network beyond loopback."""

import json
import os
import socket
import subprocess
import tempfile
import time
from http.client import HTTPConnection
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def check(directory, expected, override=None, invidious="", iv_override=None):
    env = os.environ.copy()
    env.pop("PEERTUBE_URL", None)
    env.pop("INVIDIOUS_URL", None)
    if iv_override is not None:
        env["INVIDIOUS_URL"] = iv_override
    if override is not None:
        env["PEERTUBE_URL"] = override
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    args = [ROOT / "opentube", f"127.0.0.1:{port}"]
    with subprocess.Popen(args, cwd=directory, env=env, stderr=subprocess.PIPE) as server:
        try:
            if expected is None:
                assert server.wait(timeout=3) == 1
                assert b"PEERTUBE_URL" in server.stderr.read()
                return
            client = HTTPConnection("127.0.0.1", port, timeout=3)
            for _ in range(100):
                try:
                    client.connect()
                    break
                except ConnectionRefusedError:
                    time.sleep(0.02)
            client.request("GET", "/config")
            response = client.getresponse()
            assert response.status == 200
            assert response.getheader("cache-control") == "no-store"
            assert json.load(response) == {"peertube": expected, "invidious": invidious}
            client.request("GET", "/subscriptions")
            response = client.getresponse()
            assert response.getheader("cache-control") == "no-store"
            assert json.load(response) == []
            for name in ("/.env", "/.invidious-feed.json", "/private/.invidious-feed.json"):
                client.request("GET", name)
                response = client.getresponse()
                assert response.status == 404
                response.read()
            client.close()
        finally:
            server.terminate()


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "public").mkdir()
    (root / "private").mkdir()
    (root / "private" / ".invidious-feed.json").write_text("{}")
    (root / ".env.example").write_text("PEERTUBE_URL=https://example.org\n")
    check(root, None)  # The template must never supply a live endpoint.
    check(root, "https://example.org", override="https://example.org")
    (root / ".env").write_text(
        'UNRELATED=hidden\nPEERTUBE_URL = "https://Video.example.org:9443/api/v1/" # instance\n'
    )
    check(root, "https://video.example.org:9443")
    check(root, "http://localhost:9000", "http://localhost:9000/")
    with (root / ".env").open("a") as env:
        env.write('INVIDIOUS_URL="https://Video.example.org/api/v1"\n')
    check(root, "https://video.example.org:9443", invidious="https://video.example.org")
    check(root, "https://video.example.org:9443", invidious="https://second.test", iv_override="https://second.test/")
    check(root, "https://video.example.org:9443", iv_override="")
    check(root, "https://video.example.org:9443", iv_override="https://user:pass@example.org")
    for bad in ["", "https://user:pass@example.org", "https://example.org/?token=secret", "no-scheme"]:
        check(root, None, bad)
print("Instance configuration checks passed.")
