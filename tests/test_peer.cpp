#include "peer_download.hpp"
#include <iostream>
#include <future>

int main(int argc,char** argv){
    using namespace dementre;
    namespace io=platform::storage;
    if(argc!=4&&argc!=5)return 2;
    std::filesystem::path target=argv[2];
    Transfer p;
    try{
        auto bytes=io::read(argv[1],2097152);
        auto pkg=DescriptorReader(bytes).parse();
        auto offset=io::exists(target)?io::size(target):0;
        auto port=std::stoi(argv[3]);
        if(!port){verifyTorrentPieces(target,pkg);return 0;}
        if(argc==5){
            // Throttle just after the first piece to make the pause deterministic.
            p.limit=1024;
            auto worker=std::async(std::launch::async,[&]{
                return downloadLoopback(pkg,target,offset,p,uint16_t(port));
            });
            while(worker.wait_for(std::chrono::milliseconds(10))!=std::future_status::ready){
                if(p.bytes>offset){p.pause=true;break;}
            }
            auto result=worker.get();
            return result==DownloadResult::Paused&&p.bytes>offset&&p.bytes<pkg.size&&
                   !p.peers&&io::size(target)==p.bytes?0:6;
        }
        auto result=downloadLoopback(pkg,target,offset,p,uint16_t(port));
        if(result!=DownloadResult::Complete||p.bytes!=pkg.size)return 3;
        verifyTorrentPieces(target,pkg);
        return 0;
    }catch(const TransferInterrupted& e){std::cerr<<e.what();return 4;}
    catch(const std::exception& e){std::cerr<<e.what();return 5;}
}
