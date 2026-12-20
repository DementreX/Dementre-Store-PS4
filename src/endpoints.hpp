#pragma once
#include <string_view>

namespace dementre::platform::endpoints {
inline constexpr char repository[] = "https://api.github.com/repos/DementreX/Dementre-Store-PS4";
inline constexpr char releases[] = "https://api.github.com/repos/DementreX/Dementre-Store-PS4/releases?per_page=20";
inline constexpr char index[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/ps4-index.html";
inline constexpr char config[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/sources.json";
inline constexpr char signature[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/sources.sig";
inline bool allowed(std::string_view url) {
    return url==repository || url==releases || url==index || url==config || url==signature;
}
}
