#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <stdexcept>
#include <vector>

namespace dementre::platform {
namespace fs = std::filesystem;
#ifdef DEMENTRE_ORBIS
// All elapsed network deadlines use the same libkernel microsecond clock
// as peer retries. Calendar timestamps and server reset dates stay in UTC.
struct Clock {
    using duration=std::chrono::microseconds;
    using time_point=std::chrono::time_point<Clock,duration>;
    using rep=duration::rep;
    using period=duration::period;
    static constexpr bool is_steady=true;
    static time_point now() noexcept;
};
#else
using Clock=std::chrono::steady_clock;
#endif
using Checkpoint=std::function<void(const char*)>;
using HttpTrace=std::function<void(const char*,int)>;
enum class Backend {Native, Fallback, Unavailable};
struct Service {
    const char* name;
    Backend backend;
    const char* implementation;
    const char* reason;
};
const char* label(Backend backend);
struct System {
    std::string firmware;
    int versionError = 0, networkError = 0, linkError = 0;
    std::optional<bool> link;
};
const System& systemInfo();
System currentNetwork();
void resolveGithub();
#ifdef DEMENTRE_ORBIS
struct EntropyResult {
    const char* source=nullptr;
    int deviceError=0,moduleError=0;
};
EntropyResult peerEntropy(uint8_t* out,size_t length,const Checkpoint& step={});
#endif
struct NativeError : std::runtime_error {
    int code;
    NativeError(const std::string& stage, int value)
        : std::runtime_error(value?stage+" "+std::to_string(value):stage),code(value){}
};
std::string nativeMetadata(const std::string& url,size_t limit,const Checkpoint& step={},
                           const std::atomic<bool>* cancel=nullptr,const HttpTrace& trace={});
std::vector<Service> services(bool pad, bool sdlPad, bool renderer, bool ime=false);
namespace storage {
void directory(const fs::path& path);
bool exists(const fs::path& path);
struct FileIdentity {
    uint64_t device,inode,size;
    int64_t modified,nanos;
    bool operator==(const FileIdentity& o)const {
        return device==o.device&&inode==o.inode&&size==o.size&&modified==o.modified&&nanos==o.nanos;
    }
};
FileIdentity identity(const fs::path& path);
void publishNew(const fs::path& tmp,const fs::path& target);
struct SpaceAttempt {const char* stage;int code;};
struct SpaceInfo {
    std::optional<uint64_t> available;
    int code;
    const char* stage="space-data";
    uint64_t total=0;
    int pathCode=0;
    int userPathCode=0;
    std::vector<SpaceAttempt> attempts{};
};
SpaceInfo blockSpace(uint64_t unit,uint64_t total,uint64_t freeBlocks,int64_t available);
SpaceInfo querySpace(const fs::path& path);
SpaceInfo userPartitionSpace(uint64_t available,uint64_t total);
SpaceInfo displaySpace(const fs::path& path,const Checkpoint& step={});
std::string spaceLabel(const SpaceInfo& info);
inline std::optional<uint64_t> space(const fs::path& path){return querySpace(path).available;}
bool capacityError(int code) noexcept;
// Read from a single checked descriptor. Never size a memory allocation
// from an untrusted file or depend on a 32-bit stream position.
class Reader {
    fs::path file;
    int fd=-1;
    uint64_t remaining=0;
public:
    Reader(const fs::path& path,uint64_t expected,uint64_t offset=0);
    Reader(const Reader&)=delete;
    Reader& operator=(const Reader&)=delete;
    ~Reader();
    void read(char* data,size_t n);
};
// Create exclusively, or append only to an existing file at its expected length.
class Writer {
    int fd=-1;
    int writeError=0;
public:
    Writer(const fs::path& path,std::optional<uint64_t> offset={});
    Writer(const Writer&)=delete;
    Writer& operator=(const Writer&)=delete;
    ~Writer();
    bool write(const char* data,size_t n) noexcept;
    int errorCode()const noexcept{return writeError;}
    bool sync() noexcept;
    bool close() noexcept;
};
uint64_t size(const fs::path& path);
void copyNew(const fs::path& source,const fs::path& dest,uint64_t expected);
void backup(const fs::path& source,const fs::path& dest,size_t limit);
std::string read(const fs::path& path, size_t limit);
// Allocate once after checking the length on the open descriptor.
size_t readInto(const fs::path& path,size_t limit,const std::function<char*(size_t)>& allocate);
void replace(const fs::path& path, const char* bytes, size_t length);
inline void replace(const fs::path& path, const std::string& data) { replace(path,data.data(),data.size()); }
}
}
