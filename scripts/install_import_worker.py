"""Install the optional import worker under the current user's systemd manager."""
from pathlib import Path
import shutil
import subprocess

root = Path(__file__).resolve().parents[1]
if not (root / ".env").is_file() or not (root / "private").is_dir():
    raise SystemExit("Create .env and private/ before installing the import worker.")
paths = []
for tool in ["yt-dlp", "node", "ffmpeg", "ffprobe", "jq", "curl"]:
    exe = shutil.which(tool)
    if not exe:
        raise SystemExit(f"Missing {tool}")
    paths.append(str(Path(exe).parent))
paths.extend(["/usr/bin", "/bin"])
unit = Path.home() / ".config/systemd/user/opentube-imports.service"
unit.parent.mkdir(parents=True, exist_ok=True)
unit.write_text(f"""[Unit]
Description=OpenTube owner-only PeerTube imports

[Service]
WorkingDirectory={root}
EnvironmentFile={root}/.env
Environment="PATH={':'.join(dict.fromkeys(paths))}"
ExecStart=/usr/bin/python3 -B scripts/import_worker.py
Restart=on-failure
RestartSec=5
NoNewPrivileges=yes
UMask=0077
Nice=10
KillMode=control-group

[Install]
WantedBy=default.target
""")
for action in (["daemon-reload"], ["enable", unit.name], ["restart", unit.name]):
    subprocess.run(["systemctl", "--user", *action], check=True)
