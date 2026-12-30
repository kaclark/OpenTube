"""One-at-a-time MP4 acquisition and publication using the local upload-video helper."""
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import tempfile
from urllib.parse import urlsplit

VIDEO_ID = re.compile(r"[a-zA-Z0-9_-]{11}")
FORMATS = ("bv[ext=mp4][vcodec^=avc1][height<=1080]+ba[ext=m4a][acodec^=mp4a]"
           "/b[ext=mp4][vcodec^=avc1][acodec^=mp4a][height<=1080]"
           "/bv[height<=1080]+ba/b[height<=?1080]")


class ImportErrorState(Exception):
    pass


def run(args, timeout):
    # No shell, terminal input or forwarded tool output. The uploader manages
    # its own local credentials and must never send them to OpenTube.
    with subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, start_new_session=True) as proc:
        try:
            data, _ = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
            raise ImportErrorState("timeout")
        if proc.returncode:
            raise ImportErrorState("tool_failed")
        return data.decode("utf-8").strip()


def inspect_media(file):
    raw = run(["ffprobe", "-v", "error", "-show_entries",
               "format=format_name,duration:stream=codec_name,codec_type", "-of", "json", str(file)], 60)
    info = json.loads(raw)
    streams = {stream["codec_type"]: stream.get("codec_name") for stream in info["streams"]}
    if not streams.get("video") or not streams.get("audio") or float(info["format"]["duration"]) <= 0:
        raise ImportErrorState("invalid_media")
    return ("mp4" in info["format"]["format_name"].split(",") and
            streams["video"] == "h264" and streams["audio"] == "aac")


def download(video_id, folder, progress):
    if not VIDEO_ID.fullmatch(video_id):
        raise ImportErrorState("invalid_id")
    if shutil.disk_usage(folder).free < 16 * 1024**3:
        raise ImportErrorState("space")
    final = folder / (video_id + ".mp4")
    with tempfile.TemporaryDirectory(dir=folder, prefix=".opentube-") as work:
        # All paths and command options are fixed. Only the validated ID
        # enters the watch URL. Never load playlists, cookies or user configs.
        tmp = Path(work)
        args = ["yt-dlp", "--ignore-config", "--no-playlist", "--no-progress", "--no-simulate",
                "--socket-timeout", "20", "--retries", "3", "--fragment-retries", "3",
                "--max-filesize", "4G", "--match-filter", "live_status !=? is_live & live_status !=? is_upcoming",
                "--js-runtimes", "node", "-t", "mp4", "-f", FORMATS,
                "-o", str(tmp / "source.%(ext)s"), "--print", "after_move:%(title)j",
                "--", "https://www.youtube.com/watch?v=" + video_id]
        title = json.loads(run(args, 5400))
        source = tmp / "source.mp4"
        if not source.is_file() or not isinstance(title, str):
            raise ImportErrorState("invalid_media")
        progress("verifying")
        if not inspect_media(source):
            progress("converting")
            converted = tmp / "converted.mp4"
            run(["ffmpeg", "-nostdin", "-v", "error", "-i", str(source), "-map", "0:v:0", "-map", "0:a:0",
                 "-c:v", "libx264", "-threads", "3", "-pix_fmt", "yuv420p", "-preset", "veryfast",
                 "-crf", "21", "-c:a", "aac", "-b:a", "160k", "-movflags", "+faststart", str(converted)], 10800)
            if not inspect_media(converted):
                raise ImportErrorState("invalid_media")
            source = converted
        if source.stat().st_size > 4 * 1024**3:
            raise ImportErrorState("space")
        # Same filesystem, atomic, and cannot overwrite an existing original.
        os.link(source, final)
        title = " ".join(title.split())[:120] or video_id
        return final, title


def publish(folder, video, title, origin):
    result = run([str(folder / "upload-video"), "public", str(video), title], 3600)
    url = urlsplit(result)
    if (f"{url.scheme}://{url.netloc}" != origin or not re.fullmatch(r"/w/[a-zA-Z0-9_-]{10,64}", url.path)
            or url.query or url.fragment):
        raise ImportErrorState("check_upload")
    return url.path
