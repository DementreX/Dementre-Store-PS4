#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <stdexcept>
#include <vector>

namespace dementre::platform {
namespace fs = std::filesystem;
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
struct NativeError : std::runtime_error {
    int code;
    NativeError(const char* stage, int value)
        : std::runtime_error(std::string(stage)+" "+std::to_string(value)),code(value){}
};
std::string nativeMetadata(const std::string& url,size_t limit);
std::vector<Service> services(bool pad, bool sdlPad, bool renderer);
namespace storage {
void directory(const fs::path& path);
bool exists(const fs::path& path);
std::optional<uint64_t> space(const fs::path& path);
uint64_t size(const fs::path& path);
std::string read(const fs::path& path, size_t limit);
void replace(const fs::path& path, const char* bytes, size_t length);
inline void replace(const fs::path& path, const std::string& data) { replace(path,data.data(),data.size()); }
}
}
