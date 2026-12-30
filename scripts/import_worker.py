"""Private host service for authenticated OpenTube imports. No TCP listener."""
import http.client
from http.server import BaseHTTPRequestHandler
import json
import os
from pathlib import Path
import re
import socketserver
import threading
from urllib.parse import urlsplit

from video_import import VIDEO_ID, ImportErrorState, download, publish

ROOT = Path(__file__).resolve().parents[1]
SOCKET = ROOT / "private" / "import.sock"
ACTIVE = {"checking", "downloading", "verifying", "converting", "publishing"}


class Worker:
    def __init__(self):
        self.origin = os.environ["PEERTUBE_URL"].removesuffix("/").removesuffix("/api/v1")
        self.host = urlsplit(self.origin).netloc
        self.owner = os.environ["IMPORT_OWNER"]
        self.channel = os.environ["IMPORT_CHANNEL"]
        self.port = int(os.environ["IMPORT_PEERTUBE_PORT"])
        self.folder = Path(os.environ["IMPORT_DIRECTORY"])
        self.mount = Path(os.environ["IMPORT_MOUNT"])
        if (not self.owner or not self.channel or not self.origin.startswith("https://")
                or not self.host or not self.folder.is_absolute() or not self.mount.is_absolute()
                or not self.folder.is_relative_to(self.mount) or self.mount == Path("/")):
            raise ValueError("Invalid import settings")
        self.lock = threading.Lock()
        self.status = {"state": "idle"}

    def verify(self, bearer):
        # Always consult the local PeerTube instance. No cookies or proxy
        # forwarding. The browser cannot choose the server, user or channel.
        if not re.fullmatch(r"Bearer [a-zA-Z0-9._~+/=-]{1,4089}", bearer):
            return 401
        client = http.client.HTTPConnection("127.0.0.1", self.port, timeout=4)
        try:
            client.request("GET", "/api/v1/users/me", headers={"Host": self.host, "Authorization": bearer})
            response = client.getresponse()
            if response.status in (401, 403):
                return 401
            if response.status != 200:
                return 503
            user = json.load(response)
        finally:
            client.close()
        channels = user.get("videoChannels") or []
        if (user.get("username") != self.owner or user.get("blocked") or not channels
                or channels[0].get("name") != self.channel):
            return 403
        return 200

    def handle(self, bearer, command):
        if command not in ("session", "status") and not VIDEO_ID.fullmatch(command):
            return 400, {}
        code = self.verify(bearer)
        if code != 200:
            return code, {}
        with self.lock:
            if command in ("session", "status"):
                return 200, self.status
            if self.status["state"] in ACTIVE:
                return (202 if command == self.status["id"] else 409), self.status
            self.status = {"state": "checking", "id": command}
            threading.Thread(target=self.process, args=(command,), daemon=True).start()
            return 202, self.status

    def process(self, video_id):
        def progress(state, **info):
            with self.lock:
                self.status = {"state": state, "id": video_id, **info}

        failure = "unavailable"
        try:
            folder = self.folder
            if (not self.mount.is_mount() or not folder.resolve().is_relative_to(self.mount.resolve())
                    or not os.access(folder / "upload-video", os.X_OK)):
                progress(failure)
                return
            records = folder / ".opentube-imports"
            records.mkdir(mode=0o700, exist_ok=True)
            receipt = records / video_id
            if receipt.exists():
                link = receipt.read_text()
                if re.fullmatch(r"/w/[a-zA-Z0-9_-]{10,64}", link):
                    progress("published", link=link)
                else:
                    progress("check_upload")
                return
            # Respect files created before the importer was installed.
            if any(p.stem == video_id or p.stem.endswith(("-" + video_id, "[" + video_id + "]"))
                   for p in folder.glob("*.mp4")):
                progress("exists")
                return
            progress("downloading")
            failure = "download_failed"
            video, title = download(video_id, folder, progress)
            # An interrupted upload could already exist on PeerTube. Record
            # intent before invoking the non-idempotent uploader exactly once.
            failure = "check_upload"
            receipt.touch(mode=0o600, exist_ok=False)
            progress("publishing")
            link = publish(folder, video, title, self.origin)
            receipt.write_text(link)
            progress("published", link=link)
        except ImportErrorState as exc:
            progress("space" if str(exc) == "space" else failure)
        except Exception:
            # Never send raw exceptions, command lines or credentials to clients.
            progress(failure)


class Handler(BaseHTTPRequestHandler):
    timeout = 6

    def log_message(self, *args):
        pass

    def do_POST(self):
        try:
            n = int(self.headers["Content-Length"])
            if self.path != "/imports" or not 1 <= n <= 11:
                raise ValueError()
            command = self.rfile.read(n).decode("ascii")
            code, state = self.server.worker.handle(self.headers.get("Authorization", ""), command)
        except Exception:
            code, state = 503, {}
        data = json.dumps(state).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


if __name__ == "__main__":
    os.umask(0o077)
    worker = Worker()
    if SOCKET.is_socket():
        SOCKET.unlink()
    with socketserver.ThreadingUnixStreamServer(str(SOCKET), Handler) as server:
        SOCKET.chmod(0o600)
        server.worker = worker
        server.serve_forever()
