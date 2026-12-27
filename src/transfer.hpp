#pragma once
#include "diagnostics.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
namespace dementre {
enum class Transport {None,Orbis,Curl,Peer};
enum class PeerStage {Waiting,Requested,Receiving};
enum class PeerIssue {Offline=1,Dns,Udp,Dht,Empty,Stalled,Exhausted};
enum class SyncPhase {Idle,Index,Source,Parse,Write,Refresh};
inline bool canStopSync(SyncPhase phase){
    return phase==SyncPhase::Index||phase==SyncPhase::Source||
           phase==SyncPhase::Parse||phase==SyncPhase::Write;
}
enum class RequestPhase {Idle,Update,Releases,Retry,Manifest,Signature,Checksums,Package,Hash,Torrent,Descriptor,Magnet,Parsing,Commit,QueueSave,Preparing,Packages};
inline bool canCancel(RequestPhase phase){
    return phase!=RequestPhase::Idle&&phase!=RequestPhase::Commit&&phase!=RequestPhase::QueueSave;
}
struct Transfer {
    std::atomic<RequestPhase> request{RequestPhase::Idle};
    void phase(RequestPhase value,const char* name){
        request=value;
        trace(name);
        checkCancel();
    }
    void checkCancel()const{
        if(cancel)throw std::runtime_error("Запрос отменён");
    }
    Log* log=nullptr;
    // Set before dispatch for an isolated local diagnostic. Never request a
    // missing descriptor or start a transport in this mode.
    bool localOnly=false;
    void trace(const char* stage,int value=0)const noexcept {if(log)log->event(stage,value);}
    std::atomic<SyncPhase> sync{SyncPhase::Idle};
    std::atomic<unsigned> requests{0};
    std::atomic<unsigned> sourceIndex{0},sourceCount{0},records{0},recordCount{0};
    std::atomic<Transport> transport{Transport::None};
    std::atomic<uint64_t> bytes{0},total{0},speed{0},upload{0},peers{0};
    std::atomic<bool> pause{false},cancel{false};
    std::atomic<bool> verifying{false};
    std::atomic<uint64_t> checkedBytes{0};
    std::atomic<unsigned> peerAttempt{0},peerCount{0},pieceKiB{0};
    std::atomic<PeerStage> peerStage{PeerStage::Waiting};
    std::atomic<unsigned> retrySeconds{0};
    std::atomic<PeerIssue> retryIssue{PeerIssue::Offline};
    uint64_t limit=0,uploadLimit=0;
    // Sample all fields that can affect the visible transfer without
    // allocating text or submitting an unchanged SDL frame.
    using Display=std::array<uint64_t,17>;
    Display display()const{
        return {total.load(),bytes.load(),speed.load(),upload.load(),peers.load(),
                checkedBytes.load(),verifying.load(),peerAttempt.load(),peerCount.load(),
                pieceKiB.load(),retrySeconds.load(),uint64_t(retryIssue.load()),
                uint64_t(peerStage.load()),pause.load(),cancel.load(),
                uint64_t(transport.load()),uint64_t(request.load())};
    }
    void reset(){
        peerStage=PeerStage::Waiting;
        verifying=false;checkedBytes=0;
        peerAttempt=0;peerCount=0;pieceKiB=0;retrySeconds=0;retryIssue=PeerIssue::Offline;
        request=RequestPhase::Idle;limit=uploadLimit=0;requests=0;sync=SyncPhase::Idle;sourceIndex=0;sourceCount=0;records=0;recordCount=0;transport=Transport::None;bytes=0;total=0;speed=0;peers=0;upload=0;pause=false;cancel=false;}
};
enum class DownloadResult {Complete,Paused,Cancelled};
// Preserve any partial file. This alone does not authorize an automatic retry.
struct TransferInterrupted : std::runtime_error {
    using std::runtime_error::runtime_error;
};
DownloadResult download(const std::string& url,const std::filesystem::path& path,uint64_t size,
                        uint64_t offset,Transfer& progress);
}
