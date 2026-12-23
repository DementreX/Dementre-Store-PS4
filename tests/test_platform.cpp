#include "endpoints.hpp"
#include "access.hpp"
#include "directory_entry.hpp"
#include "worker.hpp"
#include <sys/stat.h>
#include "updater.hpp"
#include "controller.hpp"
#include "platform.hpp"
#include "text.hpp"
#include <chrono>
#include <stdexcept>
using namespace dementre;
void check(bool v){if(!v)throw std::runtime_error("platform regression");}
int main(){
    platform::Worker<int> worker;
    worker.start([](bool sce,int rc){return !sce&&!rc?9:0;});
    bool busy=false;
    try{worker.start([](bool,int){return 0;});}catch(const std::logic_error&){busy=true;}
    check(busy&&worker.get()==9&&!worker.valid());
    worker.start([](bool,int)->int{throw std::runtime_error("worker");});
    bool caught=false;
    try{worker.get();}catch(const std::runtime_error&){caught=true;}
    check(caught&&!worker.valid());
    int finalized=0;
    {platform::Worker<int> last;last.start([&](bool,int){return ++finalized;});}
    check(finalized==1);
    using namespace platform::endpoints;
    const auto jazz=std::string(homebrewBase)+"JZEP01994.torrent";
    check(homebrewTorrent(jazz)&&!homebrewTorrent(jazz+"?a")&&!homebrewTorrent(jazz+"/../x"));
    check(!homebrewTorrent(std::string(homebrewBase)+"unknown.torrent"));
    check(allowed(repository)&&allowed(releases)&&allowed(platform::endpoints::index)&&allowed(probe)&&!allowed(std::string(probe)+"?"));
    for(auto invalid:{std::string(repository)+"-other",std::string(repository)+"/../other",
                      std::string(platform::endpoints::index)+"?more",std::string(releases)+"&page=2",
                      std::string("http://api.github.com/repos/DementreX/Dementre-Store-PS4"),
                      std::string(repository)+std::string(1,'\0')+"x"})
        check(!allowed(invalid));
    check(platform::NativeError("HTTP",-123).code==-123);
    std::string list=R"([{"tag_name":"v1.2.0-beta.3","draft":false,"prerelease":true,"assets":[{"name":"Dementre-Store-PS4.pkg"},{"name":"dementre-update.json"},{"name":"dementre-update.sig"}]},{"tag_name":"v1.2.0","draft":false,"prerelease":false,"assets":[]}])";
    check(selectReleases(list,"beta","1.2.0-alpha.4").update=="v1.2.0-beta.3");
    check(selectReleases(list,"stable","0.1.1").update.empty());
    check(selectReleases(list,"alpha","0.1.1").update.empty());
    check(selectReleases(list,"beta","1.2.0").update.empty());
    const std::string previewRow=R"({"tag_name":"v0.7.0-alpha.20","draft":false,"prerelease":true,"assets":[{"name":"Dementre-Store-PS4.pkg","state":"uploaded"},{"name":"SHA256SUMS"}]})";
    auto manual=[&](std::string row){return selectReleases("["+row+"]","alpha","0.7.0-alpha.19");};
    check(manual(previewRow).update.empty()&&manual(previewRow).manual=="v0.7.0-alpha.20");
    check(selectReleases("["+previewRow+"]","alpha","0.7.0-alpha.20").manual.empty());
    check(selectReleases("["+previewRow+"]","beta","0.1.1").manual.empty());
    check(manual(std::string(previewRow).replace(previewRow.find("false"),5,"true")).manual.empty());
    check(manual(std::string(previewRow).replace(previewRow.find("uploaded"),8,"starter")).manual.empty());
    check(manual(std::string(previewRow).replace(previewRow.find(".pkg"),4,".txt")).manual.empty());
    auto partial=std::string(previewRow).insert(previewRow.size()-2,R"(,{"name":"dementre-update.json"})");
    check(manual(partial).manual.empty()&&manual(partial).update.empty());
    auto complete=partial.insert(partial.size()-2,R"(,{"name":"dementre-update.sig"})");
    auto next=std::string(previewRow).replace(previewRow.find(".20"),3,".21");
    auto both=manual(next+",null,3,"+complete+","+previewRow);
    check(both.update=="v0.7.0-alpha.20"&&both.manual=="v0.7.0-alpha.21");
    auto large=list;
    large.insert(2,"\"id\":4294967297,\"body\":\""+std::string(158166,'x')+"\",");
    check(selectReleases(large,"beta","1.2.0-alpha.4").update=="v1.2.0-beta.3");
    bool invalidList=false;
    try{selectReleases(large.substr(0,1645),"beta","1.2.0-alpha.4");}
    catch(const std::runtime_error&){invalidList=true;}
    check(invalidList);
    platform::Edges e;
    check(e.pressed(4,true,0));check(!e.pressed(4,true,1010));check(!e.pressed(4,false,1200));check(e.pressed(4,true,1201));
    check(e.pressed(2,true,100));check(!e.pressed(2,true,480));check(e.pressed(2,true,490));
    check(folded("игры Ёж ABC")==U"ИГРЫ ЁЖ ABC");check(folded("\xD0")==U"?");
    namespace fs=std::filesystem;
    namespace io=platform::storage;
    auto root=fs::temp_directory_path()/("store-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    io::directory(root);
    check(io::capacityError(ENOSPC)&&io::capacityError(EDQUOT)&&!io::capacityError(EPERM));
    check(io::querySpace(root).available.has_value());
    check(io::displaySpace(root).available.has_value());
    const auto full=io::userPartitionSpace(0,400ULL<<30);
    check(full.available&&*full.available==0&&io::spaceLabel(full)=="Свободно на PS4  0 МиБ");
    check(io::spaceLabel(io::userPartitionSpace(25ULL<<29,400ULL<<30))=="Свободно на PS4  12,5 ГиБ");
    check(io::spaceLabel({25ULL<<29,0,"space-user-path",400ULL<<30,EPERM})=="Свободно на PS4  12,5 ГиБ");
    check(!io::userPartitionSpace(1,0).available&&!io::userPartitionSpace(UINT64_MAX,UINT64_MAX).available);
    check(!io::userPartitionSpace(401ULL<<30,400ULL<<30).available);
    check(!io::userPartitionSpace(0,400ULL<<20).available);
    check(io::spaceLabel({{},EPERM})=="Свободно  нет данных");
    check(io::spaceLabel({{},ENOENT,"space-module",0,EPERM,EACCES})=="Свободно  нет данных");
    check(io::spaceLabel({0,0,"space-user",400ULL<<30,EPERM,EACCES})=="Свободно на PS4  0 МиБ");
    auto missing=io::querySpace(root/"missing");
    check(!missing.available&&missing.code!=0&&std::string(missing.stage)=="space-stat");
    check(io::blockSpace(4096,1024,24,11).available==45056);
    check(io::blockSpace(4096,1024,24,0).available==0);
    for(auto invalid:{io::blockSpace(0,1,1,1),io::blockSpace(1,1,2,1),
                      io::blockSpace(1,2,1,2),io::blockSpace(1,2,1,-1),
                      io::blockSpace(4096,UINT64_MAX,0,0)})
        check(!invalid.available&&invalid.code!=0);
    {
        io::Writer first(root/"partial");
        check(first.write("abc",3)&&first.sync()&&first.close());
        io::Writer next(root/"partial",3);
        check(next.write("def",3)&&next.close());
        bool refused=false;
        try{io::Writer wrong(root/"partial",4);}catch(...){refused=true;}
        check(refused&&io::read(root/"partial",6)=="abcdef");
    }
    io::replace(root/"file","bytes");check(io::read(root/"file",5)=="bytes");
    fs::create_symlink(root/"file",root/"trap");
    bool blocked=false;
    try{io::read(root/"trap",5);}catch(...){blocked=true;}
    check(blocked);
    fs::create_symlink(root/"file",root/"file.writing");
    blocked=false;
    try{io::replace(root/"file","oops");}catch(...){blocked=true;}
    check(blocked&&io::read(root/"file",5)=="bytes");
    struct Entry { unsigned short d_reclen; unsigned char d_namlen; char d_name[10]; };
    auto decode=[](Entry entry,size_t bytes){
        const char* data=reinterpret_cast<const char*>(&entry);
        Entry result{};
        return io::nextEntry(data,bytes,result)&&bytes==0&&std::string(result.d_name)=="test";
    };
    constexpr unsigned short len=offsetof(Entry,d_name)+5;
    check(decode({len,4,"test"},len));
    check(!decode({len,4,"test"},len-1));
    check(!decode({0,4,"test"},len));
    check(!decode({len,4,"testx"},len));
    check(!decode({len,4,"te/t"},len));
    check(!decode({len,4,"te"},len));
    check(!decode({len,255,"test"},len));
    auto preview=root/"preview";
    io::directory(preview/"logs");
    io::copyNew(root/"file",preview/"logs"/"before",5);
    bool refused=false;
    try{io::copyNew(root/"file",preview/"logs"/"before",5);}catch(...){refused=true;}
    check(refused&&io::read(preview/"logs"/"before",5)=="bytes");
    auto mode=[](const fs::path& path){struct stat s{};check(::stat(path.c_str(),&s)==0);return s.st_mode&0777;};
    auto prior=mode(root/"file");
    fs::create_symlink(root/"file",preview/"symlink");
    fs::create_directory_symlink(root,preview/"escape");
    fs::create_hard_link(root/"file",preview/"alias");
    io::directory(root/"sibling");
    io::replace(root/"sibling/file","other");
    auto siblingMode=mode(root/"sibling/file");
    io::updatePreviewModes(preview);
    check(mode(root/"sibling/file")==siblingMode&&io::modeResult().verified==3);
    check(mode(preview)==0777&&mode(preview/"logs")==0777&&mode(preview/"logs"/"before")==0777);
    check(mode(root/"file")==prior&&io::modeResult().applied==3&&io::modeResult().skipped==3);
    check(io::modeResult().failed==0);
    io::updatePreviewModes(root);
    check(io::modeResult().failed==1&&mode(root/"file")==prior);
    check(std::string(io::modeResult().lastStage)=="mode-root");
    fs::rename(preview,root/"old");
    fs::create_directory_symlink(root/"sibling",preview);
    io::updatePreviewModes(preview);
    check(mode(root/"sibling/file")==siblingMode&&io::modeResult().verified==3);
    fs::remove_all(root);
}
