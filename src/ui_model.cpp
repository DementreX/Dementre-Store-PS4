#include "ui_model.hpp"
#include <algorithm>
#include <utility>
namespace dementre {
std::vector<Row> UiModel::rows() const {
 std::vector<Row> out;
 switch(tab){
 case Tab::Catalog: for(auto& x:data.games)out.push_back({x.title,x.id+" | v"+x.version+" | FW "+x.firmware,x.kind+" | "+std::to_string(x.size)+" bytes"});break;
 case Tab::Discovered: for(auto& x:data.discovered)out.push_back({x.title,x.title_id+" | v"+x.version+" | FW "+x.firmware,"Metadata only | "+x.source});break;
 case Tab::Queue: for(auto& x:data.jobs)out.push_back({x.title,x.id+" | "+x.state,x.error.empty()?(x.state=="verified"?"Verified file; not installed":"Package queue"):x.error});break;
 case Tab::Sources: for(auto& x:data.sources)out.push_back({x.name,x.kind+" | "+(x.enabled?"enabled":"disabled"),x.error.empty()?x.location:x.error});break;
 case Tab::Settings:out={{"Import trusted catalog","catalog-inbox.json","Explicit import from store directory"},{"Import source list","sources-inbox.json","Explicit import of authorized metadata sources"},{"Recover interrupted jobs","Recovery","Check completed staging or mark failed"},{"Refresh local view","Local database","No network access"},{"Exit","Close Dementre Store","Wait for any active task first"},{"Import signed catalog","catalog-inbox.json + catalog-inbox.sig","Verify against local catalog-trust.pem"},{"Check app update","GitHub Releases","Verify signed PS4 update manifest"},{"Download app update","GitHub Releases","Stage verified package; no installation"},{"Toggle auto-check",std::filesystem::exists(root/"updates.disabled")?"Disabled":"Enabled","Requires update-trust.pem"},{"Toggle auto-download",std::filesystem::exists(root/"updates.auto-download")?"Enabled":"Disabled","Download verified app update on startup"}};break;
 }return out;
}
void UiModel::replace(Snapshot next){data=std::move(next);auto count=rows().size();selected=count?std::min(selected,count-1):0;}
void UiModel::finish(Result r){busy=false;status=(r.ok?"OK: ":"ERROR: ")+r.message;}
std::optional<std::vector<std::string>> UiModel::input(Input key){
 if(busy)return {};
 if(key==Input::Left||key==Input::Right){int k=static_cast<int>(tab);tab=static_cast<Tab>((k+(key==Input::Left?4:1))%5);selected=0;return {};}
 auto count=rows().size();if(key==Input::Up){if(selected) --selected;return {};}
 if(key==Input::Down){if(selected+1<count)++selected;return {};}
 if(key==Input::Back){if(tab!=Tab::Catalog){tab=Tab::Catalog;selected=0;}else exit=true;return {};}
 if(key==Input::Refresh){if(tab==Tab::Sources)return std::vector<std::string>{"source-sync"};return std::vector<std::string>{"@refresh"};}
 if(!count||selected>=count)return {};
 if(tab==Tab::Catalog&&key==Input::Confirm)return std::vector<std::string>{"enqueue",data.games[selected].id,firmware};
 if(tab==Tab::Queue){auto& j=data.jobs[selected];if(key==Input::Confirm&&(j.state=="queued"||j.state=="failed"))return std::vector<std::string>{"fetch",j.id};if(key==Input::Secondary&&(j.state=="queued"||j.state=="failed"||j.state=="verified"))return std::vector<std::string>{"remove",j.id};}
 if(tab==Tab::Sources){auto& x=data.sources[selected];if(key==Input::Confirm&&x.enabled)return std::vector<std::string>{"source-sync",x.name};if(key==Input::Secondary)return std::vector<std::string>{"source-enable",x.name,x.enabled?"0":"1"};}
 if(tab==Tab::Settings&&key==Input::Confirm){switch(selected){case 0:return std::vector<std::string>{"import",(root/"catalog-inbox.json").string()};case 1:return std::vector<std::string>{"source-import",(root/"sources-inbox.json").string()};case 2:return std::vector<std::string>{"recover"};case 3:return std::vector<std::string>{"@refresh"};case 4:exit=true;break;case 5:return std::vector<std::string>{"import-signed",(root/"catalog-inbox.json").string(),(root/"catalog-inbox.sig").string()};case 6:return std::vector<std::string>{"update-check",firmware};case 7:return std::vector<std::string>{"update-stage",firmware};case 8:return std::vector<std::string>{"update-toggle"};case 9:return std::vector<std::string>{"update-auto-download"};}}
 return {};
}
std::string UiModel::actions()const{
 if(busy)return "Working... Please do not close.";
 switch(tab){case Tab::Catalog:return "Cross: Queue package | Triangle: Refresh";case Tab::Discovered:return "Metadata only | Triangle: Refresh";case Tab::Queue:return "Cross: Fetch / retry | Square: Remove job | Triangle: Refresh";case Tab::Sources:return "Cross: Sync selected | Square: Toggle | Triangle: Sync all";case Tab::Settings:return "Cross: Select | Triangle: Refresh";}return "";
}
}
