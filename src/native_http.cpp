#include "endpoints.hpp"
#include "native_http.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <stdexcept>
#ifdef DEMENTRE_ORBIS
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <orbis/Ssl.h>
#include <orbis/Http.h>
// OpenOrbis 0.5.3 exports these functions but declares them as void().
// Use typed symbol aliases, not calls through the SDK placeholders.
// Signatures and runtime checks are documented in docs/NATIVE-API.md.
extern "C" int32_t orbisSetRedirect(int32_t,int32_t) __asm__("sceHttpSetAutoRedirect");
extern "C" int32_t orbisSetReceiveTimeout(int32_t,uint32_t) __asm__("sceHttpSetRecvTimeOut");
extern "C" int32_t orbisSetHeaderLimit(int32_t,uint64_t) __asm__("sceHttpSetResponseHeaderMaxSize");
#endif

namespace dementre::platform::http {
namespace {
using View=std::string_view;
constexpr View api="https://api.github.com/repos/";
constexpr View releases="https://github.com/";
constexpr View suffix="/releases?per_page=20";
constexpr View asset="/releases/download/";
constexpr View alnum="abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
bool prefix(View url,View start){return url.substr(0,start.size())==start;}
bool part(View value,size_t maximum,View extra){
    if(value.empty()||value.size()>maximum||alnum.find(value.front())==View::npos)return false;
    for(char c:value)if(alnum.find(c)==View::npos&&extra.find(c)==View::npos)return false;
    return true;
}
bool project(View id){
    auto slash=id.find('/');
    return slash!=View::npos&&part(id.substr(0,slash),39,"-")&&part(id.substr(slash+1),100,"._-");
}
}
bool isFeed(View url){
    if(!prefix(url,api)||url.size()<api.size()+suffix.size()||
       url.substr(url.size()-suffix.size())!=suffix)return false;
    return project(url.substr(api.size(),url.size()-api.size()-suffix.size()));
}
bool isCatalogReference(View url){
    constexpr View origin="https://love-games1.net/load/0-0-0-";
    if(!prefix(url,origin))return false;
    url.remove_prefix(origin.size());
    return url.size()>3&&url.size()<=12&&url.substr(url.size()-3)=="-20"&&
           url.substr(0,url.size()-3).find_first_not_of("0123456789")==View::npos;
}
bool isCatalogTorrent(View url){
    constexpr View origin="https://love-games1.net/_ld/";
    constexpr View suffix=".torrent";
    if(!prefix(url,origin))return false;
    url.remove_prefix(origin.size());
    auto slash=url.find('/');
    if(!slash||slash>8||url.substr(0,slash).find_first_not_of("0123456789")!=View::npos)return false;
    auto name=url.substr(slash+1);
    return name.size()>suffix.size()&&name.substr(name.size()-suffix.size())==suffix&&
           part(name,255,"._-")&&name.find("..")==View::npos;
}
bool isReleaseFile(View url){
    if(!prefix(url,releases))return false;
    url.remove_prefix(releases.size());
    auto split=url.find(asset);
    if(split==View::npos||!project(url.substr(0,split)))return false;
    url.remove_prefix(split+asset.size());
    auto slash=url.find('/');
    return slash!=View::npos&&part(url.substr(0,slash),128,"._-+")&&part(url.substr(slash+1),255,"._-+");
}
bool isAssetRedirect(View url){
    if(url.size()>8192||(!prefix(url,"https://release-assets.githubusercontent.com/github-production-release-asset/")&&
       !prefix(url,"https://objects.githubusercontent.com/github-production-release-asset/")))return false;
    for(unsigned char c:url)if(c<=32||c>=127||c=='\\'||c=='#')return false;
    return url.find("/../")==View::npos&&url.find("/./")==View::npos;
}
bool validTag(View value){
    if(value.size()>250)return false;
    if(prefix(value,"W/"))value.remove_prefix(2);
    if(value.size()<2||value.front()!='"'||value.back()!='"')return false;
    for(unsigned char c:value.substr(1,value.size()-2))if(c<=32||c>=127||c=='"')return false;
    return true;
}
int rateDelay(int status,const Headers& h,int64_t now){
    if(status!=403&&status!=429)return 0;
    if(status==403&&h.remaining!=0&&h.retryAfter<0)return 0;
    int64_t wait=h.retryAfter;
    if(h.remaining==0&&now>0&&h.resetAt>now)wait=std::max(wait,h.resetAt-now);
    return wait>0?int(std::min<int64_t>(wait,86400)):60;
}
Headers parseHeaders(View raw){
    if(!raw.empty()&&raw.back()=='\0')raw.remove_suffix(1);
    if(raw.size()>headerLimit||raw.find('\0')!=View::npos)throw std::runtime_error("Недопустимый заголовок HTTP");
    Headers result;
    while(!raw.empty()){
        auto end=raw.find('\n');
        auto line=raw.substr(0,end);
        raw.remove_prefix(end==View::npos?raw.size():end+1);
        if(!line.empty()&&line.back()=='\r')line.remove_suffix(1);
        if(line.empty())break;
        if(prefix(line,"HTTP/"))continue;
        auto pos=line.find(':');
        if(!pos||pos==View::npos||line.find('\r')!=View::npos||line.front()==' '||line.front()=='\t')
            throw std::runtime_error("Ошибка строки HTTP");
        std::string key(line.substr(0,pos));
        for(auto& c:key)if(c>='A'&&c<='Z')c=char(c+32);
        auto value=line.substr(pos+1);
        while(!value.empty()&&(value.front()==' '||value.front()=='\t'))value.remove_prefix(1);
        while(!value.empty()&&(value.back()==' '||value.back()=='\t'))value.remove_suffix(1);
        auto unique=[&](std::string& field){
            if(!field.empty()||value.empty())throw std::runtime_error("Неоднозначный заголовок HTTP");
            field=value;
        };
        auto numeric=[&](int64_t& field){
            if(field!=-1||value.empty()||value.size()>12){field=-2;return;}
            int64_t n=0;
            for(char c:value){
                if(c<'0'||c>'9'){field=-2;return;}
                n=n*10+(c-'0');
            }
            field=n;
        };
        if(key=="x-ratelimit-remaining")numeric(result.remaining);
        if(key=="x-ratelimit-reset")numeric(result.resetAt);
        if(key=="retry-after")numeric(result.retryAfter);
        if(key=="location")unique(result.location);
        if(key=="content-range")unique(result.range);
        if(key=="content-type")unique(result.contentType);
        if(key=="etag"&&validTag(value))unique(result.etag);
    }
    return result;
}
std::string Response::body(size_t limit,const std::atomic<bool>* cancel){
    std::string result,buffer(16384,'\0');
    for(;;){
        if(cancel&&*cancel)throw std::runtime_error("Запрос отменён");
        size_t n=read(buffer.data(),buffer.size());
        if(cancel&&*cancel)throw std::runtime_error("Запрос отменён");
        if(!n)return result;
        if(n>buffer.size()||n>limit-result.size())throw std::runtime_error("Превышен размер ответа");
        result.append(buffer.data(),n);
    }
}

#ifdef DEMENTRE_ORBIS
namespace {
// Shared across the diagnostic, update checks and synchronous feed reads.
// A clock correction during a run must not cause a tight retry loop.
std::atomic<int64_t> resumeApi{0};
int64_t monotonicSeconds(){
    using namespace std::chrono;
    return duration_cast<seconds>(steady_clock::now().time_since_epoch()).count();
}
int checked(int rc,const char* stage){
    if(rc<0)throw NativeError(stage,rc);
    return rc;
}
struct Context {
    int net=-1,ssl=-1,http=-1;
    Context(){
        if(systemInfo().networkError)return;
        net=sceNetPoolCreate("Dementre",512*1024,0);
        if(net<0)return;
        ssl=static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL));
        if(ssl<0)return;
        ssl=sceSslInit(512*1024);
        if(ssl<0)return;
        http=static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP));
        if(http>=0)http=sceHttpInit(net,ssl,1024*1024);
    }
};
struct Request final : Response {
    int tmpl=-1,conn=-1,req=-1;
    ~Request()override{
        if(req>=0)sceHttpDeleteRequest(req);
        if(conn>=0)sceHttpDeleteConnection(conn);
        if(tmpl>=0)sceHttpDeleteTemplate(tmpl);
    }
    size_t read(char* data,size_t n)override{
        if(n>UINT32_MAX)throw std::runtime_error("Лимит чтения HTTP");
        return size_t(checked(sceHttpReadData(req,data,uint32_t(n)),"HTTPS read"));
    }
};
}
#endif
std::unique_ptr<Response> open(const std::string& url,const std::string& etag,uint64_t offset,
                               const Checkpoint& step,bool fixedOrigin,const HttpTrace& trace){
#ifdef DEMENTRE_ORBIS
    const bool file=isReleaseFile(url),feed=isFeed(url);
    const bool fixed=fixedOrigin&&endpoints::allowed(url)&&etag.empty()&&!offset;
    if((!fixed&&!file&&!feed&&!isCatalogTorrent(url)&&!isCatalogReference(url)&&!endpoints::homebrewTorrent(url))||
       (offset&&!file)||(!etag.empty()&&(!feed||!validTag(etag))))return {};
    const bool rest=prefix(url,api);
    if(rest){
        auto left=resumeApi.load()-monotonicSeconds();
        if(left>0)throw RateLimited(0,int(left));
    }
    if(step)step("http_init");
    // Process-lifetime pools. No SSL exception callback, cookies or credentials.
    static const Context ctx;
    if(!fixed&&(ctx.net<0||ctx.ssl<0||ctx.http<0))return {};
    checked(systemInfo().networkError,"SceNet");
    checked(ctx.net,"SceNetPool");checked(ctx.ssl,"SceSsl");checked(ctx.http,"SceHttp");
    std::string target=url;
    for(int hop=0;hop<=3;++hop){
        if(trace)trace("http-hop",hop);
        if(step)step("http_template");
        auto r=std::make_unique<Request>();
        r->tmpl=checked(sceHttpCreateTemplate(ctx.http,"DementreStore/" DEMENTRE_VERSION,ORBIS_HTTP_VERSION_1_1,0),"HTTP template");
        // SceHttp can reject the response inside SendRequest, before callers
        // can read the HTTP status, Location or any bytes of the body.
        if(step)step("http_headers");
        const auto parent=orbisSetHeaderLimit(r->tmpl,headerLimit);
        if(trace)trace("http-template-rc",parent);
        if(step)step("http_connect");
        r->conn=checked(sceHttpCreateConnectionWithURL(r->tmpl,target.c_str(),false),"HTTPS connect");
        r->req=checked(sceHttpCreateRequestWithURL(r->conn,ORBIS_METHOD_GET,target.c_str(),0),"HTTPS request");
        const int cap=responseLimit(r->req,orbisSetHeaderLimit,parent>=0);
        if(trace)trace("http-limit",cap);
        if(cap<0&&parent<0&&step)step("http_default");
        // Consult and set the request, never mutate the shared HTTP context.
        if(!fixed){
            if(step)step("http_redirect");
            if(!manualRedirects(r->req,sceHttpGetAutoRedirect,orbisSetRedirect)){
                if(step)step("http_redirect_denied");
                if(!hop)return {};
                throw std::runtime_error("Нет контроля перенаправлений HTTPS");
            }
            if(step)step("http_manual");
        }
        // All timeout values are in microseconds.
        checked(sceHttpSetResolveTimeOut(r->req,8000000),"DNS timeout");
        checked(sceHttpSetConnectTimeOut(r->req,12000000),"Connect timeout");
        checked(sceHttpSetSendTimeOut(r->req,12000000),"Send timeout");
        if(orbisSetReceiveTimeout(r->req,15000000)<0){
            if(step)step("http_timeout_denied");
            if(!fixed){
                if(!hop)return {};
                throw std::runtime_error("Не удалось задать тайм-аут чтения HTTPS");
            }
        }
        if(rest)checked(sceHttpAddRequestHeader(r->req,"Accept-Encoding","identity",0),"HTTP encoding");
        if(rest)checked(sceHttpAddRequestHeader(r->req,"Accept","application/vnd.github+json",0),"HTTP Accept");
        if(!etag.empty())checked(sceHttpAddRequestHeader(r->req,"If-None-Match",etag.c_str(),0),"ETag");
        if(offset){
            auto range="bytes="+std::to_string(offset)+"-";
            checked(sceHttpAddRequestHeader(r->req,"Range",range.c_str(),0),"Range");
        }
        if(step)step("http_send");
        const auto sent=sceHttpSendRequest(r->req,nullptr,0);
        if(sent==headerTooLarge){
            if(trace)trace("http-oversize",sent);
            throw OversizedHeaders{};
        }
        checked(sent,"HTTPS send");
        if(step)step("http_status");
        checked(sceHttpGetStatusCode(r->req,&r->status),"HTTP status");
        if(trace)trace("http-result",r->status);
        const bool denied=rest&&(r->status==403||r->status==429);
        if(!fixed||denied){
            char* raw=nullptr;size_t length=0;
            auto rc=sceHttpGetAllResponseHeaders(r->req,&raw,&length);
            if(!denied)checked(rc,"HTTP headers");
            if(rc>=0&&raw&&length&&length<=headerLimit){
                if(trace)trace("http-size",int(length));
                try{r->headers=parseHeaders(View(raw,length));}
                catch(const std::runtime_error&){if(!denied)throw;}
            }else if(!denied)throw std::runtime_error("Ошибочные заголовки HTTPS");
        }
        if(denied){
            int wait=rateDelay(r->status,r->headers,std::time(nullptr));
            if(!wait)throw NativeError("GitHub отказал в доступе. HTTP",r->status);
            resumeApi=monotonicSeconds()+wait;
            throw RateLimited(r->status,wait);
        }
        if(file&&redirects(r->status)){
            if(!isAssetRedirect(r->headers.location))throw std::runtime_error("Отклонено перенаправление GitHub");
            target=r->headers.location;
            continue;
        }
        return r;
    }
    throw std::runtime_error("Лимит перенаправлений GitHub");
#else
    (void)url;(void)etag;(void)offset;(void)step;(void)fixedOrigin;(void)trace;
    return {};
#endif
}
}
namespace dementre::platform {
std::string nativeMetadata(const std::string& url,size_t limit,const Checkpoint& step,const std::atomic<bool>* cancel,const HttpTrace& trace){
    if(!endpoints::allowed(url))throw std::runtime_error("Недопустимый источник");
    auto response=http::open(url,{},0,step,true,trace);
    if(!response)throw std::runtime_error("Требуется Orbis");
    if(response->status!=200)throw NativeError("GitHub HTTP",response->status);
    if(step)step("http_read");
    auto result=response->body(limit,cancel);
    if(step)step("http_close");
    response.reset();
    return result;
}
}
