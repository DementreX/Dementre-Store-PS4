#pragma once
#include "platform.hpp"
#include <functional>
#include <atomic>
#include <mutex>
#include <string_view>
#include <vector>
namespace dementre {
struct ReportRow {
    std::string name,status,detail,backend;
    int code;
    std::string id{};
};
struct Device {
    bool pad=false,sdlPad=false,video=false;
    int padError=0;
    int width=0,height=0,renderWidth=0,renderHeight=0;
    bool nativeWorker=false;
    int workerError=0;
    unsigned padReturns=0,padInputs=0;
    unsigned imeOpened=0,imeAccepted=0;
    int imeError=0;
};
class Log {
    std::filesystem::path dir,session;
    size_t written=0;
    std::mutex guard;
    std::atomic<bool> enabled{false};
    std::atomic<unsigned> level{1};
    void record(std::string_view action,int result,bool request) noexcept;
public:
    explicit Log(const std::filesystem::path& root) noexcept;
    void event(std::string_view action,int result=0) noexcept;
    bool previousExit() noexcept;
    void error(std::string_view message) noexcept;
    void detail(std::string_view name,int value=0) noexcept {if(level>=2)event(name,value);}
    void requested(std::string_view id) noexcept;
    void setLevel(unsigned value){level=value;}
    bool active()const{return enabled;}
    void exportTo(const std::filesystem::path& usb)const;
};
using ProbeStarted = std::function<void(const char* name)>;
std::vector<ReportRow> diagnose(const std::filesystem::path& root,const std::string& test,
                                Device device,const ProbeStarted& started={},Log* log=nullptr);
std::string statusRu(const std::string& code);
}
