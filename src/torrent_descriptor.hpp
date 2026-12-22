#pragma once
#include <openssl/evp.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace dementre {
struct TorrentPackage {
    std::string name,pieces,seed;
    uint64_t size=0,pieceSize=0;
};

// Read bencoded values directly from a bounded descriptor, without allocating
// a tree of unknown tracker fields. Never use torrent names as local paths.
class DescriptorReader {
    std::string_view input;
    static void need(bool ok){if(!ok)throw std::runtime_error("Некорректный файл .torrent");}
    char front()const{need(!input.empty());return input.front();}
    void take(char c){need(front()==c);input.remove_prefix(1);}
    uint64_t number(char end){
        uint64_t value=0;
        need(front()>='0'&&front()<='9');
        if(front()=='0')need(input.size()>1&&input[1]==end);
        while(front()!=end){
            unsigned digit=unsigned(front()-'0');
            need(digit<=9&&value<=(std::numeric_limits<uint64_t>::max()-digit)/10);
            value=value*10+digit;input.remove_prefix(1);
        }
        take(end);return value;
    }
    std::string_view bytes(){
        auto length=number(':');need(length<=input.size());
        auto result=input.substr(0,length);input.remove_prefix(length);return result;
    }
    uint64_t integer(){take('i');return number('e');}
    void skip(unsigned depth){
        need(depth<32);
        char c=front();
        if(c=='l'||c=='d'){
            take(c);while(front()!='e'){if(c=='d')bytes();skip(depth+1);}take('e');
        }else if(c=='i'){take('i');if(front()=='-')take('-');number('e');}
        else bytes();
    }
    static bool usableSeed(std::string_view url){
        return url.size()<=4096&&url.substr(0,8)=="https://"&&url.size()>8&&
            url.find_first_of("\r\n\t \\") == url.npos&&url.find('\0')==url.npos;
    }
public:
    explicit DescriptorReader(std::string_view data):input(data){}
    TorrentPackage parse(){
        TorrentPackage pkg;
        take('d');bool info=false,seeds=false;
        while(front()!='e'){
            auto key=bytes();
            if(key=="info"){
                need(!info);info=true;take('d');
                while(front()!='e'){
                    auto k=bytes();
                    if(k=="length"){need(!pkg.size);pkg.size=integer();need(pkg.size>=4&&pkg.size<=uint64_t(INT64_MAX));}
                    else if(k=="piece length"){need(!pkg.pieceSize);pkg.pieceSize=integer();need(pkg.pieceSize>0&&pkg.pieceSize<=64*1024*1024);}
                    else if(k=="name"){need(pkg.name.empty());auto name=bytes();need(name.size()>4&&name.size()<=255);pkg.name=name;}
                    else if(k=="pieces"){need(pkg.pieces.empty());auto pieces=bytes();need(!pieces.empty());pkg.pieces=pieces;}
                    else if(k=="files")throw std::runtime_error("Ожидается раздача с одним PKG");
                    else skip(0);
                }
                take('e');
            }else if(key=="url-list"){
                need(!seeds);seeds=true;
                auto seed=[&](){auto url=bytes();if(pkg.seed.empty()&&usableSeed(url))pkg.seed=url;};
                if(front()=='l'){take('l');while(front()!='e')seed();take('e');}else seed();
            }else skip(0);
        }
        take('e');need(input.empty()&&info&&pkg.size&&pkg.pieceSize);
        need(pkg.pieces.size()%20==0&&pkg.pieces.size()/20==1+(pkg.size-1)/pkg.pieceSize);
        need(pkg.name.size()>4&&pkg.name.substr(pkg.name.size()-4)==".pkg"&&pkg.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_. ()")==pkg.name.npos);
        if(!pkg.seed.empty()&&pkg.seed.back()=='/'){
            for(char c:pkg.name)pkg.seed+=c==' '?"%20":std::string(1,c);
        }
        return pkg;
    }
};

inline void verifyTorrentPieces(const std::filesystem::path& path,const TorrentPackage& pkg){
    std::ifstream in(path,std::ios::binary);
    std::vector<char> buf(64*1024);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    uint64_t remaining=pkg.size;
    for(size_t i=0;i<pkg.pieces.size();i+=20){
        auto left=std::min(remaining,pkg.pieceSize);remaining-=left;
        if(!ctx||EVP_DigestInit_ex(ctx.get(),EVP_sha1(),nullptr)!=1)throw std::runtime_error("Ошибка SHA-1");
        while(left){
            auto n=std::min<uint64_t>(left,buf.size());
            if(!in.read(buf.data(),n)||EVP_DigestUpdate(ctx.get(),buf.data(),n)!=1)throw std::runtime_error("Ошибка чтения PKG");
            left-=n;
        }
        unsigned char digest[EVP_MAX_MD_SIZE];unsigned n=0;
        if(EVP_DigestFinal_ex(ctx.get(),digest,&n)!=1||n!=20||
           std::string_view(reinterpret_cast<char*>(digest),20)!=std::string_view(pkg.pieces).substr(i,20))
            throw std::runtime_error("PKG не совпадает с торрентом");
    }
}
}
