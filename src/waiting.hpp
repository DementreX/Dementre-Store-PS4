#pragma once
#include "store.hpp"
#include "platform.hpp"
#include <algorithm>
#include <stdexcept>

namespace dementre {
// A waiting entry has no network activity or file yet. Resolve the saved
// identity against the visible catalog instead of storing executable commands.
struct Waiting {
    std::string id,digest,url,title;
    std::string key()const{
        if(!id.empty())return (digest.empty()?"P":"B")+id+" "+digest;
        return "T"+digest+" "+url;
    }
    bool matches(const Job& job)const{
        if(!id.empty())return id==job.id;
        return (!url.empty()&&url==job.sourceUrl)||(!digest.empty()&&job.id=="bt-"+digest);
    }
    std::vector<std::string> command(const std::string& fw)const{
        if(!id.empty()){
            if(digest.empty())return {"enqueue",id,fw};
            return {"torrent-pkg",digest,id,fw};
        }
        return {"torrent-pkg",digest,url};
    }
};
using WaitingList=std::vector<Waiting>;
inline constexpr size_t maxWaiting=32, maxKey=4224;
inline bool validWaitingKey(const std::string& key){
    return !key.empty()&&key.size()<=maxKey&&key.find_first_of("\r\n\0",0,3)==key.npos;
}
inline void writeWaiting(const std::filesystem::path& root,const WaitingList& entries){
    std::string bytes="Dementre-queue-1\n";
    if(entries.size()>maxWaiting)throw std::runtime_error("Очередь заполнена");
    for(auto& row:entries){
        const auto key=row.key();
        if(!validWaitingKey(key))throw std::runtime_error("Неверная запись очереди");
        bytes+=key+"\n";
    }
    platform::storage::replace(root/"waiting.list",bytes);
}
inline std::vector<std::string> readWaiting(const std::filesystem::path& root){
    const auto path=root/"waiting.list";
    if(!platform::storage::exists(path))return {};
    auto bytes=platform::storage::read(path,32+maxWaiting*(maxKey+1));
    const std::string header="Dementre-queue-1\n";
    if(bytes.compare(0,header.size(),header))throw std::runtime_error("Неверный формат очереди");
    std::vector<std::string> keys;
    for(auto pos=header.size();pos<bytes.size();){
        auto end=bytes.find('\n',pos);
        auto key=bytes.substr(pos,end-pos);
        if(end==bytes.npos||!validWaitingKey(key)||keys.size()>=maxWaiting)
            throw std::runtime_error("Повреждён список ожидания");
        keys.push_back(std::move(key));
        pos=end+1;
    }
    return keys;
}
inline WaitingList restoreWaiting(const std::vector<std::string>& keys,const Snapshot& data){
    WaitingList out;
    for(auto& key:keys){
        Waiting row;
        if(key.empty())continue;
        if(key[0]=='P'||key[0]=='B'){
            for(auto& g:data.games){
                Waiting candidate{g.id,key[0]=='B'?g.digest:"","",g.title};
                if(candidate.key()==key){row=std::move(candidate);break;}
            }
        }else if(key[0]=='T'){
            auto split=key.find(' ');
            if(split==key.npos)continue;
            auto url=key.substr(split+1),digest=key.substr(1,split-1);
            for(auto& g:data.discovered){
                for(auto& c:g.choices)if(c.url==url&&c.digest==digest){
                    row={"",digest,url,g.title};break;
                }
                if(!row.title.empty())break;
            }
        }
        if(row.title.empty())continue;
        if(std::any_of(data.jobs.begin(),data.jobs.end(),[&](const Job& j){return row.matches(j);}))continue;
        if(std::none_of(out.begin(),out.end(),[&](const Waiting& w){return w.key()==key;}))
            out.push_back(std::move(row));
    }
    return out;
}
}
