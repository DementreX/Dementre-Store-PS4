"""Audit OpenOrbis stubs. Never infer a firmware export or a working ABI from a name."""
import json, os, re, subprocess, sys
from pathlib import Path
sdk = Path(os.environ["OO_PS4_TOOLCHAIN"])
checks = {
    "kernel": "sceKernelGetFsSandboxRandomWord sceKernelOpen sceKernelLseek sceKernelRename sceKernelFsync sceKernelGetSystemSwVersion sceKernelFchmod sceKernelGetdents sceKernelFstat sceKernelRead sceKernelWrite scePthreadAttrInit scePthreadAttrSetstacksize scePthreadCreate scePthreadJoin",
    "LibcInternal": "malloc free",
    "Sysmodule": "sceSysmoduleLoadModule",
    "Net": "sceNetInit sceNetPoolCreate sceNetSocket sceNetSocketClose sceNetSetsockopt sceNetGetsockopt sceNetBind sceNetGetsockname sceNetGetpeername sceNetConnect sceNetSendto sceNetRecvfrom sceNetSend sceNetRecv",
    "NetCtl": "sceNetCtlInit sceNetCtlGetInfo",
    "Http": "sceHttpInit sceHttpCreateTemplate sceHttpSendRequest sceHttpGetAllResponseHeaders sceHttpGetAutoRedirect sceHttpAddRequestHeader sceHttpSetConnectTimeOut sceHttpSetResolveTimeOut sceHttpSetSendTimeOut sceHttpSetAutoRedirect sceHttpSetResponseHeaderMaxSize",
    "Ssl": "sceSslInit sceSslTerm",
    "Random": "sceRandomGetRandomNumber",
    "Pad": "scePadInit scePadOpen scePadGetHandle scePadReadState scePadClose",
    "UserService": "sceUserServiceInitialize sceUserServiceGetInitialUser sceUserServiceTerminate",
    "SystemService": "sceSystemServiceGetStatus",
    "VideoOut": "sceVideoOutOpen sceVideoOutSubmitFlip",
    "GnmDriver": "sceGnmSubmitCommandBuffers",
    "AudioOut": "sceAudioOutInit sceAudioOutOpen",
    "Ime": "sceImeOpen",
    "ImeDialog": "sceImeDialogInit sceImeDialogGetStatus sceImeDialogGetResult sceImeDialogTerm sceImeDialogAbort",
    "MsgDialog": "sceMsgDialogOpen",
    "CommonDialog": "sceCommonDialogInitialize",
    "AppInstUtil": "sceAppInstUtilInitialize sceAppInstUtilAppInstallPkg sceAppInstUtilAppExists",
    "Bgft": "sceBgftServiceInit sceBgftServiceDownloadGetProgress",
    "Json2": "", "Xml": "", "Sqlite": ""
}
report = []
for k, functions in checks.items():
    name = "libkernel" if k == "kernel" else "libSce" + k
    path = sdk/"lib"/(name+".so")
    header = sdk/"include/orbis"/(("libkernel" if k=="kernel" else k)+".h")
    declarations = header.read_text(errors="replace") if header.exists() else ""
    symbols = set()
    if path.exists():
        output = subprocess.check_output(["llvm-readelf-18","--dyn-syms","--wide",path],text=True)
        symbols = {line.split()[-1] for line in output.splitlines() if " FUNC " in line and " UND " not in line}
    entries = {}
    for symbol in functions.split():
        decl = re.search(r"^[^/\n]*\b"+symbol+r"\s*\([^;]*\);", declarations, re.M)
        entries[symbol] = {"export_stub":symbol in symbols,"declaration":decl.group(0).strip() if decl else None}
    report.append(dict(library=name, header=header.exists(), stub=path.exists(), exports=len(symbols),
                       functions=entries, build="BUILD ONLY" if symbols else "BLOCKED",
                       firmware={"12.00":"NOT TESTED","12.02":"NOT TESTED"}))
print(json.dumps(report,indent=2))
for module in ("libkernel","libScePad","libSceUserService","libSceNetCtl","libSceNet"):
    for symbol,entry in next(r for r in report if r["library"]==module)["functions"].items():
        if not (entry["export_stub"] and entry["declaration"]):
            sys.exit("Missing required OpenOrbis function: "+symbol)
