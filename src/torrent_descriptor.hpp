#pragma once
#include <openssl/evp.h>
#include "platform.hpp"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <array>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace dementre {
struct TorrentPackage {
    std::string name,pieces,seed;
    uint64_t size=0,pieceSize=0,total=0,start=0;
    bool multi=false,privateTorrent=false;
    std::string infoHash;
    size_t first()const{return start/pieceSize;}
    size_t last()const{return (start+size-1)/pieceSize;}
    uint64_t pieceBytes(size_t i)const{return std::min(pieceSize,total-i*pieceSize);}
    size_t prefix()const{return start%pieceSize;}
    size_t suffix()const{return last()*pieceSize+pieceBytes(last())-start-size;}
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
    void fileList(TorrentPackage& pkg){
        need(!pkg.multi&&!pkg.size);
        pkg.multi=true;
        take('l');
        size_t count=0;
        while(front()!='e'){
            need(++count<=8192);
            take('d');
            uint64_t length=0;
            bool gotSize=false,regular=true;
            std::string_view leaf;
            while(front()!='e'){
                auto key=bytes();
                if(key=="length"){need(!gotSize);gotSize=true;length=integer();}
                else if(key=="path"){
                    need(leaf.empty());
                    take('l');
                    while(front()!='e'){
                        leaf=bytes();
                        need(!leaf.empty()&&leaf.size()<=1024&&leaf!="."&&leaf!=".."&&
                             leaf.find_first_of("/\\")==leaf.npos&&leaf.find('\0')==leaf.npos);
                    }
                    take('e');
                }else if(key=="attr")regular=bytes().find_first_of("pl")==std::string_view::npos;
                else skip(0);
            }
            take('e');
            need(gotSize&&!leaf.empty()&&length<=uint64_t(INT64_MAX)-pkg.total);
            // Never use a peer-supplied path. Prefer the largest package, not the first entry.
            if(regular&&length>pkg.size&&leaf.size()>4&&
               (leaf.substr(leaf.size()-4)==".pkg"||leaf.substr(leaf.size()-4)==".PKG")){
                pkg.start=pkg.total;pkg.size=length;
            }
            pkg.total+=length;
        }
        take('e');
        if(pkg.size<4)throw std::runtime_error("В раздаче нет PKG");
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
                need(!info);info=true;
                auto raw=input;
                take('d');
                while(front()!='e'){
                    auto k=bytes();
                    if(k=="length"){need(!pkg.size&&!pkg.multi);pkg.size=integer();need(pkg.size>=4&&pkg.size<=uint64_t(INT64_MAX));}
                    else if(k=="piece length"){need(!pkg.pieceSize);pkg.pieceSize=integer();need(pkg.pieceSize>0&&pkg.pieceSize<=64*1024*1024);}
                    else if(k=="name"){need(pkg.name.empty());auto name=bytes();need(!name.empty()&&name.size()<=255);pkg.name=name;}
                    else if(k=="pieces"){need(pkg.pieces.empty());auto pieces=bytes();need(!pieces.empty());pkg.pieces=pieces;}
                    else if(k=="files")fileList(pkg);
                    else if(k=="private")pkg.privateTorrent=integer()!=0;
                    else skip(0);
                }
                take('e');
                unsigned char hash[20];unsigned len=0;
                need(EVP_Digest(raw.data(),raw.size()-input.size(),hash,&len,EVP_sha1(),nullptr)==1&&len==20);
                pkg.infoHash.assign(reinterpret_cast<char*>(hash),len);
            }else if(key=="url-list"){
                need(!seeds);seeds=true;
                auto seed=[&](){auto url=bytes();if(pkg.seed.empty()&&usableSeed(url))pkg.seed=url;};
                if(front()=='l'){take('l');while(front()!='e')seed();take('e');}else seed();
            }else skip(0);
        }
        take('e');need(input.empty()&&info&&pkg.size&&pkg.pieceSize);
        if(!pkg.multi)pkg.total=pkg.size;
        need(pkg.pieces.size()%20==0&&pkg.pieces.size()/20==1+(pkg.total-1)/pkg.pieceSize);
        if(pkg.multi){pkg.seed.clear();return pkg;}
        need(pkg.name.size()>4&&pkg.name.find_first_of("/\\")==std::string::npos&&pkg.name.find('\0')==std::string::npos);
        auto ext=pkg.name.substr(pkg.name.size()-4);
        need(ext==".pkg"||ext==".PKG");
        if(!pkg.seed.empty()&&pkg.seed.back()=='/'){
            need(pkg.name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_. ()")==pkg.name.npos);
            for(char c:pkg.name)pkg.seed+=c==' '?"%20":std::string(1,c);
        }
        return pkg;
    }
};

// After abrupt termination, the last OS write can be shorter than a full
// piece. Compare its on-disk bytes against the freshly verified piece before
// appending anything. Only the PKG portion is stored in .part.
inline void checkPartialPiece(const std::filesystem::path& path,uint64_t done,
                              std::string_view saved){
    if(saved.empty())return;
    if(saved.size()>done)throw std::runtime_error("Ошибка смещения части");
    platform::storage::Reader file(path,done,done-saved.size());
    std::array<char,16384> buffer;
    while(!saved.empty()){
        auto n=std::min(saved.size(),buffer.size());
        file.read(buffer.data(),n);
        if(std::string_view(buffer.data(),n)!=saved.substr(0,n))
            throw std::runtime_error("Сохранённая часть повреждена. Файл оставлен без изменений");
        saved.remove_prefix(n);
    }
}
inline void verifyTorrentPieces(const std::filesystem::path& path,const TorrentPackage& pkg,
                               const std::function<void(uint64_t)>& progress={},
                               const std::filesystem::path& fragments={}){
    platform::storage::Reader in(path,pkg.size);
    std::vector<char> buf(64*1024);
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    uint64_t remaining=pkg.size;
    // Boundary pieces can include bytes from neighbouring files. Retain only
    // these fragments under internal names for re-verification on restart.
    auto consume=[&](platform::storage::Reader& reader,uint64_t count){
        while(count){
            auto n=std::min<uint64_t>(count,buf.size());
            reader.read(buf.data(),n);
            if(EVP_DigestUpdate(ctx.get(),buf.data(),n)!=1)throw std::runtime_error("Ошибка проверки PKG");
            count-=n;
        }
    };
    auto edge=[&](const char* side,size_t n){
        if(!n)return;
        auto file=(fragments.empty()?path.parent_path():fragments)/(path.stem().string()+side);
        platform::storage::Reader part(file,n);
        consume(part,n);
    };
    for(size_t index=pkg.first();index<=pkg.last();++index){
        auto left=std::min(remaining,pkg.pieceBytes(index)-(index==pkg.first()?pkg.prefix():0));remaining-=left;
        if(!ctx||EVP_DigestInit_ex(ctx.get(),EVP_sha1(),nullptr)!=1)throw std::runtime_error("Ошибка SHA-1");
        if(index==pkg.first())edge(".prefix",pkg.prefix());
        consume(in,left);
        if(index==pkg.last())edge(".suffix",pkg.suffix());
        unsigned char digest[EVP_MAX_MD_SIZE];unsigned n=0;
        if(EVP_DigestFinal_ex(ctx.get(),digest,&n)!=1||n!=20||
           std::string_view(reinterpret_cast<char*>(digest),20)!=std::string_view(pkg.pieces).substr(index*20,20))
            throw std::runtime_error("PKG не совпадает с торрентом");
        if(progress)progress(pkg.size-remaining);
    }
}
}
