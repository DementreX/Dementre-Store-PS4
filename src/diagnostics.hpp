#pragma once
#include "platform.hpp"
#include <vector>
namespace dementre {
struct ReportRow {
    std::string name,status,detail,backend;
    int code;
};
struct Device {
    bool pad=false,sdlPad=false,video=false;
    int padError=0;
};
class Log {
    std::filesystem::path dir;
    size_t written=0;
    bool enabled=false;
    unsigned level=1;
public:
    explicit Log(const std::filesystem::path& root) noexcept;
    void event(const std::string& action,int result=0) noexcept;
    void setLevel(unsigned value){level=value;}
    bool active()const{return enabled;}
    void exportTo(const std::filesystem::path& usb)const;
};
std::vector<ReportRow> diagnose(const std::filesystem::path& root,const std::string& test,Device device);
std::string statusRu(const std::string& code);
}
