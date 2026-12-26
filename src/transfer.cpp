#include "stream_download.hpp"
#include "release_get.hpp"
#include "network_runtime.hpp"
#include "trust.hpp"
#include <chrono>
#include <memory>
#include <cstdlib>
#include <unistd.h>
#include <string_view>
#include <thread>
namespace dementre {
namespace {
struct Output {
    Transfer& progress;
    uint64_t done,size,base;
    std::string expected;
    bool rangeSeen=false,rangeOK=false;
    platform::storage::Writer file;
    dementre::platform::Clock::time_point start=dementre::platform::Clock::now();
    Output(Transfer& p,const std::filesystem::path& path,uint64_t n,uint64_t offset)
        :progress(p),done(offset),size(n),base(offset),file(path,offset?std::optional<uint64_t>(offset):std::nullopt) {
        if(offset)expected=std::to_string(offset)+"-"+std::to_string(n-1)+"/"+std::to_string(n);
    }
    void checkCapacity(const std::filesystem::path& path){
        if(!platform::storage::capacityError(file.errorCode()))return;
        // A short write can leave more bytes than the previous progress counter.
        // Resume from the actual prefix, and only after a successful sync.
        if(file.sync()){
            auto actual=platform::storage::size(path);
            if(actual>0&&actual<size){
                progress.bytes=actual;
                throw TransferInterrupted("Недостаточно места. Освободите место и продолжите загрузку");
            }
        }
        throw std::runtime_error("Недостаточно места для PKG");
    }
    void discard(const std::filesystem::path& path) {
        if(!file.close()||::unlink(path.c_str())!=0)throw std::runtime_error("Ошибка повтора загрузки");
    }
};
bool startsWith(std::string_view line,std::string_view lower){
    if(line.size()<lower.size())return false;
    for(size_t i=0;i<lower.size();++i){
        char ch=line[i];
        if(ch>='A'&&ch<='Z')ch=char(ch-'A'+'a');
        if(ch!=lower[i])return false;
    }
    return true;
}
size_t checkHeader(char* ptr,size_t chunk,size_t count,void* context) {
    if(chunk&&count>SIZE_MAX/chunk)return 0;
    auto& out=*static_cast<Output*>(context);
    std::string_view line(ptr,chunk*count);
    if(startsWith(line,"http/")){
        // A redirect or a 1xx response does not establish the final range.
        out.rangeSeen=false;out.rangeOK=false;
    }else if(startsWith(line,"content-range:")){
        line.remove_prefix(14);
        while(!line.empty()&&(line.front()==' '||line.front()=='\t'))line.remove_prefix(1);
        while(!line.empty()&&std::string_view(" \t\r\n").find(line.back())!=std::string_view::npos)line.remove_suffix(1);
        out.rangeOK=!out.rangeSeen&&startsWith(line,"bytes ")&&line.substr(6)==out.expected;
        out.rangeSeen=true;
    }
    return chunk*count;
}
int stop(void* p,curl_off_t,curl_off_t,curl_off_t,curl_off_t) {
    auto& t=*static_cast<Transfer*>(p);return t.cancel||t.pause;
}
size_t writeChunk(char* ptr,size_t chunk,size_t count,void* context) {
    auto& out=*static_cast<Output*>(context);
    if(chunk&&count>SIZE_MAX/chunk)return 0;
    auto bytes=chunk*count;
    if(out.base&&!out.rangeOK)return 0;
    if(bytes>out.size-out.done)return 0;
    if(!out.file.write(ptr,bytes))return 0;
    out.progress.bytes=out.done+=bytes;
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(dementre::platform::Clock::now()-out.start).count();
    if(ms>0)out.progress.speed=static_cast<uint64_t>((out.done-out.base)*1000.0/ms);
    return bytes;
}
}
DownloadResult receivePackage(platform::http::Response& response,const std::filesystem::path& path,
                              uint64_t size,uint64_t offset,Transfer& progress){
    if(offset>=size)throw std::runtime_error("Недопустимый диапазон");
    if(response.status==200&&offset){
        // The server ignored Range. Never append a full response to a prefix.
        Output partial(progress,path,size,offset);
        partial.discard(path);offset=0;
    }
    if(response.status!=(offset?206:200))throw platform::NativeError("GitHub HTTP",response.status);
    if(!offset&&!response.headers.range.empty())throw std::runtime_error("Неожиданный диапазон");
    Output sink(progress,path,size,offset);
    if(offset){
        const auto& range=response.headers.range;
        sink.rangeOK=startsWith(range,"bytes ")&&range.substr(6)==sink.expected;
        if(!sink.rangeOK)throw std::runtime_error("Ответ сервера не соответствует диапазону PKG");
    }
    progress.bytes=offset;
    std::string buffer(64*1024,'\0');
    while(!progress.cancel&&!progress.pause){
        size_t n;
        try{n=response.read(buffer.data(),buffer.size());}
        catch(const platform::NativeError&){
            if(sink.done&&sink.done<size&&sink.file.sync())throw TransferInterrupted("Соединение прервано");
            throw;
        }
        if(!n){
            if(!sink.file.sync())throw std::runtime_error("Ошибка записи PKG");
            if(sink.done==size)return DownloadResult::Complete;
            if(sink.done)throw TransferInterrupted("Получена только часть PKG");
            throw std::runtime_error("Пустой ответ сервера");
        }
        if(n>buffer.size()||writeChunk(buffer.data(),1,n,&sink)!=n){
            sink.checkCapacity(path);
            throw std::runtime_error("Ошибка записи или неверный размер PKG");
        }
        if(progress.limit){
            auto deadline=sink.start+std::chrono::milliseconds(int64_t(1000.0*(sink.done-offset)/progress.limit));
            while(!progress.pause&&!progress.cancel&&dementre::platform::Clock::now()<deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }
    if(progress.cancel)return DownloadResult::Cancelled;
    if(!sink.file.sync())throw std::runtime_error("Ошибка записи PKG");
    if(sink.done==size)return DownloadResult::Complete;
    if(!sink.done){sink.discard(path);return DownloadResult::Cancelled;}
    return DownloadResult::Paused;
}
DownloadResult download(const std::string& url,const std::filesystem::path& path,uint64_t size,
                        uint64_t offset,Transfer& progress) {
    if(url.rfind("https://",0)!=0||offset>size)throw std::runtime_error("Недопустимый адрес или размер");
    progress.total=size;progress.bytes=offset;
    if(offset==size)return DownloadResult::Complete;
    const bool release=platform::http::isReleaseFile(url);
    auto trace=[&](const char* name,int code){progress.trace(name,code);};
#ifdef DEMENTRE_ORBIS
    if(release){
        for(unsigned attempt=0;attempt<3;++attempt){
            try{
                progress.trace("attempt",attempt+1);
                auto response=platform::http::open(url,{},offset,[&](const char* stage){
                    progress.trace(stage);
                },false,trace);
                if(!response){
                    if(!attempt)break; // no request sent, safe to select libcurl
                    throw TransferInterrupted("Продолжение через SceHttp недоступно");
                }
                progress.transport=Transport::Orbis;
                return receivePackage(*response,path,size,offset,progress);
            }catch(const TransferInterrupted&){
                if(attempt==2)throw;
                offset=platform::storage::size(path);
                if(!offset||offset>=size)throw;
                if(progress.cancel)return DownloadResult::Cancelled;
                if(progress.pause)return DownloadResult::Paused;
                std::this_thread::sleep_for(std::chrono::milliseconds(300*(attempt+1)));
            }catch(const platform::http::OversizedHeaders& e){
                // Before receivePackage() the existing prefix is untouched.
                // Never switch after a body read or an in-flight retry.
                if(attempt)throw TransferInterrupted("Заголовки HTTPS слишком велики. Можно продолжить");
                if(progress.cancel)return DownloadResult::Cancelled;
                if(progress.pause)return DownloadResult::Paused;
                progress.trace("http-fallback",e.code);
                break;
            }catch(const platform::NativeError& e){
                progress.trace("http-code",e.code);
                if(offset)throw TransferInterrupted("Сбой SceHttp. Можно продолжить загрузку");
                throw;
            }
        }
    }
#endif
    progress.transport=Transport::Curl;
    initialize_network();
    for(unsigned attempt=0;attempt<3&&offset<size;++attempt){
        progress.trace("attempt",attempt+1);
        std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> c(curl_easy_init(),curl_easy_cleanup);
        if(!c)throw std::runtime_error("Ошибка HTTPS");
        auto set=[&](CURLoption key,auto value){
            auto code=curl_easy_setopt(c.get(),key,value);
            if(code!=CURLE_OK)throw std::runtime_error(curl_easy_strerror(code));
        };
        set(CURLOPT_URL,url.c_str());set(CURLOPT_NOSIGNAL,1L);
        set(CURLOPT_PROTOCOLS_STR,"https");set(CURLOPT_REDIR_PROTOCOLS_STR,"https");
        set(CURLOPT_FOLLOWLOCATION,release?0L:1L);set(CURLOPT_MAXREDIRS,5L);
        set(CURLOPT_FAILONERROR,1L);set(CURLOPT_CONNECTTIMEOUT,15L);
        set(CURLOPT_LOW_SPEED_LIMIT,128L);set(CURLOPT_LOW_SPEED_TIME,45L);
        set(CURLOPT_USERAGENT,"DementreStore/" DEMENTRE_VERSION);
        platform::tls::configure(c.get());
        if(offset)set(CURLOPT_RESUME_FROM_LARGE,static_cast<curl_off_t>(offset));
        if(progress.limit)set(CURLOPT_MAX_RECV_SPEED_LARGE,static_cast<curl_off_t>(progress.limit));
        set(CURLOPT_XFERINFOFUNCTION,stop);set(CURLOPT_XFERINFODATA,&progress);set(CURLOPT_NOPROGRESS,0L);
        Output sink(progress,path,size,offset);
        set(CURLOPT_HEADERFUNCTION,checkHeader);set(CURLOPT_HEADERDATA,&sink);
        set(CURLOPT_WRITEFUNCTION,writeChunk);set(CURLOPT_WRITEDATA,&sink);
        auto code=release?platform::http::releaseGet(c.get(),url,writeChunk,checkHeader,&sink,trace)
                         :curl_easy_perform(c.get());
        sink.checkCapacity(path);
        long status=0;
        curl_easy_getinfo(c.get(),CURLINFO_RESPONSE_CODE,&status);
        progress.trace("http-code",int(status));
        if(code!=CURLE_OK)progress.trace("curl-code",-int(code));
        if(code==CURLE_ABORTED_BY_CALLBACK){
            if(progress.cancel)return DownloadResult::Cancelled;
            if(progress.pause&&sink.done>0&&sink.done<size&&sink.file.sync())return DownloadResult::Paused;
            return DownloadResult::Cancelled;
        }
        if(offset&&status==200&&code==CURLE_RANGE_ERROR&&attempt<2){
            // The server ignored Range. Never append a full response to a prefix.
            sink.discard(path);offset=0;progress.bytes=0;progress.speed=0;continue;
        }
        if(offset&&status==206&&sink.rangeSeen&&!sink.rangeOK)
            throw std::runtime_error("Ответ сервера не соответствует диапазону PKG");
        if(code==CURLE_OK&&status==(offset?206:200)&&(!offset||sink.rangeOK)&&sink.done==size){
            if(!sink.file.sync())throw std::runtime_error("Ошибка записи PKG");
            return DownloadResult::Complete;
        }
        bool transient=code==CURLE_OPERATION_TIMEDOUT||code==CURLE_RECV_ERROR||code==CURLE_COULDNT_CONNECT||
            code==CURLE_PARTIAL_FILE||code==CURLE_COULDNT_RESOLVE_HOST||code==CURLE_GOT_NOTHING;
        if(transient&&attempt==2&&sink.done>0&&sink.done<size){
            if(!sink.file.sync())throw std::runtime_error("Ошибка записи PKG");
            throw TransferInterrupted("Соединение прервано. Крест - продолжить загрузку");
        }
        if(!transient||attempt==2||sink.done==size)
            throw std::runtime_error(code==CURLE_OK?"Неверный размер ответа":curl_easy_strerror(code));
        offset=sink.done;
        if(!offset)sink.discard(path);
        std::this_thread::sleep_for(std::chrono::milliseconds(300*(attempt+1)));
    }
    return DownloadResult::Complete;
}
}
