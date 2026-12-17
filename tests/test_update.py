import json, pathlib, subprocess, sys, tempfile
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
    sign(data);pub.unlink();assert 'trust' in run('update-check','12.02',ok=False)
    run('update-toggle');assert (root/'updates.disabled').exists()
    run('update-toggle');assert not (root/'updates.disabled').exists()
    print('PASS: update signature, version, firmware, platform, filename, size, hash syntax, missing key, opt-out')
