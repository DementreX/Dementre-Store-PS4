#ifdef DEMENTRE_ORBIS
#include <fcntl.h>
#include <orbis/libkernel.h>
#ifndef DEMENTRE_BOOT_LOG
#define DEMENTRE_BOOT_LOG "/data/Dementre-boot.log"
#endif
#endif
#include "display.hpp"
#include "poster.hpp"
#include "screen.hpp"
#include "idle.hpp"
#include "access.hpp"
// Native SDL2 frontend with ScePad and an optional host smoke harness.
#include "ui_model.hpp"
#include "updater.hpp"
#include "platform.hpp"
#include "controller.hpp"
#include "keyboard.hpp"
#include "text.hpp"
#include <SDL.h>
#include <array>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cerrno>
#include "worker.hpp"
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <cctype>
using namespace dementre;
namespace {
using namespace dementre::display;
const char* retryReason(PeerIssue issue){
 switch(issue){
 case PeerIssue::Offline:return "Нет связи с сетью";
 case PeerIssue::Dns:return "Не удалось получить адреса DHT";
 case PeerIssue::Udp:return "Ошибка обмена UDP";
 case PeerIssue::Dht:return "DHT не ответил";
 case PeerIssue::Empty:return "DHT не нашёл пиров";
 case PeerIssue::Stalled:return "Нет прогресса от пиров";
 case PeerIssue::Exhausted:return "Пиры недоступны или нет нужной части";
 }
 return "Связь прервана";
}
const char* requestTitle(RequestPhase phase){
 switch(phase){
 case RequestPhase::Update:return "Проверка канала обновлений";
 case RequestPhase::Releases:return "Получение списка релизов GitHub";
 case RequestPhase::Retry:return "GitHub временно недоступен. Повтор запроса";
 case RequestPhase::Checksums:return "Сверка SHA-256 с GitHub";
 case RequestPhase::Manifest:return "Загрузка манифеста и подписи";
 case RequestPhase::Signature:return "Проверка подписи обновления";
 case RequestPhase::Package:return "Загрузка обновления";
 case RequestPhase::Packages:return "Проверка файлов PKG";
 case RequestPhase::Hash:return "Проверка PKG и SHA-256";
 case RequestPhase::Torrent:return "Поиск раздачи в локальной базе";
 case RequestPhase::Magnet:return "Magnet  Получение метаданных от пиров";
 case RequestPhase::Descriptor:return "Получение файла .torrent";
 case RequestPhase::Parsing:return "Проверка содержимого .torrent";
 case RequestPhase::Commit:return "Сохранение";
 case RequestPhase::QueueSave:return "Сохранение очереди";
 case RequestPhase::Preparing:return "Подготовка загрузки PKG";
 default:return "Выполняется запрос";
 }
}
void paragraph(SDL_Renderer* r,const std::vector<std::string>& lines,int y,size_t first,size_t count,int x=372){
 for(size_t i=0;i<count&&first+i<lines.size();++i)
    text(r,x,y+26*int(i),lines[first+i],2,826,191,213,236);
}
void draw(SDL_Renderer* r,const UiModel& m,const std::vector<Row>& rows,const Transfer& transfer,Poster& poster,
          const std::string& disk,const std::string& active,std::optional<bool> connected,bool padMissing){
 const bool peerJob=m.busy&&!active.empty()&&transfer.transport==Transport::Peer;
 const bool verifying=m.busy&&transfer.verifying.load();
 const auto retry=m.busy?transfer.retrySeconds.load():0u;
 SDL_SetRenderDrawColor(r,9,16,30,255);SDL_RenderClear(r);
 rect(r,0,0,1280,88,16,28,47);
 rect(r,46,23,42,42,90,232,204);
 text(r,59,34,"D",3,20,8,35,48);
 text(r,106,34,"DEMENTRE STORE",3,310);
 text(r,455,37,"Загрузки  "+std::to_string(m.queueSize()),2,275,126,207,234);
 text(r,922,37,DEMENTRE_VERSION,2,300,149,174,207);
 rect(r,42,106,268,470,14,26,44);
 for(size_t i=0;i<sections.size();++i){
    int y=114+int(i)*46;
    bool active=i==static_cast<size_t>(m.tab);
    bool focused=m.menu&&*m.menu==i;
    if(active)rect(r,46,y,260,40,24,66,85);
    if(focused)rect(r,46,y,260,40,90,232,204);
    if(active)rect(r,46,y,4,40,90,232,204);
    text(r,62,y+13,(i<9?"0":"")+std::to_string(i+1),2,28,focused?9:97,focused?49:151,focused?62:179);
    text(r,102,y+13,sections[i],2,201,focused?8:active?255:177,focused?30:active?255:195,focused?46:active?255:220);
 }
 auto title=m.filters?"Фильтры и сортировка":m.logs?"Журнал и экспорт":sections[static_cast<size_t>(m.tab)];
 if(m.tab==Tab::VR&&!m.filters&&!m.logs)title=m.vrTitle();
 text(r,338,119,title,3,720,230,240,255);
 if(m.preview){
    const auto& offer=*m.preview;
    rect(r,338,159,888,415,19,41,70);
    rect(r,338,159,5,415,90,232,204);
    text(r,369,187,offer.copy?"Копия текущей Alpha":"Ручная загрузка Alpha",3,827);
    text(r,369,235,offer.tag+"    "+std::to_string(offer.size/1048576)+","+
         std::to_string(offer.size*10/1048576%10)+" МиБ    GitHub Releases",2,827,128,222,211);
    if(offer.authenticated)text(r,369,280,"Подписи GitHub и Ed25519 проверены",2,827,90,232,204);
    else text(r,369,280,"У выпуска нет подписи обновления Ed25519",2,827,255,203,115);
    text(r,369,309,"SHA-256 проверяет целостность файла. Установка вручную",2,827,197,217,238);
    text(r,369,354,"SHA-256  "+offer.sha.substr(0,32),2,827,156,190,224);
    text(r,369,381,"         "+offer.sha.substr(32),2,827,156,190,224);
    text(r,369,429,"/data/pkg/Dementre-Store-PS4-"+offer.tag+".pkg",2,827);
    rect(r,367,480,828,59,90,232,204);
    text(r,387,502,"Квадрат  Сохранить PKG       Круг  Отмена",2,790,8,35,48);
 }else if(m.systemKeyboard){
    text(r,350,185,"Системная клавиатура PS4",2,820,128,222,211);
 }else if(m.keyboard){
    text(r,341,167,(m.editingRepo?m.repository:m.query)+"_",2,850);
    for(size_t i=0;i<50;++i){
        int x=340+(i%10)*88,y=207+(i/10)*68;
        bool active=m.key==i;
        rect(r,x,y,82,59,active?24:25,active?117:48,active?160:79);
        text(r,x+(i>=48?5:28),y+19,m.letter(i),i>=48?2:3,77);
    }
 }else if(m.card){
    const auto& card=*m.card;
    rect(r,338,160,888,414,19,41,70);
    if(card.heading.size()==1&&folded(card.heading.front()).size()<=45)
        text(r,372,193,card.heading.front(),3,820);
    else paragraph(r,card.heading,182,0,2);
    text(r,372,239,card.subtitle,2,820,128,222,211);
    rect(r,370,269,824,2,43,66,95);
    const bool hasPoster=!card.cover.empty();
    const int bodyLeft=hasPoster?578:372;
    if(hasPoster&&!poster.draw(r,card.cover))text(r,365,364,poster.loading()?"Загрузка…":"Нет обложки",2,190);
    paragraph(r,card.body,293,card.page*Card::linesPerPage,Card::linesPerPage,bodyLeft);
    if(card.pages()>1)
        text(r,bodyLeft,438,"Страница "+std::to_string(card.page+1)+" / "+std::to_string(card.pages()),2,600,128,222,211);
    if(!m.card->choices.empty()){
        const auto& choice=m.card->choices[m.card->choice];
        std::string prefix;
        if(m.card->choices.size()>1)
            prefix="L1/R1  "+std::to_string(m.card->choice+1)+"/"+std::to_string(m.card->choices.size())+"  ";
        text(r,372,483,prefix+choice.label,2,820,128,222,211);
    }
    bool available=!m.card->id.empty()||m.card->hasTorrent();
    rect(r,370,511,824,50,available?90:47,available?232:66,available?204:87);
    const char* label=!available?"Нет ссылки для загрузки":
        m.cardJob()?"Перейти к загрузке":
        m.downloading?"Добавить в очередь":
        m.card->directPkg()?"Скачать PKG по HTTPS":
        m.card->magnet()?"Скачать PKG через magnet":
        m.card->hasTorrent()?"Скачать PKG из раздачи":"Скачать";
    text(r,390,529,label,2,760,available?8:182,available?32:193,available?47:208);
 }else{
    if(m.tab==Tab::Queue&&!m.logs&&!rows.empty()){
        auto remaining=m.queueRemaining(m.busy&&transfer.total?std::string_view(active):std::string_view{},
                                        transfer.bytes.load());
        if(remaining){
            const auto mib=(*remaining>>20)+bool(*remaining%1048576);
            text(r,662,122,"Осталось скачать  "+std::to_string(mib)+" МиБ",2,372,128,222,211);
        }
    }
    const bool pages=!m.filters&&(m.tab==Tab::Games||m.tab==Tab::VR||m.tab==Tab::Utilities||m.tab==Tab::Search);
    if(pages&&rows.size()>7)text(r,722,122,"Стр. "+std::to_string(m.selected/7+1)+" / "+
        std::to_string((rows.size()+6)/7),2,304,128,222,211);
    if(!rows.empty())text(r,1050,122,std::to_string(m.selected+1)+" / "+std::to_string(rows.size()),2,172,152,188,225);
    if(rows.empty())text(r,346,180,"Записей пока нет",2,820);
    size_t first=rows.size()>7?std::min(rows.size()-7,m.selected>3?m.selected-3:0):0;
    if(pages)first=(m.selected/7)*7;
    if(rows.size()>7){
        rect(r,1220,160,6,374,27,45,68);
        int height=std::max(16,int(374*7/rows.size()));
        rect(r,1220,160+int(std::min(first,rows.size()-7)*(374-height)/(rows.size()-7)),6,height,90,232,204);
    }
    for(size_t i=first;i<rows.size()&&i<first+7;++i){
        int y=160+int(i-first)*54;
        bool sel=i==m.selected&&!m.menu;
        rect(r,338,y,870,50,sel?90:19,sel?232:34,sel?204:56);
        const auto& row=rows[i];
        text(r,358,y+(row.subtitle.empty()?18:7),row.title,2,805,sel?7:229,sel?32:238,sel?47:249);
        int subtitleWidth=805;
        if(!row.sizeText.empty()){
            // Right-align in bitmap cells. Keep the title and focus arrow clear.
            int width=0;
            std::string_view rest=row.sizeText;
            while(!rest.empty()){nextCodepoint(rest);width+=12;}
            text(r,1163-width,y+29,row.sizeText,2,width,sel?10:128,sel?64:222,sel?76:211);
            subtitleWidth-=width+24;
        }
        if(verifying&&m.tab==Tab::Queue&&row.id==active){
            text(r,358,y+29,"Проверка PKG  "+std::to_string(transfer.checkedBytes.load()>>20)+" МиБ",2,
                 subtitleWidth,sel?23:255,sel?69:216,sel?81:139);
        }else if(peerJob&&m.tab==Tab::Queue&&row.id==active){
            std::string label=retry?"Повтор через "+std::to_string(retry)+" с":"Загрузка";
            label+="  BitTorrent  Сохранено "+std::to_string(transfer.bytes.load()>>20)+" МиБ";
            text(r,358,y+29,label,2,subtitleWidth,sel?23:255,sel?69:216,sel?81:139);
        }else text(r,358,y+29,row.subtitle,2,subtitleWidth,sel?23:144,sel?69:176,sel?81:209);
        if(sel){
            for(int j=0;j<7;++j)rect(r,1177+2*j,y+11+2*j,4,28-4*j,10,64,76);
        }
    }
    if(m.selected<rows.size()){
        std::string_view details=rows[m.selected].details;
        if(verifying&&m.tab==Tab::Queue&&rows[m.selected].id==active)
            details="Проверка частей файла. Крест - приостановить";
        else if(peerJob&&m.tab==Tab::Queue&&rows[m.selected].id==active)
            details=retry?retryReason(transfer.retryIssue.load()):"Крест - приостановить загрузку";
        auto rest=details;
        for(int i=0;i<71&&!rest.empty();++i)nextCodepoint(rest);
        if(rest.empty())text(r,338,553,details,2,881,176,208,239);
        else text(r,338,553,std::string(details.substr(0,details.size()-rest.size()))+"…",2,881,176,208,239);
    }
 }
 rect(r,0,591,1280,129,14,26,44);
 rect(r,45,589,1182,2,43,66,95);
 const auto total=transfer.total.load();
 const auto request=transfer.request.load();
 const bool loading=m.busy&&total&&(request==RequestPhase::Idle||request==RequestPhase::Package);
 const auto completed=verifying?transfer.checkedBytes.load():transfer.bytes.load();
 if(loading||(m.busy&&request==RequestPhase::Packages&&verifying&&total))rect(r,45,586,int(1182.0*std::min(completed,total)/total),5,77,222,204);
 else if(m.busy&&request!=RequestPhase::Idle){
    const int tick=(SDL_GetTicks()/2)%2000;
    rect(r,45,583,1182,10,43,66,95);
    rect(r,45+(tick<1000?tick:2000-tick),583,182,10,77,222,204);
 }
 const bool canStop=m.busy&&canStopSync(transfer.sync)&&!m.keyboard;
 const bool cancelRequest=m.busy&&canCancel(request)&&!m.keyboard;
 text(r,50,609,padMissing?"Контроллер отключён. Нажмите PS и выберите свой профиль":
      cancelRequest?"Треугольник - отменить запрос   Круг - назад":
      canStop?"Треугольник - остановить синхронизацию   Круг - назад":
      loading&&!m.menu&&!m.card&&m.tab==Tab::Queue&&m.selected<m.data.jobs.size()&&
          m.data.jobs[m.selected].id==active?"Крест - пауза   Квадрат - отменить загрузку":m.actions(),2,1180,151,192,238);
 const auto phase=transfer.sync.load();
 if(m.busy&&phase!=SyncPhase::Idle){
    std::string label="Синхронизация  ";
    const unsigned sources=transfer.sourceCount.load();
    if(sources)label+="Источник "+std::to_string(transfer.sourceIndex.load())+"/"+std::to_string(sources)+"  ";
    const unsigned count=transfer.recordCount.load();
    rect(r,45,583,1182,10,43,66,95);
    if(phase==SyncPhase::Write&&count){
        const unsigned done=std::min(count,transfer.records.load());
        rect(r,45,583,int(1182.0*done/count),10,77,222,204);
        label+="Запись карточек  "+std::to_string(done)+"/"+std::to_string(count)+"  "+std::to_string(100ull*done/count)+"%";
    }else{
        int step=(SDL_GetTicks()/2)%2000;
        rect(r,45+(step<1000?step:2000-step),583,182,10,77,222,204);
        label+=phase==SyncPhase::Refresh?"Обновление списка":phase==SyncPhase::Parse?"Разбор каталога":
               phase==SyncPhase::Write?"Сохранение базы":"Получение данных";
    }
    if(phase==SyncPhase::Source&&transfer.requests)label+="  Запрос "+std::to_string(transfer.requests.load());
    if(transfer.cancel)label="Останавливаем синхронизацию...";
    text(r,50,641,label,2,1180,128,222,211);
 }else if(retry){
    const std::string label=transfer.pause?"Автоповтор остановлен. Сохранение...":
        transfer.cancel?"Отмена загрузки...":
        std::string(retryReason(transfer.retryIssue.load()))+". Повтор через "+std::to_string(retry)+" с";
    text(r,50,641,label,2,1180,243,216,139);
 }else text(r,50,641,m.status,2,1180,243,216,139);
 std::string link="Неизвестно";
 if(connected)link=*connected?"Есть связь":"Нет связи";
 text(r,50,675,"FW "+(m.firmware.empty()?"?":m.firmware)+"   "+disk+"   Сеть  "+link+"   Журнал  "+(m.logActive?"Вкл":"Недоступен"),2,1180,144,167,197);
 SDL_RenderPresent(r);
}
// One publication per command. The worker never touches the UI model and
// never waits for the renderer. The next command starts only after get().
struct QueueNotice {
    std::string id;
    std::vector<Job> jobs;
    std::atomic<bool> ready{false};
    void post(const std::string& key,const std::vector<Job>& rows){
        id=key;jobs=rows;
        ready.store(true,std::memory_order_release);
    }
};
struct Work{Result result;ViewChanges changes;std::vector<ReportRow> tests;};
Work perform(const std::filesystem::path& root,const Command& args,Device device,Transfer* transfer,
             std::atomic<const char*>* probe,Log* log,QueueNotice& notice){
 Work w;
 try {
    if(args[0]=="diagnostics"){
        // Each displayed name is a string literal, valid across frames.
        w.tests=diagnose(root,args.at(1),device,[probe](const char* name){probe->store(name);},log);
        int passed=0,failed=0;
        for(const auto& row:w.tests){
            passed+=row.status=="PASS";
            failed+=row.status=="FAIL";
        }
        w.result={failed==0,"Пройдено "+std::to_string(passed)+"  Ошибок "+std::to_string(failed)+
            "  Без проверки "+std::to_string(w.tests.size()-passed-failed)+". Отчёт сохранён"};
        return w;
    }
    w.result=args[0]=="@refresh"?Result{true,"Данные обновлены"}:command(root,args,transfer,&w.changes,
        [&](const std::string& id,const std::vector<Job>& jobs){notice.post(id,jobs);});
    if(!w.result.ok&&transfer->cancel&&transfer->request!=RequestPhase::Idle)
        w.result={true,"Запрос отменён"};
    if(!w.result.ok)log->error(w.result.message);
    log->event("command-result",w.result.ok?0:-1);
    if(transfer->sync!=SyncPhase::Idle){
        transfer->sync=SyncPhase::Refresh;
        if(!w.result.ok&&transfer->cancel&&
           (w.result.message=="Синхронизация отменена"||w.result.message=="Запрос отменён"))
            w.result={true,"Синхронизация отменена"};
        else if(w.result.ok&&w.result.message=="Completed")w.result.message="Синхронизация завершена";
        else if(w.result.message=="One or more tasks failed; see queue or sources")
            w.result.message="Не все источники обновлены";
    }
    if(args[0]=="@refresh"||(args[0]=="restore-db"&&w.result.ok))
        w.changes.catalog=snapshot(root,transfer);
    if(auto& data=w.changes.catalog){
        log->event("snapshot");
        log->event("cards",int(data->discovered.size()));
        log->event("queue-size",int(data->jobs.size()));
        log->detail("sources",int(data->sources.size()));
        if(data->spaceKnown)log->detail("free-mib",int(data->available>>20));
    }else{
        log->event("catalog-kept");
        if(w.changes.jobs)log->event("queue-size",int(w.changes.jobs->size()));
        if(w.changes.sources)log->event("sources",int(w.changes.sources->size()));
    }
 }catch(const std::exception& e){log->error(e.what());w.result={false,e.what()};}
 return w;
}
struct Sdl {
 SDL_Window* win=nullptr;
 SDL_Renderer* r=nullptr;
 SDL_GameController* pad=nullptr;
 void releasePad(){
    if(!pad)return;
    SDL_GameControllerClose(pad);
    pad=nullptr;
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
 }
 void findPad(){
    if(SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)!=0)return;
    for(int i=0;i<SDL_NumJoysticks();++i){
        if(!SDL_IsGameController(i))continue;
        pad=SDL_GameControllerOpen(i);
        if(pad)return;
    }
    // Drop the joystick driver before the next native acquisition attempt.
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
 }
 ~Sdl(){releasePad();if(r)SDL_DestroyRenderer(r);if(win)SDL_DestroyWindow(win);SDL_Quit();}
};
}
// Independent of SQLite, the session logger, string allocations and folder creation.
template<size_t N> static void bootMark(const char (&line)[N]) noexcept {
#ifdef DEMENTRE_ORBIS
    int fd=sceKernelOpen(DEMENTRE_BOOT_LOG,O_WRONLY|O_APPEND|O_CREAT|O_NOFOLLOW,0777);
    if(fd<0)return;
    sceKernelWrite(fd,line,N-1);
    sceKernelFsync(fd);
    sceKernelClose(fd);
#else
    (void)line;
#endif
}
int main(int argc,char** argv){try{
 bootMark("start " DEMENTRE_VERSION "\n");
 bootMark("build " DEMENTRE_GIT_SHA "\n");
#ifdef DEMENTRE_ORBIS
 (void)argc;(void)argv;
 constexpr bool smoke=false;
 std::filesystem::path root="/data/DementreStore/preview";
 platform::storage::directory(root.parent_path());
#else
 bool smoke=argc>2&&std::string(argv[2])=="--smoke";
 std::filesystem::path root=argc>1?argv[1]:"./store";
#endif
 platform::storage::directory(root);
 bootMark("session\n");
 Log log(root);log.event("open");
 bootMark("video-pad\n");
 log.event("video");
 platform::Controller native;Sdl s;platform::Buttons keysDown{};
 bool nativeActive=native.read(keysDown,0);
 log.event("pad",native.error);
 bootMark("sdl-init\n");
 if(SDL_Init(SDL_INIT_VIDEO)!=0)throw std::runtime_error(SDL_GetError());
 Screen screen;
#ifdef DEMENTRE_ORBIS
 constexpr bool fullscreen=true;
#else
 constexpr bool fullscreen=false;
#endif
 bootMark("window\n");
 s.win=openScreen("Dementre Store",screen,fullscreen);
 if(!s.win)throw std::runtime_error(SDL_GetError());
 bootMark("renderer\n");
 s.r=SDL_CreateRenderer(s.win,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);
 if(!s.r)s.r=SDL_CreateRenderer(s.win,-1,SDL_RENDERER_SOFTWARE);
 if(!s.r||!fitScreen(s.r,screen))throw std::runtime_error(SDL_GetError());
 log.event("display-width",screen.width);log.event("display-height",screen.height);
 log.event("render-width",screen.renderWidth);log.event("render-height",screen.renderHeight);
 bootMark("splash\n");
 SDL_SetRenderDrawColor(s.r,9,16,30,255);
 SDL_RenderClear(s.r);
 display::text(s.r,470,300,"DEMENTRE STORE",4,450);
 display::text(s.r,470,380,"Открываем каталог...",2,450,90,232,204);
 SDL_RenderPresent(s.r);
 bootMark("modes\n");
#ifdef DEMENTRE_ORBIS
 log.event("mode-start");
 platform::storage::updatePreviewModes(root);
 auto modes=platform::storage::modeResult();
 log.event("mode-applied",modes.applied);
 log.event("mode-verified",modes.verified);
 log.event("mode-unconfirmed",modes.unconfirmed);
 log.event("mode-skipped",modes.skipped);
 log.event("mode-errors",modes.failed);
 if(modes.lastError){log.event("mode-code",modes.lastError);log.event(modes.lastStage,modes.lastError);}
#endif
 bootMark("system\n");
 UiModel m(root,platform::systemInfo().firmware);
 m.logActive=log.active();
#ifdef DEMENTRE_ORBIS
 bootMark("bootstrap\n");
 log.event("bootstrap");
 Transfer startup;startup.log=&log;
 auto initial=bootstrap(root,"/app0",&startup);
 log.event("bootstrap",initial.ok?0:-1);
 if(!initial.ok)log.error(initial.message);
 m.status=initial.message;
#endif
 bootMark("snapshot\n");
 log.event("db");
 try {m.replace(snapshot(root));}catch(const std::exception& e){m.status=e.what();log.error(e.what());log.event("failure",-1);}
 log.setLevel(m.data.prefs.logLevel);
 try{
    auto keys=readWaiting(root);
    m.waiting=restoreWaiting(keys,m.data);
    log.event("waiting-load",int(m.waiting.size()));
    if(keys.size()!=m.waiting.size())log.event("waiting-skipped",int(keys.size()-m.waiting.size()));
 }catch(const std::exception& e){m.status=e.what();log.error(e.what());}
 log.event("cards",int(m.data.discovered.size()));
 log.event("queue-size",int(m.data.jobs.size()));
 log.event("sources",int(m.data.sources.size()));
 Poster poster;
 Transfer transfer;transfer.log=&log;std::string active;
 Uint32 started=0,lastSample=0,lastProgress=0;
 std::optional<Transfer::Display> lastTransfer;
 int operation=0;
 bool posterPending=false;
 std::atomic<const char*> probe{nullptr};
 QueueNotice notice;
 platform::Keyboard ime;
 platform::Worker<int> listWriter;
 bool automaticDownload=false;
 platform::Worker<Work> work;platform::Edges edges;Uint32 next_scan=0;bool close_requested=false;unsigned frames=0;
 bool hadPad=nativeActive,awaitPadInput=false;
 unsigned padReturns=0,padInputs=0;
 int lastPadError=native.error;
 platform::Worker<platform::storage::SpaceInfo> diskProbe;
 std::string disk=m.data.spaceKnown?platform::storage::spaceLabel({m.data.available,0}):"Диск  проверка";
 // No periodic probe on a static screen. Refresh only after a relevant
 // operation or an explicit diagnostic, and never spin on a denied path.
 std::optional<Uint32> nextDisk=SDL_GetTicks()+2000;
 bool spaceBlocked=false,resumesSchedule=false;
 std::optional<bool> connected;
 Uint32 nextLink=SDL_GetTicks();
 IdleClock idle(nextLink);
 unsigned draws=0;
 bool repaint=true,updateOperation=false;
 Uint32 lastDraw=0;
 auto start=[&](const Command& args,bool automatic=false){
    if(m.busy)return;
    try{
        automaticDownload=automatic;
        m.downloading=args[0]=="fetch";
        started=lastSample=SDL_GetTicks();
        lastProgress=started-250;
        lastTransfer.reset();
        repaint=true;
        resumesSchedule=args[0]=="catalog-sync"||(args[0]=="settings"&&args.size()>1&&
                          (args[1]=="sync_minutes"||args[1]=="defaults"));
        log.event("op",++operation);
        log.event(args.front());
        if(m.reuseUpdateCheck(args,started)){
            auto wait=m.apiWait(started);
            log.event(wait?"api-wait":"update-recent",int(wait));log.event("finish",wait?-1:0);return;
        }
        if(args.front()=="settings"&&args.size()==2)log.event(args[1]);
        if(args.front()=="diagnostics"&&args.size()==2)log.requested(args[1]);
        if(args.front()=="export"){
            log.exportTo("/mnt/usb0");log.event("usb-export");m.status="Экспорт завершён";return;
        }
        transfer.reset();active=args[0]=="fetch"?args.at(1):"";
        updateOperation=args[0]=="update-check"||args[0]=="update-stage"||args[0]=="update-auto-stage"||
                        args[0]=="update-export"||args[0]=="preview-save";
        if((updateOperation&&args[0]!="update-export")||args[0].rfind("preview-",0)==0)
            transfer.request=RequestPhase::Update;
        if(args[0]=="torrent-pkg"||args[0]=="torrent-file")transfer.request=RequestPhase::Torrent;
        if(args[0]=="catalog-sync"||args[0]=="catalog-auto")transfer.sync=SyncPhase::Index;
        if(args[0]=="source-sync")transfer.sync=SyncPhase::Source;
        m.busy=true;m.status="Выполняется запрос";
        probe=nullptr;
        Device device{nativeActive,s.pad!=nullptr,true,native.error,screen.width,screen.height,screen.renderWidth,screen.renderHeight};
        device.padReturns=padReturns;
        device.padInputs=padInputs;
        device.imeOpened=ime.opened;device.imeAccepted=ime.accepted;device.imeError=ime.error;
        work.start([root=m.root,args,device,&transfer,&probe,&log,&notice](bool sce,int code) mutable {
            log.event(sce?"worker-sce":"worker-fallback",code);
            device.nativeWorker=sce;
            device.workerError=code;
            return perform(root,args,device,&transfer,&probe,&log,notice);
        });
    }catch(const std::exception& e){m.finish({false,e.what()});log.error(e.what());log.event("failure",-1);}
 };
#ifdef DEMENTRE_ORBIS
 if(initial.ok){bootMark("recover\n");start({"recover"});}
#endif
 bool scheduling=false;
 const Uint32 autoAfter=SDL_GetTicks()+30000;
 bootMark("rows\n");
 const std::array<SDL_Scancode,14> keys={SDL_SCANCODE_LEFT,SDL_SCANCODE_RIGHT,SDL_SCANCODE_UP,SDL_SCANCODE_DOWN,SDL_SCANCODE_RETURN,SDL_SCANCODE_X,SDL_SCANCODE_R,SDL_SCANCODE_ESCAPE,SDL_SCANCODE_PAGEUP,SDL_SCANCODE_PAGEDOWN,SDL_SCANCODE_F1,SDL_SCANCODE_F2,SDL_SCANCODE_Q,SDL_SCANCODE_E};
 const std::array<SDL_GameControllerButton,8> buttons={SDL_CONTROLLER_BUTTON_DPAD_LEFT,SDL_CONTROLLER_BUTTON_DPAD_RIGHT,SDL_CONTROLLER_BUTTON_DPAD_UP,SDL_CONTROLLER_BUTTON_DPAD_DOWN,SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_X,SDL_CONTROLLER_BUTTON_Y,SDL_CONTROLLER_BUTTON_B};
 auto visibleRows=m.rows();
 bool dirty=false;
 while(!m.exit){
  SDL_PumpEvents();
  if(SDL_HasEvent(SDL_QUIT))close_requested=true;
  const bool foreground=SDL_HasEvent(SDL_APP_DIDENTERFOREGROUND);
  if(SDL_HasEvent(SDL_WINDOWEVENT)||SDL_HasEvent(SDL_RENDER_TARGETS_RESET)||
     SDL_HasEvent(SDL_RENDER_DEVICE_RESET)||foreground)repaint=true;
  SDL_FlushEvents(SDL_FIRSTEVENT,SDL_LASTEVENT);
  const bool wasAttached=nativeActive||s.pad;
  const bool detached=s.pad&&!SDL_GameControllerGetAttached(s.pad);
  if(detached)s.releasePad();
  if(detached||foreground)native.wake();
  platform::Buttons input{};
  auto now=SDL_GetTicks();
  if(m.busy)idle.active(now);
  if(m.updateCooldown(now))repaint=true;
  nativeActive=!s.pad&&native.read(input,now);
  if(!s.pad&&native.fallbackAllowed()&&SDL_TICKS_PASSED(now,next_scan)){
      next_scan=now+2000;
      s.findPad();
      if(s.pad)log.event("pad-sdl");
  }
  const bool attached=nativeActive||s.pad;
  const bool changed=attached!=wasAttached||detached;
  if(native.error!=lastPadError){
      lastPadError=native.error;
      if(lastPadError)log.event("pad-error",lastPadError);
  }
  if(changed||!frames){
      repaint=true;
      idle.active(now);
      if(!attached){
          log.event("disconnect",native.error);
          awaitPadInput=false;
      }else{
          log.event("pad",native.error);
          if(nativeActive&&native.borrowed())log.event("pad-shared");
          if(hadPad&&changed){
              log.event("pad-return",int(++padReturns));
              awaitPadInput=true;
          }
          hadPad=true;
      }
  }
  const bool resetInput=changed||foreground||!frames;
  ++frames;
  // Sample completion first. A fast error must not leave a late publication
  // that could overwrite the final state on the following frame.
  const bool finished=work.ready();
  const bool queueFrame=notice.ready.exchange(false,std::memory_order_acquire);
  if(queueFrame){
    active=std::move(notice.id);
    m.data.jobs=std::move(notice.jobs);
    m.downloading=true;
    m.accepted(active);
    if(!automaticDownload)m.open(Tab::Queue);
    if(m.tab==Tab::Queue&&!m.menu)
        for(size_t i=0;i<m.data.jobs.size();++i)if(m.data.jobs[i].id==active)m.selected=i;
    m.status="Подготовка загрузки PKG";
    dirty=true;
  }
  if(finished){
    repaint=true;
    try{
        auto w=work.get();
        if(!spaceBlocked&&(transfer.total||w.changes.catalog||w.changes.jobs))nextDisk=now+1000;
        if(m.holdSchedule&&resumesSchedule&&w.result.ok&&!transfer.cancel){
            m.resumeSchedule();
            log.event("auto-resume");
            dirty=true;
        }
        dirty=m.apply(std::move(w.changes))||dirty;
        log.setLevel(m.data.prefs.logLevel);
        if(!w.tests.empty()){
            for(const auto& row:w.tests)if(row.id=="space"&&row.status=="PASS"){
                disk=row.detail;spaceBlocked=false;
            }
            dirty=true;
            m.report=std::move(w.tests);
            if(m.tab==Tab::Diagnostics&&!m.logs)m.selected=m.rows().size()-m.report.size();
        }
        if(w.result.ok&&w.result.message=="Completed"&&!active.empty()&&transfer.pause)w.result.message="Загрузка остановлена";
        if(transfer.transport!=Transport::None)
            log.event(transfer.transport==Transport::Peer?"fetch-peer":transfer.transport==Transport::Orbis?"fetch-sce":"fetch-curl",w.result.ok?0:-1);
        log.event("elapsed-ms",int(SDL_GetTicks()-started));
        if(transfer.total)log.event("transfer-mib",int(transfer.bytes.load()>>20));
        if(updateOperation&&w.result.ok&&!w.result.preview&&!transfer.cancel){
            m.updateNotice=w.result.message;
            if(m.tab==Tab::Settings||m.tab==Tab::Home)dirty=true;
        }
        m.completed(active,w.result.ok&&w.result.message=="Completed"&&!transfer.pause&&!transfer.cancel);
        log.event("finish",w.result.ok?0:-1);m.finish(std::move(w.result),SDL_GetTicks());
    }catch(const std::exception& e){m.finish({false,e.what()});log.error(e.what());log.event("failure",-1);}
  }
  if(listWriter.ready()){
    try{log.event("waiting-saved",listWriter.get());}
    catch(const std::exception& e){
        log.event("waiting-save-error",-1);log.error(e.what());
        m.status="Не удалось сохранить очередь на диск";repaint=true;
    }
  }
  if(m.waitingChanged&&!listWriter.valid()){
    m.waitingChanged=false;
    try{
        listWriter.start([root,entries=m.waiting](bool,int){
            writeWaiting(root,entries);
            return int(entries.size());
        });
    }catch(const std::exception& e){
        log.error(e.what());m.status="Не удалось записать очередь";repaint=true;
    }
  }
  if(!close_requested&&!smoke){
    if(auto next=m.nextWaiting()){
        log.event("waiting-next",int(m.waiting.size()));
        start(*next,true);
    }
  }
  if(close_requested&&m.busy){
    if(!active.empty()||transfer.request==RequestPhase::QueueSave)transfer.pause=true;
    else if(canStopSync(transfer.sync)||canCancel(transfer.request))transfer.cancel=true;
  }
  if(close_requested&&!m.busy)break;
  if(diskProbe.ready()){
    repaint=true;
    try{
        auto info=diskProbe.get();
        disk=platform::storage::spaceLabel(info);
        spaceBlocked=!info.available&&info.pathCode==EPERM;
        if(spaceBlocked){nextDisk.reset();log.event("space-idle-stop");}
    }catch(...){disk="Диск  ошибка";log.event("space-data",-1);}
  }
  if(!close_requested&&!smoke&&!m.busy&&!diskProbe.valid()&&nextDisk&&SDL_TICKS_PASSED(now,*nextDisk)){
    nextDisk.reset();
    try{
        diskProbe.start([root,&log](bool,int){
            auto info=platform::storage::displaySpace(root);
            // Detailed logging can require several fsyncs. Keep it off the renderer.
            if(info.pathCode)log.event("space-path-code",info.pathCode);
            if(info.userPathCode)log.event("space-user-code",info.userPathCode);
            for(const auto& item:info.attempts)log.event(item.stage,item.code);
            log.event(info.stage,info.code);
            if(info.available){
                log.event("free-mib",int(*info.available>>20));
                log.event("space-total-mib",int(info.total>>20));
            }
            return info;
        });
    }catch(...){disk="Диск  ошибка";log.event("space-data",-1);}
  }
  if(!scheduling&&SDL_TICKS_PASSED(now,autoAfter))scheduling=true;
  if(!close_requested&&!smoke&&!m.preview&&scheduling){
    if(auto update=m.scheduledUpdate(now)){log.event("update-scheduled");start(*update);}
    else if(auto scheduled=m.scheduled(now)){log.event("auto");start(*scheduled);}
  }
  if(m.busy){
    if(const char* name=probe.exchange(nullptr))m.status=std::string("Проверка  ")+name;
  }
  const auto request=transfer.request.load();
  const auto transferSize=transfer.total.load();
  const bool showingTransfer=m.busy&&transferSize&&(request==RequestPhase::Idle||(request==RequestPhase::Package&&!transfer.cancel));
  if(m.busy&&request!=RequestPhase::Idle&&!showingTransfer){
    const Uint32 elapsed=SDL_GetTicks()-started;
    m.status=std::string(transfer.cancel?"Ожидание отмены":requestTitle(request))+"  "+std::to_string(elapsed/1000)+" с";
    if(request==RequestPhase::Packages&&transfer.verifying&&transferSize)
        m.status+="  "+std::to_string(int(100.0*std::min(transferSize,transfer.checkedBytes.load())/transferSize))+"%";
    if(SDL_TICKS_PASSED(now,lastSample+10000)){
        lastSample=now;
        log.event("ui-wait",int(elapsed/1000));
        if(transfer.total)log.event("transfer-mib",int(transfer.bytes.load()>>20));
    }
  }
  // Keep the 16 ms input poll. Sample counters and format transfer labels
  // independently so a static peer wait does not continually allocate text.
  if(!showingTransfer)lastTransfer.reset();
  if(showingTransfer&&(queueFrame||repaint||now-lastProgress>=250)){
    lastProgress=now;
    if(close_requested)transfer.pause=true;
    const auto latest=transfer.display();
    auto b=transfer.bytes.load(),speed=transfer.speed.load();
    if(now-lastSample>=10000){
        lastSample=now;
        log.event("transfer-mib",int(b>>20));log.event("speed-kib",int(speed>>10));
        if(transfer.transport==Transport::Peer){
            log.event("transfer-part-kib",int(transfer.pieceKiB.load()));
            log.event("transfer-draws",int(draws));
            log.event("transfer-sdl",SDL_GetNumAllocations());
        }
    }
    if(!lastTransfer||latest!=*lastTransfer||queueFrame||repaint){
      lastTransfer=latest;
      repaint=true;
      auto total=transferSize,peers=transfer.peers.load();
      if(transfer.cancel)m.status="Отмена загрузки...";
      else if(transfer.pause)m.status="Пауза. Сохранение загрузки...";
      else if(transfer.verifying){
        auto checked=std::min(transfer.checkedBytes.load(),total);
        m.status="Проверка PKG  "+std::to_string(int(100.0*checked/total))+"%  "+
                 std::to_string(checked>>20)+"/"+std::to_string(total>>20)+" МиБ";
      }else{
        auto backend=transfer.transport==Transport::Peer?"BitTorrent ":transfer.transport==Transport::Orbis?"SceHttp ":transfer.transport==Transport::Curl?"libcurl ":"";
        m.status=backend+(request==RequestPhase::Package?std::string("Обновление"):
           transfer.transport==Transport::Peer?std::string(peers?"передача":"поиск пиров"):active)+" "+std::to_string(int(100.0*b/total))+"%  "+
           std::to_string(b/1048576)+"/"+std::to_string(total/1048576)+" МиБ  "+std::to_string(speed/1024)+" КиБ/с";
        if(speed&&b<total)m.status+="  Осталось "+std::to_string((total-b+speed-1)/speed)+" с";
        if(transfer.transport==Transport::Peer&&transfer.peerCount){
            if(!peers)m.status="BitTorrent  Подключение к пиру "+std::to_string(transfer.peerAttempt.load())+
                "/"+std::to_string(transfer.peerCount.load())+"   Сохранено "+std::to_string(b>>20)+" МиБ";
            else if(transfer.peerStage==PeerStage::Waiting)
                m.status="BitTorrent  Ожидание разрешения пира на передачу";
            else if(transfer.peerStage==PeerStage::Requested)
                m.status="BitTorrent  Ожидание первого блока от пира";
            else if(auto partial=transfer.pieceKiB.load())
                m.status+="  В части "+std::to_string(partial)+" КиБ";
            else if(!speed)m.status="BitTorrent  Пир подключён. Ожидание данных   Сохранено "+std::to_string(b>>20)+" МиБ";
        }else if(peers)m.status+="  Пиров "+std::to_string(peers)+"  Отдача "+std::to_string(transfer.upload.load()/1024)+" КиБ/с";
      }
    }
  }
  if(!nativeActive&&s.pad){
    auto axis=[&](auto key){return SDL_GameControllerGetAxis(s.pad,key);};
    auto button=[&](auto key){return SDL_GameControllerGetButton(s.pad,key)!=0;};
    input[12]=button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    input[0]=axis(SDL_CONTROLLER_AXIS_LEFTX)<-18000;
    input[13]=button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    input[1]=axis(SDL_CONTROLLER_AXIS_LEFTX)>18000;
    input[2]=axis(SDL_CONTROLLER_AXIS_LEFTY)<-18000;
    input[3]=axis(SDL_CONTROLLER_AXIS_LEFTY)>18000;
    input[8]=axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT)>16000;
    input[9]=axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT)>16000;
    input[10]=button(SDL_CONTROLLER_BUTTON_START);
    input[11]=button(SDL_CONTROLLER_BUTTON_BACK);
    for(size_t i=0;i<buttons.size();++i)input[i]|=button(buttons[i]);
  }
  // IME owns buttons until the dialog terminates. Suppress the closing
  // Cross/Circle until release, even if the user holds it for another frame.
  const bool imeFrame=ime.active();
  if(imeFrame){
    auto& value=m.editingRepo?m.repository:m.query;
    auto state=ime.poll(value);
    if(state!=platform::Keyboard::State::Running){
        m.systemKeyboard=false;dirty=repaint=true;
        if(state==platform::Keyboard::State::Failed){
            log.event("ime-fallback",ime.error);
            m.status="Системная клавиатура недоступна. Ввод в магазине";
        }else{
            const bool accepted=state==platform::Keyboard::State::Accepted;
            log.event(accepted?"ime-done":"ime-cancel");
            if(auto action=m.input(accepted?Input::Options:Input::Back))start(*action);
        }
    }
  }
  if(resetInput||imeFrame)edges.reset(input);
  const Uint8* k=SDL_GetKeyboardState(nullptr);
  for(unsigned i=0;!imeFrame&&i<keys.size();++i){
    bool down=k[keys[i]]||input[i];
    if(edges.pressed(i,down,now)&&!close_requested){
        if(awaitPadInput&&input[i]){
            awaitPadInput=false;
            log.event("pad-input",int(++padInputs));
        }
        if(!m.menu&&m.busy&&!active.empty()&&m.tab==Tab::Queue&&m.selected<m.data.jobs.size()&&m.data.jobs[m.selected].id==active) {
            if(i==4){log.event("pause");transfer.pause=true;continue;}
            if(i==5&&transfer.total){log.event("cancel");transfer.cancel=true;continue;}
        }
        if(i==6&&m.busy&&(canStopSync(transfer.sync)||canCancel(transfer.request))&&!m.keyboard){
            transfer.cancel=true;log.event("cancel");break;
        }
        repaint=true;
        if(idle.quiet(now))log.event("idle-wake",int(idle.seconds(now)));
        idle.active(now);
        const auto section=m.tab;
        bool card=bool(m.card),keyboard=m.keyboard,filters=m.filters;
        auto a=m.input(static_cast<Input>(i),dirty?nullptr:&visibleRows);
        // A card is an overlay on the same list. Never build thousands of
        // rows in parallel with starting a download from that card.
        if(m.tab!=section||(!card&&!m.card&&i!=2&&i!=3&&i!=8&&i!=9&&!a))dirty=true;
        if(m.menu)log.detail("menu",int(*m.menu));
        if(card!=bool(m.card))log.event(m.card?"card-open":"card-close",int(m.selected));
        if(!keyboard&&m.keyboard){
            if(!m.editingRepo)log.event("search-open");
            int rc=ime.open(m.editingRepo?m.repository:m.query,m.editingRepo,m.editingCrawl);
            m.systemKeyboard=ime.active();
            log.event(rc?"ime-fallback":"ime-open",rc);
            if(rc)m.status="Системная клавиатура недоступна. Ввод в магазине";
        }
        if(filters!=m.filters)log.detail("filter",m.filters);
        if(m.card&&card){
            if(i<2||i>=12)log.detail("variant",int(m.card->choice+1));
            if(i==2||i==3||i==8||i==9)log.detail("page",int(m.card->page+1));
        }
        if(m.tab!=section)log.event("section",int(m.tab));
        else if(!keyboard&&!m.keyboard)log.event("focus",int(m.selected));
        if(m.waitingChanged)dirty=true;
        if(a)start(*a);
        break;
    }
  }
  if(m.logActive!=log.active()){m.logActive=log.active();repaint=true;}
  if(dirty){
      repaint=true;
      visibleRows=m.rows();
      m.selected=visibleRows.empty()?0:std::min(m.selected,visibleRows.size()-1);
      dirty=false;
  }
  // Poll the poster worker without copying the URL or rebuilding a frame.
  const std::string emptyCover;
  if(m.card||posterPending||repaint)poster.update(s.r,m.card?m.card->cover:emptyCover,&log);
  if(posterPending!=poster.loading()){
      repaint=true;
      posterPending=poster.loading();
      if(posterPending)log.detail("poster-start");
      else if(m.card&&!m.card->cover.empty())log.event("poster-end",poster.available(m.card->cover)?0:-1);
  }
  if(!m.busy&&!idle.quiet(now)&&SDL_TICKS_PASSED(now,nextLink)){
      auto link=platform::currentNetwork().link;
      if(link!=connected){connected=link;repaint=true;}
      nextLink=now+5000;
  }
  // VideoOut retains the submitted frame. Keep polling ScePad and SDL
  // events, but do not rebuild thousands of glyph rectangles when idle.
  if(smoke||repaint||queueFrame||(m.busy&&!showingTransfer&&now-lastDraw>=66u)){
      if(frames==1)bootMark("draw\n");
      draw(s.r,m,visibleRows,transfer,poster,disk,active,connected,!attached);
      ++draws;lastDraw=now;repaint=false;
      if(queueFrame&&m.tab==Tab::Queue)log.event("queue-shown",int(m.data.jobs.size()));
      if(frames==1){
          bootMark("ready\n");
          if(log.previousExit()&&m.data.prefs.syncMinutes){
              m.holdSchedule=true;
              m.status="Автосинхронизация на паузе. Обновите индекс в Источниках";
              dirty=true;
              log.event("auto-hold");
          }
          bootMark("running\n");
      }
  }
  if(!m.busy&&idle.checkpoint(now)){
      log.event("idle-draws",int(draws));
      log.event("idle-sdl",SDL_GetNumAllocations());
      log.event("idle-seconds",int(idle.seconds(now)));
  }
  if(smoke&&frames>=3)break;
  SDL_Delay(!m.busy&&idle.quiet(now)?32:16);
 }
 log.event("quit");
 if(work.valid())work.wait();
 try{
    if(listWriter.valid())log.event("waiting-saved",listWriter.get());
    if(m.waitingChanged)writeWaiting(root,m.waiting);
 }catch(const std::exception& e){log.event("waiting-save-error",-1);log.error(e.what());}
 if(diskProbe.valid())diskProbe.wait();
 log.event("shutdown");
 return 0;
 }catch(const std::exception& e){
    bootMark("exception\n");
    std::cerr<<"Dementre SDL: "<<e.what()<<'\n';return 1;
 }catch(...){bootMark("unknown-exception\n");return 1;}}
