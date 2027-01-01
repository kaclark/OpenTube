"""Check refresh timing and cache invalidation with synthetic data and a loopback listener."""
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
VIDEOS = [{"videoId": "sample12345", "author": "Test", "title": "Cached video"}]
DAY = 86400


def read_feed():
    conn = HTTPConnection("127.0.0.1", port, timeout=3)
    conn.request("GET", "/subscriptions")
    response = conn.getresponse()
    assert response.status == 200
    result = json.load(response)
    conn.close()
    return result


def check(age, visible, refresh, source=None):
    cache.write_text(json.dumps({"source": source or key, "updated": int(time.time()) - age,
                                 "videos": VIDEOS}))
    cache.chmod(0o600)
    with subprocess.Popen([ROOT / "opentube", f"127.0.0.1:{port}"], cwd=root, env=env,
                          stderr=subprocess.DEVNULL) as app:
        try:
            for _ in range(100):
                try:
                    read_feed()
                    break
                except ConnectionRefusedError:
                    time.sleep(.02)
            # An expired snapshot should trigger an attempted refresh. Close
            # before TLS to simulate an outage without ever sending a token.
            upstream.settimeout(2 if refresh else .4)
            try:
                client, _ = upstream.accept()
                client.close()
                assert refresh, "unexpected upstream request for a fresh snapshot"
            except socket.timeout:
                assert not refresh, "missing refresh after 72 hours"
            assert read_feed() == (VIDEOS if visible else [])
            credential.unlink()
            assert read_feed() == []
        finally:
            app.terminate()


with tempfile.TemporaryDirectory() as tmp, socket.socket() as upstream:
    root = Path(tmp)
    for name in ("public", "private", "feed-cache"):
        (root / name).mkdir()
    credential = root / "private/.invidious-feed.json"
    cache = root / "feed-cache/videos.json"
    upstream.bind(("127.0.0.1", 0))
    upstream.listen()
    origin = f"https://127.0.0.1:{upstream.getsockname()[1]}"
    env = dict(os.environ, PEERTUBE_URL="https://peer.example.org", INVIDIOUS_URL=origin, OPENTUBE_ORIGIN="")
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    for args in [(3 * DAY - 60, True, False), (3 * DAY + 60, True, True),
                 (7 * DAY + 60, False, True), (60, False, True, "other-account")]:
        credential.write_text(json.dumps({"origin": origin, "token": {
            "session": "fixture", "signature": "example", "scopes": ["GET:feed"]}}))
        credential.chmod(0o600)
        info = credential.stat()
        sec, nanos = divmod(info.st_mtime_ns, 10**9)
        key = f"{origin}/{info.st_ino}-{sec}-{nanos}"
        check(*args)
print("72-hour cache, outage fallback, expiry and disconnection passed.")
