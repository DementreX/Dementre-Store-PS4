import pathlib, sqlite3, subprocess, sys, tempfile
exe = sys.argv[1]
with tempfile.TemporaryDirectory() as t:
    p = pathlib.Path(t); root = p/'store'; page = p/'page.html'
    def run(*a, ok=True):
        r = subprocess.run([exe, str(root), *a], capture_output=True, text=True)
        assert (r.returncode == 0) == ok, (a, r.stdout, r.stderr)
        return r.stdout
    page.write_text('''<!doctype html><html><head><meta property="og:title" content="Ignore fallback"><script type="application/ld+json">{"@graph":[{"@type":"VideoGame","name":"Open Demo","identifier":"CUSA12345","softwareVersion":"01.02","image":"https://example.org/cover.png","description":"Demo only"}]}</script></head><body><div data-game-title="Second Demo" data-title-id="CUSA54321" data-version="01.00" data-min-fw="12.02" data-cover="javascript:alert(1)"></div><a href="magnet:?xt=ignored">ignored</a></body></html>''')
    assert '2' in run('discover-file', str(page))
    assert 'Open Demo\tCUSA12345\t01.02' in run('discovered', 'Open Demo')
    assert 'Second Demo\tCUSA54321\t01.00\t12.02' in run('discovered')
    with sqlite3.connect(root/'store.db') as d:
        assert d.execute('select cover from discovered where title=?', ('Second Demo',)).fetchone() == ('',)
        assert d.execute('select cover,description from discovered where title=?', ('Open Demo',)).fetchone() == ('https://example.org/cover.png','Demo only')
        assert d.execute('select count(*) from items').fetchone() == (0,)
    assert not run('list')
    run('enqueue','CUSA12345','12.02',ok=False)
    page.write_text('<html><head><meta property="og:title" content="Updated &amp; Demo CUSA12345"></head><body><h1>Fallback</h1></body></html>')
    run('discover-file',str(page)); assert 'Updated & Demo' in run('discovered'); assert 'Second Demo' not in run('discovered')
    page.write_bytes(b'x'*(2*1024*1024+1));run('discover-file',str(page),ok=False);assert 'Updated & Demo' in run('discovered')
    run('discover','http://example.org/',ok=False)
    print('PASS: JSON-LD, marked HTML cards, Open Graph, filtering, local storage, refresh, size limit, HTTPS-only, separation from download catalog')
