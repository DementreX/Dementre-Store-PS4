#pragma once
#include "torrent_descriptor.hpp"
#include "transfer.hpp"

namespace dementre {
DownloadResult downloadPeers(const TorrentPackage& pkg,const std::filesystem::path& path,
                             uint64_t offset,Transfer& progress);
// Test entry point only connects to a local test peer.
#ifndef DEMENTRE_ORBIS
DownloadResult downloadLoopback(const TorrentPackage& pkg,const std::filesystem::path& path,
                                uint64_t offset,Transfer& progress,uint16_t port);
#endif
}
