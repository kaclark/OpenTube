"""Publish the Centre Place playlist or a complete public channel uploads list."""
import argparse
import json
from pathlib import Path
import re
from urllib.request import Request, urlopen

PLAYLIST = "PLEnqfPnCRxLKqM_A7vmYc9xZ2xZcg-itw"
AUTHOR = "UCWv114UTADTuZBweshlMa1g"
PUBLIC = Path(__file__).resolve().parents[1] / "public"


def collect(origin, playlist, author):
    positions = {}
    count = None
    while count is None or len(positions) < count:
        start = len(positions)
        url = f"{origin}/api/v1/playlists/{playlist}"
        if start:
            url += f"?index={start}"
        request = Request(url, headers={"User-Agent": "OpenTube playlist importer", "Accept": "application/json"})
        with urlopen(request, timeout=30) as response:
            page = json.load(response)
        if (page["playlistId"] != playlist or page["authorId"] != author
                or not page["isListed"] or count not in (None, page["videoCount"])):
            raise ValueError("Playlist changed or is no longer public")
        count = page["videoCount"]
        # Invidious may return overlapping pages, including videos before start.
        for row in page["videos"]:
            index = row["index"]
            if index in positions and row["videoId"] != positions[index]["videoId"]:
                raise ValueError("Playlist order changed during import")
            positions[index] = row
        if len(positions) <= start or set(positions) != set(range(len(positions))) or len(positions) > count:
            raise ValueError("Incomplete playlist page")

    unique = {}
    hidden = 0
    for index in range(count):
        row = positions[index]
        if (not row.get("title", "").strip() or row.get("private") or row.get("isListed") is False
                or row.get("title") in ("[Private video]", "[Deleted video]")):
            hidden += 1
            continue
        # The uploads list identifies the owner even if a collaboration has no byline.
        owner = row.get("authorId") or (author if playlist.startswith("UU") else "")
        if owner != author or not re.fullmatch(r"[\w-]{11}", row["videoId"], re.ASCII):
            raise ValueError(f"Unexpected video at position {index}")
        video = {k: row[k] for k in ("videoId", "title", "lengthSeconds")}
        if not row["lengthSeconds"] and row.get("liveNow"):
            # A playlist snapshot cannot tell whether an event is live at playback time.
            video["publishedText"] = "Live event"
        unique.setdefault(row["videoId"], video)
    print(f"{count} positions, {hidden} hidden, {count - hidden - len(unique)} repeats, {len(unique)} videos")
    return {"playlistId": playlist, "authorId": author, "author": page["author"],
            "title": page["title"], "videos": list(unique.values())}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8881)
    parser.add_argument("--expected", type=int)
    parser.add_argument("--channel", help="Channel ID for its full uploads list")
    parser.add_argument("--slug", help="OpenTube channel slug for the uploads list")
    args = parser.parse_args()
    if args.channel or args.slug:
        if not re.fullmatch(r"UC[A-Za-z0-9_-]{22}", args.channel or ""):
            parser.error("Supply a valid --channel ID")
        if not re.fullmatch(r"[a-z0-9-]+", args.slug or "") or args.slug == "centre-place-lectures":
            parser.error("Supply a unique --slug")
        if not args.expected:
            parser.error("Supply the expected number of public uploads via --expected")
        author = args.channel
        playlist = "UU" + author[2:]
        dest = PUBLIC / (args.slug + ".json")
        if dest.exists() and json.loads(dest.read_text())["authorId"] != author:
            parser.error("That slug is already in use by another channel")
    else:
        author, playlist = AUTHOR, PLAYLIST
        dest = PUBLIC / "centre-place-lectures.json"
        if args.expected is None:
            args.expected = 282
    with urlopen(f"http://127.0.0.1:{args.port}/config", timeout=5) as config:
        origin = json.load(config)["invidious"]
    if not origin.startswith("https://"):
        parser.error("Configure an HTTPS Invidious instance first")
    catalog = collect(origin, playlist, author)
    if not catalog["videos"] or len(catalog["videos"]) != args.expected:
        parser.error("Unexpected count. Check the playlist before changing --expected.")
    tmp = dest.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    tmp.replace(dest)
