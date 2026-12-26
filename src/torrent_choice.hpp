#pragma once
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

struct TorrentChoice {
    std::string url,digest,label;
};
// Project magnets contain only a v1 info hash. No peer addresses, trackers,
// web seeds or external URLs from the source page are accepted.
inline constexpr std::string_view btihPrefix="magnet:?xt=urn:btih:";
inline bool catalogMagnet(std::string_view url){
    return url.size()==btihPrefix.size()+40&&url.substr(0,btihPrefix.size())==btihPrefix&&
           url.substr(btihPrefix.size()).find_first_not_of("0123456789abcdef")==url.npos;
}
inline bool matchesMagnet(std::string_view url,std::string_view hash){
    if(!catalogMagnet(url)||hash.size()!=20)return false;
    constexpr char hex[]="0123456789abcdef";
    url.remove_prefix(btihPrefix.size());
    for(unsigned char byte:hash){
        if(url[0]!=hex[byte>>4]||url[1]!=hex[byte&15])return false;
        url.remove_prefix(2);
    }
    return true;
}
inline void addTorrentChoice(std::vector<TorrentChoice>& choices,const TorrentChoice& value){
    auto exists=std::find_if(choices.begin(),choices.end(),[&](const TorrentChoice& x){
        return x.url==value.url&&x.digest==value.digest;
    });
    if(exists==choices.end())choices.push_back(value);
}
