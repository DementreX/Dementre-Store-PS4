#pragma once
#include "platform.hpp"
#include <sqlite3.h>
#include <memory>

namespace dementre {
// Read just one small shard. The writable catalog and backups stay compact.
inline std::string localCover(const std::filesystem::path& directory,const std::string& url){
    unsigned shard=0;
    for(unsigned char c:url)shard=(31*shard+c)%32;
    auto file=directory/("covers"+std::to_string(shard)+".db");
    if(!platform::storage::exists(file))return {};
    auto bytes=platform::storage::read(file,6*1024*1024);
    if(bytes.empty())return {};
    sqlite3* raw=nullptr;
    auto rc=sqlite3_open(":memory:",&raw);
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
    if(rc!=SQLITE_OK)return {};
    // The backing buffer must outlive the statement and connection.
    if(sqlite3_deserialize(raw,"main",reinterpret_cast<unsigned char*>(bytes.data()),
         bytes.size(),bytes.size(),SQLITE_DESERIALIZE_READONLY)!=SQLITE_OK)return {};
    sqlite3_stmt* query=nullptr;
    if(sqlite3_prepare_v2(raw,"SELECT jpeg FROM covers WHERE url=?",-1,&query,nullptr)!=SQLITE_OK)return {};
    std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> stmt(query,sqlite3_finalize);
    if(sqlite3_bind_text(query,1,url.data(),int(url.size()),SQLITE_STATIC)!=SQLITE_OK||
       sqlite3_step(query)!=SQLITE_ROW)return {};
    int size=sqlite3_column_bytes(query,0);
    auto data=static_cast<const char*>(sqlite3_column_blob(query,0));
    return data&&size>0&&size<=128*1024?std::string(data,size):std::string();
}
}
