#pragma once
#include "store.hpp"
namespace dementre {
std::filesystem::path update_key(const std::filesystem::path& root);
// Discovery only. A complete asset set still requires signature verification.
struct ReleaseSelection { std::string update,manual; };
ReleaseSelection selectReleases(const std::string&,const std::string&,const std::string&);
std::string update_channel(const std::filesystem::path& root);
Result export_update(const std::filesystem::path& root,const std::string& firmware);
Result github_update(const std::filesystem::path& root,const std::string& firmware,bool download,bool reuseChecked=false,Transfer* progress=nullptr);
Result verify_local_update(const std::filesystem::path& root,const std::string& tag,const std::string& firmware,const std::filesystem::path& manifest,const std::filesystem::path& signature,const std::filesystem::path& package={});
}
