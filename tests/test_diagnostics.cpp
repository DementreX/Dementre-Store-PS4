#include "diagnostics.hpp"
#include <chrono>
#include "worker.hpp"
#include <sstream>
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
    Log session(root);
    session.requested("all");
    session.requested("token=secret");
    // Interleave dispatch/worker messages and UI events. Every entry must
    // survive as one complete record without logging arbitrary values.
    platform::Worker<int> task;
    for(int id=0;id<10;++id){
        task.start([&](bool,int){
            for(int i=0;i<20;++i)session.event("worker-sce",i);
            return 7;
        });
        for(int i=0;i<20;++i)session.event("pad",i);
        check(task.get()==7);
    }
    auto lines=platform::storage::read(root/"logs/session.log",65536);
    check(lines.find("token")==std::string::npos&&lines.find("secret")==std::string::npos);
    check(lines.find(" request-all 0\n")<lines.find(" worker-sce 0\n"));
    size_t count=0;
    std::istringstream input(lines);
    std::string line;
    while(std::getline(input,line)){
        if(count++==0)continue;
        std::istringstream words(line);
        long long time=0;std::string name,extra;int code=-1;
        check((words>>time>>name>>code)&&!(words>>extra)&&time>0&&code>=0&&code<20);
        check(name=="request-all"||name=="worker-sce"||name=="pad");
    }
    check(count==402);
    session.previousExit();
    session.error("HTTP 403 https://host/?token=secret");
    session.setLevel(0);session.event("cards",200);session.error("DNS secret");
    session.setLevel(2);session.detail("variant",2);
    auto trace=platform::storage::read(root/"logs/session.log",65536);
    check(trace.find("previous-incomplete -1")!=std::string::npos);
    check(trace.find("secret")==std::string::npos&&trace.find("cards 200")==std::string::npos);
    check(trace.find("error-http -1")!=std::string::npos&&trace.find("error-dns -1")!=std::string::npos&&trace.find("variant 2")!=std::string::npos);
    diagnose(root,"all",{}, {},&session);
    auto events=platform::storage::read(root/"logs/session.log",65536);
    check(events.find(" dns 0\n")<events.find(" https 0\n"));
    check(events.find(" https 0\n")<events.find(" github 0\n"));
    check(events.find(" github 0\n")<events.find(" ca_bundle 0\n"));
    check(events.find(" ca_bundle 0\n")!=std::string::npos);
    auto file=root/"diagnostics/diagnostics.json";
    auto* report=json_object_from_file(file.c_str());
    check(report!=nullptr);
    check(std::string(json_object_get_string(json_object_object_get(report,"requested_test")))=="all");
    check(std::string(json_object_get_string(json_object_object_get(report,"phase")))=="complete");
    check(!json_object_object_get(report,"active_test"));
    check(!json_object_object_get(report,"active_step"));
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
        if(id=="permissions"||id=="ca_bundle"||id=="dns"||id=="update_key"||id=="pad"||id=="https"||id=="github"||id=="firmware"||id=="installer")check(status=="BLOCKED");
        if(id=="sqlite"||id=="search"||id=="storage")check(status=="PASS");
    }
    json_object_put(report);
    auto read=[&](auto path){return platform::storage::read(path,512*1024);};
    const auto previous=root/"diagnostics/diagnostics.previous.json";
    const auto complete=read(file);
    // Interrupt between durable checkpoint and probe. This models the absence
    // of further writes without terminating the test process or any device.
    struct Stop {};
    int probes=0;
    try {
        diagnose(root,"all",{},[&](const char*){if(++probes==2)throw Stop{};});
        check(false);
    }catch(const Stop&){}
    check(read(previous)==complete);
    const auto interrupted=read(file);
    report=json_object_from_file(file.c_str());
    check(report!=nullptr);
    check(std::string(json_object_get_string(json_object_object_get(report,"requested_test")))=="all");
    check(std::string(json_object_get_string(json_object_object_get(report,"phase")))=="running");
    check(std::string(json_object_get_string(json_object_object_get(report,"active_test")))=="graphics");
    auto* done=json_object_object_get(report,"tests");
    check(json_object_array_length(done)==1);
    check(std::string(json_object_get_string(json_object_object_get(json_object_array_get_idx(done,0),"id")))=="firmware");
    json_object_put(report);
    try {diagnose(root,"invalid",{});check(false);}catch(const std::runtime_error& e){
        check(std::string(e.what())=="Неизвестный тест");
    }
    check(read(file)==interrupted&&read(previous)==complete);
    check(diagnose(root,"sqlite",{}).size()==1);
    check(read(previous)==interrupted);
    fs::create_directory(root/"usb");
    Log logger(root);logger.exportTo(root/"usb");
    auto exported=fs::directory_iterator(root/"usb")->path();
    check(read(exported/"diagnostics.json")==read(file));
    check(read(exported/"diagnostics.previous.json")==interrupted);
    fs::remove_all(root);
}
