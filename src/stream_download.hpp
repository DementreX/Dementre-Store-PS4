#pragma once
#include "native_http.hpp"
#include "transfer.hpp"

namespace dementre {
DownloadResult receivePackage(platform::http::Response& response,const std::filesystem::path& path,
                              uint64_t size,uint64_t offset,Transfer& progress);
}
