// Native SDL2 frontend with ScePad and an optional host smoke harness.
#include "ui_model.hpp"
#include "updater.hpp"
#include "platform.hpp"
#include "controller.hpp"
#include "text.hpp"
#include <SDL.h>
#include <array>
#include <algorithm>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <cctype>
using namespace dementre;
namespace {
using Glyph=std::array<unsigned char,7>;
// Original compact 5x7 bitmap glyphs. No system fonts or assets required.
Glyph glyph(char32_t c){
 static const std::array<Glyph,26> letters={{
 {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
 {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
 {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},{30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
 {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},{17,17,10,4,4,4,4},{31,1,2,4,8,16,31}}};
 static const std::array<Glyph,10> digits={{{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},{14,17,17,15,1,1,14}}};
 c=uppercase(c);
 static const std::array<Glyph,32> ru={{
 {14,17,17,31,17,17,17},{31,16,16,30,17,17,30},{30,17,17,30,17,17,30},{31,16,16,16,16,16,16},
 {6,10,10,10,10,31,17},{31,16,16,30,16,16,31},{21,21,21,14,21,21,21},{30,1,1,14,1,1,30},
 {17,17,19,21,25,17,17},{10,4,17,19,21,25,17},{17,18,20,24,20,18,17},{7,9,9,9,9,9,17},
 {17,27,21,21,17,17,17},{17,17,17,31,17,17,17},{14,17,17,17,17,17,14},{31,17,17,17,17,17,17},
 {30,17,17,30,16,16,16},{15,16,16,16,16,16,15},{31,4,4,4,4,4,4},{17,17,17,15,1,1,14},
 {4,14,21,21,21,14,4},{17,17,10,4,10,17,17},{18,18,18,18,18,31,1},{17,17,17,15,1,1,1},
 {21,21,21,21,21,21,31},{21,21,21,21,21,31,1},{24,8,8,14,9,9,14},{17,17,17,29,21,21,29},
 {16,16,16,30,17,17,30},{30,1,1,15,1,1,30},{18,21,21,29,21,21,18},{15,17,17,15,5,9,17}}};
 if(c==U'Ё')return {10,0,31,16,30,16,31};
 if(c>=U'А'&&c<=U'Я')return ru[c-U'А'];
 if(c==U'—'||c==U'–')c='-';
 if(c=='%')return {25,26,2,4,8,11,19};
 if(c==',')return {0,0,0,0,0,4,8};
 if(c>='A'&&c<='Z')return letters[c-'A'];
 if(c>='0'&&c<='9')return digits[c-'0'];
 switch(c){case ' ':return {};case '.':return {0,0,0,0,0,12,12};case ':':return {0,12,12,0,12,12,0};case '-':return {0,0,0,31,0,0,0};case '_':return {0,0,0,0,0,0,31};case '/':return {1,1,2,4,8,16,16};case '|':return {4,4,4,4,4,4,4};case '!':return {4,4,4,4,4,0,4};case '+':return {0,4,4,31,4,4,0};case '[':return {14,8,8,8,8,8,14};case ']':return {14,2,2,2,2,2,14};default:return {14,17,1,2,4,0,4};}
}
void rect(SDL_Renderer* r,int x,int y,int w,int h,Uint8 red,Uint8 green,Uint8 blue){SDL_Rect b{x,y,w,h};SDL_SetRenderDrawColor(r,red,green,blue,255);SDL_RenderFillRect(r,&b);}
void text(SDL_Renderer* r,int x,int y,std::string_view s,int scale,int width,Uint8 red=225,Uint8 green=232,Uint8 blue=244){
 int end=x+width;SDL_SetRenderDrawColor(r,red,green,blue,255);while(!s.empty()){if(x+5*scale>end)break;auto g=glyph(nextCodepoint(s));for(int row=0;row<7;++row)for(int col=0;col<5;++col)if(g[row]&(1<<(4-col))){SDL_Rect p{x+col*scale,y+row*scale,scale,scale};SDL_RenderFillRect(r,&p);}x+=6*scale;}
}
void paragraph(SDL_Renderer* r,std::string_view value,int y,int lines){
 for(int i=0;i<lines&&!value.empty();++i){
    auto part=value;
    for(int col=0;col<66&&!value.empty();++col)nextCodepoint(value);
    text(r,372,y+26*i,part.substr(0,part.size()-value.size()),2,826,191,213,236);
 }
}
void draw(SDL_Renderer* r,const UiModel& m,const std::vector<Row>& rows,const Transfer& transfer){
 SDL_SetRenderDrawColor(r,10,19,34,255);SDL_RenderClear(r);
 rect(r,0,0,1280,93,15,32,55);
 text(r,50,33,"DEMENTRE STORE",4,550);
 text(r,685,37,"ТЕСТОВАЯ СБОРКА   " DEMENTRE_VERSION,2,480,100,213,208);
 for(size_t i=0;i<sections.size();++i){
    int y=114+int(i)*46;
    bool active=i==static_cast<size_t>(m.tab);
    if(active){rect(r,45,y,261,40,25,76,108);rect(r,45,y,5,40,68,227,201);}
    text(r,64,y+13,sections[i],2,240,active?255:154,active?255:177,active?255:204);
 }
 auto title=m.filters?"Фильтры и сортировка":m.logs?"Журнал и экспорт":sections[static_cast<size_t>(m.tab)];
 text(r,338,119,title,3,830,123,218,216);
 if(m.keyboard){
    text(r,341,167,(m.editingRepo?m.repository:m.query)+"_",2,850);
    for(size_t i=0;i<50;++i){
        int x=340+(i%10)*88,y=207+(i/10)*68;
        bool active=m.key==i;
        rect(r,x,y,82,59,active?24:25,active?117:48,active?160:79);
        text(r,x+(i>=48?5:28),y+19,m.letter(i),i>=48?2:3,77);
    }
 }else if(m.card){
    rect(r,338,160,888,399,19,41,70);
    paragraph(r,m.card->title,190,2);
    text(r,372,265,m.card->subtitle,2,805,128,222,211);
    paragraph(r,m.card->details,316,5);
    bool available=!m.card->id.empty();
    rect(r,370,472,810,58,available?17:47,available?108:66,available?134:87);
    text(r,390,492,available?"Добавить в очередь":"Нет разрешённого пакета. Доступно только описание",2,760);
 }else{
    if(!rows.empty())text(r,1080,122,std::to_string(m.selected+1)+" / "+std::to_string(rows.size()),2,150,152,188,225);
    if(rows.empty())text(r,346,180,"Записей пока нет",2,820);
    auto first=m.selected>=7?m.selected-6:0;
    for(size_t i=first;i<rows.size()&&i<first+7;++i){
        int y=160+int(i-first)*54;
        bool sel=i==m.selected;
        rect(r,338,y,888,50,sel?23:19,sel?94:39,sel?145:64);
        if(sel)rect(r,338,y,5,50,96,242,210);
        text(r,358,y+7,rows[i].title,2,846);
        text(r,358,y+29,rows[i].subtitle,2,846,sel?190:136,sel?239:177,sel?247:206);
    }
    if(m.selected<rows.size())text(r,338,553,rows[m.selected].details,2,881,176,208,239);
 }
 rect(r,45,589,1182,2,43,66,95);
 const auto total=transfer.total.load();
 const bool loading=m.busy&&total;
 if(loading)rect(r,45,586,int(1182.0*std::min(transfer.bytes.load(),total)/total),5,77,222,204);
 text(r,50,609,loading?"В загрузках выберите активный файл. Крест - пауза   Квадрат - отмена":m.actions(),2,1180,151,192,238);
 text(r,50,641,m.status,2,1180,243,216,139);
 std::string link="Неизвестно";
 static std::optional<bool> connected;
 static Uint32 nextLink=0;
 if(SDL_TICKS_PASSED(SDL_GetTicks(),nextLink)){
    connected=platform::currentNetwork().link;
    nextLink=SDL_GetTicks()+5000;
 }
 if(connected)link=*connected?"Есть связь":"Нет связи";
 text(r,50,675,"FW "+(m.firmware.empty()?"?":m.firmware)+"   Свободно "+(m.data.spaceKnown?std::to_string(m.data.available/1048576)+" МиБ":"?")+"   Сеть  "+link+"   Журнал  "+(m.logActive?"Вкл":"Недоступен"),2,1180,144,167,197);
 SDL_RenderPresent(r);
}
struct Work{Result result;std::optional<Snapshot> data;std::vector<ReportRow> tests;};
Work perform(const std::filesystem::path& root,const Command& args,Device device,Transfer* transfer){
 Work w;
 try {
    if(args[0]=="diagnostics"){
        w.tests=diagnose(root,args.at(1),device);
        w.result={true,"Отчёт сохранён. Результаты под списком тестов"};
        return w;
    }
    w.result=args[0]=="@refresh"?Result{true,"Данные обновлены"}:command(root,args,transfer);
    w.data=snapshot(root);
 }catch(const std::exception& e){w.result={false,e.what()};}
 return w;
}
struct Sdl {SDL_Window* win=nullptr;SDL_Renderer* r=nullptr;SDL_GameController* pad=nullptr;~Sdl(){if(pad)SDL_GameControllerClose(pad);if(r)SDL_DestroyRenderer(r);if(win)SDL_DestroyWindow(win);SDL_Quit();}};
}
int main(int argc,char** argv){try{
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
 Log log(root);log.event("open");
 UiModel m(root,platform::systemInfo().firmware);
 m.logActive=log.active();
#ifdef DEMENTRE_ORBIS
 log.event("bootstrap");
 auto initial=bootstrap(root,"/app0");
 log.event("bootstrap",initial.ok?0:-1);
 m.status=initial.message;
 if(initial.ok){
    auto recovered=command(root,{"recover"});
    log.event("recover",recovered.ok?0:-1);
    if(!recovered.ok)m.status=recovered.message;
 }
#endif
 log.event("db");
 try {m.replace(snapshot(root));}catch(const std::exception& e){m.status=e.what();log.event("failure",-1);}
 log.setLevel(m.data.prefs.logLevel);
 log.event("video");
 Sdl s;platform::Controller native;platform::Buttons keysDown{};
 bool nativeActive=native.read(keysDown,0);
 log.event("pad",native.error);
 if(SDL_Init(SDL_INIT_VIDEO)!=0)throw std::runtime_error(SDL_GetError());
 bool fallback=!nativeActive&&SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)==0;
 s.win=SDL_CreateWindow("Dementre Store",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,1280,720,SDL_WINDOW_SHOWN);if(!s.win)throw std::runtime_error(SDL_GetError());
 s.r=SDL_CreateRenderer(s.win,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);if(!s.r)s.r=SDL_CreateRenderer(s.win,-1,SDL_RENDERER_SOFTWARE);if(!s.r)throw std::runtime_error(SDL_GetError());SDL_RenderSetLogicalSize(s.r,1280,720);
 Transfer transfer;std::string active;
 std::future<Work> work;platform::Edges edges;Uint32 next_scan=0;bool close_requested=false;unsigned frames=0;
 auto start=[&](const Command& args){
    if(m.busy)return;
    try{
        log.event(args.front());
        if(args.front()=="export"){
            log.exportTo("/mnt/usb0");m.status="Экспорт завершён";return;
        }
        transfer.reset();active=args[0]=="fetch"?args.at(1):"";
        m.busy=true;m.status="Выполняется запрос";
        work=std::async(std::launch::async,perform,m.root,args,Device{nativeActive,s.pad!=nullptr,true,native.error},&transfer);
    }catch(const std::exception& e){m.finish({false,e.what()});log.event("failure",-1);}
 };
 // Probe the network only after explicit opt-in on the isolated preview.
 try{
    if(!smoke&&!m.firmware.empty()&&platform::storage::exists(update_key(root))&&platform::storage::exists(root/"updates.enabled"))
        start({platform::storage::exists(root/"updates.auto-download")?"update-stage":"update-check",m.firmware});
 }catch(const std::exception& e){m.status=e.what();}
 const std::array<SDL_Scancode,12> keys={SDL_SCANCODE_LEFT,SDL_SCANCODE_RIGHT,SDL_SCANCODE_UP,SDL_SCANCODE_DOWN,SDL_SCANCODE_RETURN,SDL_SCANCODE_X,SDL_SCANCODE_R,SDL_SCANCODE_ESCAPE,SDL_SCANCODE_PAGEUP,SDL_SCANCODE_PAGEDOWN,SDL_SCANCODE_F1,SDL_SCANCODE_F2};
 const std::array<SDL_GameControllerButton,8> buttons={SDL_CONTROLLER_BUTTON_DPAD_LEFT,SDL_CONTROLLER_BUTTON_DPAD_RIGHT,SDL_CONTROLLER_BUTTON_DPAD_UP,SDL_CONTROLLER_BUTTON_DPAD_DOWN,SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_X,SDL_CONTROLLER_BUTTON_Y,SDL_CONTROLLER_BUTTON_B};
 auto visibleRows=m.rows();
 bool dirty=false;
 while(!m.exit){SDL_PumpEvents();if(SDL_HasEvent(SDL_QUIT))close_requested=true;SDL_FlushEvents(SDL_FIRSTEVENT,SDL_LASTEVENT);
  if(s.pad&&!SDL_GameControllerGetAttached(s.pad)){SDL_GameControllerClose(s.pad);s.pad=nullptr;}
  platform::Buttons input{};
  auto now=SDL_GetTicks();
  auto prior=nativeActive;
  nativeActive=native.read(input,now);
  if(prior!=nativeActive||frames==0)log.event(nativeActive?"pad":"disconnect",native.error);
  ++frames;
  if(!nativeActive&&!fallback&&SDL_TICKS_PASSED(now,next_scan))fallback=SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)==0;
  if(fallback&&!nativeActive&&!s.pad&&SDL_TICKS_PASSED(SDL_GetTicks(),next_scan)){next_scan=SDL_GetTicks()+2000;for(int i=0;i<SDL_NumJoysticks();++i)if(SDL_IsGameController(i)){s.pad=SDL_GameControllerOpen(i);if(s.pad)break;}}
  if(work.valid()&&work.wait_for(std::chrono::milliseconds(0))==std::future_status::ready){
    try{
        auto w=work.get();dirty=true;
        if(w.data){m.replace(std::move(*w.data));log.setLevel(m.data.prefs.logLevel);}
        if(!w.tests.empty()){
            m.report=std::move(w.tests);
            if(m.tab==Tab::Diagnostics&&!m.logs)m.selected=m.rows().size()-m.report.size();
        }
        if(w.result.ok&&w.result.message=="Completed"&&!active.empty()&&transfer.pause)w.result.message="Загрузка остановлена";
        log.event("finish",w.result.ok?0:-1);m.finish(std::move(w.result));
    }catch(const std::exception& e){m.finish({false,e.what()});log.event("failure",-1);}
  }
  if(close_requested&&!m.busy)break;
  if(!close_requested&&!smoke){
    if(auto scheduled=m.scheduled(now))start(*scheduled);
  }
  if(m.busy&&transfer.total){
    if(close_requested)transfer.pause=true;
    auto b=transfer.bytes.load(),speed=transfer.speed.load();
    auto total=transfer.total.load(),peers=transfer.peers.load();
    m.status=active+" "+std::to_string(int(100.0*b/total))+"%  "+
       std::to_string(b/1048576)+"/"+std::to_string(total/1048576)+" МиБ  "+std::to_string(speed/1024)+" КиБ/с";
    if(speed&&b<total)m.status+="  Осталось "+std::to_string((total-b+speed-1)/speed)+" с";
    if(peers)m.status+="  Пиров "+std::to_string(peers)+"  Отдача "+std::to_string(transfer.upload.load()/1024)+" КиБ/с";
  }
  if(!nativeActive&&s.pad){
    auto axis=[&](auto key){return SDL_GameControllerGetAxis(s.pad,key);};
    auto button=[&](auto key){return SDL_GameControllerGetButton(s.pad,key)!=0;};
    input[0]=button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)||axis(SDL_CONTROLLER_AXIS_LEFTX)<-18000;
    input[1]=button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)||axis(SDL_CONTROLLER_AXIS_LEFTX)>18000;
    input[2]=axis(SDL_CONTROLLER_AXIS_LEFTY)<-18000;
    input[3]=axis(SDL_CONTROLLER_AXIS_LEFTY)>18000;
    input[8]=axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT)>16000;
    input[9]=axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT)>16000;
    input[10]=button(SDL_CONTROLLER_BUTTON_START);
    input[11]=button(SDL_CONTROLLER_BUTTON_BACK);
  }
  const Uint8* k=SDL_GetKeyboardState(nullptr);
  for(unsigned i=0;i<keys.size();++i){
    bool down=k[keys[i]]||input[i]||(!nativeActive&&s.pad&&i<buttons.size()&&SDL_GameControllerGetButton(s.pad,buttons[i]));
    if(edges.pressed(i,down,now)&&!close_requested){
        if(m.busy&&transfer.total&&m.tab==Tab::Queue&&m.selected<m.data.jobs.size()&&m.data.jobs[m.selected].id==active) {
            if(i==4){transfer.pause=true;continue;}
            if(i==5){transfer.cancel=true;continue;}
        }
        dirty=true;
        const auto section=m.tab;
        auto a=m.input(static_cast<Input>(i));
        if(m.tab!=section)log.event("section",int(m.tab));
        else log.event("focus",int(m.selected));
        if(a)start(*a);
        break;
    }
  }
  m.logActive=log.active();
  if(dirty){visibleRows=m.rows();dirty=false;}
  draw(s.r,m,visibleRows,transfer);
  if(smoke&&frames>=3)break;
  SDL_Delay(16);
 }
 log.event("quit");
 if(work.valid())work.wait();
 log.event("shutdown");
 return 0;
 }catch(const std::exception& e){std::cerr<<"Dementre SDL: "<<e.what()<<'\n';return 1;}}
