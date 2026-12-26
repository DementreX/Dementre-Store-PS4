#pragma once
#include "native_http.hpp"
#include <curl/curl.h>

namespace dementre::platform::http {
// A release may point at a short-lived URL. Only headers and the response
// code are needed at each redirect, never forward its body to a file sink.
struct ReleaseSink {
    CURL* handle;
    curl_write_callback body,header;
    void* data;
    std::string raw;
    bool discard=false;
    static size_t headers(char* bytes,size_t size,size_t count,void* context) noexcept {
        auto& sink=*static_cast<ReleaseSink*>(context);
        if(!size||count>headerLimit/size)return 0;
        const size_t n=size*count;
        if(n>headerLimit-sink.raw.size())return 0;
        try{
            const std::string_view line(bytes,n);
            if(line.substr(0,5)=="HTTP/")sink.raw.clear();
            sink.raw.append(bytes,n);
            if(line=="\r\n"||line=="\n"){
                long status=0;
                if(curl_easy_getinfo(sink.handle,CURLINFO_RESPONSE_CODE,&status)!=CURLE_OK)return 0;
                // End a redirect before libcurl tries to resume or deliver
                // a redirect body as part of the selected package.
                if(redirects(int(status))){sink.discard=true;return 0;}
            }
            return sink.header?sink.header(bytes,size,count,sink.data):n;
        }catch(...){return 0;}
    }
    static size_t write(char* bytes,size_t size,size_t count,void* context) noexcept {
        auto& sink=*static_cast<ReleaseSink*>(context);
        long status=0;
        if(curl_easy_getinfo(sink.handle,CURLINFO_RESPONSE_CODE,&status)!=CURLE_OK)return 0;
        if(redirects(int(status))){sink.discard=true;return 0;}
        if(status!=200&&status!=206)return 0;
        try{return sink.body(bytes,size,count,sink.data);}catch(...){return 0;}
    }
};

inline CURLcode releaseGet(CURL* handle,const std::string& url,curl_write_callback body,
                           curl_write_callback header,void* data,const HttpTrace& trace){
    if(!isReleaseFile(url))throw std::runtime_error("Недопустимый адрес выпуска GitHub");
    // The caller has already enabled certificate and hostname verification.
    // Stop automatic redirects even when falling back before the first GET.
    auto set=[&](CURLoption key,auto value){
        const auto rc=curl_easy_setopt(handle,key,value);
        if(rc!=CURLE_OK)throw std::runtime_error(curl_easy_strerror(rc));
    };
    ReleaseSink sink{handle,body,header,data,{}};
    struct DetachCallbacks {
        CURL* handle;
        ~DetachCallbacks(){
            curl_easy_setopt(handle,CURLOPT_HEADERFUNCTION,static_cast<curl_write_callback>(nullptr));
            curl_easy_setopt(handle,CURLOPT_HEADERDATA,static_cast<void*>(nullptr));
            curl_easy_setopt(handle,CURLOPT_WRITEFUNCTION,static_cast<curl_write_callback>(nullptr));
            curl_easy_setopt(handle,CURLOPT_WRITEDATA,static_cast<void*>(nullptr));
        }
    } detach{handle};
    set(CURLOPT_FOLLOWLOCATION,0L);
    set(CURLOPT_PROTOCOLS_STR,"https");
    set(CURLOPT_HEADERFUNCTION,ReleaseSink::headers);
    set(CURLOPT_HEADERDATA,&sink);
    set(CURLOPT_WRITEFUNCTION,ReleaseSink::write);
    set(CURLOPT_WRITEDATA,&sink);
    auto target=url;
    for(int hop=0;hop<=3;++hop){
        if(trace)trace("http-curl-hop",hop);
        sink.raw.clear();
        sink.discard=false;
        set(CURLOPT_URL,target.c_str());
        const auto code=curl_easy_perform(handle);
        if(code!=CURLE_OK&&!(code==CURLE_WRITE_ERROR&&sink.discard))return code;
        long status=0;
        if(curl_easy_getinfo(handle,CURLINFO_RESPONSE_CODE,&status)!=CURLE_OK)
            throw std::runtime_error("Нет статуса HTTP");
        if(trace){trace("http-result",int(status));trace("http-size",int(sink.raw.size()));}
        if(!redirects(int(status)))return code;
        auto location=parseHeaders(sink.raw).location;
        if(!isAssetRedirect(location))throw std::runtime_error("Отклонено перенаправление GitHub");
        target=std::move(location);
    }
    throw std::runtime_error("Лимит перенаправлений GitHub");
}
}
