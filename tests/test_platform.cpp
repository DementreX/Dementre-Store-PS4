#include "endpoints.hpp"
#include "updater.hpp"
#include "controller.hpp"
#include "platform.hpp"
#include "text.hpp"
#include <chrono>
#include <stdexcept>
using namespace dementre;
void check(bool v){if(!v)throw std::runtime_error("platform regression");}
int main(){
    using namespace platform::endpoints;
    check(allowed(repository)&&allowed(releases)&&allowed(index));
    for(auto invalid:{std::string(repository)+"-other",std::string(repository)+"/../other",
                      std::string(index)+"?more",std::string(releases)+"&page=2",
                      std::string("http://api.github.com/repos/DementreX/Dementre-Store-PS4"),
                      std::string(repository)+std::string(1,'\0')+"x"})
        check(!allowed(invalid));
    check(platform::NativeError("HTTP",-123).code==-123);
    std::string list=R"([{"tag_name":"v1.2.0-beta.3","draft":false,"prerelease":true,"assets":[{"name":"Dementre-Store-PS4.pkg"},{"name":"dementre-update.json"},{"name":"dementre-update.sig"}]},{"tag_name":"v1.2.0","draft":false,"prerelease":false,"assets":[]}])";
    check(candidate(list,"beta","1.2.0-alpha.4")=="v1.2.0-beta.3");
    check(candidate(list,"stable","0.1.1").empty());
    check(candidate(list,"alpha","0.1.1").empty());
    check(candidate(list,"beta","1.2.0").empty());
    platform::Edges e;
    check(e.pressed(4,true,0));check(!e.pressed(4,true,1010));check(!e.pressed(4,false,1200));check(e.pressed(4,true,1201));
    check(e.pressed(2,true,100));check(!e.pressed(2,true,480));check(e.pressed(2,true,490));
    check(folded("игры Ёж ABC")==U"ИГРЫ ЁЖ ABC");check(folded("\xD0")==U"?");
    namespace fs=std::filesystem;
    namespace io=platform::storage;
    auto root=fs::temp_directory_path()/("store-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    io::directory(root);
    io::replace(root/"file","bytes");check(io::read(root/"file",5)=="bytes");
    fs::create_symlink(root/"file",root/"trap");
    bool blocked=false;
    try{io::read(root/"trap",5);}catch(...){blocked=true;}
    check(blocked);
    fs::create_symlink(root/"file",root/"file.writing");
    blocked=false;
    try{io::replace(root/"file","oops");}catch(...){blocked=true;}
    check(blocked&&io::read(root/"file",5)=="bytes");
    fs::remove_all(root);
}
