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

    run("restore-db",success=False)
    assert db.read_bytes()==before
    backup=root/"store.db.bak"
    backup.write_bytes(image)
    db.write_bytes(b"damaged")
    (root/"store.db-journal").write_bytes(b"journal")
    run("restore-db",success=False)
    assert db.read_bytes()==b"damaged"
    (root/"store.db-journal").unlink()
    run("restore-db")
    assert b"good" in run("sources")
    assert (root/"store.db.before-restore.1").read_bytes()==b"damaged"
    assert db.read_bytes()==image==backup.read_bytes()
    backup.write_bytes(b"not a database")
    run("restore-db",success=False)
    assert db.read_bytes()==image
    with sqlite3.connect(db) as d:
        assert d.execute("pragma user_version").fetchone()==(4,)
        d.execute("insert into items(id,title,version,fw,license,kind,uri,sha,size) values(?,?,?,?,?,?,?,?,?)",("../outside","t","1","5.05","test","https","https://example.org","x",1))
        d.execute("insert into queue(id,state) values('../outside','downloading')")
    outside=root/"outside.part"
    outside.write_bytes(b"must remain")
    (root/"packages").mkdir(exist_ok=True)
    run("recover",success=False)
    assert outside.read_bytes()==b"must remain"
