#pragma once
#include "torrent_descriptor.hpp"
#include "transfer.hpp"

namespace dementre {
std::string resolveCatalogMagnet(const std::string& location,Transfer& progress);
DownloadResult downloadPeers(const TorrentPackage& pkg,const std::filesystem::path& path,
                             uint64_t offset,Transfer& progress,const std::filesystem::path& fragments={});
#ifdef DEMENTRE_ORBIS
using SocketSample=std::function<void(bool udp,int status,uint32_t length,int32_t mode)>;
unsigned checkPeerRetry(const platform::Checkpoint& step);
void checkPeerSession(const platform::Checkpoint& step);
void checkPeerBuffers(const platform::Checkpoint& step);
void checkMagnetMetadata(const platform::Checkpoint& step);
void checkPeerSockets(const platform::Checkpoint& step,Log* log,const SocketSample& sample);
#else
// Test entry point only connects to a local test peer.
DownloadResult downloadLoopback(const TorrentPackage& pkg,const std::filesystem::path& path,
                                uint64_t offset,Transfer& progress,uint16_t port);
#endif
}
