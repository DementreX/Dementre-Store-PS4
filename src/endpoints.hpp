#pragma once
#include <string_view>

namespace dementre::platform::endpoints {
inline constexpr char repository[] = "https://api.github.com/repos/DementreX/Dementre-Store-PS4";
inline constexpr char releases[] = "https://api.github.com/repos/DementreX/Dementre-Store-PS4/releases?per_page=20";
inline constexpr char index[] = "https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/development/orbis-first/catalog/ps4-index.html";
inline bool allowed(std::string_view url) {
    return url==repository || url==releases || url==index;
}
}
