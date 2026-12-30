"""Local integration test. Use generated media and a temporary OpenTube admin and a fake uploader."""
import http.client
import http.server
import json
import os
from pathlib import Path
import socket
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import video_import
import import_worker
import admin

ORIGIN = "https://app.example.com"
VIDEO = "abc12345678"


class Local(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        if self.path == "/sample.mp4":
            data = sample.read_bytes()
            kind = "video/mp4"
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


cookie = ""
credentials = json.dumps({"username": "owner", "password": "sample"})


def call(body, origin=ORIGIN, path="/imports", extra=None):
    global cookie
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=8)
    headers = {"Origin": origin, "Cookie": cookie}
    headers.update(extra or {})
    conn.request("POST", path, body, headers)
    response = conn.getresponse()
    assert response.getheader("Cache-Control") == "no-store"
    result = response.status, json.load(response)
    if path == "/auth/login" and response.status == 200:
        assert result[1] == {}
        value = response.getheader("Set-Cookie")
        assert all(part in value for part in ["Path=/", "Secure", "HttpOnly", "SameSite=Strict", "Max-Age=43200"])
        cookie = value.split(";")[0]
        assert cookie.startswith("__Host-opentube=")
        assert len(cookie.split("=")[1]) == 64
    if path == "/auth/logout" and response.status == 200:
        assert "Max-Age=0" in response.getheader("Set-Cookie")
    conn.close()
    return result


def wait_finished():
    for _ in range(150):
        status, result = call("status")
        assert status == 200
        if result["state"] not in import_worker.ACTIVE:
            return result
        time.sleep(0.1)
    raise TimeoutError("worker did not finish")


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    (root / "private").mkdir()
    (root / "public").mkdir()
    media = root / "videos"
    media.mkdir()
    sample = root / "sample.mp4"
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "color=size=160x90:duration=1",
                    "-f", "lavfi", "-i", "sine=duration=1", "-c:v", "libx264", "-c:a", "aac", sample], check=True)
    helper = media / "upload-video"
    helper.write_text("""#!/bin/sh
set -eu
test "$1" = public
test -s "$2"
test -n "$3"
echo upload >> "$(dirname "$0")/calls"
echo https://peer.example.com/w/abcdefghijk
""")
    helper.chmod(0o700)
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Local) as peer, \
            socketserver.ThreadingUnixStreamServer(str(root / "private/import.sock"), import_worker.Handler) as bridge:
        os.environ.update(PEERTUBE_URL="https://peer.example.com", OPENTUBE_ORIGIN=ORIGIN,
                          INVIDIOUS_URL="", IMPORT_DIRECTORY=str(media), IMPORT_MOUNT=str(root))
        account = root / "account"
        admin.create("owner", "sample", account)
        assert account.stat().st_mode & 0o777 == 0o600
        assert "sample" not in account.read_text()
        bridge.worker = import_worker.Worker(account)
        for server in [peer, bridge]:
            threading.Thread(target=server.serve_forever, daemon=True).start()
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]

        original = video_import.run
        def local_media(args, timeout):
            if args[0] == "yt-dlp":
                assert args[-1] == "https://www.youtube.com/watch?v=" + VIDEO
                args[-1] = f"http://127.0.0.1:{peer.server_port}/sample.mp4"
            return original(args, timeout)

        with patch.object(Path, "is_mount", lambda path: path == root), \
                patch.object(video_import, "run", local_media), \
                subprocess.Popen([ROOT / "opentube", f"127.0.0.1:{port}"], cwd=root) as app:
            try:
                for _ in range(100):
                    try:
                        if call("session")[0] == 200:
                            break
                    except ConnectionRefusedError:
                        time.sleep(.05)
                assert call("session") == (200, {"state": "guest"})
                assert call(VIDEO, extra={"Authorization": "Bearer owner"})[0] == 401
                assert call(VIDEO, extra={"Cookie": "__Host-opentube=" + "a"*64})[0] == 401
                assert call(credentials, "https://other.example.com", "/auth/login")[0] == 403
                assert call("invalid", path="/auth/login")[0] == 400
                assert call(credentials.replace("owner", "guest"), path="/auth/login")[0] == 401
                assert call(credentials.replace("sample", "wrong"), path="/auth/login")[0] == 401
                assert call(credentials, path="/auth/login")[0] == 200
                assert call("session") == (200, {"username": "owner", "state": "idle"})
                assert call(VIDEO, origin="https://another.example.com")[0] == 403
                assert call("../badinput")[0] == 400
                assert call("https://example.com/")[0] == 400
                assert call("status")[1]["state"] == "idle"
                assert call(VIDEO)[0] == 202
                assert call("abc12345679")[0] == 409
                result = wait_finished()
                assert result["state"] == "published", result
                assert video_import.inspect_media(media / (VIDEO + ".mp4"))
                assert call(VIDEO)[0] == 202
                assert wait_finished()["state"] == "published"
                assert (media / "calls").read_text() == "upload\n"
                assert call("logout", path="/auth/logout")[0] == 200
                assert call(VIDEO)[0] == 401  # Even with the previous cookie.
                assert call(credentials, path="/auth/login")[0] == 200
                with patch("admin.time.monotonic", return_value=time.monotonic() + admin.LIFETIME + 1):
                    assert call(VIDEO)[0] == 401
                for _ in range(5):
                    assert call(credentials.replace("sample", "bad"), path="/auth/login")[0] == 401
                assert call(credentials, path="/auth/login")[0] == 429
                print("Local admin authorization, logout, expiry, throttling, real yt-dlp, MP4 verification and duplicate protection passed.")
            finally:
                app.terminate()
