#pragma once
#include "torrent_choice.hpp"
#include "platform.hpp"
#include <atomic>
#include <string>
#include <vector>
inline constexpr char projectCatalog[]="Dementre PS4";
inline constexpr size_t projectLimit=6*1024*1024;
struct GameMetadata {
    std::string title, description, cover, title_id, version, min_fw, source, key, category, vr, developer, region, license, original, content_id, package_type, torrent, digest;std::vector<TorrentChoice> choices;
};
std::vector<GameMetadata> parseProject(const std::string& data);
// The consumer owns the current record. The enclosing transaction must
// commit only after the final row count has been verified.
using ProjectRow=std::function<void(GameMetadata&&,size_t)>;
void visitProject(const std::string& data,const ProjectRow& consume);
std::vector<GameMetadata> parse_site(const std::string& location, bool remote);
std::vector<GameMetadata> parse_metadata(const std::string& bytes,const std::string& location);

struct SourceResponse {
    std::string bytes,etag;
    bool unchanged=false;
};
SourceResponse fetch_metadata(const std::string& location,const std::string& etag,const std::atomic<bool>* cancel=nullptr);

std::string fetchPoster(const std::string& url);
struct DocumentTransferError : std::runtime_error {
    int code;
    explicit DocumentTransferError(int value);
};

#include <functional>
using PageReader=std::function<std::string(const std::string&)>;
std::vector<GameMetadata> crawlCatalog(const std::string& index,const PageReader& read);
std::string fetchTorrent(const std::string& url,const dementre::platform::Checkpoint& step={},const std::atomic<bool>* cancel=nullptr);

const std::string& archiveGameIndex();
std::vector<GameMetadata> crawlArchiveGames(const PageReader& read);
