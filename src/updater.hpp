#pragma once
#include "store.hpp"
namespace dementre {
std::filesystem::path update_key(const std::filesystem::path& root);
// Discovery only. A complete asset set still requires signature verification.
struct ReleaseSelection {
    std::string update,manual;
    std::optional<PreviewOffer> preview;
};
ReleaseSelection selectReleases(const std::string&,const std::string&,const std::string&,bool copy=false);
std::string update_channel(const std::filesystem::path& root);
// The old "1" setting authorizes signed staging only.
inline constexpr char alphaCacheMode[]="alpha-cache\n";
bool alpha_cache_enabled(const std::filesystem::path& root);
Result export_update(const std::filesystem::path& root,const std::string& firmware);
enum class UpdateAction {Check,Stage,AutoStage,Copy,SavePreview,SaveCopy};
Result github_update(const std::filesystem::path& root,const std::string& firmware,UpdateAction action,
                     Transfer* progress=nullptr,const std::string& approval={});
#ifdef DEMENTRE_ORBIS
void checkPreviewPolicy(const platform::Checkpoint& step);
void checkReleaseHeaders(const platform::Checkpoint& step,const platform::HttpTrace& trace);
#endif
Result verify_local_update(const std::filesystem::path& root,const std::string& tag,const std::string& firmware,const std::filesystem::path& manifest,const std::filesystem::path& signature,const std::filesystem::path& package={});
}
