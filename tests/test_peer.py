"""BEP 3 peer fixture with no public network or commercial data."""
import hashlib
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile

def encode(v):
    if isinstance(v, bytes):
        return str(len(v)).encode()+b":"+v
    if isinstance(v,int):
        return b"i"+str(v).encode()+b"e"
    if isinstance(v,list):
        return b"l"+b"".join(map(encode,v))+b"e"
    return b"d"+b"".join(encode(k)+encode(v[k]) for k in sorted(v))+b"e"


def read(conn,n):
    data=b""
    while len(data)<n:
        part=conn.recv(n-len(data))
        if not part:
            raise EOFError
        data+=part
    return data


piece=32768
game=b"\x7fCNT"+bytes(range(256))*287
prefix=b"other"*33
torrent=prefix+game+b"update"*99
info={b"files":[{b"length":n,b"path":[name]} for n,name in [
    (len(prefix),b"info.txt"),(len(game),b"base.pkg"),(594,b"update.pkg")]],
    b"name":b"demo",b"piece length":piece,
    b"pieces":b"".join(hashlib.sha1(torrent[i:i+piece]).digest() for i in range(0,len(torrent),piece))}
with tempfile.TemporaryDirectory() as tmp:
    root=pathlib.Path(tmp)
    desc=root/"input.torrent"
    desc.write_bytes(encode({b"info":info}))
    output=root/"result.part"
    args=[sys.argv[1],str(desc),str(output)]
    for mode in ("pause","corrupt","resume"):
        fail=mode=="corrupt"
        pause=mode=="pause"
        with socket.socket() as server:
            server.settimeout(7)
            server.bind(("127.0.0.1",0))
            server.listen()
            udp=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
            udp.settimeout(4)
            udp.bind(server.getsockname())
            command=args+[str(server.getsockname()[1])]+(["pause"] if pause else [])
            with subprocess.Popen(command,stderr=subprocess.PIPE) as client:
                with udp:
                    request,origin=udp.recvfrom(1024)
                    assert request.startswith(b"d1:ad2:id20:") and request.endswith(b"1:y1:qe")
                    assert b"9:info_hash20:"+hashlib.sha1(encode(info)).digest()+b"e1:q9:get_peers1:t4:" in request
                    compact=socket.inet_aton("127.0.0.1")+struct.pack("!H",server.getsockname()[1])
                    reply={b"t":request[-11:-7],b"y":b"r",b"r":{b"id":b"a"*20,b"values":[compact]}}
                    udp.sendto(encode(reply),origin)
                conn,_=server.accept()
                with conn:
                    conn.settimeout(4)
                    msg=read(conn,68)
                    assert msg[:20]==b"\x13BitTorrent protocol"
                    assert msg[28:48]==hashlib.sha1(encode(info)).digest()
                    conn.sendall(msg[:48]+b"z"*20)
                    assert read(conn,5)==b"\0\0\0\1\2"
                    conn.sendall(b"\0\0\0\2\5\xe0\0\0\0\1\1")
                    for i in range(0 if pause else 1,3):
                        replies=[]
                        for _ in range(0,len(torrent[i*piece:(i+1)*piece]),16384):
                            length,kind,index,offset,size=struct.unpack("!IBIII",read(conn,17))
                            assert (length,kind,index)==(13,6,i)
                            start=i*piece+offset
                            data=torrent[start:start+size]
                            if fail and i==1:
                                data=b"x"*len(data)
                            replies.append(struct.pack("!IBII",9+len(data),7,i,offset)+data)
                        conn.sendall(b"".join(reversed(replies)))
                        if pause or (fail and i==1):
                            break
                _,error=client.communicate(timeout=6)
                assert client.returncode==(4 if fail else 0),error
        assert output.read_bytes()==(game[:piece-len(prefix)] if fail or pause else game)
    output.rename(root/"result.pkg")
    args[2]=str(root/"result.pkg")
    subprocess.run(args+["0"],check=True)
    (root/"result.prefix").write_bytes(b"x"*len(prefix))
    assert subprocess.run(args+["0"]).returncode==5
    info[b"files"][1][b"path"]=[b"..",b"escape.pkg"]
    desc.write_bytes(encode({b"info":info}))
    assert subprocess.run(args+["0"]).returncode==5
    print("BEP 3 multi-file, boundary pieces, pause, corruption and resume OK")
