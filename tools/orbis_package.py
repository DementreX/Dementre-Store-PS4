"""Build and validate the isolated Orbis preview from a fresh staging directory."""
import ssl
import datetime, hashlib, json, os, re, shutil, subprocess, sys, tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from orbis_imports import write_report
from orbis_layout import inspect_image
sdk = Path(os.environ["OO_PS4_TOOLCHAIN"]).resolve()
root = Path("build-orbis-probe").resolve()
if sys.argv[1:] not in ([],["--inventory"]):
    sys.exit("usage: orbis_package.py [--inventory]")
probe = "--inventory" in sys.argv
store = root/("inventory" if probe else "store")
out = root/("inventory-package" if probe else "package")
out.mkdir(exist_ok=True)
title = "DMTR00701" if probe else "DMTR00700"
cid = "IV0000-"+title+"_00-DEMENTRESTORE000"
version = "01.04" if probe else (store/"sfo-version.txt").read_text().strip()
if not re.fullmatch(r"[0-9]{2}\.[0-9]{2}", version):
    sys.exit("Invalid PS4 APP_VER")
if not probe and Path("ps4/release.version").read_text().split()[1] != version:
    sys.exit("APP_VER changed since the native build")
def check(ok, message):
    if not ok:
        sys.exit(message)
def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()
def tool(*args):
    env = dict(os.environ, DOTNET_SYSTEM_GLOBALIZATION_INVARIANT="1")
    if "PKGTOOL_SSL" in env:
        env["LD_LIBRARY_PATH"] = env["PKGTOOL_SSL"]
    subprocess.run([sdk/"bin/linux/PkgTool.Core",*args],check=True,env=env)
elf = (store/"store.elf").read_bytes()
oe = (store/"store.oelf").read_bytes()
check(elf.startswith(b'\x7fELF\x02\x01') and elf[18:20]==b'>\0', "Wrong architecture")
check(oe.startswith(b'\x7fELF\x02\x01\x01\x09') and oe[16:20]==bytes.fromhex("10fe3e00"), "Not Orbis OELF")
layout = inspect_image((store/"eboot.bin").read_bytes(), oe)
imports = subprocess.check_output(["llvm-readelf-18","-d",store/"store.elf"],text=True)
(out/"imports.txt").write_text(imports)
names = re.findall(r'NEEDED.*?\[(.*?)\]',imports)
check("libkernel.so" in names and "libScePad.so" in names and all(re.fullmatch(r'lib(kernel|Sce\w+)\.so',n) for n in names),"Unexpected imports")
check(("libSceAppInstUtil.so" in names)==probe,"Installer import in wrong target")
symbols = subprocess.check_output(["llvm-readelf-18","--wide","--dyn-syms",store/"store.elf"],text=True)
if probe:
    allowed={"sceAppInstUtilInitialize","sceAppInstUtilTerminate","sceAppInstUtilAppExists"}
    check(set(re.findall(r"\bsceAppInstUtil\w+",symbols))==allowed,"Only read-only inventory calls allowed")
else:
    check("sceAppInstUtil" not in symbols,"No installer calls in preview")
write_report(sdk,store/"store.elf",names,symbols,out/"imports.json")
ca = root/"cacert.pem"
check(sha(ca)=="b6e66569cc3d438dd5abe514d0df50005d570bfc96c14dca8f768d020cb96171","CA bundle mismatch")
if not probe:
    check(sha(ca).encode() in elf, "The running store must pin the packaged CA bundle")
    # Validate exactly the bytes going into this PKG, without system roots.
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.load_verify_locations(cafile=str(ca))
    count = context.cert_store_stats()["x509"]
    check(count == context.cert_store_stats()["x509_ca"] == 145 and ca.read_bytes().count(b"-----BEGIN CERTIFICATE-----") == count,
          "Incomplete CA store")
    print("BUILD ONLY: 145 X.509 roots loaded and SHA-256 verified")
files = {"eboot.bin":store/"eboot.bin","sce_sys/icon0.png":Path("ps4/icon0.png"),
         "ssl/cacert.pem":ca,"update-trust.pem":Path("ps4/update-trust.pem"),
         "sce_module/libc.prx":sdk/"src/modules/libc.prx",
         "sce_module/libSceFios2.prx":sdk/"src/modules/libSceFios2.prx",
         "sce_sys/about/right.sprx":sdk/"src/modules/right.sprx"}
