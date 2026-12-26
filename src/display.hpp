#pragma once
#include "text.hpp"
#include <array>
#include <SDL.h>
namespace dementre::display {
using Glyph=std::array<unsigned char,7>;
// Original compact 5x7 bitmap glyphs. No system fonts or assets required.
inline Glyph glyph(char32_t c){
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
 switch(c){
 case U'—':case U'–':case U'‑':case U'−':c='-';break;
 case U'é':case U'É':c='E';break;
 case U'á':case U'Á':c='A';break;
 case U'ï':case U'Ï':c='I';break;
 case U'ö':case U'Ö':return {10,0,14,17,17,17,14};
 case U'ü':case U'Ü':return {10,0,17,17,17,17,14};
 case U'«':return {0,0,9,18,9,0,0};
 case U'»':return {0,0,18,9,18,0,0};
 case U'“':case U'”':case U'„':case '"':return {10,10,10,0,0,0,0};
 case U'’':case U'‘':case '\'':return {4,4,8,0,0,0,0};
 case '(':return {2,4,8,8,8,4,2};
 case ')':return {8,4,2,2,2,4,8};
 case '#':return {10,10,31,10,31,10,10};
 case '&':return {12,18,20,8,21,18,13};
 case U'…':return {0,0,0,0,0,0,21};
 case U'™':return {23,29,21,0,0,0,0};
 case U'®':return {14,17,29,25,21,17,14};
 case U'№':return {19,27,17,21,25,17,17};
 case U'•':return {0,0,4,14,4,0,0};
 case U'■':return {0,0,14,14,14,0,0};
 case U'°':return {4,10,4,0,0,0,0};
 case '*':return {0,21,14,31,14,21,0};
 case '=':return {0,0,31,0,31,0,0};
 case ';':return {0,4,4,0,4,4,8};
 case '\\':return {16,16,8,4,2,1,1};
 case 0x200b:case 0xa0:return {};
 }
 if(c=='%')return {25,26,2,4,8,11,19};
 if(c==',')return {0,0,0,0,0,4,8};
 if(c>='A'&&c<='Z')return letters[c-'A'];
 if(c>='0'&&c<='9')return digits[c-'0'];
 switch(c){case ' ':return {};case '.':return {0,0,0,0,0,12,12};case ':':return {0,12,12,0,12,12,0};case '-':return {0,0,0,31,0,0,0};case '_':return {0,0,0,0,0,0,31};case '/':return {1,1,2,4,8,16,16};case '|':return {4,4,4,4,4,4,4};case '!':return {4,4,4,4,4,0,4};case '+':return {0,4,4,31,4,4,0};case '[':return {14,8,8,8,8,8,14};case ']':return {14,2,2,2,2,2,14};default:return {14,17,1,2,4,0,4};}
}
inline void rect(SDL_Renderer* r,int x,int y,int w,int h,Uint8 red,Uint8 green,Uint8 blue){SDL_Rect b{x,y,w,h};SDL_SetRenderDrawColor(r,red,green,blue,255);SDL_RenderFillRect(r,&b);}
inline void text(SDL_Renderer* r,int x,int y,std::string_view s,int scale,int width,Uint8 red=225,Uint8 green=232,Uint8 blue=244){
 const int end=x+width;
 SDL_SetRenderDrawColor(r,red,green,blue,255);
 // Group consecutive pixels of a glyph, then submit small bounded batches.
 // The controller thread is also the renderer on Orbis.
 std::array<SDL_Rect,96> batch;
 size_t count=0;
 auto flush=[&]{
    if(count)SDL_RenderFillRects(r,batch.data(),int(count));
    count=0;
 };
 while(!s.empty()&&x+5*scale<=end){
    auto g=glyph(nextCodepoint(s));
    for(int row=0;row<7;++row){
        for(int col=0;col<5;){
            if(!(g[row]&(1<<(4-col)))){++col;continue;}
            int begin=col++;
            while(col<5&&(g[row]&(1<<(4-col))))++col;
            batch[count++]={x+begin*scale,y+row*scale,(col-begin)*scale,scale};
            if(count==batch.size())flush();
        }
    }
    x+=6*scale;
 }
 flush();
}
}
