"""Simulate the Orbis image backend without using any console data."""
import os, pathlib, sqlite3, subprocess, sys, tempfile
with tempfile.TemporaryDirectory() as tmp:
    root = pathlib.Path(tmp)
    db = root/"store.db"
    def run(*cmd, success=True):
        result = subprocess.run([sys.argv[1],str(root),*cmd],capture_output=True,env=dict(os.environ,DEMENTRE_TEST_DB_IMAGE="1"))
        assert (result.returncode==0)==success,(cmd,result.stderr)
        return result.stdout
    run("list")
    run("source-add","good","file","/tmp/demo.html")
    assert b"good" in run("sources")
    image = db.read_bytes()
    assert db.with_suffix(".db.bak").read_bytes()[:16] == b"SQLite format 3\0"
    (root/"store.db-wal").write_bytes(b"untouched")
    run("list",success=False)
    assert db.read_bytes()==image
    (root/"store.db-wal").unlink()
    db.write_bytes(b"damaged")
    run("list",success=False)
    assert db.read_bytes()==b"damaged"
    db.write_bytes(image)
    with sqlite3.connect(db) as d:
        d.execute("pragma user_version=900")
    before=db.read_bytes()
    run("list",success=False)
    assert db.read_bytes()==before
