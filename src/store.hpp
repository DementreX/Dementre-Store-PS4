#pragma once
#include "torrent_choice.hpp"
#include "transfer.hpp"
#include "search.hpp"
#include <filesystem>
#include <string>
#include <vector>
namespace dementre {
struct Game {std::string id,title,version,firmware,kind; long long size=0;std::string license,category,developer,description,digest,torrent;};
struct Discovery {std::string title,title_id,version,firmware,source,description,cover,category,vr,developer,region,license,original,content_id,package_type,digest;std::vector<TorrentChoice> choices;};
struct Job {
    std::string id,title,state,error,kind;
    uint64_t size=0,saved=0;
    std::string sourceUrl{};
};
struct Source {std::string name,kind,location,last_sync,error; bool enabled=false,syncDue=false;};
struct Preferences {
    unsigned syncMinutes=0,downloadKiB=0,uploadKiB=0,logLevel=1;
};
struct Inventory {
    std::string status,stage;
    std::vector<std::string> present;
    int64_t unixTime=0;
};
struct Snapshot {Preferences prefs;Inventory inventory;std::vector<Game> games; std::vector<Discovery> discovered; std::vector<Job> jobs; std::vector<Source> sources; unsigned long long available=0;bool spaceKnown=false,autoCheck=false,autoDownload=false;std::string channel="stable";std::shared_ptr<SearchIndex> search;};
struct Result {bool ok=false; std::string message,queued{};};
// All operations acquire a per-store lock. Never call simultaneously for one root.
Result bootstrap(const std::filesystem::path& root,const std::filesystem::path& resources);
Snapshot snapshot(const std::filesystem::path& root);
Result command(const std::filesystem::path& root,const std::vector<std::string>& args,Transfer* transfer=nullptr);
int cli(int argc,char** argv);
}
