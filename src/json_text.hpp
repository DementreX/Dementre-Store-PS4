#pragma once
#include <libxml/xmlstring.h>
#include <stdexcept>
#include <string>
#include <string_view>

namespace dementre {
// In json-c 0.18 STRICT, signed char values above 127 compare <= 0x1f.
// Escape Unicode scalars in JSON strings without changing the signed bytes.
inline std::string asciiJson(std::string_view input){
    std::string out;
    out.reserve(input.size());
    auto escape=[&](unsigned value){
        out+="\\u";
        for(int shift=12;shift>=0;shift-=4)out+="0123456789abcdef"[(value>>shift)&15];
    };
    bool quoted=false,escaped=false;
    while(!input.empty()){
        unsigned char c=input.front();
        if(c&&c<128){
            if(escaped)escaped=false;
            else if(c=='\\'&&quoted)escaped=true;
            else if(c=='"')quoted=!quoted;
            out+=char(c);
            input.remove_prefix(1);
            continue;
        }
        int n=input.size()>4?4:int(input.size());
        int scalar=xmlGetUTF8Char(reinterpret_cast<const unsigned char*>(input.data()),&n);
        if(!quoted||escaped||!c||c>0xf4||scalar<128||scalar>0x10ffff||
           (scalar>=0xd800&&scalar<=0xdfff)||n<=1||(n==3&&scalar<2048)||(n==4&&scalar<65536))
            throw std::runtime_error("Некорректный UTF-8 в JSON");
        if(scalar<65536)escape(scalar);
        else{
            unsigned v=unsigned(scalar)-65536;
            escape(0xd800+(v>>10));escape(0xdc00+(v&1023));
        }
        input.remove_prefix(n);
    }
    return out;
}
}
