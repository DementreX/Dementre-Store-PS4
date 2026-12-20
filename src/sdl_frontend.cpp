// Native, in-process SDL2 frontend. Host-tested; Orbis target still requires a port.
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
void draw(SDL_Renderer* r,const UiModel& m){
 SDL_SetRenderDrawColor(r,12,20,35,255);SDL_RenderClear(r);text(r,48,32,"DEMENTRE STORE",5,700);text(r,48,77,"STANDALONE P2P | NATIVE UI PROTOTYPE",2,850,122,167,220);
 const std::array<const char*,5> names={"CATALOG","DISCOVERED","QUEUE","SOURCES","SETTINGS"};for(int i=0;i<5;++i){int x=48+i*236;bool active=static_cast<int>(m.tab)==i;rect(r,x,116,220,48,active?37:22,active?86:39,active?144:61);text(r,x+12,132,names[i],2,196);}
 auto rows=m.rows();std::size_t first=m.selected>=7?m.selected-6:0;for(std::size_t i=first;i<rows.size()&&i<first+7;++i){int y=190+static_cast<int>(i-first)*54;bool sel=i==m.selected;rect(r,48,y,1184,49,sel?34:20,sel?72:31,sel?122:49);if(sel)rect(r,48,y,5,49,94,179,255);text(r,64,y+7,rows[i].title,2,1110);text(r,64,y+28,rows[i].subtitle,1,1110,148,174,208);}
 if(rows.empty())text(r,64,220,"NO ENTRIES. IMPORT A TRUSTED CATALOG IN SETTINGS.",2,1140,155,177,205);
 if(!rows.empty()&&m.selected<rows.size())text(r,50,578,rows[m.selected].details,2,1176,151,183,222);
 text(r,50,610,m.actions(),2,1180,121,181,244);text(r,50,642,m.status,2,1180,m.busy?255:174,m.busy?201:220,142);text(r,50,674,"FW "+m.firmware+" (CONFIGURED) | FREE MIB: "+std::to_string(m.data.available/1048576)+" | CIRCLE: BACK | D-PAD: NAVIGATE",1,1180,140,159,187);SDL_RenderPresent(r);
}
struct Work{Result result;std::optional<Snapshot> data;};
Work perform(const std::filesystem::path& root,const std::vector<std::string>& args){Work w;w.result=args[0]=="@refresh"?Result{true,"Refreshed"}:command(root,args);try{w.data=snapshot(root);}catch(const std::exception& e){w.result={false,w.result.message+"; refresh: "+e.what()};}return w;}
struct Sdl {SDL_Window* win=nullptr;SDL_Renderer* r=nullptr;SDL_GameController* pad=nullptr;~Sdl(){if(pad)SDL_GameControllerClose(pad);if(r)SDL_DestroyRenderer(r);if(win)SDL_DestroyWindow(win);SDL_Quit();}};
}
int main(int argc,char** argv){try{
 bool smoke=argc>2&&std::string(argv[2])=="--smoke";
#ifdef DEMENTRE_ORBIS
 std::filesystem::path root="/data/DementreStore/preview";
 platform::storage::directory(root.parent_path());
 platform::storage::directory(root);
#else
 std::filesystem::path root=argc>1?argv[1]:"./store";
#endif
 UiModel m(root,platform::systemInfo().firmware);
 try {m.replace(snapshot(root));}catch(const std::exception& e){m.status=e.what();}
 Sdl s;platform::Controller native;platform::Buttons keysDown{};
 bool nativeActive=native.read(keysDown,0);
 if(SDL_Init(SDL_INIT_VIDEO)!=0)throw std::runtime_error(SDL_GetError());
 bool fallback=!nativeActive&&SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)==0;
 s.win=SDL_CreateWindow("Dementre Store",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,1280,720,SDL_WINDOW_SHOWN);if(!s.win)throw std::runtime_error(SDL_GetError());
 s.r=SDL_CreateRenderer(s.win,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);if(!s.r)s.r=SDL_CreateRenderer(s.win,-1,SDL_RENDERER_SOFTWARE);if(!s.r)throw std::runtime_error(SDL_GetError());SDL_RenderSetLogicalSize(s.r,1280,720);
 std::future<Work> work;platform::Edges edges;Uint32 next_scan=0;bool close_requested=false;unsigned frames=0;
 if(!smoke&&!m.firmware.empty()&&platform::storage::exists(update_key(root))&&!std::filesystem::exists(root/"updates.disabled")){m.busy=true;m.status="Checking GitHub update";work=std::async(std::launch::async,perform,m.root,std::vector<std::string>{std::filesystem::exists(root/"updates.auto-download")?"update-stage":"update-check",m.firmware});}
 const std::array<SDL_Scancode,12> keys={SDL_SCANCODE_LEFT,SDL_SCANCODE_RIGHT,SDL_SCANCODE_UP,SDL_SCANCODE_DOWN,SDL_SCANCODE_RETURN,SDL_SCANCODE_X,SDL_SCANCODE_R,SDL_SCANCODE_ESCAPE,SDL_SCANCODE_PAGEUP,SDL_SCANCODE_PAGEDOWN,SDL_SCANCODE_F1,SDL_SCANCODE_F2};
 const std::array<SDL_GameControllerButton,8> buttons={SDL_CONTROLLER_BUTTON_DPAD_LEFT,SDL_CONTROLLER_BUTTON_DPAD_RIGHT,SDL_CONTROLLER_BUTTON_DPAD_UP,SDL_CONTROLLER_BUTTON_DPAD_DOWN,SDL_CONTROLLER_BUTTON_A,SDL_CONTROLLER_BUTTON_X,SDL_CONTROLLER_BUTTON_Y,SDL_CONTROLLER_BUTTON_B};
 while(!m.exit){SDL_PumpEvents();if(SDL_HasEvent(SDL_QUIT))close_requested=true;SDL_FlushEvents(SDL_FIRSTEVENT,SDL_LASTEVENT);
  if(s.pad&&!SDL_GameControllerGetAttached(s.pad)){SDL_GameControllerClose(s.pad);s.pad=nullptr;}
  platform::Buttons input{};
  auto now=SDL_GetTicks();
  nativeActive=native.read(input,now);
  if(!nativeActive&&!fallback&&SDL_TICKS_PASSED(now,next_scan))fallback=SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER)==0;
  if(fallback&&!nativeActive&&!s.pad&&SDL_TICKS_PASSED(SDL_GetTicks(),next_scan)){next_scan=SDL_GetTicks()+2000;for(int i=0;i<SDL_NumJoysticks();++i)if(SDL_IsGameController(i)){s.pad=SDL_GameControllerOpen(i);if(s.pad)break;}}
  if(work.valid()&&work.wait_for(std::chrono::milliseconds(0))==std::future_status::ready){auto w=work.get();if(w.data)m.replace(std::move(*w.data));m.finish(std::move(w.result));}
  if(close_requested&&!m.busy)break;
  const Uint8* k=SDL_GetKeyboardState(nullptr);for(unsigned i=0;i<keys.size();++i){bool down=k[keys[i]]||input[i]||(!nativeActive&&s.pad&&i<buttons.size()&&SDL_GameControllerGetButton(s.pad,buttons[i]));if(edges.pressed(i,down,now)&&!close_requested){auto a=m.input(static_cast<Input>(i));if(a){m.busy=true;m.status="Working: "+(*a)[0];work=std::async(std::launch::async,perform,m.root,*a);}}}
  draw(s.r,m);if(smoke&&++frames>=3)break;SDL_Delay(16);
 }
 if(work.valid())work.wait();
 return 0;
 }catch(const std::exception& e){std::cerr<<"Dementre SDL: "<<e.what()<<'\n';return 1;}}
