#include "transfer.hpp"
#include "network_runtime.hpp"
#include <chrono>
#include <memory>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <string_view>
#include <thread>
namespace dementre {
namespace {
struct Output {
    Transfer& progress;
    uint64_t done,size,base;
    std::string expected;
    bool rangeSeen=false,rangeOK=false;
    int fd=-1;
    std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    Output(Transfer& p,const std::filesystem::path& path,uint64_t n,uint64_t offset)
        :progress(p),done(offset),size(n),base(offset) {
        if(offset)expected=std::to_string(offset)+"-"+std::to_string(n-1)+"/"+std::to_string(n);
        fd=::open(path.c_str(),O_WRONLY|O_NOFOLLOW|(offset?O_APPEND:O_CREAT|O_EXCL),0600);
        if(fd<0)throw std::runtime_error("Не удалось открыть временный файл");
        if(offset&&::lseek(fd,0,SEEK_END)!=static_cast<off_t>(offset)){
            ::close(fd);throw std::runtime_error("Размер частичного файла изменился");
        }
    }
    void discard(const std::filesystem::path& path) {
        int file=fd;fd=-1;
        if(::close(file)!=0||::unlink(path.c_str())!=0)throw std::runtime_error("Ошибка повтора загрузки");
    }
    ~Output(){if(fd>=0)::close(fd);}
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
    for(size_t off=0;off<bytes;){
        auto n=::write(out.fd,ptr+off,bytes-off);
        if(n<=0)return 0;
        off+=n;
    }
    out.progress.bytes=out.done+=bytes;
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-out.start).count();
    if(ms>0)out.progress.speed=static_cast<uint64_t>((out.done-out.base)*1000.0/ms);
    return bytes;
}
}
DownloadResult download(const std::string& url,const std::filesystem::path& path,uint64_t size,
                        uint64_t offset,Transfer& progress) {
    if(url.rfind("https://",0)!=0||offset>size)throw std::runtime_error("Недопустимый адрес или размер");
    initialize_network();
    progress.total=size;progress.bytes=offset;
    for(unsigned attempt=0;attempt<3&&offset<size;++attempt){
        std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> c(curl_easy_init(),curl_easy_cleanup);
        if(!c)throw std::runtime_error("Ошибка HTTPS");
        auto set=[&](CURLoption key,auto value){
            auto code=curl_easy_setopt(c.get(),key,value);
            if(code!=CURLE_OK)throw std::runtime_error(curl_easy_strerror(code));
        };
        set(CURLOPT_URL,url.c_str());set(CURLOPT_NOSIGNAL,1L);
        set(CURLOPT_PROTOCOLS_STR,"https");set(CURLOPT_REDIR_PROTOCOLS_STR,"https");
        set(CURLOPT_FOLLOWLOCATION,1L);set(CURLOPT_MAXREDIRS,5L);
        set(CURLOPT_SSL_VERIFYPEER,1L);set(CURLOPT_SSL_VERIFYHOST,2L);
        set(CURLOPT_FAILONERROR,1L);set(CURLOPT_CONNECTTIMEOUT,15L);
        set(CURLOPT_LOW_SPEED_LIMIT,128L);set(CURLOPT_LOW_SPEED_TIME,45L);
        set(CURLOPT_USERAGENT,"DementreStore/" DEMENTRE_VERSION);
#ifdef DEMENTRE_ORBIS
        set(CURLOPT_CAINFO,"/app0/ssl/cacert.pem");
#else
        if(auto ca=std::getenv("DEMENTRE_CA_BUNDLE"))set(CURLOPT_CAINFO,ca);
#endif
        if(offset)set(CURLOPT_RESUME_FROM_LARGE,static_cast<curl_off_t>(offset));
        if(progress.limit)set(CURLOPT_MAX_RECV_SPEED_LARGE,static_cast<curl_off_t>(progress.limit));
        set(CURLOPT_XFERINFOFUNCTION,stop);set(CURLOPT_XFERINFODATA,&progress);set(CURLOPT_NOPROGRESS,0L);
        Output sink(progress,path,size,offset);
        set(CURLOPT_HEADERFUNCTION,checkHeader);set(CURLOPT_HEADERDATA,&sink);
        set(CURLOPT_WRITEFUNCTION,writeChunk);set(CURLOPT_WRITEDATA,&sink);
        auto code=curl_easy_perform(c.get());
        long status=0;
        curl_easy_getinfo(c.get(),CURLINFO_RESPONSE_CODE,&status);
        if(code==CURLE_ABORTED_BY_CALLBACK){
            if(progress.cancel)return DownloadResult::Cancelled;
            if(progress.pause&&sink.done>0&&sink.done<size&&::fsync(sink.fd)==0)return DownloadResult::Paused;
            return DownloadResult::Cancelled;
        }
        if(offset&&status==200&&code==CURLE_RANGE_ERROR&&attempt<2){
            // The server ignored Range. Never append a full response to a prefix.
            sink.discard(path);offset=0;progress.bytes=0;progress.speed=0;continue;
        }
        if(offset&&status==206&&sink.rangeSeen&&!sink.rangeOK)
            throw std::runtime_error("Ответ сервера не соответствует диапазону PKG");
        if(code==CURLE_OK&&status==(offset?206:200)&&(!offset||sink.rangeOK)&&sink.done==size){
            if(::fsync(sink.fd)!=0)throw std::runtime_error("Ошибка записи PKG");
            return DownloadResult::Complete;
        }
        bool transient=code==CURLE_OPERATION_TIMEDOUT||code==CURLE_RECV_ERROR||code==CURLE_COULDNT_CONNECT||
            code==CURLE_PARTIAL_FILE||code==CURLE_COULDNT_RESOLVE_HOST||code==CURLE_GOT_NOTHING;
        if(transient&&attempt==2&&sink.done>0&&sink.done<size){
            if(::fsync(sink.fd)!=0)throw std::runtime_error("Ошибка записи PKG");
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
