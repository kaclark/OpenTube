#!/usr/bin/env python3
"""Local, single-use Invidious consent flow for the public subscription feed."""
import argparse
import http.client
import json
import os
from pathlib import Path
import secrets
import subprocess
import tempfile
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs, quote, unquote, urlencode, urlsplit

ROOT = Path(__file__).resolve().parents[1]
CREDENTIAL = ROOT / "private" / ".invidious-feed.json"


def configured_origin(port):
    client = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    client.request("GET", "/config")
    origin = json.load(client.getresponse())["invidious"]
    client.close()
    url = urlsplit(origin)
    if url.scheme != "https" or not url.hostname or url.username or url.password or origin != "https://" + url.netloc:
        raise SystemExit("Configure an HTTPS INVIDIOUS_URL and start OpenTube first.")
    return origin


def connect(origin, encoded):
    # Invidious versions may encode the token once more inside the query.
    token = json.loads(encoded if encoded.startswith("{") else unquote(encoded))
    if not isinstance(token, dict) or token.get("scopes") != ["GET:feed"]:
        raise ValueError("Invalid permission")
    compact = json.dumps(token, separators=(",", ":"))
    if len(compact) > 2048:
        raise ValueError("Oversized token")
    # Check the token with the exact origin that issued it. Never follow redirects.
    client = http.client.HTTPSConnection(urlsplit(origin).netloc, timeout=12)
    try:
        client.request("GET", "/api/v1/auth/feed?max_results=1&page=1",
                       headers={"Authorization": "Bearer " + quote(compact, safe="")})
        response = client.getresponse()
        if response.status != 200 or not isinstance(json.load(response).get("videos"), list):
            raise ValueError("Feed request failed")
    finally:
        client.close()
    # NamedTemporaryFile creates a private file, then replace it atomically.
    CREDENTIAL.parent.mkdir(mode=0o700, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", dir=CREDENTIAL.parent, prefix=".invidious-feed-", delete=False) as f:
        json.dump({"origin": origin, "token": token}, f, separators=(",", ":"))
    os.replace(f.name, CREDENTIAL)


class Callback(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass  # Never log the callback URL.

    def do_GET(self):
        url = urlsplit(self.path)
        if self.headers.get("Host") != self.server.authority or url.path != self.server.nonce:
            self.send_error(404)
            return
        try:
            encoded = parse_qs(url.query)["token"][0]
            connect(self.server.origin, encoded)
        except Exception:
            message = "No feed connected. Check your Invidious account and try authorization again."
        else:
            message = "Connected. OpenTube will show your subscription videos publicly. You can close this tab."
            self.server.connected = True
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(("<!doctype html><title>OpenTube</title><script>history.replaceState(null,'','/result')</script>"
                          "<body style='font:18px system-ui;background:#050708;color:white;margin:12%'>"
                          "<h1>OpenTube</h1><p>" + message + "</p>").encode())
        self.server.result = message


    def handle_one_request(self):
        self.connection.settimeout(10)
        super().handle_one_request()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8881, help="OpenTube listener port")
    parser.add_argument("--disconnect", action="store_true", help="Stop publishing and remove local authorization")
    args = parser.parse_args()
    if args.disconnect:
        CREDENTIAL.unlink(missing_ok=True)
        (ROOT / "feed-cache" / "videos.json").unlink(missing_ok=True)
        print("Local feed authorization removed. Revoke the token in the Invidious token manager too.")
        return
    origin = configured_origin(args.port)
    with HTTPServer(("127.0.0.1", 0), Callback) as server:
        server.authority = f"127.0.0.1:{server.server_port}"
        server.origin = origin
        server.nonce = "/" + secrets.token_urlsafe(32)
        server.connected = False
        server.result = None
        server.timeout = 1
        callback = "http://" + server.authority + server.nonce
        params = urlencode({"scopes": "GET:feed", "callback_url": callback,
                            "expire": int(time.time()) + 30 * 86400})
        url = origin + "/authorize_token?" + params
        print(f"Authorize GET:feed on {origin} to share subscription videos publicly.", flush=True)
        subprocess.Popen(["xdg-open", url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        deadline = time.monotonic() + 600
        while not server.result and time.monotonic() < deadline:
            server.handle_request()
        if not server.result:
            raise SystemExit("Consent timed out. No changes made.")
        print(server.result, flush=True)
        if not server.connected:
            raise SystemExit(1)


if __name__ == "__main__":
    main()
