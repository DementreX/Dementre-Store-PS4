#pragma once
#include <string_view>

namespace dementre::platform::endpoints {
inline constexpr char repository[] = "https://api.github.com/repos/DementreX/Dementre-Store-PS4";
inline constexpr char releases[] = "https://api.github.com/repos/DementreX/Dementre-Store-PS4/releases?per_page=20";
inline constexpr char indexDigest[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/ps4-games.sha256";
inline constexpr char index[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/ps4-games.jsonl";
inline constexpr char config[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/sources.json";
inline constexpr char signature[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/sources.sig";
// Match the exact public commit that produced this package. The diagnostic
// compares all 64 bytes with /app0/homebrew.sig, independent of the REST quota.
inline constexpr char probe[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/" DEMENTRE_GIT_SHA "/catalog/homebrew.sig";
inline constexpr char homebrewBase[]="https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/47490fe43dce8280f0a6e6f1a4b7891b2ff5438c/catalog/torrents/";
inline bool homebrewTorrent(std::string_view url){
    constexpr std::string_view base=homebrewBase;
    if(url.substr(0,base.size())!=base)return false;
    url.remove_prefix(base.size());
    return url=="JZEP01994.torrent"||url=="OTYR00001.torrent"||url=="PSYD00001.torrent";
}
inline bool allowed(std::string_view url) {
    return url==repository || url==releases || url==index || url==indexDigest || url==config || url==signature || url==probe;
}
}
