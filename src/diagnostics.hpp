#pragma once
#include "platform.hpp"
#include <functional>
#include <atomic>
#include <mutex>
#include <vector>
namespace dementre {
struct ReportRow {
    std::string name,status,detail,backend;
    int code;
};
struct Device {
    bool pad=false,sdlPad=false,video=false;
    int padError=0;
    int width=0,height=0,renderWidth=0,renderHeight=0;
    bool nativeWorker=false;
    int workerError=0;
};
class Log {
    std::filesystem::path dir;
    size_t written=0;
    std::mutex guard;
    std::atomic<bool> enabled{false};
    unsigned level=1;
public:
    explicit Log(const std::filesystem::path& root) noexcept;
    void event(const std::string& action,int result=0) noexcept;
    void setLevel(unsigned value){level=value;}
    bool active()const{return enabled;}
    void exportTo(const std::filesystem::path& usb)const;
};
using ProbeStarted = std::function<void(const char* name)>;
std::vector<ReportRow> diagnose(const std::filesystem::path& root,const std::string& test,
                                Device device,const ProbeStarted& started={},Log* log=nullptr);
std::string statusRu(const std::string& code);
}
