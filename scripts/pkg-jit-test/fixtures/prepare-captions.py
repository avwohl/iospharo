"""Prepare public captions for the offline YouTube test."""

import base64
import json
from pathlib import Path
import subprocess
import sys


def prepare(directory):
    episode = "jrP7buPo2yA"
    url = f"https://www.youtube.com/watch?v={episode}"
    directory.mkdir(exist_ok=True, parents=True)
    captions = directory / f"{episode}.en-orig.vtt"
    if not captions.is_file():
        subprocess.run(
            ["yt-dlp", "--ignore-config", "--skip-download", "--write-auto-subs",
             "--sub-langs", "en-orig", "--sub-format", "vtt",
             "-o", "%(id)s.%(ext)s", url],
            cwd=directory, check=True, timeout=90,
        )
    data = captions.read_bytes()
    if not data.startswith(b"WEBVTT") or b"-->" not in data:
        raise ValueError("The file has no WebVTT cues")
    # Let yt-dlp select the language and write the file inside each test directory.
    subtitle = {"ext": "vtt", "url": "data:text/vtt;base64," + base64.b64encode(data).decode()}
    info = {"id": episode, "title": episode, "url": url,
            "automatic_captions": {"en-orig": [subtitle]}}
    (directory / "captions.json").write_text(json.dumps(info), encoding="utf-8")


if __name__ == "__main__":
    prepare(Path(sys.argv[1]))
