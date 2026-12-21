#pragma once
#include <SDL.h>

namespace dementre::display {
struct Screen {
    int width=0,height=0,renderWidth=0,renderHeight=0;
};
inline bool tvMode(int w,int h){
    return w>=1280&&h>=720&&w<=3840&&h<=2160&&int64_t(w)*9==int64_t(h)*16;
}
inline SDL_Window* openScreen(const char* title,Screen& screen,bool fullscreen){
    SDL_DisplayMode mode{};
    // The OpenOrbis SDL driver already owns the VideoOut handle and queries
    // sceVideoOutGetResolutionStatus. Opening another main port would conflict.
    bool known=fullscreen&&SDL_GetCurrentDisplayMode(0,&mode)==0&&tvMode(mode.w,mode.h);
    if(fullscreen&&!known)
        known=SDL_GetDesktopDisplayMode(0,&mode)==0&&tvMode(mode.w,mode.h);
    screen.width=known?mode.w:fullscreen?1920:1280;
    screen.height=known?mode.h:fullscreen?1080:720;
    Uint32 flags=SDL_WINDOW_SHOWN;
    if(fullscreen)flags|=SDL_WINDOW_BORDERLESS;
    SDL_Window* window=nullptr;
    if(known)
        window=SDL_CreateWindow(title,0,0,screen.width,screen.height,flags|SDL_WINDOW_FULLSCREEN_DESKTOP);
    if(!window)window=SDL_CreateWindow(title,0,0,screen.width,screen.height,flags);
    return window;
}
inline bool fitScreen(SDL_Renderer* renderer,Screen& screen){
    // 1280x720 are UI coordinates only. 1080p requires a fractional 1.5x scale.
    return SDL_GetRendererOutputSize(renderer,&screen.renderWidth,&screen.renderHeight)==0&&
        screen.renderWidth>0&&screen.renderHeight>0&&
        SDL_RenderSetIntegerScale(renderer,SDL_FALSE)==0&&
        SDL_RenderSetLogicalSize(renderer,1280,720)==0;
}
}
