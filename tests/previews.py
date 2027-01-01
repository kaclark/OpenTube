"""Exercise public post cards without a browser or external requests."""
from html.parser import HTMLParser
from http.client import HTTPConnection
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import socket
import subprocess
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
UUID = "12345678-1234-1234-1234-123456789abc"
ID = "Ab_456789-0"
TITLE = 'A "title" & </title><script>bad()</script>'
requests = []


class Provider(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        requests.append((self.path, self.headers.get("Authorization"), self.headers.get("Cookie")))
        key = self.path.split("/")[-1]
        if key == UUID:
            data = dict(uuid=key, name=TITLE, privacy={"id": 1}, channel={"displayName": "Sample"},
                        description="First line.\n  Second line. " + "🌍" * 350,
                        duration=3723, previewPath="/lazy-static/thumbnails/safe.jpg")
        else:
            data = dict(videoId=key, title="A video", author="Alice", lengthSeconds=64,
                        description="An explanation.", private=key == "private1234",
                        isListed=key != "unlisted123", isFamilyFriendly=key != "flagged1234")
        self.send_response(200)
        self.end_headers()
        self.wfile.write(json.dumps(data).encode())


class Head(HTMLParser):
    def __init__(self, html):
        super().__init__()
        self.meta = {}
        self.feed(html)

    def handle_starttag(self, tag, attrs):
        fields = dict(attrs)
        if tag == "meta" and "content" in fields:
            self.meta[fields.get("property") or fields.get("name")] = fields["content"]
        if tag == "link" and fields.get("rel") == "canonical":
            self.meta["canonical"] = fields["href"]


def fetch(path, status=200, method="GET"):
    client = HTTPConnection("127.0.0.1", port, timeout=6)
    client.request(method, path, headers={"Authorization": "Bearer example", "Cookie": "example=session"})
    response = client.getresponse()
    assert response.status == status, (response.status, path)
    data = response.read().decode()
    client.close()
    return data


with ThreadingHTTPServer(("127.0.0.1", 0), Provider) as provider:
    threading.Thread(target=provider.serve_forever, daemon=True).start()
    origin = f"http://127.0.0.1:{provider.server_port}"
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    env = dict(os.environ, PEERTUBE_URL=origin, INVIDIOUS_URL=origin, OPENTUBE_ORIGIN="")
    with subprocess.Popen([ROOT / "opentube", f"127.0.0.1:{port}"], cwd=ROOT, env=env) as app:
        try:
            for _ in range(100):
                try:
                    fetch("/config")
                    break
                except ConnectionRefusedError:
                    time.sleep(.03)
            fetch("/post/bad", 404)
            fetch("/post/iv:abc1234567!", 404)
            fetch("/post/" + UUID, 405, "POST")
            assert not requests
            html = fetch("/post/" + UUID)
            assert "<script>bad()" not in html and 'src="/ot-' in html
            tags = Head(html).meta
            assert tags["og:url"] == tags["canonical"] == f"http://127.0.0.1:{port}/post/{UUID}"
            assert tags["og:title"] == tags["twitter:title"] == TITLE
            assert tags["og:image"] == tags["twitter:image"] == origin + "/lazy-static/thumbnails/safe.jpg"
            assert tags["twitter:card"] == "summary_large_image"
            assert tags["video:duration"] == "3723"
            summary = tags["og:description"]
            assert summary.startswith("Sample · 1:02:03 — First line. Second line. 🌍") and summary.endswith("…")
            assert summary == tags["twitter:description"] == json.loads(fetch("/card/" + UUID))
            assert not fetch("/post/" + UUID, method="HEAD")
            assert requests == [("/api/v1/videos/" + UUID, None, None)]
            tags = Head(fetch("/post/iv:" + ID)).meta
            assert tags["og:description"] == "Alice · 1:04 — An explanation."
            assert tags["og:image"] == origin + "/vi/" + ID + "/maxres.jpg"
            for key in ("private1234", "unlisted123", "flagged1234"):
                assert "An explanation" not in fetch("/post/iv:" + key)
            print("Public post cards, escaping, previews, privacy and cache checks passed.")
        finally:
            app.terminate()
