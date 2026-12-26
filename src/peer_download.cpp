#include "peer_download.hpp"
#include "torrent_choice.hpp"
#include <openssl/rand.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <map>
#include <new>
#include <set>
#include <thread>
#ifdef DEMENTRE_ORBIS
#include <orbis/Net.h>
#include <orbis/libkernel.h>
#else
#include <netdb.h>
#endif

namespace dementre {
namespace {
namespace io=platform::storage;
using S=std::string;
using View=std::string_view;
#ifdef DEMENTRE_ORBIS
// Use libkernel elapsed microseconds for peer deadlines and throughput.
struct Clock {
    using duration=std::chrono::microseconds;
    using time_point=std::chrono::time_point<Clock,duration>;
    using rep=duration::rep;
    using period=duration::period;
    static constexpr bool is_steady=true;
    static time_point now() noexcept {return time_point(duration(sceKernelGetProcessTime()));}
};
#else
using Clock=std::chrono::steady_clock;
#endif
using namespace std::chrono_literals;
struct BadPeer{const char* reason="peer-protocol";};
// Only these transient failures may restart a live, user-initiated transfer.
// A paused queue row, a disk error or a bad descriptor never enters this loop.
struct PeerUnavailable : TransferInterrupted {
    PeerIssue reason;
    PeerUnavailable(PeerIssue issue,const char* message):TransferInterrupted(message),reason(issue){}
};
struct Stopped{};
void expect(bool ok){if(!ok)throw BadPeer{};}
void check(const Transfer& p){if(p.pause||p.cancel)throw Stopped{};}
constexpr unsigned maxQueries=80;
// Acquire one bounded batch per transfer, before sending a packet.
// Never seed identifiers from a clock, saved state or controller input.
class PeerIds {
    std::array<uint8_t,20+4*maxQueries+12> bytes{};
    size_t cursor=0;
public:
    explicit PeerIds(const Transfer& progress){
        progress.trace("dht-nonce");
#ifdef DEMENTRE_ORBIS
        auto result=platform::peerEntropy(bytes.data(),bytes.size(),[&](const char* stage){progress.trace(stage);});
        if(result.deviceError)progress.trace("rng-device-error",result.deviceError);
        if(result.moduleError)progress.trace("rng-module-error",result.moduleError);
        bool ready=result.source!=nullptr;
#else
        bool ready=RAND_bytes(bytes.data(),bytes.size())==1;
#endif
        if(!ready||std::all_of(bytes.begin(),bytes.end(),[&](uint8_t v){return v==bytes[0];}))
            throw TransferInterrupted("Нет системной энтропии для P2P");
        progress.trace("rng-ready");
    }
    S take(size_t n){
        if(n>bytes.size()-cursor)throw TransferInterrupted("Лимит запросов DHT");
        auto p=bytes.data()+cursor;
        cursor+=n;
        return S(reinterpret_cast<const char*>(p),n);
    }
};
#ifndef DEMENTRE_ORBIS
struct Socket {
    int fd;
    Socket(int type,const Transfer&):fd(::socket(AF_INET,type,0)){
        if(fd<0)throw TransferInterrupted("Ошибка сокета P2P");
        int flags=fcntl(fd,F_GETFL,0);
        if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0){
            ::close(fd);throw TransferInterrupted("Нет неблокирующего режима P2P");
        }
    }
    Socket(const Socket&)=delete;
    ~Socket(){::close(fd);}
};
#endif
using Address=sockaddr_in;
Address address(uint32_t ip,uint16_t port){
    Address a{};
#ifdef DEMENTRE_ORBIS
    a.sin_len=sizeof(a);
#endif
    a.sin_family=AF_INET;a.sin_addr.s_addr=ip;a.sin_port=port;
    return a;
}
bool same(Address a,Address b){
    return a.sin_addr.s_addr==b.sin_addr.s_addr&&a.sin_port==b.sin_port;
}
// A reply supplies up to 64 peers and discovery stops after reaching 16.
// Retain only the latest attempts of this one job, never in the log or DB.
constexpr size_t maxCandidates=80;
class PeerHistory {
    std::array<Address,maxCandidates> recent{};
    size_t count=0;
    size_t rank(Address peer)const{
        for(size_t i=count;i>0;--i)if(same(recent[i-1],peer))return i;
        return 0;
    }
public:
    void tried(Address peer){
        if(count==recent.size()){
            std::move(recent.begin()+1,recent.end(),recent.begin());
            --count;
        }
        recent[count++]=peer;
    }
    // Keep DHT order for new addresses, then try least recently used first.
    // Don't filter out the only peer when a small swarm is rediscovered.
    size_t prioritize(std::vector<Address>& peers)const{
        if(peers.size()>maxCandidates)throw TransferInterrupted("Слишком много адресов P2P");
        std::array<size_t,maxCandidates> ranks{};
        size_t known=0;
        for(size_t i=0;i<peers.size();++i){
            const auto addr=peers[i];
            const auto r=rank(addr);
            if(r)++known;
            size_t j=i;
            while(j&&ranks[j-1]>r){
                peers[j]=peers[j-1];ranks[j]=ranks[j-1];--j;
            }
            peers[j]=addr;ranks[j]=r;
        }
        return known;
    }
};
#ifdef DEMENTRE_ORBIS
// SceNet handles are not POSIX descriptors. Keep creation, I/O and close
// entirely inside libSceNet. See docs/NATIVE-API.md for option/error ABI.
constexpr int orbisNbio=0x1200;
constexpr int orbisDontWait=0x80;
constexpr int orbisConnectTimeout=0x1109;
// BSD boolean options may report a flag mask rather than the integer 1.
// The buffer starts at zero, including any bytes not filled by SceNet.
bool modeEnabled(int rc,OrbisNetSocklen_t length,int32_t value){
    return !rc&&(length==1||length==2||length==4)&&value>0;
}
static_assert(sizeof(OrbisNetSockaddr)==sizeof(Address)&&sizeof(Address)==16);
static_assert(SOL_SOCKET==0xffff&&SO_ERROR==0x1007);
OrbisNetSockaddr nativeAddress(Address addr){
    OrbisNetSockaddr result{};
    std::memcpy(&result,&addr,sizeof(addr));
    return result;
}
bool readAddress(const OrbisNetSockaddr& raw,OrbisNetSocklen_t length,Address& result){
    if(length!=sizeof(raw)||raw.sa_family!=ORBIS_NET_AF_INET)return false;
    std::memcpy(&result,&raw,sizeof(result));
    return true;
}
bool netError(int rc,int code){
    return uint32_t(rc)==(0x80410100u|uint32_t(code))||(rc==-1&&errno==code);
}
bool temporary(int rc){return netError(rc,EAGAIN)||netError(rc,EINTR);}
struct SocketFailure : TransferInterrupted {
    int code;
    S stage;
    SocketFailure(const S& message,int value)
        :TransferInterrupted(message+"  "+std::to_string(value)),code(value),stage(message){}
};
struct Socket {
    OrbisNetId fd;
    Socket(int type,const Transfer& progress,const SocketSample& sample={}){
        const bool udp=type==SOCK_DGRAM;
        fd=sceNetSocket(udp?"DementreDHT":"DementrePeer",ORBIS_NET_AF_INET,
                        udp?ORBIS_NET_SOCK_DGRAM:ORBIS_NET_SOCK_STREAM,0);
        progress.trace(udp?"udp-open":"tcp-open",fd<0?fd:0);
        if(fd<0)throw SocketFailure(udp?"Ошибка UDP":"Ошибка TCP",fd);
        int32_t mode=1;
        int rc=sceNetSetsockopt(fd,SOL_SOCKET,orbisNbio,&mode,sizeof(mode));
        progress.trace(udp?"udp-nbio":"tcp-nbio",rc);
        if(!rc){
            mode=0;
            OrbisNetSocklen_t len=sizeof(mode);
            int readback=sceNetGetsockopt(fd,SOL_SOCKET,orbisNbio,&mode,&len);
            progress.trace(udp?"udp-mode":"tcp-mode",readback);
            progress.trace(udp?"udp-length":"tcp-length",int(len));
            progress.trace(udp?"udp-value":"tcp-value",mode);
            if(sample){
                try{sample(udp,readback,len,mode);}
                catch(...){sceNetSocketClose(fd);throw;}
            }
            const bool nonblocking=modeEnabled(readback,len,mode);
            if(!udp){
                // Bound native connect even on consoles reporting a positive
                // NBIO mask. Never rely on an unconfirmed blocking socket.
                const int32_t timeoutUs=1500000;
                int timeout=sceNetSetsockopt(fd,SOL_SOCKET,orbisConnectTimeout,&timeoutUs,sizeof(timeoutUs));
                progress.trace("tcp-timeout",timeout);
                if(!nonblocking)rc=timeout;
            }else if(!nonblocking)progress.trace("udp-dontwait");
        }
        if(rc){
            sceNetSocketClose(fd);
            throw SocketFailure(udp?"UDP  неблокирующий режим":"TCP  неблокирующий режим",rc);
        }
    }
    Socket(const Socket&)=delete;
    ~Socket(){sceNetSocketClose(fd);}
    int sendPacket(View data,Address to)const{
        auto raw=nativeAddress(to);
        return sceNetSendto(fd,data.data(),data.size(),orbisDontWait,&raw,sizeof(raw));
    }
    int packet(char* data,size_t size,Address& from)const{
        OrbisNetSockaddr raw{};
        OrbisNetSocklen_t len=sizeof(raw);
        errno=0;
        auto n=sceNetRecvfrom(fd,data,size,orbisDontWait,&raw,&len);
        if(n>0&&!readAddress(raw,len,from))return 0;
        return n;
    }
};
#endif
bool publicNode(Address a){
    auto ip=ntohl(a.sin_addr.s_addr);
    unsigned first=ip>>24,second=(ip>>16)&255;
    return ntohs(a.sin_port)>=1024&&first>0&&first<224&&first!=127&&first!=10&&
        !(first==169&&second==254)&&!(first==172&&second>=16&&second<=31)&&
        !(first==192&&(second==168||second==0))&&!(first==100&&second>=64&&second<128)&&
        !(first==198&&(second==18||second==19));
}
uint32_t resolve(const char* host){
#ifdef DEMENTRE_ORBIS
    int pool=sceNetPoolCreate("DementreP2P",128*1024,0);
    if(pool<0)return 0;
    int resolver=sceNetResolverCreate("DementreP2P",pool,0);
    OrbisNetInAddr addr{};
    bool ok=resolver>=0&&sceNetResolverStartNtoa(resolver,host,&addr,0,1,0)>=0;
    if(resolver>=0)sceNetResolverDestroy(resolver);
    sceNetPoolDestroy(pool);
    return ok?addr.s_addr:0;
#else
    addrinfo hints{},*result=nullptr;
    hints.ai_family=AF_INET;hints.ai_socktype=SOCK_DGRAM;
    if(getaddrinfo(host,nullptr,&hints,&result)!=0)return 0;
    auto ip=reinterpret_cast<Address*>(result->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(result);return ip;
#endif
}
Address compact(View v){
    expect(v.size()==6);
    uint32_t ip;uint16_t port;
    std::memcpy(&ip,v.data(),4);std::memcpy(&port,v.data()+4,2);
    return address(ip,port);
}

// BEP 5. Only accept responses to our own outstanding transaction and address.
struct Reply {
    View data,tx,type,nodes;
    std::vector<Address> peers;
    char front()const{expect(!data.empty());return data.front();}
    void take(char c){expect(front()==c);data.remove_prefix(1);}
    View string(){
        size_t n=0;
        expect(front()>='0'&&front()<='9');
        while(front()!=':'){
            unsigned x=unsigned(front()-'0');expect(x<10&&n<=4096);
            n=n*10+x;data.remove_prefix(1);
        }
        take(':');expect(n<=data.size());
        auto v=data.substr(0,n);data.remove_prefix(n);return v;
    }
    void value(unsigned depth=0,bool result=false){
        expect(depth<=8);
        if(front()=='d'){
            take('d');
            while(front()!='e'){
                auto k=string();
                if(!depth&&k=="t")tx=string();
                else if(!depth&&k=="y")type=string();
                else if(result&&k=="nodes")nodes=string();
                else if(result&&k=="values"){
                    take('l');
                    while(front()!='e'){
                        auto item=string();
                        if(item.size()==6&&peers.size()<64)peers.push_back(compact(item));
                    }
                    take('e');
                }else value(depth+1,!depth&&k=="r");
            }
            take('e');
        }else if(front()=='l'){
            take('l');while(front()!='e')value(depth+1);take('e');
        }else if(front()=='i'){
            auto n=data.find('e');expect(n!=View::npos);data.remove_prefix(n+1);
        }else string();
    }
};
std::vector<Address> discover(const S& hash,const Transfer& progress,uint16_t localPort,PeerIds& ids){
    progress.trace("dht-socket");
    Socket udp(SOCK_DGRAM,progress);
    std::multimap<S,Address> todo;
    std::map<S,std::pair<Address,Clock::time_point>> pending;
    std::set<std::pair<uint32_t,uint16_t>> seen;
    std::vector<Address> peers;
    auto allowed=[&](Address node){
#ifndef DEMENTRE_ORBIS
        if(localPort)return ntohl(node.sin_addr.s_addr)==INADDR_LOOPBACK&&node.sin_port==htons(localPort);
#endif
        return publicNode(node);
    };
    auto add=[&](Address node,S id){
        if(!allowed(node)||seen.size()>=512||!seen.emplace(node.sin_addr.s_addr,node.sin_port).second)return;
        for(size_t i=0;i<id.size();++i)id[i]^=hash[i];
        todo.emplace(id,node);
    };
#ifndef DEMENTRE_ORBIS
    if(localPort)add(address(htonl(INADDR_LOOPBACK),htons(localPort)),{});
    else
#endif
    for(auto host:{"router.bittorrent.com","router.utorrent.com","dht.transmissionbt.com"}){
        check(progress);progress.trace("dht-dns");add(address(resolve(host),htons(6881)),{});
    }
    progress.trace("dht-hosts",int(todo.size()));
    if(todo.empty())throw PeerUnavailable(PeerIssue::Dns,"DHT: ошибка DNS");
    const auto query="d1:ad2:id20:"+ids.take(20)+"9:info_hash20:"+hash+"e1:q9:get_peers1:t4:";
    const auto end=Clock::now()+18s;
    unsigned sent=0,delivered=0,replies=0;
#ifdef DEMENTRE_ORBIS
    int sendError=0;
#endif
    while(Clock::now()<end&&peers.size()<16){
        check(progress);
        auto now=Clock::now();
        for(auto it=pending.begin();it!=pending.end();){
            if(it->second.second<now)it=pending.erase(it);else ++it;
        }
        while(!todo.empty()&&pending.size()<6&&sent<maxQueries){
            auto node=todo.begin()->second;todo.erase(todo.begin());
            auto tx=ids.take(4),data=query+tx+"1:y1:qe";
            ++sent;
#ifdef DEMENTRE_ORBIS
            if(sent==1)progress.trace("dht-first-send");
            const auto sentBytes=udp.sendPacket(data,node);
            if(sent==1)progress.trace("dht-first-result",sentBytes);
            if(sentBytes<0&&!sendError){
                sendError=sentBytes;
                progress.trace("dht-send",sentBytes);
            }
#else
            const auto sentBytes=sendto(udp.fd,data.data(),data.size(),0,reinterpret_cast<sockaddr*>(&node),sizeof(node));
#endif
            if(sentBytes==int(data.size())){
                ++delivered;
                pending.emplace(tx,std::make_pair(node,now+1800ms));
            }
        }
#ifdef DEMENTRE_ORBIS
        if(!delivered&&sendError)throw PeerUnavailable(PeerIssue::Udp,"Ошибка отправки UDP");
#endif
        if(pending.empty())break;
        Address from{};
        std::array<char,4096> buf{};
#ifdef DEMENTRE_ORBIS
        auto len=udp.packet(buf.data(),buf.size(),from);
        if(len<0){
            if(temporary(len)){std::this_thread::sleep_for(15ms);continue;}
            progress.trace("dht-recv",len);
            throw PeerUnavailable(PeerIssue::Udp,"Ошибка приёма UDP");
        }
#else
        pollfd event{udp.fd,POLLIN,0};
        const auto rc=poll(&event,1,100);
        if(rc<0&&errno==EINTR)continue;
        if(rc<0||(rc>0&&!(event.revents&POLLIN))){
            progress.trace("dht-poll",rc<0?errno:event.revents);
            throw TransferInterrupted("DHT недоступен. Проверьте сеть и повторите загрузку");
        }
        if(!rc)continue;
        socklen_t n=sizeof(from);
        auto len=recvfrom(udp.fd,buf.data(),buf.size(),0,reinterpret_cast<sockaddr*>(&from),&n);
#endif
        if(len<=0||size_t(len)>=buf.size())continue;
        try{
            Reply r{};r.data=View(buf.data(),size_t(len));r.value();
            auto it=pending.find(S(r.tx));
            if(!r.data.empty()||it==pending.end()||!same(it->second.first,from))continue;
            pending.erase(it);
            ++replies;
            if(r.type!="r")continue;
            for(auto p:r.peers)if(allowed(p)&&std::none_of(peers.begin(),peers.end(),[&](Address a){return same(a,p);}))
                peers.push_back(p);
            while(r.nodes.size()>=26){
                add(compact(r.nodes.substr(20,6)),S(r.nodes.substr(0,20)));
                r.nodes.remove_prefix(26);
            }
        }catch(const BadPeer&){}
    }
    progress.trace("dht-sent",int(delivered));
    progress.trace("dht-replies",int(replies));
    if(delivered&&!replies)throw PeerUnavailable(PeerIssue::Dht,"DHT не ответил. Проверьте доступ к UDP");
    return peers;
}

uint32_t integer(View bytes){
    expect(bytes.size()>=4);uint32_t n;std::memcpy(&n,bytes.data(),4);return ntohl(n);
}
S number(uint32_t n){n=htonl(n);return S(reinterpret_cast<const char*>(&n),4);}

// BEP 10 negotiation and BEP 9 data headers. Never treat a peer-supplied
// size as an allocation bound before checking it against the descriptor cap.
constexpr unsigned maxInfo=2*1024*1024-8;
constexpr unsigned metaBlock=16384;
struct MetaHeader {
    unsigned extension=0,size=0,type=UINT32_MAX,index=UINT32_MAX;
    View payload;
    explicit MetaHeader(View msg,bool handshake){
        Reply r{};r.data=msg;
        bool mapped=false;
        auto number=[&]{
            r.take('i');
            unsigned n=0;
            expect(r.front()>='0'&&r.front()<='9');
            while(r.front()!='e'){
                unsigned v=unsigned(r.front()-'0');
                expect(v<=9&&n<=(maxInfo-v)/10);
                n=n*10+v;r.data.remove_prefix(1);
            }
            r.take('e');return n;
        };
        r.take('d');
        while(r.front()!='e'){
            auto key=r.string();
            if(handshake&&key=="m"){
                expect(!mapped);mapped=true;
                r.take('d');
                while(r.front()!='e'){
                    auto name=r.string();
                    if(name=="ut_metadata"){expect(!extension);extension=number();expect(extension!=0);}
                    else r.value(1);
                }
                r.take('e');
            }else if(key==(handshake?"metadata_size":"total_size")){expect(!size);size=number();expect(size!=0);}
            else if(!handshake&&key=="msg_type"){expect(type==UINT32_MAX);type=number();}
            else if(!handshake&&key=="piece"){expect(index==UINT32_MAX);index=number();}
            else r.value(1);
        }
        r.take('e');payload=r.data;
        expect(size&&size<=maxInfo);
        if(handshake)expect(extension&&extension<256&&payload.empty());
        else expect(type==1&&index<=(size-1)/metaBlock&&payload.size()==std::min(metaBlock,size-index*metaBlock));
    }
};
S rawInfoHash(View url){
    if(!catalogMagnet(url))throw std::runtime_error("Недопустимый magnet");
    url.remove_prefix(btihPrefix.size());
    auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
    S hash;
    for(size_t i=0;i<url.size();i+=2)hash.push_back(char((digit(url[i])<<4)|digit(url[i+1])));
    return hash;
}
S checkedMetadata(const S& info,const S& hash){
    unsigned char digest[20];unsigned n=0;
    expect(!info.empty()&&info.size()<=maxInfo&&hash.size()==20&&
           EVP_Digest(info.data(),info.size(),digest,&n,EVP_sha1(),nullptr)==1&&n==20&&
           std::memcmp(digest,hash.data(),20)==0);
    S descriptor="d4:info"+info+"e";
    // A matching hash establishes swarm identity only. Validate the package
    // structure and reject private metadata before any cache or queue write.
    auto pkg=DescriptorReader(descriptor).parse();
    expect(pkg.infoHash==hash);
    if(pkg.privateTorrent)throw std::runtime_error("Закрытая раздача не поддерживается");
    return descriptor;
}

// A single allocation per active transfer, including reconnects. Never
// expose bytes from the previous peer until every new block is accounted for.
class PieceWindow {
    static constexpr size_t block=16384;
    struct Slot {size_t pos=0,length=0;};
    std::array<Slot,16> waiting{};
    std::unique_ptr<char[]> data;
    size_t capacity=0,length=0,requested=0,received=0;
    unsigned pending=0;
public:
    void start(size_t n){
        if(!n||n>16u*1024*1024)throw TransferInterrupted("Недопустимый размер части");
        if(!data){
            data.reset(new(std::nothrow) char[n]);
            if(!data)throw TransferInterrupted("Не хватает памяти для части торрента");
            capacity=n;
        }
        if(n>capacity)throw TransferInterrupted("Изменился размер части");
        length=n;requested=received=pending=0;waiting={};
    }
    bool outstanding()const{return pending!=0;}
    bool complete()const{return length&&received==length;}
    bool request(size_t& pos,size_t& count){
        if(requested==length||pending==waiting.size())return false;
        auto slot=std::find_if(waiting.begin(),waiting.end(),[](auto x){return !x.length;});
        expect(slot!=waiting.end());
        pos=requested;
        count=std::min(block,length-pos);
        *slot={pos,count};requested+=count;++pending;
        return true;
    }
    size_t put(size_t pos,View bytes){
        auto slot=std::find_if(waiting.begin(),waiting.end(),[&](auto x){return x.length&&x.pos==pos;});
        expect(slot!=waiting.end()&&slot->length==bytes.size()&&pos<length&&bytes.size()<=length-pos);
        std::memcpy(data.get()+pos,bytes.data(),bytes.size());
        slot->length=0;--pending;
        received+=bytes.size();
        return received;
    }
    View verified(View hash)const{
        expect(complete()&&!pending&&hash.size()==20);
        unsigned char digest[EVP_MAX_MD_SIZE];unsigned n=0;
        if(EVP_Digest(data.get(),length,digest,&n,EVP_sha1(),nullptr)!=1||n!=20)
            throw TransferInterrupted("Ошибка проверки хеша части");
        if(std::memcmp(digest,hash.data(),20)!=0)throw BadPeer{"peer-bad-piece"};
        return {data.get(),length};
    }
};

// A new connection starts choked and has no access to the prior peer's
// window. Exercise this same state machine with in-memory frames on Orbis.
class PeerStream {
    bool choked=true,firstFrame=true,firstBlock=true,firstPiece=true;
public:
    template<class Send,class Read>
    View next(size_t index,const TorrentPackage& pkg,PieceWindow& window,Transfer& progress,
              Clock::time_point& deadline,const char*& timeout,Send send,Read read){
        expect(index<pkg.pieces.size()/20);
        progress.pieceKiB=0;
        timeout=choked?"peer-choked":"peer-data-wait";
        deadline=Clock::now()+12s;
        bool active=false;
        unsigned control=0;
        while(!active||!window.complete()){
            check(progress);
            if(!choked&&!active){
                const auto length=pkg.pieceBytes(index);
                if(firstBlock)progress.trace("peer-window",int(length));
                window.start(length);
                active=true;
                deadline=Clock::now()+12s;
            }
            size_t offset,n;
            // Do not fill the 16 slots until this peer has returned a
            // correctly framed first block. Reconnects restart with one.
            while(!choked&&(!firstBlock||!window.outstanding())&&window.request(offset,n)){
                char req[17]={0,0,0,13,6};
                const uint32_t fields[]={htonl(uint32_t(index)),htonl(uint32_t(offset)),htonl(uint32_t(n))};
                std::memcpy(req+5,fields,sizeof(fields));
                send(View(req,sizeof(req)));
                if(firstBlock){
                    progress.peerStage=PeerStage::Requested;
                    progress.trace("peer-request",int(n));
                }
            }
            const View msg=read();
            if(++control>4096)throw BadPeer{"peer-control-limit"};
            if(msg.empty())continue;
            const auto type=uint8_t(msg[0]);
            if(firstFrame){progress.trace("peer-frame",type);firstFrame=false;}
            if(type==0||type==1){
                expect(msg.size()==1);
                if(type==0&&active&&window.outstanding())throw BadPeer{"peer-choked"};
                choked=type==0;
                timeout=choked?"peer-choked":"peer-data-wait";
                continue;
            }
            if(type==5){
                if(1+index/8>=msg.size()||!(uint8_t(msg[1+index/8])&(0x80>>(index%8))))
                    throw BadPeer{"peer-missing"};
                continue;
            }
            if(type!=7)continue;
            expect(active&&!choked&&msg.size()>9&&msg.size()<=9+16384&&integer(msg.substr(1))==index);
            const auto received=window.put(integer(msg.substr(5)),msg.substr(9));
            if(firstBlock){
                progress.peerStage=PeerStage::Receiving;
                progress.trace("peer-block",int(received));
                firstBlock=false;
            }
            control=0;
            progress.pieceKiB=unsigned(received>>10);
            deadline=Clock::now()+12s;
        }
        if(firstPiece)progress.trace("peer-hash",int(index));
        auto bytes=window.verified(View(pkg.pieces).substr(index*20,20));
        firstPiece=false;
        return bytes;
    }
};

class Peer {
    Socket tcp;
    Transfer& progress;
    // The returned view is consumed before the next read. The worker has a
    // dedicated 2 MiB stack. No allocation per TCP frame or request block.
    std::array<char,65536> frame;
    Clock::time_point deadline;
    const char* timeout="peer-connect-wait";
    void ready(short events){
#ifdef DEMENTRE_ORBIS
        (void)events;
        check(progress);
        if(Clock::now()>=deadline)throw BadPeer{timeout};
#else
        while(Clock::now()<deadline){
            check(progress);
            pollfd p{tcp.fd,events,0};
            auto rc=poll(&p,1,100);
            if(rc>0){expect((p.revents&events)!=0);return;}
            expect(rc==0||errno==EINTR);
        }
        throw BadPeer{};
#endif
    }
    void sendAll(View bytes){
        while(!bytes.empty()){
            ready(POLLOUT);
#ifdef DEMENTRE_ORBIS
            errno=0;
            auto count=sceNetSend(tcp.fd,bytes.data(),bytes.size(),orbisDontWait);
            if(temporary(count)){std::this_thread::sleep_for(4ms);continue;}
            if(count<0)progress.trace("tcp-send",count);
#else
            auto count=send(tcp.fd,bytes.data(),bytes.size(),MSG_NOSIGNAL);
            if(count<0&&(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR))continue;
#endif
            expect(count>0&&size_t(count)<=bytes.size());bytes.remove_prefix(size_t(count));
        }
    }
    View read(size_t n){
        expect(n<=frame.size());
        for(size_t pos=0;pos<n;){
            ready(POLLIN);
#ifdef DEMENTRE_ORBIS
            errno=0;
            auto got=sceNetRecv(tcp.fd,frame.data()+pos,n-pos,orbisDontWait);
            if(temporary(got)){std::this_thread::sleep_for(4ms);continue;}
            if(got<0)progress.trace("tcp-recv",got);
#else
            auto got=recv(tcp.fd,frame.data()+pos,n-pos,0);
            if(got<0&&(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR))continue;
#endif
            if(got<=0)throw BadPeer{got?"peer-recv":"peer-eof"};
            expect(size_t(got)<=n-pos);
            pos+=size_t(got);
        }
        return {frame.data(),n};
    }
    View message(){
        const auto n=integer(read(4));
        if(n>frame.size())throw BadPeer{"peer-oversize"};
        return read(n);
    }
    PeerStream stream;
public:
    Peer(Address addr,const S& hash,const S& id,Transfer& p,bool metadataOnly=false):tcp(SOCK_STREAM,p),progress(p){
        deadline=Clock::now()+6s;
#ifdef DEMENTRE_ORBIS
        auto target=nativeAddress(addr);
        // Bound time lost to stale DHT entries. A successful connect gets
        // a separate handshake deadline, even when it took the full budget.
        deadline=Clock::now()+3s;
        uint32_t pollUs=15000;
        errno=0;
        int rc=sceNetConnect(tcp.fd,&target,sizeof(target));
        while(rc){
            if(!netError(rc,EINPROGRESS)&&!netError(rc,EALREADY)&&!netError(rc,ENOTCONN)&&!temporary(rc)){
                p.trace("tcp-connect",rc);
                throw BadPeer{"peer-refused"};
            }
            ready(POLLOUT);
            if(sceKernelUsleep(pollUs)!=0)throw TransferInterrupted("Таймер подключения P2P недоступен");
            pollUs=std::min(60000u,pollUs*2);
            ready(POLLOUT);
            // SO_ERROR can be zero while a nonblocking connection is pending.
            int32_t error=0;
            OrbisNetSocklen_t size=sizeof(error);
            int status=sceNetGetsockopt(tcp.fd,SOL_SOCKET,SO_ERROR,&error,&size);
            if(status||size!=sizeof(error)||error){
                p.trace("tcp-error",status?status:error);
                throw BadPeer{"peer-refused"};
            }
            OrbisNetSockaddr raw{};
            size=sizeof(raw);
            errno=0;
            rc=sceNetGetpeername(tcp.fd,&raw,&size);
            Address connected{};
            if(!rc)expect(readAddress(raw,size,connected)&&same(connected,addr));
        }
#else
        if(connect(tcp.fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0){
            expect(errno==EINPROGRESS);
            ready(POLLOUT);
            int err=0;socklen_t len=sizeof(err);
            expect(getsockopt(tcp.fd,SOL_SOCKET,SO_ERROR,&err,&len)==0&&err==0);
        }
#endif
        deadline=Clock::now()+6s;
        timeout="peer-handshake";
        const S header="\x13" "BitTorrent protocol";
        // BEP 10 bit 20. Our local ut_metadata ID is 1, independent of the
        // remote ID which we must use in outgoing requests.
        S reserved(8,0);
        if(metadataOnly)reserved[5]=0x10;
        sendAll(header+reserved+hash+id);
        auto answer=read(68);
        expect(answer.substr(0,20)==header&&answer.substr(28,20)==hash&&answer.substr(48)!=id);
        if(metadataOnly)expect((uint8_t(answer[25])&0x10)!=0);
        else sendAll(number(1)+"\x02");
    }
    S metadata(const S& hash){
        auto sendFrame=[&](unsigned extension,const S& body){
            sendAll(number(uint32_t(body.size()+2))+char(20)+char(extension)+body);
        };
        unsigned skipped=0;
        auto receiveFrame=[&](unsigned extension){
            for(;;){
                auto msg=message();
                if(msg.size()>=2&&msg[0]==20&&uint8_t(msg[1])==extension)return msg;
                expect(++skipped<=128);
            }
        };
        timeout="peer-metadata-wait";
        const auto end=Clock::now()+45s;
        deadline=Clock::now()+8s;
        sendFrame(0,"d1:md11:ut_metadatai1eee");
        const auto hello=receiveFrame(0);
        const MetaHeader remote(View(hello).substr(2),true);
        S info;
        info.reserve(remote.size);
        for(unsigned i=0;info.size()<remote.size;++i){
            deadline=std::min(end,Clock::now()+8s);
            sendFrame(remote.extension,"d8:msg_typei0e5:piecei"+std::to_string(i)+"ee");
            const auto response=receiveFrame(1);
            const MetaHeader part(View(response).substr(2),false);
            expect(part.index==i&&part.size==remote.size);
            info.append(part.payload.data(),part.payload.size());
        }
        return checkedMetadata(info,hash);
    }
    View piece(size_t index,const TorrentPackage& pkg,PieceWindow& window){
        return stream.next(index,pkg,window,progress,deadline,timeout,
            [&](View request){sendAll(request);},[&]{return message();});
    }
};
DownloadResult receive(const TorrentPackage& pkg,const std::filesystem::path& path,
                       uint64_t offset,Transfer& p,uint16_t localPort,PieceWindow& window,PeerHistory& history){
    if(pkg.privateTorrent)throw std::runtime_error("Для закрытой раздачи нужен трекер");
    if(pkg.pieceSize>16*1024*1024)throw std::runtime_error("Часть торрента больше 16 МиБ");
    p.total=pkg.size;p.bytes=offset;p.transport=Transport::Peer;
    if(offset==pkg.size)return DownloadResult::Complete;
    if(offset>pkg.size)throw std::runtime_error("Неверный размер частичной загрузки");
    if(platform::systemInfo().networkError)throw TransferInterrupted("Не удалось запустить сетевую службу");
    if(platform::currentNetwork().link==false)throw PeerUnavailable(PeerIssue::Offline,"Сеть недоступна");
    std::optional<io::Writer> writer;
    auto flush=[&]{
        if(!writer)return;
        bool ok=writer->sync();
        ok=writer->close()&&ok;
        p.trace("peer-flush",ok?0:-1);
        if(!ok)throw TransferInterrupted("Ошибка сохранения PKG");
    };
    try{
        check(p);
        p.trace("dht-start");
        PeerIds ids(p);
        auto candidates=discover(pkg.infoHash,p,localPort,ids);
        p.trace("dht-found",int(candidates.size()));
        p.peerCount=unsigned(candidates.size());
        if(candidates.empty())throw PeerUnavailable(PeerIssue::Empty,"DHT не нашёл пиров");
        p.trace("peer-seen",int(history.prioritize(candidates)));
        auto peerId="-DS0700-"+ids.take(12);
        uint64_t done=offset;
        auto start=Clock::now();
        auto lastPiece=start;
        auto lastSync=start;
        uint64_t synced=offset;
        // Never create a new file at a nonzero offset after the retry delay.
        // Writer checks the length again on the opened descriptor.
        try{
            auto fileOffset=offset||io::exists(path)?std::optional<uint64_t>(offset):std::nullopt;
            writer.emplace(path,fileOffset);
        }catch(const std::exception&){
            throw TransferInterrupted("Не удалось открыть частичную загрузку. Проверьте файл и место");
        }
        auto& output=*writer;
        for(auto remote:candidates){
            check(p);
            if(Clock::now()-lastPiece>=90s){
                p.trace("peer-budget");
                throw PeerUnavailable(PeerIssue::Stalled,"Нет прогресса от пиров");
            }
            ++p.peerAttempt;
            history.tried(remote);
            auto attempt=Clock::now();
            try{
                p.peerStage=PeerStage::Waiting;
                p.trace("peer-connect",int(p.peerAttempt.load()));
                Peer peer(remote,pkg.infoHash,peerId,p);p.peers=1;
                p.trace("peer-ready",int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-attempt).count()));
                const auto peerStart=done;
                while(done<pkg.size){
                    const size_t index=(pkg.start+done)/pkg.pieceSize;
                    if(done==peerStart)p.trace("piece-begin",int(index));
                    auto piece=peer.piece(index,pkg,window);
                    auto skip=pkg.start+done-index*pkg.pieceSize;
                    const size_t prefix=index==pkg.first()?pkg.prefix():0;
                    expect(skip>=prefix&&skip<piece.size());
                    if(skip>prefix){
                        p.trace("piece-resume",int(skip-prefix));
                        checkPartialPiece(path,done,piece.substr(prefix,skip-prefix));
                    }
                    auto n=std::min<uint64_t>(piece.size()-skip,pkg.size-done);
                    auto side=[&](const char* ext){return path.parent_path()/(path.stem().string()+ext);};
                    check(p);
                    if(done==peerStart)p.trace("piece-verified",int(piece.size()));
                    if(prefix)io::replace(side(".prefix"),piece.data(),prefix);
                    if(index==pkg.last()&&pkg.suffix())io::replace(side(".suffix"),piece.data()+skip+n,pkg.suffix());
                    if(!output.write(piece.data()+skip,n)){
                        p.trace("piece-io-error",output.errorCode());
                        throw TransferInterrupted("Ошибка записи PKG. Проверьте свободное место");
                    }
                    if(done==peerStart)p.trace("piece-written",int(n));
                    done+=n;p.bytes=done;p.pieceKiB=0;
                    if(done<pkg.size&&(done-synced>=(128ull<<20)||Clock::now()-lastSync>=30s)){
                        if(!output.sync()){
                            p.trace("piece-io-error",-1);
                            throw TransferInterrupted("Не удалось сохранить данные на диске");
                        }
                        synced=done;lastSync=Clock::now();
                        p.trace("piece-synced-mib",int(done>>20));
                    }
                    auto elapsed=[&]{return uint64_t(1+std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count());};
                    while(p.limit&&(done-offset)*1000/p.limit>elapsed()){
                        check(p);std::this_thread::sleep_for(40ms);
                    }
                    lastPiece=Clock::now();
                    p.speed=(done-offset)*1000/elapsed();
                }
                p.peers=0;
                flush();
                return DownloadResult::Complete;
            }catch(const BadPeer& failure){
                p.trace(failure.reason,int(p.pieceKiB.load()));
                p.trace("peer-drop",int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-attempt).count()));
                p.peers=0;p.speed=0;p.pieceKiB=0;
            }
        }
        throw PeerUnavailable(PeerIssue::Exhausted,"Пиры недоступны или нет нужной части");
    }catch(const TransferInterrupted&){
        p.peers=0;
        flush();
        throw;
    }catch(const Stopped&){
        p.peers=0;
        if(!p.cancel)flush();
        return p.cancel?DownloadResult::Cancelled:DownloadResult::Paused;
    }catch(...){
        p.peers=0;
        flush();
        throw;
    }
}
#ifdef DEMENTRE_ORBIS
void waitRetry(uint32_t us){
    if(sceKernelUsleep(us)!=0)throw TransferInterrupted("Таймер повтора P2P недоступен");
}
// The same worker keeps the job, not the sockets. receive() has already
// synced and closed the last complete piece before we wait. There is no
// detached timer that can outlive a pause or start a different queue item.
template<class Attempt,class Now,class Sleep>
DownloadResult retryPeers(Transfer& p,uint64_t offset,Attempt attempt,Now now,Sleep sleep){
    unsigned retries=0;
    for(;;){
        if(p.pause||p.cancel)return p.cancel?DownloadResult::Cancelled:DownloadResult::Paused;
        try{
            return attempt(offset);
        }catch(const PeerUnavailable& error){
            const auto deadline=now()+10s;
            offset=p.bytes.load();
            p.peers=0;p.speed=0;p.peerCount=0;p.peerAttempt=0;p.pieceKiB=0;
            p.retryIssue=error.reason;
            p.trace("peer-retry-wait",int(error.reason));
            for(;;){
                if(p.pause||p.cancel){
                    p.retrySeconds=0;
                    p.trace("peer-retry-stop",p.cancel?2:1);
                    return p.cancel?DownloadResult::Cancelled:DownloadResult::Paused;
                }
                const auto left=deadline-now();
                if(left<=Clock::duration::zero())break;
                const auto us=std::chrono::duration_cast<std::chrono::microseconds>(left).count();
                p.retrySeconds=unsigned((us+999999)/1000000);
                sleep(uint32_t(std::min<int64_t>(us,50000)));
            }
            p.retrySeconds=0;
            p.trace("peer-retry",int(++retries));
            p.trace("resume-mib",int(offset>>20));
        }
    }
}
#endif
}
S resolveCatalogMagnet(const S& location,Transfer& p){
#ifdef DEMENTRE_ORBIS
    const auto hash=rawInfoHash(location);
    if(platform::systemInfo().networkError)throw TransferInterrupted("Не удалось запустить сетевую службу");
    S descriptor;
    PeerHistory history;
    try{
        auto result=retryPeers(p,0,[&](uint64_t)->DownloadResult{
            check(p);
            if(platform::currentNetwork().link==false)throw PeerUnavailable(PeerIssue::Offline,"Сеть недоступна");
            PeerIds ids(p);
            auto candidates=discover(hash,p,0,ids);
            p.trace("magnet-peers",int(candidates.size()));
            if(candidates.empty())throw PeerUnavailable(PeerIssue::Empty,"DHT не нашёл пиров");
            p.trace("peer-seen",int(history.prioritize(candidates)));
            auto peerId="-DS0700-"+ids.take(12);
            const auto end=Clock::now()+60s;
            for(auto remote:candidates){
                check(p);
                if(Clock::now()>=end)break;
                history.tried(remote);
                try{
                    Peer peer(remote,hash,peerId,p,true);
                    descriptor=peer.metadata(hash);
                    p.trace("magnet-bytes",int(descriptor.size()));
                    return DownloadResult::Complete;
                }catch(const BadPeer& e){p.trace(e.reason);}
            }
            throw PeerUnavailable(PeerIssue::Exhausted,"Нет метаданных от пиров");
        },Clock::now,waitRetry);
        if(result!=DownloadResult::Complete)throw Stopped{};
    }catch(const Stopped&){throw TransferInterrupted("Запрос отменён");}
    return descriptor;
#else
    (void)location;(void)p;
    throw std::runtime_error("Для magnet требуется Orbis");
#endif
}
DownloadResult downloadPeers(const TorrentPackage& pkg,const std::filesystem::path& path,uint64_t offset,Transfer& p){
    PieceWindow window;
    PeerHistory history;
#ifdef DEMENTRE_ORBIS
    return retryPeers(p,offset,[&](uint64_t saved){
        return receive(pkg,path,saved,p,0,window,history);
    },Clock::now,waitRetry);
#else
    return receive(pkg,path,offset,p,0,window,history);
#endif
}
#ifdef DEMENTRE_ORBIS
void checkPeerSession(const platform::Checkpoint& step){
    auto verify=[](bool pass){if(!pass)throw std::runtime_error("peer session");};
    step("session-order");
    // Two batches of 22, with 15 attempted before the first retry.
    // The addresses are synthetic loopback endpoints, never opened.
    PeerHistory history;
    std::vector<Address> batch;
    auto endpoint=[](unsigned port){return address(htonl(INADDR_LOOPBACK),htons(3000+port));};
    for(unsigned i=0;i<22;++i)batch.push_back(endpoint(i));
    verify(!history.prioritize(batch));
    for(unsigned i=0;i<15;++i)history.tried(batch[i]);
    std::reverse(batch.begin(),batch.begin()+15);
    verify(history.prioritize(batch)==15);
    for(unsigned i=0;i<22;++i)verify(same(batch[i],endpoint((15+i)%22)));
    for(unsigned i=0;i<17;++i)history.tried(batch[i]);
    verify(history.prioritize(batch)==22&&same(batch.front(),endpoint(10)));
    for(unsigned i=0;i<maxCandidates;++i)history.tried(endpoint(100+i));
    verify(!history.prioritize(batch));

    step("session-frames");
    constexpr size_t index=9,block=16384;
    TorrentPackage pkg;
    S source(2*block+3,'x');
    source[block]='y';source.back()='z';
    pkg.pieceSize=source.size();pkg.total=pkg.size=(index+1)*pkg.pieceSize;
    pkg.pieces.resize((index+1)*20);
    unsigned char hash[EVP_MAX_MD_SIZE];unsigned n=0;
    verify(EVP_Digest(source.data(),source.size(),hash,&n,EVP_sha1(),nullptr)==1&&n==20);
    std::memcpy(pkg.pieces.data()+20*index,hash,n);
    const S unchoke(1,char(1)),choke(1,char(0));
    const S bitfield=S(1,char(5))+char(0)+char(0x40);
    auto part=[&](size_t pos){return S(1,char(7))+number(index)+number(pos)+source.substr(pos,block);};
    const auto first=part(0),middle=part(block),tail=part(2*block);
    PieceWindow window;
    Transfer local;
    auto exchange=[&](std::initializer_list<View> frames,bool complete,const char* failure){
        PeerStream peer;
        auto current=frames.begin();
        unsigned sent=0;
        auto send=[&](View req){
            verify(req.size()==17&&integer(req)==13&&req[4]==6&&integer(req.substr(5))==index);
            verify(sent<3&&integer(req.substr(9))==sent*block&&integer(req.substr(13))==(sent==2?3u:block));
            verify(sent==0||local.pieceKiB==16);
            ++sent;
        };
        auto read=[&]{
            verify(current!=frames.end());
            if(*current==first)verify(sent==1);
            if(*current==tail)verify(sent==3);
            return *current++;
        };
        const char* timeout=nullptr;
        Clock::time_point deadline{};
        try{
            auto bytes=peer.next(index,pkg,window,local,deadline,timeout,send,read);
            verify(complete&&bytes==source&&sent==3&&current==frames.end());
        }catch(const BadPeer& error){
            verify(!complete&&View(error.reason)==failure&&current==frames.end());
        }
    };
    exchange({bitfield,unchoke,first,tail,middle},true,"");
    step("session-switch");
    // Leave slots in flight, then connect a peer that did not get any requests.
    exchange({unchoke,first,choke},false,"peer-choked");
    exchange({middle},false,"peer-protocol");
    exchange({S(3,char(1))},false,"peer-protocol");
    exchange({S(1,char(5))+char(0)+char(0)},false,"peer-missing");
    exchange({unchoke,first,tail,middle},true,"");
    exchange({unchoke,first,middle,tail},true,"");
}
void checkPeerBuffers(const platform::Checkpoint& step){
    // Exercise the same request window as the live download, but keep
    // fixture bytes entirely in memory. A new piece invalidates all slots.
    step("blocks-window");
    PieceWindow window;
    constexpr size_t block=16384;
    S source(16*block+17,'\0');
    for(size_t i=0;i<source.size();++i)source[i]=char((i+i/block)%251);
    auto digest=[](View bytes){
        unsigned char hash[EVP_MAX_MD_SIZE];unsigned n=0;
        if(EVP_Digest(bytes.data(),bytes.size(),hash,&n,EVP_sha1(),nullptr)!=1||n!=20)
            throw std::runtime_error("SHA-1");
        return S(reinterpret_cast<const char*>(hash),n);
    };
    auto rejected=[](auto operation){
        try{operation();}catch(const BadPeer&){return;}
        throw std::runtime_error("Некорректный блок принят");
    };
    try{
        const auto hash=digest(source);
        const char* previous=nullptr;
        for(unsigned pass=0;pass<128;++pass){
            window.start(source.size());
            size_t pos=0,n=0;
            for(size_t i=0;i<16;++i)
                expect(window.request(pos,n)&&pos==i*block&&n==block);
            expect(!window.request(pos,n));
            for(size_t i=16;i>0;--i){
                auto off=(i-1)*block;
                window.put(off,View(source).substr(off,block));
            }
            expect(window.request(pos,n)&&pos==16*block&&n==17);
            window.put(pos,View(source).substr(pos));
            auto result=window.verified(hash);
            expect(result==source&&(!previous||previous==result.data()));
            previous=result.data();
        }
        step("blocks-restart");
        size_t pos=0,n=0;
        window.start(source.size());
        expect(window.request(pos,n));
        window.put(0,View(source).substr(0,n));
        rejected([&]{window.put(0,View(source).substr(0,n));});
        rejected([&]{window.verified(hash);});
        expect(window.request(pos,n));
        window.start(17);
        rejected([&]{window.put(pos,View(source).substr(0,n));});
        expect(window.request(pos,n)&&!pos&&n==17);
        rejected([&]{window.put(0,View(source).substr(0,16));});
        rejected([&]{window.put(UINT32_MAX,View(source).substr(0,17));});
        const auto tail=View(source).substr(0,n);
        window.put(0,tail);
        rejected([&]{window.verified(hash);});
        expect(window.verified(digest(tail))==tail);
    }catch(const BadPeer&){throw std::runtime_error("Ошибка буфера торрента");}
}
void checkMagnetMetadata(const platform::Checkpoint& step){
    auto reject=[](auto operation){
        try{operation();}catch(const BadPeer&){return;}
        throw std::runtime_error("Ошибочные метаданные приняты");
    };
    try{
        step("magnet-frame");
        const S info="d6:lengthi4e4:name9:probe.pkg12:piece lengthi4e6:pieces20:"+S(20,'x')+"e";
        const S size=std::to_string(info.size());
        const S hello="d1:md11:ut_metadatai7ee13:metadata_sizei"+size+"ee";
        const S data="d8:msg_typei1e5:piecei0e10:total_sizei"+size+"ee"+info;
        const MetaHeader remote(hello,true),part(data,false);
        expect(remote.extension==7&&part.index==0&&part.size==remote.size&&part.payload==info);
        reject([]{MetaHeader("d1:md11:ut_metadatai1ee13:metadata_sizei2097153ee",true);});
        reject([&]{MetaHeader(View(data).substr(0,data.size()-1),false);});
        reject([&]{MetaHeader("d8:msg_typei1e5:piecei1e10:total_sizei"+size+"ee"+info,false);});
        step("magnet-hash");
        const S descriptor="d4:info"+info+"e";
        const auto hash=DescriptorReader(descriptor).parse().infoHash;
        expect(checkedMetadata(info,hash)==descriptor);
        expect(rawInfoHash(S(btihPrefix)+S(40,'a'))==S(20,char(0xaa)));
        expect(matchesMagnet(S(btihPrefix)+S(40,'a'),S(20,char(0xaa)))&&
               !matchesMagnet(S(btihPrefix)+S(40,'a'),S(20,char(0xab))));
        reject([&]{checkedMetadata(info+"x",hash);});
    }catch(const BadPeer&){throw std::runtime_error("Ошибка протокола magnet");}
}
unsigned checkPeerRetry(const platform::Checkpoint& step){
    // Exercise the real Orbis timer once. All transfer attempts are local
    // callbacks, with no files, database, network or real download involved.
    auto verify=[](bool ok){if(!ok)throw std::runtime_error("peer retry policy");};
    step("retry-clock");
    Transfer local;
    constexpr uint64_t saved=4ull<<20;
    unsigned attempts=0;
    auto start=Clock::now();
    auto result=retryPeers(local,0,[&](uint64_t offset){
        if(++attempts==1){
            verify(!offset);
            local.bytes=saved;local.peerCount=5;local.pieceKiB=16;
            throw PeerUnavailable(PeerIssue::Exhausted,"fixture");
        }
        verify(offset==saved&&!local.retrySeconds&&!local.peerCount&&!local.pieceKiB);
        return DownloadResult::Complete;
    },Clock::now,waitRetry);
    auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();
    verify(result==DownloadResult::Complete&&attempts==2&&elapsed>=10000&&elapsed<11000);

    // Drive the same loop with a deterministic clock at the deadline.
    step("retry-pause");
    for(bool cancel:{false,true}){
        local.reset();attempts=0;
        Clock::time_point tick{};
        auto attempt=[&](uint64_t offset)->DownloadResult{
            verify(++attempts<=2&&offset==saved);
            local.bytes=offset;
            throw PeerUnavailable(PeerIssue::Empty,"fixture");
        };
        auto advance=[&](uint32_t us){
            verify(us>0&&us<=50000&&local.retrySeconds>0&&local.retrySeconds<=10);
            tick+=std::chrono::microseconds(us);
            if(tick.time_since_epoch()==20s){
                verify(local.retrySeconds==1);
                if(cancel)local.cancel=true;
                else local.pause=true;
            }
        };
        auto now=[&]{return tick;};
        auto stopped=retryPeers(local,saved,attempt,now,advance);
        verify(stopped==(cancel?DownloadResult::Cancelled:DownloadResult::Paused)&&
               attempts==2&&!local.retrySeconds&&local.bytes==saved);
        tick+=1min;
        verify(retryPeers(local,saved,attempt,now,advance)==stopped&&attempts==2);
    }
    step("retry-permanent");
    local.reset();
    bool blocked=false;
    try{
        retryPeers(local,saved,[](uint64_t)->DownloadResult{throw TransferInterrupted("disk");},
                   Clock::now,[](uint32_t){throw std::runtime_error("unexpected retry");});
    }catch(const TransferInterrupted&){blocked=true;}
    verify(blocked&&!local.retrySeconds);
    return unsigned(elapsed);
}
void checkPeerSockets(const platform::Checkpoint& step,Log* log,const SocketSample& sample){
    if(int rc=platform::systemInfo().networkError)throw platform::NativeError("SceNet",rc);
    Transfer p;
    p.log=log;
    try{
        step("p2p-mode");
        if(!modeEnabled(0,4,1)||!modeEnabled(0,4,4)||!modeEnabled(0,1,1)||
           modeEnabled(0,4,0)||modeEnabled(0,0,1)||modeEnabled(-1,4,1))
            throw platform::NativeError("Проверка SO_NBIO",EINVAL);
        step("p2p-udp");
        Socket udp(SOCK_DGRAM,p,sample);
        step("p2p-bind");
        const auto local=htonl(INADDR_LOOPBACK);
        auto raw=nativeAddress(address(local,0));
        if(int rc=sceNetBind(udp.fd,&raw,sizeof(raw)))throw platform::NativeError("UDP bind",rc);
        OrbisNetSocklen_t len=sizeof(raw);
        if(int rc=sceNetGetsockname(udp.fd,&raw,&len))throw platform::NativeError("UDP адрес",rc);
        Address target{},from{};
        if(!readAddress(raw,len,target)||target.sin_addr.s_addr!=local||!target.sin_port)
            throw platform::NativeError("Неверный локальный адрес",EINVAL);
        step("p2p-empty");
        char bytes[16]{};
        int rc=udp.packet(bytes,sizeof(bytes),from);
        if(!netError(rc,EAGAIN))throw platform::NativeError("UDP ожидался EAGAIN",rc<0?rc:EIO);
        step("p2p-loop");
        constexpr View data="Dementre";
        rc=udp.sendPacket(data,target);
        if(rc!=int(data.size()))throw platform::NativeError("UDP отправка",rc<0?rc:EIO);
        auto until=Clock::now()+1s;
        do{
            rc=udp.packet(bytes,sizeof(bytes),from);
            if(rc>0&&same(target,from)&&View(bytes,size_t(rc))==data){
                p.trace("udp-loop-ok",rc);
                step("p2p-tcp");
                Socket tcp(SOCK_STREAM,p,sample);
                return;
            }
            if(rc<0&&!temporary(rc))throw platform::NativeError("UDP приём",rc);
            std::this_thread::sleep_for(5ms);
        }while(Clock::now()<until);
        throw platform::NativeError("UDP нет ответа от локального сокета",ETIMEDOUT);
    }catch(const SocketFailure& e){throw platform::NativeError(e.stage,e.code);}
}
#else
DownloadResult downloadLoopback(const TorrentPackage& pkg,const std::filesystem::path& path,uint64_t offset,Transfer& p,uint16_t port){
    if(!port)throw std::runtime_error("Missing test peer");
    PieceWindow window;
    PeerHistory history;
    return receive(pkg,path,offset,p,port,window,history);
}
#endif
}
