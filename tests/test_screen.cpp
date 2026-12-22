#include "screen.hpp"
#include "display.hpp"
#include <iostream>
#include <stdexcept>
using namespace dementre::display;
void check(bool value){if(!value)throw std::runtime_error("screen regression");}
int main(int argc,char** argv){
    check(tvMode(1280,720)&&tvMode(1920,1080)&&!tvMode(0,0)&&!tvMode(1024,768));
    for(char32_t cp:std::u32string_view(U"«»#…’()&™®“”"))
        check(glyph(cp)!=glyph('?')&&glyph(cp)!=glyph(' '));
    check(SDL_Init(SDL_INIT_VIDEO)==0);
    Screen output;
    auto* window=openScreen("Dementre",output,true);
    check(window);
    auto* renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    check(renderer&&fitScreen(renderer,output));
    check(output.width==output.renderWidth&&output.height==output.renderHeight);
    if(argc==3){
        check(output.width==std::stoi(argv[1])&&output.height==std::stoi(argv[2]));
        check((SDL_GetWindowFlags(window)&SDL_WINDOW_FULLSCREEN_DESKTOP)==SDL_WINDOW_FULLSCREEN_DESKTOP);
    }
    std::cout<<"Window "<<output.width<<"x"<<output.height<<"\n";
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    for(int h:{720,1080}){
        Screen mode{h*16/9,h};
        auto* surface=SDL_CreateRGBSurfaceWithFormat(0,mode.width,h,32,SDL_PIXELFORMAT_ARGB8888);
        check(surface);
        auto* r=SDL_CreateSoftwareRenderer(surface);
        check(r&&fitScreen(r,mode));
        check(mode.width==mode.renderWidth&&mode.height==mode.renderHeight);
        SDL_SetRenderDrawColor(r,0,0,0,255);SDL_RenderClear(r);
        rect(r,0,0,1280,720,11,45,75);
        SDL_RenderPresent(r);
        const auto color=SDL_MapRGB(surface->format,11,45,75);
        for(int y=0;y<mode.height;++y){
            auto* p=reinterpret_cast<Uint32*>(static_cast<Uint8*>(surface->pixels)+surface->pitch*y);
            for(int x=0;x<mode.width;++x)check(p[x]==color);
        }
        SDL_DestroyRenderer(r);SDL_FreeSurface(surface);
        std::cout<<mode.width<<"x"<<mode.height<<" full coverage\n";
    }
    SDL_Quit();
}
