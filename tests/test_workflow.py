import fcntl, hashlib, json, pathlib, sqlite3, subprocess, sys, tempfile
exe=sys.argv[1]
with tempfile.TemporaryDirectory() as t:
    p=pathlib.Path(t); root=p/'store'; page=p/'page.html'; missing=p/'missing.html'
    page.write_text('<html><body><div data-game-title="Authorized Demo" data-title-id="CUSA12345"></div></body></html>')
    def run(*a,ok=True):
        r=subprocess.run([exe,str(root),*a],capture_output=True,text=True)
        assert (r.returncode==0)==ok,(a,r.stdout,r.stderr)
        return r.stdout
    run('source-add','demo','file',str(page));run('source-add','missing','file',str(missing));run('source-sync',ok=False)
    assert 'Authorized Demo' in run('discovered'); assert 'cannot open HTML' in run('sources')
    run('source-enable','missing','0');run('source-sync');assert not run('list')
    page.write_text('<html><body><div data-game-title="Updated Demo"></div></body></html>');run('source-sync','demo');assert 'Updated Demo' in run('discovered');assert 'Authorized Demo' not in run('discovered')
    run('source-remove','demo');assert not run('discovered')
    f=p/'fixture.pkg';f.write_bytes(b'\x7fCNTtest fixture not installable')
    row=dict(id='good',title='Test',version='01.00',min_fw='5.05',license='test fixture',kind='local',uri=str(f),size=f.stat().st_size,sha256=hashlib.sha256(f.read_bytes()).hexdigest())
    manifest=p/'catalog.json';manifest.write_text(json.dumps({'schema':1,'items':[row,dict(row,id='bad',sha256='0'*64),dict(row,id='interrupted')]}));run('import',str(manifest))
    for i in ('good','bad','interrupted'):run('enqueue',i,'12.02')
    with sqlite3.connect(root/'store.db') as d:d.execute("UPDATE queue SET state='downloading' WHERE id='interrupted'")
    (root/'packages').mkdir();(root/'packages/interrupted.part').write_bytes(b'partial')
    assert '1' in run('recover');assert not (root/'packages/interrupted.part').exists();run('fetch-all',ok=False);assert 'good\tverified' in run('queue');assert 'bad\tfailed' in run('queue');assert 'interrupted\tfailed' in run('queue')
    run('fetch','interrupted');assert 'interrupted\tverified' in run('queue');assert 'available' in run('storage')
    with open(root/'.lock','r+') as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB);run('queue',ok=False)
    print('PASS: source management, independent sync failure, metadata isolation, queue batch, recovery, storage, writer lock')
