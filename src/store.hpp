#pragma once
#include "torrent_choice.hpp"
#include "transfer.hpp"
#include "search.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>
namespace dementre {
struct Game {std::string id,title,version,firmware,kind; long long size=0;std::string license,category,developer,description,digest,torrent;};
struct Discovery {std::string title,title_id,version,firmware,source,description,cover,category,vr,developer,region,license,original,content_id,package_type,digest;std::vector<TorrentChoice> choices;};
struct Job {
    std::string id,title,state,error,kind;
    uint64_t size=0,saved=0;
    std::string sourceUrl{};
    bool inPkg=false;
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
struct Snapshot {Preferences prefs;Inventory inventory;std::vector<Game> games; std::vector<Discovery> discovered; std::vector<Job> jobs; std::vector<Source> sources; unsigned long long available=0;bool spaceKnown=false,autoCheck=false,autoDownload=false,alphaCache=false;std::string channel="stable";std::shared_ptr<SearchIndex> search;std::string projectDigest;};
// A transient choice on the controller. Never treated as a signed manifest.
struct PreviewOffer {
    std::string tag,sha;
    uint64_t size=0;
    bool copy=false,authenticated=false;
    std::string identity()const{return (authenticated?"signed/":"")+tag+"/"+sha+"/"+std::to_string(size);}
};
struct Result {
    bool ok=false;
    std::string message,queued{};
    bool noUpdate=false;
    uint32_t apiWaitSeconds=0;
    std::optional<PreviewOffer> preview{};
};
// Produced by the worker from the same committed database as the command.
// Empty means the visible model, including its FTS index, is still current.
struct ViewChanges {
    std::optional<Snapshot> catalog;
    std::optional<std::vector<Job>> jobs;
    std::optional<std::vector<Source>> sources;
    std::optional<Preferences> prefs;
    std::optional<std::string> channel;
    std::optional<bool> autoCheck,autoDownload,alphaCache;
};
// All operations acquire a per-store lock. Never call simultaneously for one root.
Result bootstrap(const std::filesystem::path& root,const std::filesystem::path& resources,Transfer* progress=nullptr);
Snapshot snapshot(const std::filesystem::path& root,Transfer* transfer=nullptr);
// Check the stored image without migrating it or allocating a second UI model.
int64_t checkCatalog(const std::filesystem::path& root,const platform::Checkpoint& step={});
void verifyTorrentProbe(const std::string& bytes);
#ifdef DEMENTRE_ORBIS
void checkIndexSync(const platform::Checkpoint& step);
void checkQueueLaunch(const std::filesystem::path& directory,const platform::Checkpoint& step,Log* log);
#endif
// Optional UI handoff after committing a new job. Supplying this callback
// starts that job on the current worker and database, without a second open.
using QueueReady=std::function<void(const std::string&,const std::vector<Job>&)>;
Result command(const std::filesystem::path& root,const std::vector<std::string>& args,Transfer* transfer=nullptr,
               ViewChanges* changes=nullptr,const QueueReady& onQueued={});
int cli(int argc,char** argv);
}
