#pragma once
#include <memory>
#include <string>
#include <vector>
struct sqlite3;
namespace dementre {
struct Snapshot;
// Rebuilt with the visible snapshot in the worker. Never adds virtual tables
// or triggers to a user database. Row numbers refer to this snapshot only.
class SearchIndex {
    sqlite3* db=nullptr;
    size_t count=0;
    mutable std::string last;
    mutable std::vector<bool> hits;
public:
    explicit SearchIndex(const Snapshot& data);
    SearchIndex(const SearchIndex&)=delete;
    ~SearchIndex();
    const std::vector<bool>& matches(const std::string& query) const;
    bool indexed() const {return db!=nullptr;}
};
}
