#include "ui_model.hpp"
#include "text.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <chrono>
using namespace dementre;
void check(bool v,const char* msg){if(!v)throw std::runtime_error(msg);}
int main(){try{
 Transfer progress;
 progress.sync=SyncPhase::Write;progress.recordCount=50;progress.records=25;
 progress.sourceCount=2;progress.sourceIndex=1;progress.reset();
 check(progress.sync==SyncPhase::Idle&&!progress.records&&!progress.recordCount&&
       !progress.sourceCount&&!progress.sourceIndex&&!progress.total,"sync reset");
 UiModel navigation({},"12.00");navigation.input(Input::Left);navigation.input(Input::Up);
 navigation.input(Input::Confirm);check(!navigation.menu&&navigation.tab==Tab::Diagnostics,"open menu item");
 navigation.input(Input::Next);check(navigation.tab==Tab::Home,"shoulder wrap");
 auto root=std::filesystem::temp_directory_path()/("dementre-ui-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 struct Cleanup{std::filesystem::path p;~Cleanup(){std::error_code e;std::filesystem::remove_all(p,e);}} cleanup{root};
 UiModel m(root,"12.02");m.replace(snapshot(root));check(m.tab==Tab::Home,"home");
 {
    UiModel checkUpdates(root,"12.00");
    const Command stage={"update-stage","12.00"};
    check(!checkUpdates.reuseUpdateCheck(stage,0),"first request");
    checkUpdates.finish({true,"GitHub v0.7.0-alpha.20. Только ручная установка PKG",{},true},1000);
    check(checkUpdates.reuseUpdateCheck(stage,5000)&&!checkUpdates.busy,"reuse negative result");
    check(checkUpdates.status.find("v0.7.0-alpha.20")!=std::string::npos&&
          checkUpdates.status.find("PKG не скачан")!=std::string::npos,"retain manual release status");
    check(!checkUpdates.reuseUpdateCheck(stage,61000),"expired result");
    checkUpdates.finish({true,"no update",{},true},62000);
    check(!checkUpdates.reuseUpdateCheck({"update-check","12.00"},62001),"explicit check");
    checkUpdates.finish({false,"error"},62002);
    check(!checkUpdates.reuseUpdateCheck(stage,62003),"no reuse after error");
    checkUpdates.finish({true,"no update",{},true},62004);
    checkUpdates.data.channel="alpha";
    check(!checkUpdates.reuseUpdateCheck(stage,62005),"new channel");
    checkUpdates.finish({true,"signed release"},63000);
    check(!checkUpdates.reuseUpdateCheck(stage,63001),"allow available download");
    const Command checkRelease={"update-check","12.00"};
    check(!checkUpdates.reuseUpdateCheck(checkRelease,64000),"first rate limit");
    checkUpdates.finish({false,"limited",{},false,60},64000);
    for(unsigned i=0;i<16;++i)
        check(checkUpdates.reuseUpdateCheck(checkRelease,65000+i*20),"skip repeated worker");
    check(checkUpdates.status.find("59 с")!=std::string::npos,"visible wait");
    check(!checkUpdates.reuseUpdateCheck(stage,67000),"let cached signed release through");
    checkUpdates.finish({false,"limited",{},false,57},67000);
    check(checkUpdates.reuseUpdateCheck(stage,67001),"skip repeated cache miss");
    check(!checkUpdates.reuseUpdateCheck({"settings","log_level"},68000),"unrelated action");
    checkUpdates.finish({true,"done"},68010);
    checkUpdates.updateCooldown(69000);
    check(checkUpdates.status=="done","cooldown preserves other results");
    check(!checkUpdates.reuseUpdateCheck(checkRelease,124000),"quota expired");
    checkUpdates.finish({false,"limited",{},false,2},UINT32_MAX-900);
    check(checkUpdates.reuseUpdateCheck(checkRelease,500)&&checkUpdates.apiWait(500)==1,"timer wrap");
    checkUpdates.updateCooldown(1100);
    check(!checkUpdates.apiWait(1100)&&checkUpdates.status.find("снова")!=std::string::npos,"retry ready");
    progress.cancel=true;
    check(!command(root,stage,&progress).ok&&progress.request==RequestPhase::Update,"cancel before discovery");
    progress.reset();
    check(!progress.cancel&&!canCancel(progress.request)&&!canCancel(RequestPhase::Commit),"reset request");
 }
 {
    std::string longWord;
    for(int i=0;i<70;++i)longWord+="Я";
    Card wide(Row("Игра","",longWord+"\nТест"));
    check(wide.body.size()==3&&folded(wide.body[0]).size()==66&&
        wide.body[0]+wide.body[1]==longWord&&wide.body[2]=="Тест","UTF-8 long word");
    Card words(Row("Игра","",std::string(63,'x')+" Две версии"));
    check(words.body.size()==2&&words.body[1]=="Две версии","whole words");
    Row withCover(std::string(195,'X'),"",longWord+"\nТест");
    withCover.cover="poster.jpg";
    Card poster(withCover);
    check(poster.heading.size()==2&&poster.body.back()=="Тест","long title with poster");
    for(const auto& line:poster.body)
        check(folded(line).size()<=50,"poster text fits beside cover");
    UiModel preview(root,"12.02");Snapshot demo;
    Discovery info;info.title="Длинная карточка";info.category="GAME";
    for(int i=0;i<20;++i)info.description+="Длинное описание без пакета. ";
    demo.discovered.push_back(info);preview.replace(demo);preview.open(Tab::Games);
    preview.input(Input::Confirm);check(preview.card&&preview.card->pages()>1,"multiple pages");
    preview.input(Input::Down);check(preview.card->page==1,"next card page");
    for(int i=0;i<12;++i)preview.input(Input::PageDown);
    check(preview.card->page+1==preview.card->pages(),"last card page");
    preview.input(Input::PageUp);check(!preview.input(Input::Confirm),"no package on page");
    preview.input(Input::Back);preview.input(Input::Confirm);check(preview.card->page==0,"reset page");
 }
 {
    Snapshot games;Discovery item;
    item.title="Demo";item.title_id="CUSA00001";item.category="GAME";
    item.choices={{"https://a.example/one","digest1","Первый"},{"https://b.example/two","digest2","Второй"}};
    games.discovered.push_back(item);
    UiModel choose(root,"12.00");choose.replace(games);choose.open(Tab::Games);
    choose.input(Input::Confirm);choose.input(Input::Right);
    check(choose.input(Input::Confirm)==Command{"torrent-pkg","digest2","https://b.example/two"},"selected torrent");
    choose.input(Input::Left);
    check(choose.input(Input::Secondary)==Command{"torrent-file","digest1","https://a.example/one"},"selected descriptor only");
    choose.card->choices[1].digest.clear();
    choose.input(Input::Right);
    check(choose.input(Input::Confirm)==Command{"torrent-pkg","","https://b.example/two"},"resolve on selection");
    choose.input(Input::Left);
    check(choose.input(Input::Confirm)==Command{"torrent-pkg","digest1","https://a.example/one"},"return to PKG variant");
 }
 Snapshot d;
 d.games.push_back({"demo","Demo","1.0","5.05","local",100,"test","GAME","dev"});
 d.games.push_back({"demo2","Demo 2","1.0","5.05","local",200,"test","GAME","dev"});
 d.discovered.push_back({"Метаданные","CUSA12345","1.0","5.05","local","Описание","","VR_GAME","optional"});
 d.jobs.push_back({"demo","Demo","queued",""});d.sources.push_back({"source","file","/tmp/source","","",true});m.replace(d);
 m.input(Input::Confirm);check(m.tab==Tab::Games&&m.rows().size()==3,"games");
 m.input(Input::Confirm);check(m.cardJob()==0,"card matches first job");
 check(!m.input(Input::Confirm)&&m.tab==Tab::Queue&&m.selected==0&&!m.card,"open existing job");
 m.open(Tab::Games);
 m.input(Input::Down);check(m.selected==1,"down");m.input(Input::Confirm);check(m.card&&m.card->id=="demo2","card");
 auto a=m.input(Input::Confirm);check(a&&*a==Command{"enqueue","demo2","12.02"},"enqueue");
 m.input(Input::Right);check(m.tab==Tab::VR&&m.rows().size()==1,"optional VR");
 m.input(Input::Confirm);check(m.card&&!m.input(Input::Confirm),"metadata isolation");m.input(Input::Back);
 m.input(Input::Touch);check(m.keyboard,"keyboard");m.input(Input::Confirm);m.input(Input::Secondary);
 m.query="описание";m.input(Input::Options);check(m.rows().size()==2,"search");
 m.input(Input::Refresh);check(m.filters,"filter menu");
 m.selected=4;m.input(Input::Confirm);m.input(Input::Back);check(m.rows().size()==1,"packages only");
 m.input(Input::Refresh);m.selected=6;m.input(Input::Confirm);m.input(Input::Back);check(m.rows().size()==2,"reset");
 d.search=std::make_shared<SearchIndex>(d);
 m.query="опис мета";m.replace(d);check(!d.search->indexed()||m.rows().size()==2,"full text across fields");
 m.query="описание";
 m.input(Input::Right);a=m.input(Input::Confirm);check(a&&*a==Command{"fetch","demo"},"fetch");
 m.busy=true;check(!m.input(Input::Secondary)&&!m.exit,"busy lock");
 m.input(Input::Left);check(m.menu.has_value(),"menu focus");
 m.input(Input::Up);m.input(Input::Back);check(!m.menu&&m.tab==Tab::Queue,"menu cancel");
 m.input(Input::Previous);check(m.tab==Tab::Search,"navigation while busy");
 m.finish({false,"failure"});check(m.status.find("failure")!=std::string::npos,"result");
 m.open(Tab::Queue);
 d.jobs[0]={"demo","Demo","paused","","https",8192,2048};
 m.replace(d);m.selected=0;
 check(m.rows()[0].subtitle.find("25%  2 / 8 КиБ")!=std::string::npos,"paused size");
 check(m.actions().find("продолжить")!=std::string::npos&&m.input(Input::Confirm)==Command{"fetch","demo"},"resume action");
 m.open(Tab::Sources);m.input(Input::Down);a=m.input(Input::Secondary);check(a&&*a==Command{"source-enable","source","0"},"toggle");
 a=m.input(Input::Options);check(a&&*a==Command{"source-priority","source"},"priority");
 m.input(Input::Down);m.input(Input::Confirm);check(m.editingRepo,"source editor");
 m.repository="owner/project";a=m.input(Input::Options);check(a&&*a==Command{"github-source","owner/project"},"github");
 m.input(Input::Options);m.input(Input::Confirm);check(m.logs,"log submenu");m.input(Input::Back);check(!m.logs,"back");
 m.open(Tab::Diagnostics);a=m.input(Input::Confirm);check(a&&*a==Command{"diagnostics","all"},"tests");
 m.open(Tab::Settings);for(int i=0;i<6;++i)m.input(Input::Down);a=m.input(Input::Confirm);check(a&&(*a)[0]=="source-import","source import");
 m.selected=11;m.input(Input::Confirm);check(m.confirmRestore&&!m.input(Input::Confirm),"restore consent");
 m.input(Input::Back);check(!m.confirmRestore,"cancel restore");
 m.input(Input::Confirm);check(m.input(Input::Secondary)==Command{"restore-db"},"restore action");
 m.replace({});m.input(Input::Back);check(m.tab==Tab::Home,"home");
 auto p=root/"sources-inbox.json";{std::ofstream f(p);f<<R"({"schema":1,"sources":[{"name":"demo","kind":"file","location":"/tmp/demo.html"}]})";}check(command(root,{"source-import",p.string()}).ok,"import sources");auto s=snapshot(root);check(s.sources.size()==1&&s.sources[0].name=="demo","source snapshot");{std::ofstream f(p);f<<R"({"schema":1,"sources":[{"name":"new","kind":"file","location":"/tmp/new.html"},{"name":"demo","kind":"file","location":"/tmp/demo.html"}]})";}check(!command(root,{"source-import",p.string()}).ok,"duplicate import fails");check(snapshot(root).sources.size()==1,"atomic rollback");
 check(command(root,{"settings","sync_minutes"}).ok,"set interval");
 check(command(root,{"settings","download_kib"}).ok,"download rate");
 check(!command(root,{"settings","seed"}).ok,"invalid setting");
 m.replace(snapshot(root));check(m.data.prefs.syncMinutes==15&&m.data.prefs.downloadKiB==512,"saved settings");
 UiModel catalog(root,"12.00");
 catalog.data.sources.push_back({"Archive","archive","","","",true,true});
 catalog.data.prefs.syncMinutes=60;
 check(!catalog.scheduled(30000),"no startup archive request");
 catalog.open(Tab::Games);catalog.busy=true;
 std::vector<Row> cached{{"Game A"},{"Game B"}};
 catalog.input(Input::Down,&cached);catalog.input(Input::Confirm,&cached);
 check(catalog.card&&catalog.card->title=="Game B","browse cached cards during sync");
 Transfer stop;stop.cancel=true;
 auto cancelled=command(root,{"source-sync","demo"},&stop);
 check(!cancelled.ok&&cancelled.message=="Синхронизация отменена","source cancel");
 check(!m.scheduled(100),"no immediate auto-sync");
 m.busy=true;check(!m.scheduled(900101),"defer auto-sync");
 m.busy=false;check(m.scheduled(900101)==Command{"catalog-sync"},"scheduled index");
 check(!m.scheduled(900102),"throttle");
 check(m.scheduled(960101)==Command{"source-sync","demo"},"scheduled source");
 check(command(root,{"settings","defaults"}).ok&&snapshot(root).prefs.syncMinutes==0,"reset");
 std::cout<<"PASS: in-process service, UI navigation, metadata isolation, busy state, source import atomicity\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
