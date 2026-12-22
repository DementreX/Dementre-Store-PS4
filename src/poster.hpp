#pragma once
#include "site_parser.hpp"
#include "local_cover.hpp"
#include "diagnostics.hpp"
#include "worker.hpp"
#include <SDL.h>
#ifdef DEMENTRE_WEBP
#include <webp/decode.h>
#endif
#include <memory>
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 4096
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"

namespace dementre {
struct PosterPixels {
    int width=0,height=0;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> rgba{nullptr,stbi_image_free};
};
class Poster {
    platform::Worker<PosterPixels> worker;
    std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture{nullptr,SDL_DestroyTexture};
    std::string requested;
    int width=0,height=0;
public:
    void update(SDL_Renderer* renderer,const std::string& url,Log* log=nullptr){
        if(worker.ready()){
            try{
                auto image=worker.get();
                if(requested==url&&image.rgba){
                    texture.reset(SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,image.width,image.height));
                    if(texture&&SDL_UpdateTexture(texture.get(),nullptr,image.rgba.get(),image.width*4)!=0)texture.reset();
                    width=image.width;height=image.height;
                }
            }catch(const std::exception&){texture.reset();}
        }
        if(worker.valid()||requested==url)return;
        requested=url;texture.reset();
        if(url.empty())return;
        try{
            worker.start([url,log](bool,int){
#ifdef DEMENTRE_ORBIS
                constexpr auto directory="/app0";
#else
                constexpr auto directory="catalog/covers";
#endif
                std::string bytes;
                try{bytes=localCover(directory,url);}
                catch(const std::exception&){if(log)log->event("poster-local",-1);}
                if(bytes.empty()){
                    if(log)log->event("poster-web");
                    bytes=fetchPoster(url);
                }else if(log)log->detail("poster-local",int(bytes.size()));
                auto data=reinterpret_cast<const unsigned char*>(bytes.data());
                PosterPixels image;
                int components=0;
#ifdef DEMENTRE_WEBP
                if(WebPGetInfo(data,bytes.size(),&image.width,&image.height)){
                    const auto area=int64_t(image.width)*image.height;
                    if(image.width>0&&image.height>0&&image.width<=4096&&image.height<=4096&&area<=4*1024*1024){
                        image.rgba.reset(static_cast<unsigned char*>(STBI_MALLOC(size_t(area)*4)));
                        if(image.rgba&&!WebPDecodeRGBAInto(data,bytes.size(),image.rgba.get(),size_t(area)*4,image.width*4))
                            image.rgba.reset();
                    }
                    return image;
                }
#endif
                if(stbi_info_from_memory(data,bytes.size(),&image.width,&image.height,&components)
                   &&image.width>0&&image.height>0&&int64_t(image.width)*image.height<=4*1024*1024)
                    image.rgba.reset(stbi_load_from_memory(data,bytes.size(),&image.width,&image.height,&components,4));
                return image;
            });
        }catch(const std::exception&){texture.reset();}
    }
    bool draw(SDL_Renderer* renderer,const std::string& url)const{
        if(requested!=url||!texture)return false;
        int w=184,h=184;
        if(width>height)h=std::max(1,w*height/width);else w=std::max(1,h*width/height);
        SDL_Rect dest{365+(184-w)/2,281+(184-h)/2,w,h};
        return SDL_RenderCopy(renderer,texture.get(),nullptr,&dest)==0;
    }
    bool available(const std::string& url)const{return requested==url&&bool(texture);}
    bool loading()const{return worker.valid();}
};
}
