// Diagnostic homebrew target; not the store or a release package.
#include <SDL.h>
#include <cstdio>
#include <string>
#include <vector>
#include <thread>
int main(){
 if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_GAMECONTROLLER)!=0){std::printf("SDL init: %s\n",SDL_GetError());return 1;}
 auto* w=SDL_CreateWindow("Dementre PS4 diagnostic",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,1280,720,SDL_WINDOW_SHOWN);
 if(!w){SDL_Quit();return 2;}
 auto* r=SDL_CreateRenderer(w,-1,SDL_RENDERER_ACCELERATED);
 if(!r)r=SDL_CreateRenderer(w,-1,SDL_RENDERER_SOFTWARE);
 if(!r){SDL_DestroyWindow(w);SDL_Quit();return 3;}
 SDL_GameController* pad=nullptr;
 std::vector<std::string> checks{"SDL2","C++17","Controller"};
 std::thread worker([&checks]{checks.push_back("Thread");});worker.join();
 bool done=false;for(unsigned i=0;i<18000&&!done;i++){
  SDL_Event e;while(SDL_PollEvent(&e)){if(e.type==SDL_QUIT)done=true;}
  if(!pad){for(int j=0;j<SDL_NumJoysticks();j++){if(SDL_IsGameController(j)){pad=SDL_GameControllerOpen(j);if(pad)break;}}}
  if(pad&&SDL_GameControllerGetButton(pad,SDL_CONTROLLER_BUTTON_B))done=true;
  SDL_SetRenderDrawColor(r,13,22,38,255);SDL_RenderClear(r);
  for(unsigned j=0;j<checks.size();j++){SDL_Rect b{100,100+int(j)*110,1080,75};SDL_SetRenderDrawColor(r,35,135,105,255);SDL_RenderFillRect(r,&b);}
  SDL_RenderPresent(r);SDL_Delay(16);
 }
 if(pad)SDL_GameControllerClose(pad);SDL_DestroyRenderer(r);SDL_DestroyWindow(w);SDL_Quit();return 0;
}
