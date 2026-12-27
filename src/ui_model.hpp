#pragma once
#include "torrent_choice.hpp"
#include "store.hpp"
#include "waiting.hpp"
#include "diagnostics.hpp"
#include <array>
#include <optional>
#include <string_view>
namespace dementre {
enum class Tab {Home,Games,VR,Utilities,Search,Queue,Installed,Sources,Settings,Diagnostics};
constexpr std::array<const char*,10> sections={"Главная","Игры PS4","Игры PS VR","Утилиты","Поиск","Загрузки","Установлено","Источники","Настройки","Диагностика"};
enum class Input {Left,Right,Up,Down,Confirm,Secondary,Refresh,Back,PageUp,PageDown,Options,Touch,Previous,Next};
using Command=std::vector<std::string>;
struct Row {
 std::string title,subtitle,details,id,cover,digest,primaryUrl,sizeText;
 std::vector<TorrentChoice> choices;
 uint64_t size=0;
 Row(std::string t,std::string s="",std::string d="",std::string key="")
    :title(std::move(t)),subtitle(std::move(s)),details(std::move(d)),id(std::move(key)){}
};
struct Card : Row {
 static constexpr size_t linesPerPage=5;
 std::vector<std::string> heading,body;
 size_t page=0,choice=0;
 explicit Card(const Row& row);
 bool hasTorrent()const{return choice<choices.size()||!digest.empty();}
 bool magnet()const{return choice<choices.size()&&catalogMagnet(choices[choice].url);}
 bool directPkg()const{
    return !id.empty()&&!primaryUrl.empty()&&choice<choices.size()&&choices[choice].url==primaryUrl;
 }
 size_t pages()const{return body.empty()?1:1+(body.size()-1)/linesPerPage;}
};
struct UiModel {
 Tab tab=Tab::Home;
 std::size_t selected=0,key=0;
 bool busy=false,exit=false,keyboard=false,logs=false,latin=false,logActive=false;
 std::string status="Готово",firmware,query;
 std::string updateNotice;
 std::optional<Card> card;
 std::optional<PreviewOffer> preview;
 std::optional<size_t> cardJob()const;
 std::optional<uint64_t> queueRemaining(std::string_view active,uint64_t received)const;
 std::string exportId,repository,removeSource;
 bool holdSchedule=false;
 bool editingCrawl=false,editingRepo=false,confirmRestore=false;
 Snapshot data;
 WaitingList waiting;
 bool downloading=false,waitingChanged=false,advance=false,systemKeyboard=false;
 size_t queueSize()const{return data.jobs.size()+waiting.size();}
 void accepted(const std::string& id);
 void completed(const std::string& id,bool success);
 std::optional<Command> nextWaiting();
 std::vector<ReportRow> report;
 std::filesystem::path root;
 explicit UiModel(std::filesystem::path path,std::string fw):firmware(std::move(fw)),root(std::move(path)){}
 std::vector<Row> rows() const;
 std::optional<Command> input(Input input,const std::vector<Row>* visible=nullptr);
 std::optional<Command> scheduled(uint32_t now);
 std::optional<Command> scheduledUpdate(uint32_t now);
 void replace(Snapshot next);
 bool apply(ViewChanges changes);
 bool reuseUpdateCheck(const Command& args,uint32_t now);
 bool updateCooldown(uint32_t now);
 void resumeSchedule(){holdSchedule=false;interval=0;syncCursor=0;}
 uint32_t apiWait(uint32_t now) const;
 void finish(Result r,uint32_t now=0);
 std::string actions() const;
 std::string letter(size_t i)const;
 void open(Tab next);
 const char* vrTitle()const{
    return vrFilter==1?"PS VR   Нужен шлем":vrFilter==2?"PS VR   Шлем по желанию":"Игры PS VR   Все";
 }
private:
 unsigned vrFilter=0;
 std::array<size_t,10> focus{};
 bool packagesOnly=false;
 std::string checkedChannel,checkedMessage;
 uint32_t checkedAt=0;
 uint32_t limitedAt=0,waitSeconds=0,lastWait=0;
 std::string waitLabel,blockedStage;
 bool checkingCache=false;
 std::optional<uint32_t> nextUpdate;
 bool automaticRequest=false;
 unsigned interval=0;
 uint32_t due=0;
 size_t syncCursor=0;

 int filter=0,sort=0;
 bool compatible=false;
 std::string region,source;
 void changeFilter();
public:
 bool filters=false;
 std::optional<size_t> menu;
};
}
