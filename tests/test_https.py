import sqlite3,hashlib,http.server,json,os,pathlib,ssl,subprocess,sys,tempfile,threading
exe=sys.argv[1]
payload=b'\x7fCNT'+b'TEST ONLY - NOT INSTALLABLE'*2048
torrent=b'd4:infod6:lengthi1e4:name4:demo12:piece lengthi16384e6:pieces20:'+hashlib.sha1(b'x').digest()+b'ee'
torrent_digest=hashlib.sha256(torrent).hexdigest()
class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path in ('/feed','/game','/descriptor','/mirror'):
            pages={
                '/feed':('application/rss+xml',b'<rss><channel><item><link>/game</link></item></channel></rss>'),
                '/game':('text/html',f'<title>Fixture Game</title><a type="application/x-bittorrent" data-redistribution="allowed" data-sha256="{torrent_digest}" href="/descriptor">Publisher</a><a type="application/x-bittorrent" data-redistribution="allowed" data-sha256="{mirror_digest}" href="/mirror">Mirror</a>'.encode()),
                '/descriptor':('application/x-bittorrent',torrent), '/mirror':('application/x-bittorrent',mirror)
            }
            mime,body=pages[self.path]
            self.send_response(200);self.send_header('Content-Type',mime)
            self.send_header('Content-Length',str(len(body)));self.end_headers();self.wfile.write(body);return
        if self.path=='/interrupted':
            header=self.headers.get('Range')
            start=int(header[6:-1]) if header else 0
            assert start in (0,101,202,303),start
            self.send_response(206 if header else 200)
            if header:self.send_header('Content-Range',f'bytes {start}-{len(payload)-1}/{len(payload)}')
            self.send_header('Content-Length',str(len(payload)-start))
            self.end_headers()
            self.wfile.write(payload[start:start+101] if start<303 else payload[start:])
            self.close_connection=True
            return
        if self.path in ('/bad-total','/duplicate'):
            assert self.headers['Range']=='bytes=101-'
            self.send_response(206)
            total=len(payload)+(self.path=='/bad-total')
            self.send_header('Content-Range',f'bytes 101-{len(payload)-1}/{total}')
            if self.path=='/duplicate':self.send_header('content-range',f'bytes 101-{len(payload)-1}/{total}')
            self.send_header('Content-Length',str(len(payload)-101))
            self.end_headers();self.wfile.write(payload[101:]);return
        if self.path=='/catalog':
            if self.headers.get("If-None-Match")=='"rev1"':
                self.send_response(304);self.end_headers();return
            self.send_response(200);self.send_header("Content-Type","application/json")
            body=b'{"items":[{"title":"Test catalog"}]}'
            self.send_header("Content-Length",str(len(body)))
            self.send_header("ETag",'"rev1"');self.end_headers()
            self.wfile.write(body);return
        if self.path=='/range':
            assert self.headers['Range']=='bytes=101-'
            self.send_response(206)
            self.send_header('Content-Range',f'bytes 101-{len(payload)-1}/{len(payload)}')
            self.send_header('Content-Length',str(len(payload)-101))
            self.end_headers();self.wfile.write(payload[101:]);return
        if self.path=='/redirect':
            self.send_response(302);self.send_header('Location','/ok');self.end_headers();return
        if self.path=='/downgrade':
            self.send_response(302);self.send_header('Location','http://127.0.0.1:1/');self.end_headers();return
        if self.path=='/missing':self.send_error(404);return
        data={'/ok':payload,'/short':payload[:100],'/large':payload+b'excess','/wrong':payload[:-1]+b'X'}.get(self.path)
        if data is None:self.send_error(404);return
        self.send_response(200);self.send_header('Content-Length',str(len(data)));self.end_headers()
        try:self.wfile.write(data)
        except (BrokenPipeError,ConnectionResetError,ssl.SSLError):pass
    def log_message(self,*args):pass
