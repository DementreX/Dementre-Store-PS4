#pragma once
#include <cstdint>
#include <string>
#include <string_view>
namespace dementre {
inline char32_t nextCodepoint(std::string_view& text) {
    if(text.empty())return 0;
    auto c=static_cast<unsigned char>(text.front());
    text.remove_prefix(1);
    if(c<128)return c;
    if(c<194||c>244)return '?';
    int more=c<224?1:c<240?2:3;
    uint32_t cp=c&((1u<<(6-more))-1u);
    for(int i=0;i<more;++i) {
        if(text.empty()||(text.front()&192)!=128)return '?';
        cp=(cp<<6)|(text.front()&63);
        text.remove_prefix(1);
    }
    return cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)||(more==2&&cp<2048)||(more==3&&cp<65536)?'?':cp;
}
inline char32_t uppercase(char32_t cp) {
    if((cp>=U'а'&&cp<=U'я')||(cp>=U'a'&&cp<=U'z'))return cp-32;
    return cp==U'ё'?U'Ё':cp;
}
inline std::u32string folded(std::string_view text) {
    std::u32string result;
    while(!text.empty())result+=uppercase(nextCodepoint(text));
    return result;
}
}
