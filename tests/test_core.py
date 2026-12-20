import hashlib,json,pathlib,subprocess,sys,tempfile
exe=sys.argv[1]
with tempfile.TemporaryDirectory() as t:
    p=pathlib.Path(t); root=p/'store'; f=p/'fixture.pkg'; f.write_bytes(b'\x7fCNT'+b'TEST ONLY - NOT INSTALLABLE')
    row=dict(id='test-1',title='Test fixture',version='01.00',min_fw='5.05',license='test fixture only',kind='local',uri=str(f),size=f.stat().st_size,sha256=hashlib.sha256(f.read_bytes()).hexdigest())
    def run(*a,ok=True):
        r=subprocess.run([exe,str(root),*a],capture_output=True,text=True)
        assert (r.returncode==0)==ok,(a,r.stdout,r.stderr)
        return r.stdout
    def imp(*rows,ok=True):
        c=p/'catalog.json';c.write_text(json.dumps(dict(schema=1,items=rows)));return run('import',str(c),ok=ok)
    imp(row); assert 'Test fixture' in run('list','fixture');assert not run('list','missing')
    run('enqueue','test-1','4.00',ok=False);run('enqueue','test-1','12.02');run('enqueue','test-1','12.02',ok=False)
    imp(dict(row,title='changed'),ok=False);assert 'Test fixture' in run('list')
    run('fetch','test-1');assert '\tverified\t' in run('queue');assert (root/'packages/test-1.pkg').read_bytes()==f.read_bytes()
    run('fetch','test-1',ok=False)
    imp(dict(row,id='bad-hash',sha256='0'*64));run('enqueue','bad-hash','12.02');run('fetch','bad-hash',ok=False);assert 'SHA-256 mismatch' in run('queue');assert not (root/'packages/bad-hash.pkg').exists()
    imp(dict(row,id='fresh'),dict(row,id='../escape'),ok=False);assert 'fresh' not in run('list')
    g=p/'bad.pkg';g.write_bytes(b'NOPE');imp(dict(row,id='bad-header',uri=str(g),size=4,sha256=hashlib.sha256(g.read_bytes()).hexdigest()));run('enqueue','bad-header','12.02');run('fetch','bad-header',ok=False);assert 'not a PS4 PKG' in run('queue')
    run('remove','bad-hash');assert 'bad-hash' not in run('queue')
    # Removing a queue item leaves its complete package available offline.
    cached=root/'packages/test-1.pkg'
    run('remove','test-1')
    f.unlink()
    run('enqueue','test-1','12.02');run('fetch','test-1')
    assert 'test-1\tverified' in run('queue')
    run('remove','test-1')
    damaged=cached.read_bytes()[:-1]+b'!'
    cached.write_bytes(damaged)
    run('enqueue','test-1','12.02');run('fetch','test-1',ok=False)
    assert 'test-1\tfailed' in run('queue') and cached.read_bytes()==damaged
    print('PASS: import, search, firmware check, duplicate queue, immutable queued entry, local fetch, hash/header validation, transaction rollback, queue removal')
