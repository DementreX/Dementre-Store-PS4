#pragma once
#include <filesystem>
namespace dementre::platform::storage {
inline constexpr unsigned appMode=0777;
struct ModeResult {
    int applied=0,skipped=0,failed=0,lastError=0;
};
// Only pass a descriptor just created by this app or validated by the tree walk.
void applyAppMode(int fd) noexcept;
// Existing data is confined to the private Preview tree. Never traverse /data/pkg.
void updatePreviewModes(const std::filesystem::path& root) noexcept;
ModeResult modeResult() noexcept;
}
