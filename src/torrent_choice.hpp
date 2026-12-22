#pragma once
#include <algorithm>
#include <string>
#include <vector>

struct TorrentChoice {
    std::string url,digest,label;
    bool descriptorOnly=false;
};
inline void addTorrentChoice(std::vector<TorrentChoice>& choices,const TorrentChoice& value){
    auto exists=std::find_if(choices.begin(),choices.end(),[&](const TorrentChoice& x){
        return x.url==value.url&&x.digest==value.digest;
    });
    if(exists==choices.end())choices.push_back(value);
}
