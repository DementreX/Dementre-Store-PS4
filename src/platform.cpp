#include "platform.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#endif
namespace dementre::platform {
const char* label(Backend backend) {
    switch (backend) {
        case Backend::Native: return "NATIVE";
        case Backend::Fallback: return "FALLBACK";
        default: return "UNAVAILABLE";
    }
}
namespace {
void sampleLink(System& s) {
#ifdef DEMENTRE_ORBIS
    if(s.linkError)return;
    OrbisNetCtlInfo link{};
    s.linkError=sceNetCtlGetInfo(ORBIS_NET_CTL_INFO_LINK,&link);
    if(!s.linkError)s.link=link.link!=0;
#else
    (void)s;
#endif
}
}
const System& systemInfo() {
    static const System info = [] {
        System s;
#ifdef DEMENTRE_ORBIS
        OrbisKernelSwVersion fw{};
        fw.Size=sizeof(fw);
        s.versionError=sceKernelGetSystemSwVersion(&fw);
        if (!s.versionError) {
            char text[16];
            std::snprintf(text,sizeof(text),"%02x.%02x",(fw.Version>>24)&255,(fw.Version>>16)&255);
            if (std::string(text).find_first_not_of("0123456789.")==std::string::npos && fw.Version)
                s.firmware=text;
        }
        auto net=static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NET));
        auto ctl=static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_NETCTL));
        s.networkError=net<0?net:sceNetInit();
        s.linkError=ctl<0?ctl:sceNetCtlInit();
#endif
        return s;
    }();
    return info;
}

System currentNetwork() {
    auto info=systemInfo();
    sampleLink(info);
    return info;
}

void resolveGithub(){
#ifdef DEMENTRE_ORBIS
    const auto init=systemInfo().networkError;
    if(init)throw NativeError("SceNet",init);
    struct Resolver {
        int pool=-1,id=-1;
        ~Resolver(){
            if(id>=0)sceNetResolverDestroy(id);
            if(pool>=0)sceNetPoolDestroy(pool);
        }
    } r;
    r.pool=sceNetPoolCreate("DementreDNS",128*1024,0);
    if(r.pool<0)throw NativeError("SceNetPool",r.pool);
    r.id=sceNetResolverCreate("DementreDNS",r.pool,0);
    if(r.id<0)throw NativeError("SceNetResolver",r.id);
    OrbisNetInAddr addr{};
    const int result=sceNetResolverStartNtoa(r.id,"api.github.com",&addr,0,1,0);
    if(result<0)throw NativeError("DNS",result);
    if(!addr.s_addr)throw NativeError("DNS",EADDRNOTAVAIL);
#else
    throw std::runtime_error("Требуется Orbis");
#endif
}