for name in ("ps4-games.jsonl","homebrew.json","homebrew.sig","homebrew.pem"):
    files[name]=Path("catalog")/name
subprocess.run("openssl pkeyutl -verify -pubin -inkey catalog/homebrew.pem -rawin -in catalog/homebrew.json -sigfile catalog/homebrew.sig".split(),check=True)
if not probe:
    for i in range(32):
        name=f"covers{i}.db"
        files[name]=Path("catalog/covers")/name
if probe:
    files={k:v for k,v in files.items() if k=="eboot.bin" or k.startswith(("sce_sys/","sce_module/"))}
files["THIRD_PARTY.txt"]=Path("ps4/THIRD_PARTY.txt")
stamp = int(subprocess.check_output(["git","log","-1","--format=%ct"]))
ts = datetime.datetime.fromtimestamp(stamp,datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S")
with tempfile.TemporaryDirectory(dir=root) as tmp:
    app = Path(tmp)
    for name,p in files.items():
        dest=app/name
        dest.parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(p,dest)
    sfo=app/"sce_sys/param.sfo"
    tool("sfo_new",sfo)
    fields={"APP_TYPE":1,"APP_VER":version,"ATTRIBUTE":0,"CATEGORY":"gd","CONTENT_ID":cid,
            "DOWNLOAD_DATA_SIZE":0,"SYSTEM_VER":0,"TITLE":"Dementre Inventory Test" if probe else "Dementre Store Preview","TITLE_ID":title,"VERSION":version}
    for key,v in fields.items():
        length={"TITLE":128,"TITLE_ID":12,"CONTENT_ID":48,"VERSION":8,"APP_VER":8}.get(key,4)
        tool("sfo_setentry",sfo,key,"--type","Integer" if isinstance(v,int) else "Utf8","--maxsize",str(length),"--value",str(v))
    check(all(x.encode() in sfo.read_bytes() for x in (cid,version,title)),"Invalid SFO")
    project=ET.fromstring(f'''<psproject fmt="gp4" version="1000">
      <volume><volume_type>pkg_ps4_app</volume_type><volume_ts>{ts}</volume_ts>
      <package content_id="{cid}" passcode="{'0'*32}" storage_type="digital50" app_type="full" c_date="{ts[:10]}" />
      <chunk_info chunk_count="1" scenario_count="1"><chunks><chunk id="0" layer_no="0" label="Chunk #0" /></chunks>
      <scenarios default_id="0"><scenario id="0" type="sp" initial_chunk_count="1" label="Scenario #0">0</scenario></scenarios></chunk_info>
      </volume><files img_no="0"/><rootdir><dir targ_name="sce_sys"><dir targ_name="about"/></dir>
      <dir targ_name="sce_module"/><dir targ_name="ssl"/></rootdir></psproject>''')
    for name in ["sce_sys/param.sfo",*files]:
        ET.SubElement(project.find("files"),"file",targ_path=name,orig_path=name)
    gp4=app/"Project.gp4"
    ET.ElementTree(project).write(gp4,encoding="utf-8",xml_declaration=True)
    shutil.copyfile(gp4,out/gp4.name)
    shutil.copyfile(sfo,out/sfo.name)
    tool("pkg_build",gp4,app)
    pkg,=app.glob("*.pkg")
    check(pkg.read_bytes()[:4]==b'\x7fCNT' and cid.encode() in pkg.read_bytes()[:128],"Invalid package")
    tool("pkg_validate",pkg)
    tool("pkg_makegp4",pkg,app/"verify")
    for name in ["sce_sys/param.sfo",*files]:
        check(sha(app/name)==sha(app/"verify"/name),"Roundtrip failed: "+name)
    check(inspect_image((app/"verify/eboot.bin").read_bytes(),oe)==layout,"Packaged SELF layout mismatch")
    (out/"layout.json").write_text(json.dumps(layout,indent=2,sort_keys=True)+"\n")
    print("BUILD ONLY: verified Orbis segment layout and packaged SELF payloads")
    target=out/("Dementre-Inventory-Test.pkg" if probe else "Dementre-Store-PS4.pkg")
    pkg.replace(target)
    (out/"SHA256SUMS").write_text(f"{sha(target)}  {target.name}\n")
    print("BUILD ONLY",sha(target))
