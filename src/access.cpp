#include "access.hpp"
#include "directory_entry.hpp"
#include <atomic>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <string_view>
#include <unistd.h>
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
// OpenOrbis 0.5.3 defines the BSD field in bits/dirent.h, then adds a
// compatibility macro pointing at a POSIX field the structure doesn't have.
#undef d_fileno
#endif

namespace dementre::platform::storage {
namespace {
std::atomic<int> applied{0},skipped{0},failed{0},lastError{0},verified{0},unconfirmed{0};
std::atomic<const char*> stage{"none"};
void failure(const char* op,int rc) noexcept {++failed;stage=op;lastError=rc?rc:EIO;}
int mode(int fd) noexcept {
#ifdef DEMENTRE_ORBIS
    return sceKernelFchmod(fd,appMode);
#else
    return ::fchmod(fd,appMode)==0?0:errno;
#endif
}
int info(int fd,struct stat& st) noexcept {
#ifdef DEMENTRE_ORBIS
    return sceKernelFstat(fd,&st);
#else
    return ::fstat(fd,&st)==0?0:errno;
#endif
}
struct Descriptor {
    int fd;
    explicit Descriptor(int value):fd(value){}
    Descriptor(const Descriptor&)=delete;
    ~Descriptor(){
        if(fd<0)return;
#ifdef DEMENTRE_ORBIS
        sceKernelClose(fd);
#else
        ::close(fd);
#endif
    }
};

template<class Visit>
void entries(Descriptor& dir,int& budget,Visit visit){
#ifdef DEMENTRE_ORBIS
    char block[2048];
    while(budget>0){
        int n=sceKernelGetdents(dir.fd,block,sizeof(block));
        if(!n)return;
        if(n<0||size_t(n)>sizeof(block)){failure("mode-read",n<0?n:EIO);return;}
        const char* data=block;
        size_t left=size_t(n);
        while(left&&budget>0){
            struct dirent record{};
            if(!nextEntry(data,left,record)){failure("mode-record",EIO);return;}
            --budget;
            if(!visit(record))return;
        }
    }
#else
    DIR* stream=::fdopendir(dir.fd);
    if(!stream){failure("mode-read",errno);return;}
    struct Guard { DIR* p; ~Guard(){::closedir(p);} } guard{stream};
    dir.fd=-1; // now owned by the directory stream
    while(budget>0){
        errno=0;
        auto* record=::readdir(stream);
        if(!record){if(errno)failure("mode-read",errno);return;}
        --budget;
        if(!visit(*record))return;
    }
#endif
}

// Only descend through names read from an open parent. Check the descriptor
// against the parent's directory record before touching modes. This matters
// on Orbis where the compatible openat call can return EPERM.
void descend(Descriptor& directory,const std::filesystem::path& path,dev_t device,
             int depth,int& remaining,bool findPreview=false){
    int parent=directory.fd;
    bool found=false;
    entries(directory,remaining,[&](const struct dirent& entry){
        const std::string_view name(entry.d_name);
        if(name=="."||name=="..")return true;
        if(findPreview&&name!="preview")return true;
        found=true;
        if(name.empty()||name.find('/')!=name.npos||
           (entry.d_type!=DT_REG&&entry.d_type!=DT_DIR&&entry.d_type!=DT_UNKNOWN)){
            ++skipped;return true;
        }
        auto childPath=path/entry.d_name;
        int flags=O_RDONLY|O_NONBLOCK|O_NOFOLLOW;
        if(findPreview||entry.d_type==DT_DIR)flags|=O_DIRECTORY;
#ifdef DEMENTRE_ORBIS
        (void)parent;
        auto inode=entry.d_fileno;
        Descriptor child(sceKernelOpen(childPath.c_str(),flags,0));
        if(child.fd<0){failure("mode-open",child.fd);return true;}
#else
        auto inode=entry.d_ino;
        Descriptor child(::openat(parent,entry.d_name,flags));
        if(child.fd<0){failure("mode-open",errno);return true;}
#endif
        struct stat st{};
        int rc=info(child.fd,st);
        if(rc)failure("mode-stat",rc);
        else if(st.st_dev!=device||!st.st_ino||st.st_ino!=inode){
            ++skipped;++unconfirmed;
        }else if(S_ISDIR(st.st_mode)&&depth>0){
            applyAppMode(child.fd);
            descend(child,childPath,device,depth-1,remaining);
        }else if(!findPreview&&S_ISREG(st.st_mode)&&st.st_nlink==1)applyAppMode(child.fd);
        else{
            ++skipped;
            if(!st.st_nlink)++unconfirmed;
        }
        return !findPreview;
    });
    if(findPreview&&!found&&!failed)failure("mode-root",ENOENT);
}
}
void applyAppMode(int fd) noexcept {
    int rc=mode(fd);
    if(rc){failure("mode-change",rc);return;}
    ++applied;
    struct stat st{};
    rc=info(fd,st);
    if(rc||(st.st_mode&0777)!=appMode)failure("mode-verify",rc?rc:EACCES);
    else ++verified;
}
void updatePreviewModes(const std::filesystem::path& root) noexcept {
    try{
#ifdef DEMENTRE_ORBIS
        if(root!="/data/DementreStore/preview"){failure("mode-root",EINVAL);return;}
#endif
        if(root.filename()!="preview"){failure("mode-root",EINVAL);return;}
        auto base=root.parent_path();
        const int flags=O_RDONLY|O_NOFOLLOW|O_DIRECTORY;
#ifdef DEMENTRE_ORBIS
        Descriptor parent(sceKernelOpen(base.c_str(),flags,0));
        if(parent.fd<0){failure("mode-parent",parent.fd);return;}
        applyAppMode(parent.fd);
#else
        Descriptor parent(::open(base.c_str(),flags));
        if(parent.fd<0){failure("mode-parent",errno);return;}
#endif
        struct stat st{};
        int rc=info(parent.fd,st);
        if(rc){failure("mode-stat",rc);return;}
        int remaining=16384;
        descend(parent,base,st.st_dev,13,remaining,true);
        if(!remaining)failure("mode-budget",E2BIG);
    }catch(...){failure("mode-memory",ENOMEM);}
}
ModeResult modeResult() noexcept {
    return {applied.load(),skipped.load(),failed.load(),lastError.load(),
            verified.load(),unconfirmed.load(),stage.load()};
}
}
