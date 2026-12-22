#include "stream_download.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
using namespace dementre;
namespace http=platform::http;
namespace io=platform::storage;
namespace fs=std::filesystem;
void check(bool v){if(!v)throw std::runtime_error("native HTTP regression");}
template<class F> void reject(F fn){
    bool failed=false;
    try{fn();}catch(const std::runtime_error&){failed=true;}
    check(failed);
}
// Exercise the response consumer on the host without simulating device results.
struct Stream : http::Response {
    std::string bytes;
    Transfer* pause=nullptr;
    bool fault=false;
    size_t read(char* buffer,size_t capacity)override{
        if(bytes.empty()&&fault)throw platform::NativeError("read",-1);
        auto n=std::min({capacity,bytes.size(),size_t(3)});
        if(n)std::memcpy(buffer,bytes.data(),n);
        bytes.erase(0,n);
        if(pause)pause->pause=true;
        return n;
    }
};
int main(){
    std::string feed="https://api.github.com/repos/example/test-app/releases?per_page=20";
    check(http::isFeed(feed));
    for(auto invalid:{feed+"x",feed+"&extra=yes",std::string("https://api.github.com/repos/a/../releases?per_page=20")})
        check(!http::isFeed(invalid));
    const std::string url="https://github.com/NichlasEk/OpenTyrian_PS4/releases/download/v0.06/OpenTyrian-PS4-0.06.pkg";
    check(http::isReleaseFile(url)&&!http::isReleaseFile(url+"?other")&&!http::isReleaseFile(url+"/../x"));
    check(http::isAssetRedirect("https://release-assets.githubusercontent.com/github-production-release-asset/1/2?a=b"));
    for(auto invalid:{"http://release-assets.githubusercontent.com/github-production-release-asset/1/2",
        "https://objects.githubusercontent.com@host/github-production-release-asset/1/2",
        "https://release-assets.githubusercontent.com.evil/github-production-release-asset/x",
        "https://release-assets.githubusercontent.com/github-production-release-asset/a\r\nX: x"})
        check(!http::isAssetRedirect(invalid));
    auto h=http::parseHeaders("HTTP/1.1 200 OK\r\nEtAG: W/\"xyz\"\r\nContent-Type: application/json\r\n\r\n");
    check(h.etag=="W/\"xyz\""&&h.contentType=="application/json");
    check(!http::validTag("\"x\"\r\nX: \"y\""));
    reject([]{http::parseHeaders("Location: one\r\nLOCATION: two\r\n");});
    reject([]{http::parseHeaders("Content-Range: bytes 3-5/6\ncontent-range: bytes 3-5/6");});
    reject([]{http::parseHeaders(std::string(65537,'a'));});
    reject([]{http::parseHeaders(std::string("X: a\0b",6));});
    auto denied=http::parseHeaders("HTTP/1.1 403 Forbidden\r\nX-RateLimit-Remaining: 0\r\nX-RateLimit-Reset: 1030\r\n");
    check(http::rateDelay(403,denied,1000)==30);
    check(http::rateDelay(403,{},1000)==0&&http::rateDelay(429,{},1000)==60);
    check(http::rateDelay(200,denied,1000)==0);
    check(http::rateDelay(403,http::parseHeaders("retry-after: 72\n"),1000)==72);
    check(http::rateDelay(429,http::parseHeaders("retry-after: 86401\n"),1000)==86400);
    for(auto line:{"X-RateLimit-Remaining: 5","Retry-After: -2","Retry-After: 6s",
                   "Retry-After: 99999999999999999999","Retry-After: 4\nRetry-After: 9"})
        check(http::rateDelay(403,http::parseHeaders(line),1000)==0);
    Stream s;
    s.bytes="012345";check(s.body(6)=="012345");
    s.bytes="012345";reject([&]{s.body(5);});
    auto root=fs::temp_directory_path()/("http-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    io::directory(root);
    auto dest=root/"asset.part";
    Transfer t;
    s.status=200;s.bytes="012345";s.pause=&t;
    check(receivePackage(s,dest,6,0,t)==DownloadResult::Paused);
    check(io::read(dest,6)=="012"&&t.bytes==3);
    t.reset();s.pause=nullptr;s.status=206;
    s.headers.range="bytes 3-5/7";
    reject([&]{receivePackage(s,dest,6,3,t);});
    check(io::read(dest,6)=="012");
    s.headers.range="bytes 3-5/6";
    check(receivePackage(s,dest,6,3,t)==DownloadResult::Complete&&io::read(dest,6)=="012345");
    fs::remove(dest);
    s.status=200;s.headers={};s.bytes="01";s.fault=true;
    bool interrupted=false;
    try{receivePackage(s,dest,6,0,t);}catch(const TransferInterrupted&){interrupted=true;}
    check(interrupted&&io::read(dest,6)=="01");
    s.fault=false;s.bytes="012345";
    check(receivePackage(s,dest,6,2,t)==DownloadResult::Complete&&io::read(dest,6)=="012345");
    fs::remove(dest);
    s.bytes="01234567";reject([&]{receivePackage(s,dest,6,0,t);});
    check(io::size(dest)<=6);
    fs::remove_all(root);
}
