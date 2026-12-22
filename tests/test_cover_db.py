"""Validate all offline poster shards using only the packaged data."""
import json
from pathlib import Path
import sqlite3

root = Path(__file__).resolve().parents[1] / "catalog"
expected = {json.loads(line).get("cover", "") for line in
            (root / "ps4-games.jsonl").read_text().splitlines()} - {""}
seen = set()
for i in range(32):
    path = root / "covers" / f"covers{i}.db"
    assert 0 < path.stat().st_size <= 6 * 1024 * 1024
    db = sqlite3.connect(path.as_uri() + "?mode=ro&immutable=1", uri=True)
    assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
    for url, jpeg in db.execute("SELECT url,jpeg FROM covers"):
        key = 0
        for byte in url.encode():
            key = (31 * key + byte) % 32
        assert key == i and url not in seen
        assert jpeg.startswith(b"\xff\xd8") and jpeg.endswith(b"\xff\xd9") and len(jpeg) <= 128*1024
        seen.add(url)
    db.close()
assert expected == seen, (len(expected - seen), len(seen - expected))
print(len(seen), "unique offline covers")
