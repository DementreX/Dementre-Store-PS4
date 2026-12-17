import hashlib,json,pathlib,subprocess,sys,tempfile
exe=sys.argv[1]
with tempfile.TemporaryDirectory() as t:
    p=pathlib.Path(t); root=p/'store'; root.mkdir()
    private=p/'key.pem'; public=root/'catalog-trust.pem'; catalog=p/'catalog.json'; sig=p/'catalog.sig'
    def openssl(*args):
        subprocess.run(['openssl',*map(str,args)],check=True,capture_output=True)
    def run(*a,ok=True):
        r=subprocess.run([exe,str(root),*map(str,a)],capture_output=True,text=True)
        assert (r.returncode==0)==ok,(a,r.stdout,r.stderr)
        return r.stdout
    def sign(): openssl('pkeyutl','-sign','-inkey',private,'-rawin','-in',catalog,'-out',sig)
    openssl('genpkey','-algorithm','ED25519','-out',private)
    openssl('pkey','-in',private,'-pubout','-out',public)
    f=p/'fixture.pkg';f.write_bytes(b'\x7fCNTtest fixture only')
    row=dict(id='signed',title='Signed fixture',version='01.00',min_fw='5.05',license='test fixture',kind='local',uri=str(f),size=f.stat().st_size,sha256=hashlib.sha256(f.read_bytes()).hexdigest())
    catalog.write_text(json.dumps({'schema':1,'items':[row]}));sign()
    run('import-signed',catalog,sig);assert 'Signed fixture' in run('list')
    original=catalog.read_bytes();catalog.write_bytes(original.replace(b'Signed fixture',b'Tampered item'))
    run('import-signed',catalog,sig,ok=False);assert 'Tampered' not in run('list')
    catalog.write_bytes(original+b'junk');sign();run('import-signed',catalog,sig,ok=False)
    catalog.write_bytes(original);sign();sig.write_bytes(b'x'*63);run('import-signed',catalog,sig,ok=False)
    sign();other=p/'other.pem';openssl('genpkey','-algorithm','ED25519','-out',other);openssl('pkey','-in',other,'-pubout','-out',public);run('import-signed',catalog,sig,ok=False)
    run('enqueue','signed','12.02');(root/'packages').mkdir();victim=p/'victim';victim.write_bytes(b'untouched');(root/'packages/signed.part').symlink_to(victim)
    run('fetch','signed',ok=False);assert victim.read_bytes()==b'untouched';assert 'queued' in run('queue');(root/'packages/signed.part').unlink();run('fetch','signed');assert 'verified' in run('queue')
    print('PASS: signed exact bytes, tamper rejection, trailing data, invalid signature, wrong public key, staging symlink rejection')
