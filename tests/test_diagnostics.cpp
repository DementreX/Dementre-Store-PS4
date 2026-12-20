#include "diagnostics.hpp"
#include <chrono>
#include <stdexcept>
#include <json-c/json.h>
namespace fs=std::filesystem;
using namespace dementre;
void check(bool v){if(!v)throw std::runtime_error("diagnostics regression");}
int main(){
    auto root=fs::temp_directory_path()/("diagnostics-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(root);
    for(int i=0;i<12;++i){
        Log logger(root);check(logger.active());
        logger.event("token=secret",42);
        logger.event("worker",i);
    }
    check(!fs::exists(root/"logs/session.10.log"));
    auto bytes=platform::storage::read(root/"logs/session.9.log",4096);
    check(bytes.find("worker 2\n")!=std::string::npos&&bytes.find("secret")==std::string::npos);
    diagnose(root,"all",{});
    auto file=root/"diagnostics/diagnostics.json";
    auto* report=json_object_from_file(file.c_str());
    check(report!=nullptr);
    auto libs=json_object_object_get(report,"libraries");
    check(json_object_array_length(libs)==20);
    for(size_t i=0;i<20;++i){
        auto lib=json_object_array_get_idx(libs,i);
        for(auto key:{"library","observed_function","status","code","backend","firmware","loaded"})
            check(json_object_object_get(lib,key)!=nullptr);
    }
    auto* tests=json_object_object_get(report,"tests");
    check(json_object_array_length(tests)>10);
    for(size_t i=0;i<json_object_array_length(tests);++i){
        auto* row=json_object_array_get_idx(tests,i);
        for(auto key:{"commit","version","firmware","unix_time","duration_ms","code","backend","id","status"})
            check(json_object_object_get(row,key)!=nullptr);
        auto id=std::string(json_object_get_string(json_object_object_get(row,"id")));
        auto status=std::string(json_object_get_string(json_object_object_get(row,"status")));
        if(id=="tls_ca"||id=="dns"||id=="update_key"||id=="pad"||id=="github"||id=="firmware"||id=="installer")check(status=="BLOCKED");
        if(id=="sqlite"||id=="search"||id=="storage")check(status=="PASS");
    }
    json_object_put(report);
    check(diagnose(root,"sqlite",{}).size()==1);
    fs::create_directory(root/"usb");
    Log logger(root);logger.exportTo(root/"usb");
    check(fs::exists(fs::directory_iterator(root/"usb")->path()/"diagnostics.json"));
    fs::remove_all(root);
}