with tempfile.TemporaryDirectory() as t:
    p=pathlib.Path(t);root=p/'store';cert=p/'cert.pem';key=p/'key.pem'
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-days','1','-subj','/CN=localhost','-addext','subjectAltName=DNS:localhost','-keyout',str(key),'-out',str(cert)],check=True,capture_output=True)
    srv=http.server.ThreadingHTTPServer(('127.0.0.1',0),Handler)
    context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER);context.load_cert_chain(cert,key);srv.socket=context.wrap_socket(srv.socket,server_side=True)
    thread=threading.Thread(target=srv.serve_forever,daemon=True);thread.start()
    try:
        env=dict(os.environ,DEMENTRE_CA_BUNDLE=str(cert),NO_PROXY='localhost,127.0.0.1',no_proxy='localhost,127.0.0.1')
        def run(*a,ok=True,trust=True):
            e=env.copy()
            if not trust:e.pop('DEMENTRE_CA_BUNDLE')
            r=subprocess.run([exe,str(root),*map(str,a)],capture_output=True,text=True,env=e,timeout=12)
            assert (r.returncode==0)==ok,(a,r.stdout,r.stderr)
            return r.stdout
        base=f'https://localhost:{srv.server_port}'
        def encode(data):return str(len(data)).encode()+b':'+data
        pieces=b''.join(hashlib.sha1(payload[i:i+16384]).digest() for i in range(0,len(payload),16384))
        info=b'4:infod6:lengthi'+str(len(payload)).encode()+b'e4:name8:demo.pkg12:piece lengthi16384e6:pieces'+encode(pieces)+b'e'
        torrent=b'd'+info+b'8:url-list'+encode((base+'/wrong').encode())+b'e'
        mirror=b'd'+info+b'8:url-list'+encode((base+'/ok').encode())+b'e'
        torrent_digest=hashlib.sha256(torrent).hexdigest()
        mirror_digest=hashlib.sha256(mirror).hexdigest()
        run('source-add','publisher','crawl',base+'/feed')
        run('source-sync','publisher')
        assert 'Fixture Game' in run('discovered')
        run('torrent-file',torrent_digest)
        assert (root/'torrents'/(torrent_digest+'.torrent')).read_bytes()==torrent
        run('torrent-pkg',mirror_digest,base+'/descriptor',ok=False)
        run('torrent-pkg',mirror_digest,base+'/mirror')
        run('fetch','bt-'+mirror_digest)
        assert (root/'packages'/('bt-'+mirror_digest+'.pkg')).read_bytes()==payload
        run('torrent-pkg',torrent_digest,base+'/descriptor')
        run('fetch','bt-'+torrent_digest,ok=False)
        assert not (root/'packages'/('bt-'+torrent_digest+'.pkg')).exists()
        run('remove','bt-'+mirror_digest)
        run('remove','bt-'+torrent_digest)
        run('source-enable','publisher','0')
        run('torrent-file',torrent_digest,ok=False)
        rows=[]
        for name,path in [('good','ok'),('redirect','redirect'),('short','short'),('large','large'),('wrong','wrong'),('downgrade','downgrade'),('missing','missing'),('untrusted','ok'),('hostname','ok')]:
            url=(base.replace('localhost','127.0.0.1') if name=='hostname' else base)+'/'+path
            rows.append(dict(id=name,title=name,version='01.00',min_fw='5.05',license='test fixture',kind='https',uri=url,size=len(payload),sha256=hashlib.sha256(payload).hexdigest()))
        manifest=p/'catalog.json';manifest.write_text(json.dumps({'schema':1,'items':rows}));run('import',manifest)
        for row in rows:
            name=row['id'];run('enqueue',name,'12.02');ok=name in ('good','redirect');run('fetch',name,ok=ok,trust=name!='untrusted');dest=root/'packages'/f'{name}.pkg'
            assert dest.exists()==ok and not (root/'packages'/f'{name}.part').exists()
            if ok:assert dest.read_bytes()==payload
        q=run('queue');assert q.count('\tverified\t')==2 and q.count('\tfailed\t')==7
        resume=dict(rows[0],id='resume',uri=base+'/range')
        manifest.write_text(json.dumps({'schema':1,'items':[resume]}));run('import',manifest)
        run('enqueue','resume','12.02')
        with sqlite3.connect(root/'store.db') as d:d.execute("UPDATE queue SET state='downloading' WHERE id='resume'")
        (root/'packages/resume.part').write_bytes(payload[:101])
        run('recover');assert 'resume\tpaused' in run('queue')
        run('fetch','resume');assert (root/'packages/resume.pkg').read_bytes()==payload
        for name,path in [('interrupted','interrupted'),('ignored','ok'),('bad-total','bad-total'),('duplicate','duplicate')]:
            item=dict(rows[0],id=name,uri=base+'/'+path)
            manifest.write_text(json.dumps({'schema':1,'items':[item]}));run('import',manifest)
            run('enqueue',name,'12.02')
            partial=root/'packages'/f'{name}.part'
            final=root/'packages'/f'{name}.pkg'
            if name=='interrupted':
                run('fetch',name,ok=False)
                assert partial.read_bytes()==payload[:303] and not final.exists()
                run('recover')
                assert 'interrupted\tpaused' in run('queue')
            else:
                with sqlite3.connect(root/'store.db') as d:
                    d.execute("UPDATE queue SET state='paused' WHERE id=?",(name,))
                partial.write_bytes(payload[:101])
            expected=name in ('interrupted','ignored')
            run('fetch',name,ok=expected)
            assert final.exists()==expected and not partial.exists()
            if expected:assert final.read_bytes()==payload
        run("source-add","tls","https",base+"/catalog")
        run("source-sync","tls")
        run("source-sync","tls",ok=False)
        with sqlite3.connect(root/"store.db") as d:
            assert d.execute("select etag from sources where name='tls'").fetchone()[0]=='"rev1"'
            d.execute("update sources set retry_at=0")
        run("source-sync","tls");assert "Test catalog" in run("discovered")
        run("github-source","owner/project");run("github-source","../bad",ok=False)
        print('PASS: TLS trusted and untrusted, hostname, HTTPS redirect, HTTP downgrade rejection, truncated transfer, oversized transfer, wrong hash, 404')
    finally:srv.shutdown();srv.server_close();thread.join()
