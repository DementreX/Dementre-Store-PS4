#include "platform.hpp"
#include "access.hpp"
#include <cerrno>
#include <array>
#include <cstring>
#include <cstdio>
#include <fcntl.h>
#include <stdexcept>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#ifdef DEMENTRE_ORBIS
#include <sys/statfs.h>
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#endif
namespace dementre::platform {
#ifdef DEMENTRE_ORBIS
Clock::time_point Clock::now() noexcept {
    return time_point(duration(sceKernelGetProcessTime()));
}
#endif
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

#ifdef DEMENTRE_ORBIS
namespace {
// OpenOrbis 0.5.3 has an untyped Random.h placeholder. Resolve only the
// named export of the SDK module, using the public ABI in NATIVE-API.md.
struct RandomModule {
    using Call=int32_t(*)(uint8_t*,size_t);
    Call call=nullptr;
    int error=ENOENT;
    RandomModule(){
        const auto load=sceSysmoduleLoadModule(ORBIS_SYSMODULE_RANDOM);
        std::array<OrbisKernelModule,512> handles{};
        size_t count=0;
        auto rc=sceKernelGetModuleList(handles.data(),handles.size(),&count);
        if(rc<0||count>handles.size()){error=rc<0?rc:EOVERFLOW;return;}
        if(load<0)error=load;
        for(size_t i=0;i<count;++i){
            OrbisKernelModuleInfo info{};
            info.size=sizeof(info);
            if(sceKernelGetModuleInfo(handles[i],&info)<0)continue;
            std::string_view name(info.name,strnlen(info.name,sizeof(info.name)));
            auto slash=name.rfind('/');
            if(slash!=name.npos)name.remove_prefix(slash+1);
            if(name!="libSceRandom"&&name!="libSceRandom.sprx")continue;
            void* symbol=nullptr;
            error=sceKernelDlsym(handles[i],"sceRandomGetRandomNumber",&symbol);
            if(!error&&symbol)call=reinterpret_cast<Call>(symbol);
            else if(!error)error=ENOENT;
            return;
        }
    }
};
}
EntropyResult peerEntropy(uint8_t* out,size_t length,const Checkpoint& step){
    if(!out||!length||length>512)throw std::invalid_argument("Размер запроса энтропии");
    EntropyResult result;
    if(step)step("rng-device");
    for(const char* device:{"/dev/urandom","/dev/random"}){
        int fd=sceKernelOpen(device,O_RDONLY|O_NONBLOCK|O_NOFOLLOW,0);
        if(fd<0){result.deviceError=fd;continue;}
        size_t done=0;
        while(done<length){
            const auto n=sceKernelRead(fd,out+done,length-done);
            if(!n||n>length-done){result.deviceError=n?int32_t(n):EIO;break;}
            done+=n;
        }
        sceKernelClose(fd);
        if(done==length){result.deviceError=0;result.source="libkernel";return result;}
    }
    // A short read never contributes bytes to a different source.
    if(step)step("rng-module");
    static const RandomModule module;
    result.moduleError=module.error;
    if(module.call){
        if(step)step("rng-call");
        for(size_t done=0;done<length;){
            const auto chunk=length-done>64?64:length-done;
            result.moduleError=module.call(out+done,chunk);
            if(result.moduleError)break;
            done+=chunk;
        }
        if(!result.moduleError)result.source="libSceRandom";
    }
    return result;
}
#endif
std::vector<Service> services(bool pad, bool sdlPad, bool renderer, bool ime) {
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
        {"http",ready?os:B::Unavailable,os==B::Native?"SceHttp + libcurl":"libcurl","libcurl, если недоступен контроль перенаправлений или источник внешний"},
        {"tls",ready?os:B::Unavailable,os==B::Native?"SceSsl + OpenSSL":"OpenSSL","OpenSSL для libcurl"},
        {"storage",os,os==B::Native?"libkernel":"POSIX",""},
        {"controller",pad?B::Native:sdlPad?B::Fallback:B::Unavailable,pad?"ScePad":sdlPad?"SDL2":"",pad?"":"Нет активного ScePad"},
        {"graphics",renderer?B::Fallback:B::Unavailable,"SDL2","Вывод через SDL"},
        {"audio",B::Unavailable,"","Звук интерфейса отключён"},
        {"keyboard",ime?B::Native:B::Fallback,ime?"SceImeDialog":"UI",ime?"":"Нет успешно открытого системного диалога в сеансе"},
        {"dialog",B::Fallback,"UI","Системный диалог не проверен"},
        {"installer",B::Unavailable,"","Установка через AppInstUtil не проверена"},
        {"background_download",B::Fallback,"worker","Только в открытом магазине"},
        {"crypto",B::Fallback,"OpenSSL","Проверка подписей, хешей и резервный TLS"},
        {"p2p_entropy",os,os==B::Native?"libkernel / libSceRandom":"OpenSSL",""},
        {"system_info",systemInfo().firmware.empty()?B::Unavailable:os,"libkernel",""},
        {"diagnostics",B::Fallback,"Dementre","Локальный отчёт"}
    };
}
namespace storage {
namespace {
[[noreturn]] void error(const fs::path& path, int code) {
    if(code==ENOENT
#ifdef DEMENTRE_ORBIS
       ||code==ORBIS_KERNEL_ERROR_ENOENT
#endif
    )throw std::runtime_error("Файл отсутствует: "+path.string());
    throw std::runtime_error(path.filename().string()+" (код "+std::to_string(code)+")");
}
struct File {
    int fd;
    explicit File(const fs::path& path,int flags) {
#ifdef DEMENTRE_ORBIS
        fd=sceKernelOpen(path.c_str(),flags|O_NOFOLLOW,appMode);
        if(fd>=0&&(flags&O_CREAT)&&(flags&O_EXCL))applyAppMode(fd);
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
    static void readFd(int fd,const fs::path& path,char* data,size_t bytes) {
        while(bytes){
#ifdef DEMENTRE_ORBIS
            auto n=sceKernelRead(fd,data,bytes);
#else
            auto n=::read(fd,data,bytes);
#endif
            if(n<=0||size_t(n)>bytes)error(path,EIO);
            data+=n;bytes-=n;
        }
    }
    void readExact(const fs::path& path,char* data,size_t bytes) {
        readFd(fd,path,data,bytes);
    }
    uint64_t length(const fs::path& path,bool rewind=true) {
#ifdef DEMENTRE_ORBIS
        auto seek=sceKernelLseek;
#else
        auto seek=::lseek;
#endif
        auto n=seek(fd,0,SEEK_END);
        if(n<0 || (rewind&&seek(fd,0,SEEK_SET)!=0))error(path,EIO);
        return static_cast<uint64_t>(n);
    }
};
}
void directory(const fs::path& p) {
#ifdef DEMENTRE_ORBIS
    int rc=sceKernelMkdir(p.c_str(),appMode);
    int fd=sceKernelOpen(p.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW,0);
    if(fd<0)error(p,rc<0?rc:fd);
    if(!rc)applyAppMode(fd);
    sceKernelClose(fd);
#else
    fs::create_directories(p);
    if(!fs::is_directory(fs::symlink_status(p))) error(p,ENOTDIR);
#endif
}
FileIdentity identity(const fs::path& path){
    File f(path,O_RDONLY);
#ifdef DEMENTRE_ORBIS
    OrbisKernelStat st{};
    if(int rc=sceKernelFstat(f.fd,&st))error(path,rc);
#else
    struct stat st{};
    if(::fstat(f.fd,&st))error(path,errno);
#endif
    auto when=st.st_mtim;
    if(!S_ISREG(st.st_mode))error(path,EINVAL);
    return {uint64_t(st.st_dev),uint64_t(st.st_ino),uint64_t(st.st_size),
            int64_t(when.tv_sec),int64_t(when.tv_nsec)};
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
SpaceInfo blockSpace(uint64_t unit,uint64_t total,uint64_t freeBlocks,int64_t available){
    if(!unit||!total||freeBlocks>total||available<0||uint64_t(available)>freeBlocks)
        return {{},EINVAL};
    if(total>UINT64_MAX/unit)return {{},EOVERFLOW};
    return {uint64_t(available)*unit,0,"space-data",total*unit};
}
#ifdef DEMENTRE_ORBIS
static SpaceInfo descriptorSpace(const fs::path& path,int flags){
    // In SDK 0.5.3 statvfs can return without filling the output fields.
    int fd=sceKernelOpen(path.c_str(),O_RDONLY|O_NOFOLLOW|flags,0);
    if(fd<0)return {{},fd,"space-open"};
    struct statfs info{};
    errno=0;
    int rc=::fstatfs(fd,&info);
    int errorCode=errno;
    sceKernelClose(fd);
    if(rc!=0)return {{},rc==-1&&errorCode?errorCode:rc,"space-stat"};
    return blockSpace(info.f_bsize,info.f_blocks,info.f_bfree,info.f_bavail);
}
#endif
SpaceInfo querySpace(const fs::path& path) {
#ifdef DEMENTRE_ORBIS
    return descriptorSpace(path,O_DIRECTORY);
#else
    std::error_code ec;
    auto s=fs::space(path,ec);
    if(ec||s.available==static_cast<uintmax_t>(-1))return {{},ec?ec.value():EIO,"space-stat"};
    return {s.available,0,"space-data",s.capacity};
#endif
}
SpaceInfo userPartitionSpace(uint64_t available,uint64_t total){
    // The partition API reports bytes. Reject untouched output, implausible
    // units and inverted counters, but a full disk really can report zero.
    if(total<(16ULL<<30)||total>(32ULL<<40)||available>total)
        return {{},EINVAL,"space-values"};
    return {available,0,"space-user",total};
}
#ifdef DEMENTRE_ORBIS
namespace {
// Optional read-only service. Keep the module reference for the process
// lifetime. No mandatory ShellCore import in the executable.
struct PartitionQuery {
    using Query=int(*)(uint64_t*,uint64_t*);
    Query call=nullptr;
    int code=0;
    const char* stage="space-module";
    std::vector<SpaceAttempt> attempts;
    bool resolve(int handle){
        void* address=nullptr;
        code=sceKernelDlsym(handle,"sceShellCoreUtilGetFreeSizeOfUserPartition",&address);
        stage="space-symbol";
        if(!code&&address)call=reinterpret_cast<Query>(address);
        else if(!code)code=ENOENT;
        return call!=nullptr;
    }
    bool load(const std::string& path,const char* label){
        int handle=int32_t(sceKernelLoadStartModule(path.c_str(),0,nullptr,0,nullptr,nullptr));
        if(handle<0){
            attempts.push_back({label,handle});
            if(!code)code=handle;
            return false;
        }
        bool ok=resolve(handle);
        attempts.push_back({label,code});
        return ok;
    }
    // A module visible to the loader need not have an accessible file in
    // the application's namespace. Only query the two named service modules.
    bool loaded(){
        std::array<OrbisKernelModule,512> handles{};
        size_t count=0;
        int rc=sceKernelGetModuleList(handles.data(),handles.size(),&count);
        if(rc<0||count>handles.size()){
            stage="space-list";code=rc<0?rc:EOVERFLOW;
            return false;
        }
        for(size_t i=0;i<count;++i){
            OrbisKernelModuleInfo info{};
            info.size=sizeof(info);
            if(sceKernelGetModuleInfo(handles[i],&info)<0)continue;
            std::string_view name(info.name,strnlen(info.name,sizeof(info.name)));
            auto slash=name.rfind('/');
            if(slash!=name.npos)name.remove_prefix(slash+1);
            if(name.size()>5&&name.substr(name.size()-5)==".sprx")name.remove_suffix(5);
            if(name=="libSceSystemService"||name=="libSceShellCoreUtil"){
                bool ok=resolve(handles[i]);
                attempts.push_back({name=="libSceSystemService"?"space-loaded-sys":"space-loaded-util",code});
                if(ok)return true;
            }
        }
        return false;
    }
    explicit PartitionQuery(const Checkpoint& step){
        if(step)step("space-list");
        if(loaded())return;
        if(step)step("space-service");
        int rc=int32_t(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SYSTEM_SERVICE));
        attempts.push_back({"space-sysmodule",rc});
        if(rc>=0){
            if(loaded())return;
        }else if(!code){stage="space-service";code=rc;}
        if(step)step("space-module");
        // Only the application's own common library directory. The kernel
        // supplies the mount component. Never persist it in logs or JSON.
        const char* mount=sceKernelGetFsSandboxRandomWord();
        const auto n=mount?strnlen(mount,33):0;
        if(n&&n<=32&&std::string_view(mount,n).find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string_view::npos){
            const auto base=std::string("/")+mount+"/common/lib/";
            if(load(base+"libSceShellCoreUtil.sprx","space-app-util")||
               load(base+"libSceSystemService.sprx","space-app-sys"))return;
        }else{
            attempts.push_back({"space-mount",EINVAL});
        }
        if(load("/system/common/lib/libSceShellCoreUtil.sprx","space-common-util"))return;
        load("/system/common/lib/libSceSystemService.sprx","space-common-sys");
    }
};
}
#endif
SpaceInfo displaySpace(const fs::path& path,const Checkpoint& step){
    auto info=querySpace(path);
#ifdef DEMENTRE_ORBIS
    // Never use a user-partition measurement as the quota of a destination,
    // USB drive or sandbox. This fallback is for the status bar and report.
    if(info.available||path!="/data/DementreStore/preview")return info;
    SpaceInfo result{{},0};
    result.pathCode=info.code;
    auto volume=[&](const char* name,const fs::path& where,int flags){
        if(step)step(name);
        const auto raw=descriptorSpace(where,flags);
        auto value=raw.available?userPartitionSpace(*raw.available,raw.total):raw;
        result.attempts.push_back({name,value.code});
        if(!value.available)return false;
        result.stage=name;
        result.available=value.available;
        result.total=value.total;
        return true;
    };
    if(volume("space-packages",path/"packages",O_DIRECTORY)||
       volume("space-db",path/"store.db",O_NONBLOCK)||
       volume("space-root","/data",O_DIRECTORY)||
       volume("space-user-path","/user",O_DIRECTORY))return result;
    result.userPathCode=result.attempts.back().code;
    static const PartitionQuery api(step);
    result.attempts.insert(result.attempts.end(),api.attempts.begin(),api.attempts.end());
    if(!api.call){
        result.code=api.code;
        result.stage=api.stage;
        return result;
    }
    if(step)step("space-call");
    uint64_t available=UINT64_MAX,total=UINT64_MAX;
    int rc=api.call(&available,&total);
    auto value=rc?SpaceInfo{{},rc,"space-call"}:userPartitionSpace(available,total);
    value.pathCode=result.pathCode;
    value.userPathCode=result.userPathCode;
    value.attempts=std::move(result.attempts);
    return value;
#else
    (void)step;
    return info;
#endif
}
std::string spaceLabel(const SpaceInfo& info){
    if(!info.available){
        // A denied statistics query says nothing about write access.
        return info.code||info.pathCode||info.userPathCode?"Свободно  см. Хранилище PS4":"Свободно  проверка";
    }
    const uint64_t bytes=*info.available;
    std::string_view stage=info.stage;
    std::string label=stage=="space-user"||stage=="space-user-path"?"Свободно на PS4  ":"Свободно  ";
    if(bytes<(1ULL<<30))return label+std::to_string(bytes>>20)+" МиБ";
    return label+std::to_string(bytes>>30)+","+std::to_string(((bytes&((1ULL<<30)-1))*10)>>30)+" ГиБ";
}
Reader::Reader(const fs::path& path,uint64_t expected,uint64_t offset):file(path){
    File f(path,O_RDONLY);
    if(offset>expected||expected>INT64_MAX||f.length(path,false)!=expected)
        throw std::runtime_error("Длина файла изменилась");
#ifdef DEMENTRE_ORBIS
    const auto at=sceKernelLseek(f.fd,off_t(offset),SEEK_SET);
#else
    const auto at=::lseek(f.fd,off_t(offset),SEEK_SET);
#endif
    if(at<0||uint64_t(at)!=offset)error(path,EIO);
    remaining=expected-offset;
    fd=f.fd;f.fd=-1;
}
Reader::~Reader(){
#ifdef DEMENTRE_ORBIS
    sceKernelClose(fd);
#else
    ::close(fd);
#endif
}
void Reader::read(char* data,size_t n){
    if(n>remaining)error(file,EIO);
    File::readFd(fd,file,data,n);
    remaining-=n;
}
Writer::Writer(const fs::path& path,std::optional<uint64_t> offset){
    File f(path,O_WRONLY|(offset?O_APPEND:O_CREAT|O_EXCL));
    if(offset&&f.length(path,false)!=*offset)
        throw std::runtime_error("Длина файла изменилась");
    fd=f.fd;
    f.fd=-1;
}
Writer::~Writer(){close();}
bool Writer::close() noexcept {
    if(fd<0)return true;
    int old=fd;fd=-1;
#ifdef DEMENTRE_ORBIS
    return sceKernelClose(old)==0;
#else
    return ::close(old)==0;
#endif
}
bool Writer::sync() noexcept {
#ifdef DEMENTRE_ORBIS
    return sceKernelFsync(fd)==0;
#else
    return ::fsync(fd)==0;
#endif
}
bool capacityError(int code) noexcept {
#ifdef DEMENTRE_ORBIS
    return uint32_t(code)==ORBIS_KERNEL_ERROR_ENOSPC||uint32_t(code)==ORBIS_KERNEL_ERROR_EDQUOT;
#else
    return code==ENOSPC||code==EDQUOT;
#endif
}
bool Writer::write(const char* data,size_t n) noexcept {
    if(writeError)return false;
    while(n){
#ifdef DEMENTRE_ORBIS
        auto got=sceKernelWrite(fd,data,n);
        if(!got||got>n){writeError=got?int32_t(got):EIO;return false;}
#else
        auto got=::write(fd,data,n);
        if(got<0&&errno==EINTR)continue;
        if(got<=0||size_t(got)>n){writeError=got<0?errno:EIO;return false;}
#endif
        data+=got;
        n-=got;
    }
    return true;
}
uint64_t size(const fs::path& p) {return File(p,O_RDONLY).length(p);}
size_t readInto(const fs::path& p,size_t limit,const std::function<char*(size_t)>& allocate){
    File f(p,O_RDONLY);
    auto n=f.length(p);
    if(n>limit)throw std::runtime_error("file exceeds size limit");
    auto* data=allocate(static_cast<size_t>(n));
    if(n&&!data)throw std::bad_alloc();
    f.readExact(p,data,static_cast<size_t>(n));
    return static_cast<size_t>(n);
}
std::string read(const fs::path& p,size_t limit) {
    std::string data;
    readInto(p,limit,[&](size_t n){data.resize(n);return data.data();});
    return data;
}
void copyNew(const fs::path& source,const fs::path& dest,uint64_t expected) {
    File input(source,O_RDONLY);
    if(input.length(source)!=expected)throw std::runtime_error("Длина исходного файла изменилась");
    Writer out(dest);
    try{
        std::vector<char> chunk(64*1024);
        for(uint64_t left=expected;left;){
            auto n=left<chunk.size()?size_t(left):chunk.size();
            input.readExact(source,chunk.data(),n);
            if(!out.write(chunk.data(),n))error(dest,EIO);
            left-=n;
        }
        if(!out.sync()||!out.close())error(dest,EIO);
    }catch(...){
        out.close();::unlink(dest.c_str());throw;
    }
}
static void publish(const fs::path& tmp,const fs::path& p){
#ifdef DEMENTRE_ORBIS
    int rc=sceKernelRename(tmp.c_str(),p.c_str());
    if(rc)error(p,rc);
#else
    fs::rename(tmp,p);
#endif
}
void publishNew(const fs::path& tmp,const fs::path& target){
    if(storage::exists(target))throw std::runtime_error("Целевой файл уже есть");
    publish(tmp,target);
}
void backup(const fs::path& source,const fs::path& dest,size_t limit){
    // Keep the previous backup intact until a bounded, synced copy is ready.
    const auto length=size(source);
    if(length>limit)throw std::runtime_error("Слишком большая база для копирования");
    const fs::path tmp=dest.string()+".writing";
    copyNew(source,tmp,length);
    try{publish(tmp,dest);}
    catch(...){::unlink(tmp.c_str());throw;}
}
void replace(const fs::path& p,const char* data,size_t n) {
    // O_EXCL keeps stale files, user symlinks and concurrent writers out.
    fs::path tmp=p.string()+".writing";
    Writer f(tmp);
    try {
        if(!f.write(data,n)||!f.sync()||!f.close())error(p,EIO);
        publish(tmp,p);
    } catch(...) {
        ::unlink(tmp.c_str());
        throw;
    }
}
}
}
