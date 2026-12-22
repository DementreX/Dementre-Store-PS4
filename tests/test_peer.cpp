#include "peer_download.hpp"
#include <iostream>

int main(int argc,char** argv){
    using namespace dementre;
    namespace io=platform::storage;
    if(argc!=4)return 2;
    std::filesystem::path target=argv[2];
    Transfer p;
    try{
        auto bytes=io::read(argv[1],2097152);
        auto pkg=DescriptorReader(bytes).parse();
        auto offset=io::exists(target)?io::size(target):0;
        auto port=std::stoi(argv[3]);
        if(!port){verifyTorrentPieces(target,pkg);return 0;}
        auto result=downloadLoopback(pkg,target,offset,p,uint16_t(port));
        if(result!=DownloadResult::Complete||p.bytes!=pkg.size)return 3;
        verifyTorrentPieces(target,pkg);
        return 0;
    }catch(const TransferInterrupted& e){std::cerr<<e.what();return 4;}
    catch(const std::exception& e){std::cerr<<e.what();return 5;}
}
