"""Cache only missing Love Games poster images for the offline database packer."""
import hashlib
import json
from pathlib import Path
import re
import sys
import time
import urllib.request
from love_games_pages import NoRedirect, ORIGIN

LIMIT = 4 * 1024 * 1024


def collect(index, cache, source=None):
    cache.mkdir(exist_ok=True, parents=True)
    opener = urllib.request.build_opener(NoRedirect)
    count = 0
    with index.open(encoding="utf-8") as rows:
        for line in rows:
            url = json.loads(line).get("cover", "")
            if source:
                from tracker_catalog import COVER
                if not COVER.fullmatch(url) or (source=="ptg")!=url.startswith("https://playtogames.net/"):
                    continue
            elif not url.startswith(ORIGIN) or not re.fullmatch(
                    r"/_ld/[0-9]+/[a-zA-Z0-9_.-]+\.(?:png|jpe?g|webp)", url[len(ORIGIN):], re.I):
                continue
            path = cache / hashlib.sha256(url.encode()).hexdigest()
            if path.exists():
                continue
            time.sleep(0.25)
            req = urllib.request.Request(url, headers={"User-Agent": "DementreStore-Catalog/1.0"})
            try:
                with opener.open(req, timeout=16) as res:
                    data = res.read(LIMIT + 1)
                    if not 0 < len(data) <= LIMIT or res.headers.get_content_type() not in (
                            "image/jpeg", "image/png", "image/webp"):
                        raise ValueError("unexpected image response")
            except (OSError, ValueError) as err:
                if getattr(err, "code", None) in (401, 403, 429):
                    raise
                print(url, str(err), flush=True)
                continue
            path.with_suffix(".tmp").write_bytes(data)
            path.with_suffix(".tmp").replace(path)
            count += 1
            if count % 25 == 0:
                print("Cached", count, flush=True)
    print("New posters", count)


if __name__ == "__main__":
    collect(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3] if len(sys.argv)>3 else None)
