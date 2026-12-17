#pragma once
#include <string>
#include <vector>
struct GameMetadata {
    std::string title, description, cover, title_id, version, min_fw, source, key;
};
std::vector<GameMetadata> parse_site(const std::string& location, bool remote);
