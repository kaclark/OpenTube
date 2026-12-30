"""Provision the single local OpenTube admin and manage worker sessions."""
import getpass
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import secrets
import stat
import sys
import tempfile
import threading
import time

ACCOUNT = Path(__file__).resolve().parents[1] / ".opentube-admin.json"
USERNAME = re.compile(r"[a-zA-Z0-9_.-]{1,64}")
LIFETIME = 12 * 3600


def derive(password, salt):
    return hashlib.scrypt(password.encode(), salt=salt, n=2**17, r=8, p=1,
                          dklen=32, maxmem=256 * 1024 * 1024)


def create(username, password, path=ACCOUNT):
    if not USERNAME.fullmatch(username) or not 1 <= len(password) <= 256:
        raise ValueError("Invalid username or password length")
    salt = secrets.token_bytes(16)
    record = {"username": username, "role": "admin", "salt": salt.hex(),
              "scrypt": derive(password, salt).hex()}
    with tempfile.NamedTemporaryFile("w", dir=path.parent, prefix=".opentube-admin-", delete=False) as f:
        json.dump(record, f)
    os.replace(f.name, path)


class Admin:
    def __init__(self, path=ACCOUNT):
        info = path.lstat()
        if not stat.S_ISREG(info.st_mode) or info.st_mode & 0o077 or info.st_uid != os.geteuid():
            raise PermissionError("Admin file must be private to the worker user")
        record = json.loads(path.read_text())
        self.username = record["username"]
        if record["role"] != "admin" or not USERNAME.fullmatch(self.username):
            raise ValueError("Invalid local admin")
        self.salt = bytes.fromhex(record["salt"])
        self.digest = bytes.fromhex(record["scrypt"])
        self.sessions = {}
        self.failures = []
        self.lock = threading.Lock()
        self.login_lock = threading.Lock()

    def login(self, data):
        if not isinstance(data, dict):
            return 400, {}
        username, password = data.get("username"), data.get("password")
        if not isinstance(username, str) or not isinstance(password, str) or not 1 <= len(password) <= 256:
            return 400, {}
        # Bound memory and failed attempts across all clients of the single account.
        if not self.login_lock.acquire(blocking=False):
            return 429, {}
        try:
            now = time.monotonic()
            self.failures = [t for t in self.failures if t > now - 60]
            if len(self.failures) >= 5:
                return 429, {}
            if not hmac.compare_digest(derive(password, self.salt), self.digest) or username != self.username:
                self.failures.append(now)
                return 401, {}
            self.failures.clear()
            token = secrets.token_hex(32)
            with self.lock:
                if len(self.sessions) >= 16:
                    del self.sessions[next(iter(self.sessions))]
                self.sessions[token] = now + LIFETIME
            return 200, token.encode("ascii")
        finally:
            self.login_lock.release()

    def valid(self, token):
        with self.lock:
            if self.sessions.get(token, 0) > time.monotonic():
                return True
            self.sessions.pop(token, None)
            return False

    def logout(self, token):
        with self.lock:
            self.sessions.pop(token, None)


if __name__ == "__main__":
    if len(sys.argv) != 2 or not USERNAME.fullmatch(sys.argv[1]):
        raise SystemExit("Usage: python3 scripts/admin.py USERNAME")
    password = getpass.getpass("New OpenTube admin password: ")
    if not password or password != getpass.getpass("Confirm password: "):
        raise SystemExit("Passwords must match and be nonempty.")
    create(sys.argv[1], password)
    print("Saved the local admin. Restart the import worker to apply changes.")
