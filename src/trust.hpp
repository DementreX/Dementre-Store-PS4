#pragma once
#include "platform.hpp"
#include <curl/curl.h>
namespace dementre::platform::tls {
inline constexpr size_t maxBundle=512*1024;
inline constexpr char bundle[]="/app0/ssl/cacert.pem";
std::string readBundle(const fs::path& path,const Checkpoint& step={});
size_t checkCertificates(const std::string& bytes,const Checkpoint& step={});
void configure(CURL* handle);
}
