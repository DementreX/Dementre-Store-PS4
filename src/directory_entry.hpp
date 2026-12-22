#pragma once
#include <cstddef>
#include <cstring>

namespace dementre::platform::storage {
// Decode variable-length records using the SDK's dirent definition. Never
// assume that the kernel filled sizeof(dirent) or aligned the next record.
template<class Entry>
bool nextEntry(const char*& data,size_t& left,Entry& record) noexcept {
    constexpr auto header=offsetof(Entry,d_name);
    if(left<=header)return false;
    record={};
    std::memcpy(&record,data,header);
    auto size=size_t(record.d_reclen);
    auto length=size_t(record.d_namlen);
    if(!length||length>=sizeof(record.d_name)||size>left||size<=header+length)return false;
    auto* name=data+header;
    if(name[length]||std::memchr(name,0,length)||std::memchr(name,'/',length))return false;
    std::memcpy(record.d_name,name,length);
    data+=size;
    left-=size;
    return true;
}
}
