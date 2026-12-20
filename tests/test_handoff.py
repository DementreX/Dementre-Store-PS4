"""Use only synthetic test data. No PS4 system calls or real installs."""
import hashlib,json,pathlib,subprocess,sys,tempfile
with tempfile.TemporaryDirectory() as t:
    root=pathlib.Path(t)
    resources=root/'resources'
    resources.mkdir()
    def run(*cmd,ok=True):
        p=subprocess.run([sys.argv[1],root,*cmd],capture_output=True)
        assert (p.returncode==0)==ok,(cmd,p.stderr)
    def openssl(*cmd):
        subprocess.run(["openssl",*cmd],check=True)
    file=root/'demo.pkg'
    b=bytearray(4096)
    b[:4]=b'\x7fCNT'
    b[64:80]=b'IV0000-OTYR00001'
    file.write_bytes(b)
    item=dict(id="OTYR00001",title="Fixture",version="0.01",min_fw="12.00",license="test",kind="local",uri=str(file),sha256=hashlib.sha256(b).hexdigest(),size=len(b))
    catalog=resources/'homebrew.json'
    catalog.write_text(json.dumps(dict(schema=1,items=[item])))
    key=root/'test.pem'
    openssl('genpkey','-algorithm','ED25519','-out',key)
    openssl('pkey','-in',key,'-pubout','-out',resources/'homebrew.pem')
    openssl('pkeyutl','-sign','-inkey',key,'-rawin','-in',catalog,'-out',resources/'homebrew.sig')
    run("import",catalog)
    run("enqueue","OTYR00001","12.00")
    run("fetch","OTYR00001")
    export=("export-pkg","OTYR00001","12.00")
    run(*export,ok=False)
    import sqlite3
    with sqlite3.connect(root/'store.db') as d:d.execute("UPDATE items SET catalog_origin='builtin'")
    run("export-pkg","OTYR00001","11.00",ok=False)
    run(*export)
    dest=root/'pkg/OTYR00001.pkg'
    assert dest.read_bytes()==b
    dest.write_bytes(b"keep")
    run(*export,ok=False)
    assert dest.read_bytes()==b"keep"
    dest.unlink()
    catalog.write_bytes(catalog.read_bytes()+b" ")
    run(*export,ok=False)
    assert not dest.exists()
    conf=root/"sources.json"
    def sign_sources(rev, projects):
        conf.write_text(json.dumps({"scope":"Dementre-Store-PS4/metadata-sources/v1","revision":rev,
             "projects":[dict(repository=x) for x in projects]}))
        openssl("pkeyutl","-sign","-inkey",key,"-rawin","-in",conf,"-out",root/"sources.sig")
    sign_sources(1,["example/demo"])
    run("source-config")
    run("source-config",ok=False)
    sign_sources(2,["example/other","bad/../url"])
    run("source-config",ok=False)
    with sqlite3.connect(root/"store.db") as d:
        assert d.execute("select name,enabled from sources").fetchall()==[("example.demo",0)]
    sign_sources(2,["example/other"])
    conf.write_bytes(conf.read_bytes()+b" ")
    run("source-config",ok=False)
    sign_sources(2,["example/other"])
    run("source-config")
    sign_sources(1,["example/demo"])
    run("source-config",ok=False)