std::vector<Service> services(bool pad, bool sdlPad, bool renderer) {
    using B=Backend;
#ifdef DEMENTRE_ORBIS
    const auto os=B::Native;
    const bool ready=systemInfo().networkError==0;
#else
    const auto os=B::Fallback;
    const bool ready=true;
#endif
    return {
        {"network",ready?os:B::Unavailable,os==B::Native?"SceNet":"sockets",ready?"":"Ошибка сети"},
        {"http",ready?os:B::Unavailable,os==B::Native?"SceHttp + libcurl":"libcurl","libcurl для перенаправлений и ETag"},
        {"tls",ready?os:B::Unavailable,os==B::Native?"SceSsl + OpenSSL":"OpenSSL","OpenSSL для libcurl"},
        {"storage",os,os==B::Native?"libkernel":"POSIX",""},
        {"controller",pad?B::Native:sdlPad?B::Fallback:B::Unavailable,pad?"ScePad":sdlPad?"SDL2":"",pad?"":"Нет активного ScePad"},
        {"graphics",renderer?B::Fallback:B::Unavailable,"SDL2","Вывод через SDL"},
        {"audio",B::Unavailable,"","Звук интерфейса отключён"},
        {"keyboard",B::Fallback,"UI","Системный диалог не проверен"},
        {"dialog",B::Fallback,"UI","Системный диалог не проверен"},
        {"installer",B::Unavailable,"","Установка через AppInstUtil не проверена"},
        {"background_download",B::Fallback,"worker","Только в открытом магазине"},
        {"crypto",B::Fallback,"OpenSSL","Нет проверенной сигнатуры SceRandom"},
        {"system_info",systemInfo().firmware.empty()?B::Unavailable:os,"libkernel",""},
        {"diagnostics",B::Fallback,"Dementre","Локальный отчёт"}
    };
}
namespace storage {
namespace {
[[noreturn]] void error(const fs::path& path, int code) {
    throw std::runtime_error(path.filename().string()+" (код "+std::to_string(code)+")");
}
struct File {
    int fd;
    explicit File(const fs::path& path,int flags) {
#ifdef DEMENTRE_ORBIS
        fd=sceKernelOpen(path.c_str(),flags|O_NOFOLLOW,0600);
        if (fd<0) error(path,fd);
#else
        fd=::open(path.c_str(),flags|O_NOFOLLOW|O_NONBLOCK,0600);
        if (fd<0) error(path,errno);
        struct stat st{};
        if (::fstat(fd,&st)!=0 || !S_ISREG(st.st_mode)) { ::close(fd);error(path,EINVAL); }
#endif
    }
    File(const File&)=delete;
    void close() {
#ifdef DEMENTRE_ORBIS
        sceKernelClose(fd);
#else
        ::close(fd);
#endif
        fd=-1;
    }
    ~File(){if(fd>=0)close();}
    uint64_t length(const fs::path& path) {
#ifdef DEMENTRE_ORBIS
        auto seek=sceKernelLseek;
#else
        auto seek=::lseek;
#endif
        auto n=seek(fd,0,SEEK_END);
        if(n<0 || seek(fd,0,SEEK_SET)!=0)error(path,EIO);
        return static_cast<uint64_t>(n);
    }
};
}
void directory(const fs::path& p) {
#ifdef DEMENTRE_ORBIS
    int rc=sceKernelMkdir(p.c_str(),0700);
    if(rc<0) {
        int fd=sceKernelOpen(p.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW,0);
        if(fd<0)error(p,rc);
        sceKernelClose(fd);
    }
#else
    fs::create_directories(p);
    if(!fs::is_directory(fs::symlink_status(p))) error(p,ENOTDIR);
#endif
}
bool exists(const fs::path& p) {
#ifdef DEMENTRE_ORBIS
    int fd=sceKernelOpen(p.c_str(),O_RDONLY|O_NOFOLLOW,0);
    if(fd>=0){sceKernelClose(fd);return true;}
    if(fd!=ORBIS_KERNEL_ERROR_ENOENT)error(p,fd);
    return false;
#else
    return fs::symlink_status(p).type()!=fs::file_type::not_found;
#endif
}
std::optional<uint64_t> space(const fs::path& path) {
    std::error_code ec;
    auto s=fs::space(path,ec);
    if(ec||s.available==static_cast<uintmax_t>(-1))return {};
    return s.available;
}
uint64_t size(const fs::path& p) {return File(p,O_RDONLY).length(p);}
std::string read(const fs::path& p,size_t limit) {
    File f(p,O_RDONLY);
    auto n=f.length(p);
    if(n>limit)throw std::runtime_error("file exceeds size limit");
    std::string data(static_cast<size_t>(n),'\0');
    size_t off=0;
    while(off<n) {
#ifdef DEMENTRE_ORBIS
        auto got=sceKernelRead(f.fd,data.data()+off,n-off);
#else
        auto got=::read(f.fd,data.data()+off,n-off);
#endif
        if(got<=0 || static_cast<size_t>(got)>n-off)error(p,EIO);
        off+=got;
    }
    return data;
}
void replace(const fs::path& p,const char* data,size_t n) {
    // O_EXCL keeps stale files, user symlinks and concurrent writers out.
    fs::path tmp=p.string()+".writing";
    File f(tmp,O_WRONLY|O_CREAT|O_EXCL);
    try {
        size_t off=0;
        while(off<n) {
#ifdef DEMENTRE_ORBIS
            auto got=sceKernelWrite(f.fd,data+off,n-off);
#else
            auto got=::write(f.fd,data+off,n-off);
#endif
            if(got<=0 || static_cast<size_t>(got)>n-off)error(p,EIO);
            off+=got;
        }
#ifdef DEMENTRE_ORBIS
        if(sceKernelFsync(f.fd)!=0)error(p,EIO);
        f.close();
        if(sceKernelRename(tmp.c_str(),p.c_str())!=0)error(p,EIO);
#else
        if(fsync(f.fd)!=0)error(p,errno);
        f.close();
        fs::rename(tmp,p);
#endif
    } catch(...) {
        ::unlink(tmp.c_str());
        throw;
    }
}
}
}
