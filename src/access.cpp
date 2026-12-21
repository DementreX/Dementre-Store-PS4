#include "access.hpp"
#include <atomic>
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <string_view>
#include <unistd.h>
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
#endif

namespace dementre::platform::storage {
namespace {
std::atomic<int> applied{0},skipped{0},failed{0},lastError{0};
void failure(int rc) noexcept {++failed;lastError=rc?rc:EIO;}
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
// Keep each parent open throughout descent. A changed path cannot redirect
// chmod to a symlink target. Do not visit special files, mounts or hard links.
void descend(int fd,dev_t device,int depth,int& remaining) noexcept {
    DIR* dir=::fdopendir(fd);
    if(!dir){failure(errno);::close(fd);return;}
    while(remaining>0){
        errno=0;
        auto* entry=::readdir(dir);
        if(!entry){if(errno)failure(errno);break;}
        const std::string_view name(entry->d_name);
        if(name=="."||name=="..")continue;
        --remaining;
        if(name.empty()||name.find('/')!=name.npos||
           (entry->d_type!=DT_REG&&entry->d_type!=DT_DIR&&entry->d_type!=DT_UNKNOWN)){
            ++skipped;continue;
        }
        int child=::openat(fd,entry->d_name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
        if(child<0){failure(errno);continue;}
        struct stat st{};
        int rc=info(child,st);
        if(rc)failure(rc);
        else if(st.st_dev!=device)++skipped;
        else if(S_ISDIR(st.st_mode)&&depth>0){
            descend(child,device,depth-1,remaining);
            continue;
        }else if(S_ISREG(st.st_mode)&&st.st_nlink==1)applyAppMode(child);
        else ++skipped;
        ::close(child);
    }
    applyAppMode(fd);
    ::closedir(dir);
}
}
void applyAppMode(int fd) noexcept {
    int rc=mode(fd);
    if(rc)failure(rc);
    else ++applied;
}
void updatePreviewModes(const std::filesystem::path& root) noexcept {
#ifdef DEMENTRE_ORBIS
    if(root!="/data/DementreStore/preview"){failure(EINVAL);return;}
#endif
    // Resolve the final two components independently without following links.
    std::filesystem::path base;
    try{
        if(root.filename()!="preview"){failure(EINVAL);return;}
        base=root.parent_path();
    }catch(...){failure(ENOMEM);return;}
    int parent=::open(base.c_str(),O_RDONLY|O_NOFOLLOW|O_DIRECTORY);
    if(parent<0){failure(errno);return;}
#ifdef DEMENTRE_ORBIS
    applyAppMode(parent);
#endif
    int fd=::openat(parent,"preview",O_RDONLY|O_NOFOLLOW|O_DIRECTORY);
    int status=errno;
    ::close(parent);
    if(fd<0){failure(status);return;}
    struct stat st{};
    int rc=info(fd,st);
    if(rc){failure(rc);::close(fd);return;}
    int remaining=16384;
    descend(fd,st.st_dev,12,remaining);
    if(!remaining)failure(E2BIG);
}
ModeResult modeResult() noexcept {
    return {applied.load(),skipped.load(),failed.load(),lastError.load()};
}
}
