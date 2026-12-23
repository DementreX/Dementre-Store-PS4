import hashlib, json, pathlib, subprocess, sys, tempfile
exe=sys.argv[1]
with tempfile.TemporaryDirectory() as t:
    p=pathlib.Path(t); root=p/'store'; root.mkdir()
    key=p/'private.pem'; pub=root/'update-trust.pem'
    subprocess.run(['openssl','genpkey','-algorithm','ED25519','-out',str(key)],check=True)
    subprocess.run(['openssl','pkey','-in',str(key),'-pubout','-out',str(pub)],check=True)
    manifest=p/'update.json'; sig=p/'update.sig'
    current=subprocess.check_output([exe,'--version'],text=True).strip().split()[-1]
    major,minor,patch=map(int,current.split('.'))
    newer=f'{major}.{minor+1}.0'; later=f'{major}.{minor+2}.0'
    data=dict(schema=1,app='Dementre-Store-PS4',platform='ps4',version=newer,min_fw='5.05',filename='Dementre-Store-PS4.pkg',size=8192,sha256='a'*64)
    def sign(d):
        manifest.write_text(json.dumps(d),encoding='utf-8')
        subprocess.run(['openssl','pkeyutl','-sign','-inkey',str(key),'-rawin','-in',str(manifest),'-out',str(sig)],check=True)
    def run(*a,ok=True):
        r=subprocess.run([exe,str(root),*a],capture_output=True,text=True)
        assert (r.returncode==0)==ok,(a,r.stdout,r.stderr)
        return r.stdout+r.stderr
    def verify(tag='v'+newer,fw='12.02',ok=True):
        return run('update-verify',tag,fw,str(manifest),str(sig),ok=ok)
    sign(data);assert 'Verified manifest' in verify()
    manifest.write_bytes(manifest.read_bytes()+b' ');assert 'signature invalid' in verify(ok=False)
    sign(data);assert 'firmware incompatible' in verify(fw='4.00',ok=False)
    assert 'version mismatch' in verify(tag='v'+later,ok=False)
    assert 'not newer' in verify(tag='v'+current,ok=False)
    for k,v in [('app','Other'),('platform','linux'),('filename','../bad.pkg'),('sha256','x'*64),('size',1),('size',2**40),('schema',2)]:
        sign(dict(data,**{k:v}));verify(ok=False)
    sign(data);sig.write_bytes(b'0'*64);verify(ok=False)
    pkg=p/'Dementre-Store-PS4.pkg';payload=b'\x7fCNT'+b'A'*60+b'IV0000-DMTR00700_00-DEMENTRESTORE000'+b'A'*8092;pkg.write_bytes(payload)
    sign(dict(data,sha256=hashlib.sha256(payload).hexdigest()))
    assert 'Verified package' in run('update-verify','v'+newer,'12.02',str(manifest),str(sig),str(pkg))
    pkg.write_bytes(payload[:-1]+b'B')
    assert 'SHA-256 mismatch' in run('update-verify','v'+newer,'12.02',str(manifest),str(sig),str(pkg),ok=False)
    pkg.write_bytes(payload[:-1])
    assert 'size mismatch' in run('update-verify','v'+newer,'12.02',str(manifest),str(sig),str(pkg),ok=False)
    wrong=b'BAD!'+payload[4:];pkg.write_bytes(wrong);sign(dict(data,sha256=hashlib.sha256(wrong).hexdigest()))
    assert 'Not a PS4 PKG' in run('update-verify','v'+newer,'12.02',str(manifest),str(sig),str(pkg),ok=False)
    pkg.write_bytes(payload)
    out=p/'release-metadata'
    script=pathlib.Path(__file__).resolve().parents[1]/'tools'/'sign_update.py'
    signing=[sys.executable,script,'--pkg',pkg,'--version',newer,'--min-fw','5.05']
    draft=p/'draft'
    subprocess.run(signing+['--prepare-only','--out',draft],check=True)
    assert not (draft/'dementre-update.sig').exists()
    subprocess.run(signing+['--key',key,'--trust',pub,'--out',out],check=True)
    assert (draft/'dementre-update.json').read_bytes()==(out/'dementre-update.json').read_bytes()
    detached=['--signature',out/'dementre-update.sig']
    verified=p/'offline'
    subprocess.run(signing+detached+['--trust',pub,'--out',verified],check=True)
    for name in ['dementre-update.json','dementre-update.sig']:
        assert (verified/name).read_bytes()==(out/name).read_bytes()
    for args in [detached, ['--key',key], detached+['--trust',pub,'--changes','changed']]:
        bad=p/'rejected'
        assert subprocess.run(signing+args+['--out',bad],capture_output=True).returncode
        assert not list(bad.glob('dementre-update.*'))
    assert 'Verified package' in run('update-verify','v'+newer,'12.02',str(out/'dementre-update.json'),str(out/'dementre-update.sig'),str(pkg))
    wrong=payload.replace(b'DMTR00700',b'DMTR00600')
    pkg.write_bytes(wrong)
    sign(dict(data,sha256=hashlib.sha256(wrong).hexdigest()))
    assert 'Content ID' in run('update-verify','v'+newer,'12.02',manifest,sig,pkg,ok=False)
    tag='v'+newer
    staged=root/'updates'/tag
    staged.mkdir(parents=True)
    (root/'updates.highest').write_text(tag)
    for name in ['dementre-update.json','dementre-update.sig']:
        (staged/name).write_bytes((out/name).read_bytes())
    (staged/pkg.name).write_bytes(wrong)
    run("update-export","12.02",ok=False)
    (staged/pkg.name).write_bytes(payload)
    cache=root/'updates.checked'
    metadata=(out/'dementre-update.json').read_bytes()
    signature=(out/'dementre-update.sig').read_bytes()
    cache.write_bytes(signature+metadata)
    run("update-stage","12.02")
    run("update-stage","4.00",ok=False)
    cache.write_bytes(bytes(64)+metadata)
    assert 'signature invalid' in run("update-stage","12.02",ok=False)
    run("update-export","4.00",ok=False)
    run("update-export","12.02")
    copied=root/'pkg'/f'Dementre-Store-PS4-{tag}.pkg'
    assert copied.read_bytes()==payload
    copied.write_bytes(b'preserve')
    run("update-export","12.02",ok=False)
    assert copied.read_bytes()==b'preserve'
    (root/'updates.highest').write_text('../../outside')
    run("update-export","12.02",ok=False)
    sign(dict(data,version=newer+'-alpha.1',channel='beta'));verify(tag='v'+newer+'-alpha.1',ok=False)
    sign(dict(data,version=newer+'-alpha.1',channel='alpha'));verify(tag='v'+newer+'-alpha.1')
    for ch in ['alpha','beta','stable']:
        run('update-channel')
        assert (root/'updates.channel').read_text()==ch
    sign(data);pub.unlink();assert 'trust' in run('update-check','12.02',ok=False)
    run('update-toggle');assert (root/'updates.enabled').exists()
    run('update-toggle');assert not (root/'updates.enabled').exists()
    run('update-auto-download');assert (root/'updates.auto-download').exists()
    run('update-auto-download');assert not (root/'updates.auto-download').exists()
    print('PASS: package size, header, hash, release signing tool, auto-download toggle, update signature, version, firmware, platform, filename, size, hash syntax, missing key, opt-out')
