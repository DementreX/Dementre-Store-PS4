#include "ui_model.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <chrono>
using namespace dementre;
void check(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
int main(){try{
 auto root=std::filesystem::temp_directory_path()/("dementre-ui-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code e;std::filesystem::remove_all(p,e);}} cleanup{root};
 UiModel m(root,"12.02");m.replace(snapshot(root));check(m.rows().empty(),"empty catalog");check(!m.input(Input::Confirm),"empty select");
 Snapshot d;d.games.push_back({"demo","Demo","1.0","5.05","local",100});d.games.push_back({"demo2","Demo 2","1.0","5.05","local",200});d.discovered.push_back({"Metadata","CUSA12345","1.0","5.05","local"});d.jobs.push_back({"demo","Demo","queued",""});d.sources.push_back({"source","file","/tmp/source","","",true});m.replace(d);
 m.input(Input::Down);check(m.selected==1,"down");auto a=m.input(Input::Confirm);check(a&&*a==std::vector<std::string>{"enqueue","demo2","12.02"},"enqueue");m.input(Input::Right);check(m.tab==Tab::Discovered&&!m.input(Input::Confirm),"metadata isolation");m.input(Input::Right);a=m.input(Input::Confirm);check(a&&*a==std::vector<std::string>{"fetch","demo"},"fetch");m.busy=true;check(!m.input(Input::Secondary)&&!m.input(Input::Back)&&!m.exit,"busy lock");m.finish({false,"failure"});check(m.status=="ERROR: failure","result");m.input(Input::Right);a=m.input(Input::Secondary);check(a&&*a==std::vector<std::string>{"source-enable","source","0"},"toggle");m.input(Input::Right);m.input(Input::Down);a=m.input(Input::Confirm);check(a&&(*a)[0]=="source-import","source import");m.replace({});m.input(Input::Back);check(m.tab==Tab::Catalog&&m.selected==0,"back");
 auto p=root/"sources-inbox.json";{std::ofstream f(p);f<<R"({"schema":1,"sources":[{"name":"demo","kind":"file","location":"/tmp/demo.html"}]})";}check(command(root,{"source-import",p.string()}).ok,"import sources");auto s=snapshot(root);check(s.sources.size()==1&&s.sources[0].name=="demo","source snapshot");{std::ofstream f(p);f<<R"({"schema":1,"sources":[{"name":"new","kind":"file","location":"/tmp/new.html"},{"name":"demo","kind":"file","location":"/tmp/demo.html"}]})";}check(!command(root,{"source-import",p.string()}).ok,"duplicate import fails");check(snapshot(root).sources.size()==1,"atomic rollback");
 std::cout<<"PASS: in-process service, UI navigation, metadata isolation, busy state, source import atomicity\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
