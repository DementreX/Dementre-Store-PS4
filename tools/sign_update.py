#!/usr/bin/env python3
"""Create release metadata for a separately validated PS4 PKG. Does not publish or install."""
import argparse, hashlib, json, pathlib, re, subprocess, tempfile
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--pkg',type=pathlib.Path,required=True)
p.add_argument('--version',required=True)
p.add_argument('--min-fw',required=True)
mode=p.add_mutually_exclusive_group(required=True)
mode.add_argument('--prepare-only',action='store_true',help='Create an unsigned draft for offline signing')
mode.add_argument('--key',type=pathlib.Path,help='Private Ed25519 signing key, kept outside Git')
mode.add_argument('--signature',type=pathlib.Path,help='Verify a detached signature against this package and version')
p.add_argument('--trust',type=pathlib.Path,default=pathlib.Path(__file__).resolve().parents[1]/'ps4'/'update-trust.pem',
               help='Public key embedded in the installed application')
p.add_argument('--out',type=pathlib.Path,required=True)
p.add_argument('--changes',help='Optional signed summary (up to 256 UTF-8 bytes)')
a=p.parse_args()
if a.changes is not None and (not 0<len(a.changes.encode())<=256 or '\0' in a.changes):p.error('invalid summary')
if not re.fullmatch(r'(0|[1-9][0-9]{0,3})\.(0|[1-9][0-9]{0,3})\.(0|[1-9][0-9]{0,3})(?:-(alpha|beta)\.[1-9][0-9]{0,3})?',a.version):p.error('invalid version')
if not re.fullmatch(r'[0-9]{1,2}\.[0-9]{2}',a.min_fw):p.error('invalid firmware')
if a.pkg.name!='Dementre-Store-PS4.pkg' or a.pkg.is_symlink() or not a.pkg.is_file():p.error('expected Dementre-Store-PS4.pkg')
size=a.pkg.stat().st_size
if not 4096<=size<=512*1024*1024:p.error('invalid package size')
content_id='IV0000-DMTR00700_00-DEMENTRESTORE000'
h=hashlib.sha256()
with a.pkg.open('rb') as f:
    if f.read(4)!=b'\x7fCNT':p.error('not a PS4 PKG header')
    f.seek(64)
    if f.read(36)!=content_id.encode('ascii'):p.error('wrong preview Content ID')
    f.seek(0)
    for chunk in iter(lambda:f.read(1024*1024),b''):h.update(chunk)
metadata=dict(schema=1,app='Dementre-Store-PS4',platform='ps4',content_id=content_id,version=a.version,
              channel=a.version.split('-')[1].split('.')[0] if '-' in a.version else 'stable',
              **({'changes':a.changes} if a.changes else {}),min_fw=a.min_fw,filename=a.pkg.name,size=size,sha256=h.hexdigest())
draft=(json.dumps(metadata,separators=(',',':'))+'\n').encode('utf-8')
a.out.mkdir(parents=True,exist_ok=True)
m=a.out/'dementre-update.json'
s=a.out/'dementre-update.sig'
if m.exists() or s.exists() or m.is_symlink() or s.is_symlink():p.error('output already exists')
if a.prepare_only:
    with m.open('xb') as f:f.write(draft)
    print('Unsigned draft only. Do not publish as an update.')
else:
    # Validate exactly the bytes to be shipped, even for an offline signature.
    with tempfile.TemporaryDirectory() as work:
        manifest=pathlib.Path(work)/m.name
        signature=pathlib.Path(work)/s.name
        manifest.write_bytes(draft)
        if a.key:
            subprocess.run(['openssl','pkeyutl','-sign','-inkey',a.key,'-rawin','-in',manifest,'-out',signature],check=True)
        else:
            if not a.signature.is_file() or a.signature.stat().st_size!=64:p.error('Expected raw Ed25519 signature')
            signature.write_bytes(a.signature.read_bytes())
        if signature.stat().st_size!=64:p.error('Expected raw Ed25519 signature')
        result=subprocess.run(['openssl','pkeyutl','-verify','-pubin','-inkey',a.trust,'-rawin','-in',manifest,'-sigfile',signature])
        if result.returncode:p.error('Signature does not match the manifest and update trust key')
        with m.open('xb') as f:f.write(draft)
        with s.open('xb') as f:f.write(signature.read_bytes())
    print('Manifest and signature verified. Publish only after physical console validation.')
