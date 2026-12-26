"""Pack cached artwork as bounded, read-only SQLite databases for /app0."""
from pathlib import Path
import concurrent.futures
import hashlib
import json
import sqlite3
import subprocess
import sys

def shard(url):
    h = 0
    for byte in url.encode():
        h = (h * 31 + byte) % 32
    return h

def thumbnail(url):
    key = hashlib.sha256(url.encode()).hexdigest()
    source = cache / key
    target = thumbs / (key + ".jpg")
    if not source.exists():
        return None
    if not target.exists():
        subprocess.run(["magick", "-limit", "memory", "64MiB", "-limit", "disk", "0",
                        str(source)+"[0]", "-thumbnail", "220x276>", "-strip",
                        "-colorspace", "sRGB", "-quality", "81", str(target)],check=True)
    data = target.read_bytes()
    assert data.startswith(b"\xff\xd8") and len(data) < 128*1024
    return url, data

if __name__ == "__main__":
    extend = sys.argv[1:2] == ["--extend"]
    cache, thumbs, output = map(Path, sys.argv[2 if extend else 1:])
    thumbs.mkdir(exist_ok=True)
    output.mkdir(exist_ok=True)
    urls = sorted({json.loads(line).get("cover","") for line in Path("catalog/ps4-games.jsonl").read_text().splitlines()} - {""})
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        records = [r for r in pool.map(thumbnail, urls) if r]
    for i in range(32):
        file = output / f"covers{i}.db"
        db = sqlite3.connect(":memory:")
        if extend and file.exists():
            # Keep unchanged image pages in place across incremental releases.
            db.deserialize(file.read_bytes())
            valid = {url for url in urls if shard(url)==i}
            old = {row[0] for row in db.execute("SELECT url FROM covers")}
            if old - valid:
                raise ValueError("Cover URLs removed. Rebuild without --extend")
        else:
            db.execute("CREATE TABLE covers(url TEXT PRIMARY KEY, jpeg BLOB NOT NULL)")
        db.executemany("INSERT OR IGNORE INTO covers VALUES(?,?)",(r for r in records if shard(r[0])==i))
        db.commit()
        assert db.execute("PRAGMA integrity_check").fetchone()==("ok",)
        data = db.serialize()
        assert len(data) <= 6*1024*1024
        file.write_bytes(data)
        db.close()
    print(len(records), "covers of", len(urls))
