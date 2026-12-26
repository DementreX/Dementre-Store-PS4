#pragma once
#include "platform.hpp"
#include <memory>
#include <string_view>

namespace dementre::platform::http {
inline constexpr size_t headerLimit=64*1024;
inline constexpr int headerTooLarge=-2143088525; // SCE_HTTP_ERROR_TOO_LARGE_RESPONSE_HEADER
static_assert(uint32_t(headerTooLarge)==0x80431073u);
struct OversizedHeaders final : NativeError {
    OversizedHeaders():NativeError("Слишком большие заголовки HTTPS",headerTooLarge){}
};
// If the template was configured, don't override it with a lower limit.
template<class Setter>
int responseLimit(int32_t id,Setter set,bool inherited){
    for(uint64_t size=headerLimit;;size/=2){
        const auto rc=set(id,size);
        if(rc>=0)return int(size);
        if(inherited||size==8192)return rc;
    }
}
inline bool redirects(int code){
    return code==301||code==302||code==303||code==307||code==308;
}
struct Headers {
    std::string etag,contentType,location,range;
    int64_t remaining=-1,resetAt=-1,retryAfter=-1;
};
// Only explicit server evidence can turn a 403 into a quota error.
int rateDelay(int status,const Headers& headers,int64_t unixTime);
// Concurrent responses may extend a quota pause, never shorten one.
class ApiCooldown {
    std::atomic<Clock::rep> until{0};
public:
    int remaining(Clock::time_point now)const{
        const auto end=Clock::time_point(Clock::duration(until.load()));
        if(now>=end)return 0;
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(end-now).count();
        return int((us+999999)/1000000);
    }
    int defer(Clock::time_point now,int seconds){
        const auto next=(now+std::chrono::seconds(seconds)).time_since_epoch().count();
        auto prior=until.load();
        while(prior<next&&!until.compare_exchange_weak(prior,next)){}
        return remaining(now);
    }
};
struct RateLimited : NativeError {
    int retrySeconds;
    RateLimited(int status,int wait)
        : NativeError("Лимит GitHub. Повтор через "+std::to_string(wait)+" с"+(status?". HTTP":""),status),
          retrySeconds(wait) {}
};
Headers parseHeaders(std::string_view raw);
bool validTag(std::string_view tag);
bool isFeed(std::string_view url);
bool isCatalogReference(std::string_view url);
bool isCatalogTorrent(std::string_view url);
bool isReleaseFile(std::string_view url);
bool isAssetRedirect(std::string_view url);
// A GET is allowed only after the request itself reports that automatic
// redirects are off. Setter success by itself is insufficient.
template<class Get,class Set>
bool manualRedirects(int32_t request,Get get,Set set){
    int32_t automatic=1;
    if(get(request,&automatic)<0)return false;
    if(!automatic)return true;
    if(set(request,0)<0)return false;
    automatic=1;
    return get(request,&automatic)>=0&&automatic==0;
}
struct Response {
    int status=0;
    Headers headers;
    virtual ~Response()=default;
    virtual size_t read(char* buffer,size_t capacity)=0;
    std::string body(size_t limit,const std::atomic<bool>* cancel=nullptr);
};
// An empty result means no GET was sent and the alternative may still be selected.
std::unique_ptr<Response> open(const std::string& url,const std::string& etag={},uint64_t offset=0,
                               const Checkpoint& step={},bool fixedOrigin=false,const HttpTrace& trace={});
}
