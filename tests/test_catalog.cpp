#include <fstream>
#include <future>
#include <algorithm>
#include "store.hpp"
#include "local_cover.hpp"
#include "site_parser.hpp"
#include "ui_model.hpp"
#include "json_text.hpp"
#include <chrono>
#include <stdexcept>
using namespace dementre;
void checked(bool v,int line){if(!v)throw std::runtime_error("catalog regression at line "+std::to_string(line));}
#define check(...) checked((__VA_ARGS__),__LINE__)
int main(int argc,char** argv){
    namespace fs=std::filesystem;
    auto path=fs::temp_directory_path()/("store-catalog-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(argc==2&&bootstrap(path,argv[1]).ok);
    {
        auto probe=platform::storage::read(fs::path(argv[1])/"torrents/JZEP01994.torrent",802);
        verifyTorrentProbe(probe);
        probe[90]^=1;
        bool rejected=false;
        try{verifyTorrentProbe(probe);}catch(const std::runtime_error&){rejected=true;}
        check(rejected);
    }
    // Hold the shared cover/torrent gate at the last checkpoint before I/O.
    // A competing request must be cancellable without waiting for the owner.
    bool cancelled=false;
    try{
        fetchTorrent("https://publisher.example/first.torrent",[&](const char* stage){
            check(std::string(stage)=="curl-request");
            auto waiter=std::async(std::launch::async,[]{
                std::atomic<bool> stop{false};
                try{
                    fetchTorrent("https://publisher.example/second.torrent",[&](const char* s){
                        check(std::string(s)=="torrent-wait");
                        stop=true;
                    },&stop);
                }catch(const std::runtime_error& e){return stop&&std::string(e.what())=="Запрос отменён";}
                return false;
            });
            cancelled=waiter.get();
            throw std::runtime_error("stop before network");
        });
    }catch(const std::runtime_error& e){check(std::string(e.what())=="stop before network");}
    check(cancelled);
    const std::string digest(64,'a');
    auto love=parse_metadata(R"HTML(<meta name="title" content="[PS4] The Exit 8 (CUSA49405) [1.0]"><meta name="description" content="Описание"><link rel="image_src" href="/poster.jpg"><a href="/file.torrent">Скачать</a>)HTML","https://love-games1.net/load/igry_dlja_konsolej/igry_dlja_playstation_4/example");
    check(love.size()==1&&love[0].title=="The Exit 8"&&love[0].title_id=="CUSA49405"&&love[0].version=="1.00"&&love[0].description=="Описание"&&love[0].cover=="https://love-games1.net/poster.jpg"&&love[0].torrent.empty());
    unsigned calls=0;
    auto crawled=crawlCatalog("https://publisher.example/rss",[&](const std::string& address){
        ++calls;
        if(address=="https://publisher.example/rss")return std::string("<rss><channel><item><link>/demo</link></item><item><link>/demo#again</link></item><item><link>https://elsewhere.example/x</link></item></channel></rss>");
        check(address=="https://publisher.example/demo");
        return "<html><title>Homebrew</title><meta name='description' content='Demo game'><a type='application/x-bittorrent' data-redistribution='allowed' data-sha256='"+digest+"' href='/demo.torrent'>Torrent</a></html>";
    });
    check(calls==2&&crawled.size()==1&&crawled[0].description=="Demo game"&&crawled[0].digest==digest&&crawled[0].torrent=="https://publisher.example/demo.torrent");
    unsigned rssRequests=0;
    auto tracker=crawlCatalog("https://publisher.example/rss",[&](const std::string&){
        ++rssRequests;
        return "<rss><channel><item><title>Demo PS4</title><category>PS4</category><description>Описание</description><link>https://publisher.example/file.torrent</link><enclosure type='application/x-bittorrent' url='https://publisher.example/file.torrent'/></item></channel></rss>";
    });
    check(rssRequests==1&&tracker.size()==1&&tracker.front().category=="GAME"&&tracker.front().torrent.empty());
    for(auto invalid:{"\"\x80\"","\"\xf4\x90\x80\x80\"","\"\xc0\xa0\""}){
        bool failed=false;
        try{asciiJson(invalid);}catch(...){failed=true;}
        check(failed);
    }
    check(parseProject("{\"schema\":1,\"count\":1}\n{\"title\":\"В \\\"0 Degrees\\\" вас ждёт…\"}")[0].title=="В \"0 Degrees\" вас ждёт…");
    for(const std::string bad:{"{\"schema\":1,\"count\":1}\n",
            "{\"schema\":1,\"count\":1}\n{\"title\":\"X\",\"choices\":[{\"url\":\"https://evil.example/\"}]}\n"}){
        bool failed=false;
        try{parseProject(bad);}catch(...){failed=true;}
        check(failed);
    }
    auto data=snapshot(path);
    const std::string url="https://love-games1.net/_ld/194/19458_-PS4-The_Exit_8.torrent";
    const std::string sha="556b0165c0b27df55f7cba7ec23defc091726a53660aa02b3ae6087437dd53f8";
    const auto html="<div data-game-title='Test' data-torrent-url='"+url+"' data-torrent-sha256='"+sha+"'></div>";
    check(parse_metadata(html,"https://other.example/")[0].choices.empty());
    check(parse_metadata("<div data-game-title='Test' data-torrent-url='"+url+"'></div>",projectCatalog)[0].choices.empty());
    auto invalid=html;
    invalid.replace(invalid.find(sha),1,"z");
    check(parse_metadata(invalid,projectCatalog)[0].choices.empty());
    UiModel model(path,"12.00");
    model.replace(data);
    {
        auto image=platform::storage::read(path/"store.db",32*1024*1024);
        std::vector<std::string> steps;
        auto count=checkCatalog(path,[&](const char* s){steps.emplace_back(s);});
        check(count==int64_t(data.games.size()+data.discovered.size()));
        check(steps==std::vector<std::string>{"catalog-open","catalog-check","catalog-links","catalog-count"});
        const auto report=diagnose(path,"catalog",{}, {});
        check(report.size()==1&&report.front().status=="PASS");
        check(platform::storage::read(path/"store.db",32*1024*1024)==image);
        auto damaged=path/"damaged";fs::create_directory(damaged);
        platform::storage::replace(damaged/"store.db","bad image");
        auto failure=diagnose(damaged,"catalog",{}, {});
        check(failure.size()==1&&failure.front().status=="FAIL"&&failure.front().detail.find("catalog-open")!=std::string::npos);
        check(platform::storage::read(damaged/"store.db",16)=="bad image");
    }
    model.open(Tab::Games);
    auto games=model.rows();
    auto exit8=std::find_if(games.begin(),games.end(),[](const Row& x){return x.title=="The Exit 8";});
    check(exit8!=games.end()&&exit8->choices.size()==1&&exit8->subtitle.find("CUSA49405")!=std::string::npos);
    const auto covers=fs::path(argv[1])/"covers";
    check(localCover(covers,exit8->cover).substr(0,2)=="\xff\xd8");
    check(localCover(covers,"https://unknown.example/missing").empty());
    model.selected=exit8-games.begin();
    check(!model.input(Input::Confirm)&&model.card&&model.card->hasTorrent());
    check(model.actions().find(".torrent")!=std::string::npos);
    check(model.input(Input::Confirm)==Command{"torrent-pkg",sha,url});
    check(model.input(Input::Secondary)==Command{"torrent-file",sha,url});
    check(!command(path,{"torrent-pkg",sha,url+"?other"}).ok);
    check(!command(path,{"torrent-file",sha,url+".other"}).ok);
    check(snapshot(path).jobs.empty()&&!fs::exists(path/"torrents"));
    // Keep a full catalog and a card on screen while the worker handles
    // the same commands as the console. No network or user files required.
    {
        ViewChanges change;
        Transfer task;
        const auto* index=model.data.search.get();
        const auto* cards=model.data.discovered.data();
        auto run=[&](Command args,bool ok=true){
            task.reset();
            auto result=command(path,args,&task,&change);
            check(result.ok==ok&&!change.catalog);
            model.apply(std::move(change));
            check(model.data.search.get()==index&&model.data.discovered.data()==cards);
        };
        run({"update-check","12.00"},false); // no provisioned key in this test
        run({"update-stage","12.00"},false);
        run({"update-toggle"});check(model.data.autoCheck);
        run({"update-toggle"});check(!model.data.autoCheck);
        run({"update-channel"});check(model.data.channel=="alpha");
        run({"settings","log_level"});check(model.data.prefs.logLevel==2);
        check(model.card&&model.card->title=="The Exit 8");
        const auto& homebrew=data.games.front();
        model.input(Input::Back);
        model.selected=0;
        model.input(Input::Confirm,&games);
        check(model.card&&model.card->directPkg()&&model.card->id==homebrew.id);
        check(model.input(Input::Confirm)==Command{"enqueue",homebrew.id,"12.00"});
        check(model.input(Input::Refresh)==Command{"torrent-pkg",homebrew.digest,homebrew.id,"12.00"});
        fs::create_directory(path/"torrents");
        fs::copy_file(fs::path(argv[1])/"torrents"/(homebrew.id+".torrent"),
                      path/"torrents"/(homebrew.digest+".torrent"));
        run({"torrent-pkg",homebrew.digest,homebrew.id,"12.00"});
        check(model.data.jobs.size()==1&&model.data.jobs.front().id==homebrew.id);
        run({"remove",homebrew.id});
        check(model.data.jobs.empty()&&snapshot(path).jobs.empty());
        const auto local=path/"local.html";
        check(command(path,{"source-add","offline","file",local.string()}).ok);
        run({"source-sync","offline"},false);
        check(std::any_of(model.data.sources.begin(),model.data.sources.end(),[](auto& source){
            return source.name=="offline"&&!source.error.empty();
        }));
        {std::ofstream f(local);f<<"<div data-game-title='Offline demo'></div>";}
        check(command(path,{"source-sync","offline"},&task,&change).ok);
        check(change.catalog&&change.catalog->discovered.size()==data.discovered.size()+1);
        check(command(path,{"source-remove","offline"}).ok);
    }
    check(data.prefs.syncMinutes==60&&data.sources.size()==1&&data.sources[0].enabled&&data.sources[0].syncDue);
    unsigned pages=0;
    auto archive=crawlArchiveGames([&](const std::string& url){
        ++pages;check(url.find("&page="+std::to_string(pages))!=std::string::npos);
        std::string docs;
        for(int i=0;i<(pages==1?50:1);++i){
            if(i)docs+=",";
            docs+="{\"identifier\":\"item-"+std::to_string(pages*100+i)+"\",\"title\":\"Game\"}";
        }
        return "{\"response\":{\"numFound\":51,\"start\":"+std::to_string((pages-1)*50)+",\"docs\":["+docs+"]}}";
    });
    check(pages==2&&archive.size()==51&&archive[0].torrent.empty()&&archive[0].category=="UNKNOWN");
    check(data.games.size()==3&&data.discovered.size()>2500);
    size_t links=0,alternatives=0;
    for(const auto& item:data.discovered){
        if(!item.choices.empty())check(!item.description.empty()&&!item.cover.empty());
        if(item.choices.size()>1)++alternatives;
        links+=item.choices.size();
    }
    check(links>=2800&&alternatives>0);
    auto stray=std::find_if(data.discovered.begin(),data.discovered.end(),[](const auto& game){return game.title_id=="CUSA24899";});
    check(stray!=data.discovered.end()&&!stray->description.empty()&&!stray->cover.empty());
    auto card=parse_metadata(R"(<script type="application/ld+json">{"@type":"VideoGame","name":"Example","description":"Details","image":[{"@type":"ImageObject","contentUrl":"/cover.png"}]}</script>)","https://example.org/game");
    check(card.size()==1&&card[0].cover=="https://example.org/cover.png"&&card[0].description=="Details");
    check(data.search&&data.search->indexed());
    const auto& hits=data.search->matches("24899 stray");
    check(!hits.empty());
    const auto& both=data.search->matches("cusa248 str");
    check(both.at(data.games.size()+size_t(stray-data.discovered.begin())));
    const auto& exact=data.search->matches("cusa24899 stray");
    check(std::count(exact.begin(),exact.end(),true)==1);
    data.search->matches("\"* ) OR -");
    auto release=parse_metadata(R"([{"tag_name":"v2.11.3-beta.1","name":"Tool","published_at":"2026-01-01","prerelease":true}])","https://api.github.com/repos/example/demo/releases");
    check(release[0].version=="2.11.3-beta.1"&&release[0].package_type=="github-prerelease");
    check(bootstrap(path,argv[1]).ok&&snapshot(path).games.size()==3);
    check(!command(path,{"enqueue","CUSA24899","12.02"}).ok);
    auto xml=parse_metadata("<games><game><title>Demo</title><category>GAME</category><vr>optional</vr></game></games>","file");
    check(xml.size()==1&&xml.front().vr=="optional"&&xml.front().category=="VR_GAME");
    check(parse_metadata("<rss><channel><item><title>Тест</title></item></channel></rss>","file")[0].title=="Тест");
    check(parse_metadata(R"({"items":[{"title":"Test","category":"UTILITY","developer":"Demo"}]})","file")[0].category=="UTILITY");
    auto gh=parse_metadata(R"([{"tag_name":"v1.02","name":"Demo","draft":false,"prerelease":true},{"draft":true,"name":"X"}])","https://api.github.com/repos/example/demo/releases");
    check(gh.size()==1&&gh[0].version=="1.02");
    for(auto bad:{"<?xml version='1.0'?><!DOCTYPE x><rss/>","{invalid","[]","<games/>"}){
        bool failed=false;try{parse_metadata(bad,"file");}catch(...){failed=true;}check(failed);
    }
    fs::create_directory(path/"diagnostics");
    auto report=path/"diagnostics"/"inventory.json";
    std::string json=R"({"id":"installed_apps","stage":"complete","status":"PASS","unix_time":42,"applications":[)";
    for(std::string id:{"DMTR00701","DMTR00700","DMTR00600","OTYR00001","JZEP01994","PSYD00001"}){
        if(json.back()!='[')json+=',';
        json+="{\"id\":\""+id+"\",\"code\":0,\"installed\":"+(id=="OTYR00001"||id=="DMTR00701"?"true":"false")+"}";
    }
    {std::ofstream f(report);f<<json<<"]}";}
    check(snapshot(path).inventory.present==std::vector<std::string>{"OTYR00001"});
    {std::ofstream f(report);f<<"{}";}
    check(snapshot(path).inventory.present.empty());
    fs::remove_all(path);
}
