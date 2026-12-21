#pragma once
#include "platform.hpp"
#include <memory>
#include <string_view>

namespace dementre::platform::http {
struct Headers {
    std::string etag,contentType,location,range;
};
Headers parseHeaders(std::string_view raw);
bool validTag(std::string_view tag);
bool isFeed(std::string_view url);
bool isReleaseFile(std::string_view url);
bool isAssetRedirect(std::string_view url);
struct Response {
    int status=0;
    Headers headers;
    virtual ~Response()=default;
    virtual size_t read(char* buffer,size_t capacity)=0;
    std::string body(size_t limit);
};
// An empty result means no GET was sent and the alternative may still be selected.
std::unique_ptr<Response> open(const std::string& url,const std::string& etag={},uint64_t offset=0,
                               const Checkpoint& step={},bool fixedOrigin=false);
}
