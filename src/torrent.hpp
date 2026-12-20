#pragma once
#include "transfer.hpp"

namespace dementre {
// If loopbackPort is nonzero only an isolated local test seed is used.
DownloadResult torrent_download(const std::string& uri,bool magnet,const std::filesystem::path& target,
                                int64_t size,Transfer& progress,unsigned short loopbackPort=0);
}
