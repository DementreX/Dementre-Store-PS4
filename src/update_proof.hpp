#pragma once
#include <string>

namespace dementre::proof {
inline constexpr size_t limit=65536;
// Authenticate an ephemeral Ed25519 key and the exact manifest under the
// GitHub Actions identity for this release. Throws on any invalid evidence.
void verify(const std::string& tag,const std::string& manifest,const std::string& envelope);
}
