#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
namespace dementre {
enum class Transport {None,Orbis,Curl,Peer};
struct Transfer {
    std::atomic<Transport> transport{Transport::None};
    std::atomic<uint64_t> bytes{0},total{0},speed{0},upload{0},peers{0};
    std::atomic<bool> pause{false},cancel{false};
    uint64_t limit=0,uploadLimit=0;
    void reset(){transport=Transport::None;bytes=0;total=0;speed=0;peers=0;upload=0;pause=false;cancel=false;}
};
enum class DownloadResult {Complete,Paused,Cancelled};
// Only thrown after the partial file has been flushed for a subsequent Range request.
struct TransferInterrupted : std::runtime_error {
    using std::runtime_error::runtime_error;
};
DownloadResult download(const std::string& url,const std::filesystem::path& path,uint64_t size,
                        uint64_t offset,Transfer& progress);
}
