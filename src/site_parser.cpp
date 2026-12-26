#include "network_runtime.hpp"
#include <mutex>
#include <chrono>
#include <thread>
#include "endpoints.hpp"
#include "json_text.hpp"
#include "native_http.hpp"
#include "trust.hpp"
#include "site_parser.hpp"
#include <libxml/HTMLparser.h>
#include <libxml/tree.h>
#include <libxml/uri.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <libxml/xpath.h>
#include <memory>
#include <regex>
#include <stdexcept>
#include <unordered_set>
namespace {
using S=std::string;
constexpr size_t limit=2*1024*1024;
void check(bool b,const char* s){if(!b)throw std::runtime_error(s);}
S clip(S s,size_t max=4096){for(char& c:s)if(static_cast<unsigned char>(c)<32)c=' ';auto first=s.find_first_not_of(' ');if(first==S::npos)return {};s=s.substr(first,s.find_last_not_of(' ')-first+1);if(s.size()>max){size_t end=max;while(end>0&&(static_cast<unsigned char>(s[end])&0xc0)==0x80)--end;s.resize(end);}return s;}
S prop(xmlNode* n,const char* k){auto p=xmlGetProp(n,BAD_CAST k);S s=p?reinterpret_cast<const char*>(p):"";xmlFree(p);return clip(s);}
S content(xmlNode* n){auto p=xmlNodeGetContent(n);S s=p?reinterpret_cast<const char*>(p):"";xmlFree(p);return s;}
bool tag(xmlNode* n,const char* t){return n->type==XML_ELEMENT_NODE&&xmlStrcasecmp(n->name,BAD_CAST t)==0;}
S url(const S& raw,const S& base){if(raw.empty())return {};auto p=xmlBuildURI(BAD_CAST raw.c_str(),BAD_CAST base.c_str());S s=p?reinterpret_cast<const char*>(p):raw;xmlFree(p);if(s.rfind("https://",0)!=0||s.size()>4096)return {};return s;}
S id(S s){std::smatch m;static const std::regex r("(?:^|[^A-Za-z0-9])((?:CUSA|PPSA)[0-9]{5})(?:$|[^A-Za-z0-9])",std::regex::icase);if(!std::regex_search(s,m,r))return {};s=m[1];for(char& c:s)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));return s;}
S valid_version(S s){
    if((s.size()!=4&&s.size()!=5)||s[s.size()-3]!='.')return {};
    for(size_t i=0;i<s.size();++i)
        if(i!=s.size()-3&&(s[i]<'0'||s[i]>'9'))return {};
    return s;
}
template<size_t cap=limit>
size_t append(char* p,size_t a,size_t b,void* context){auto& s=*static_cast<S*>(context);if(a&&b>cap/a)return 0;size_t n=a*b;if(n>cap-s.size())return 0;try{s.append(p,n);return n;}catch(...){return 0;}}
size_t header(char* ptr,size_t width,size_t count,void* arg){
    if(width&&count>SIZE_MAX/width)return 0;
    auto length=width*count;
    try{
        if(length>5&&length<=260) {
            S name(ptr,5);
            for(char& c:name)c=std::tolower(static_cast<unsigned char>(c));
            if(name=="etag:")*static_cast<S*>(arg)=clip(S(ptr+5,length-5),250);
        }
        return length;
    }catch(...){return 0;}
}
S local(const S& location){std::ifstream f(location,std::ios::binary);check(bool(f),"cannot open HTML");S s(limit+1,'\0');f.read(s.data(),s.size());check(!f.bad(),"HTML read failed");s.resize(f.gcount());check(s.size()<=limit,"HTML exceeds 2 MiB");return s;}
S jstr(json_object* j,const char* key){json_object* v=nullptr;if(j&&json_object_object_get_ex(j,key,&v)&&v&&json_object_get_type(v)==json_type_string)return clip(S(json_object_get_string(v),json_object_get_string_len(v)));return {};}
void readCatalogTorrent(xmlNode* node,GameMetadata& game){
    auto file=prop(node,"data-torrent-url");
    if(!dementre::platform::http::isCatalogTorrent(file))return;
    auto digest=prop(node,"data-torrent-sha256");
    if(digest.size()!=64||digest.find_first_not_of("0123456789abcdef")!=S::npos)return;
    game.torrent=file;
    game.digest=digest;
    game.choices.push_back({file,digest,"Love Games"});
}
void add(std::vector<GameMetadata>& out,GameMetadata g,const S& source) {
    g.title=clip(g.title,300);
    if(g.title.empty()||out.size()>=500)return;
    g.description=clip(g.description);g.cover=url(g.cover,source);
    if(g.title_id!="JZEP01994"&&g.title_id!="OTYR00001"&&g.title_id!="PSYD00001")
        g.title_id=id(g.title_id.empty()?g.title:g.title_id);
    if(source.rfind("https://api.github.com/",0)==0){
        if(g.version.size()>64||g.version.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz.-_+")!=S::npos)
            g.version.clear();
    }else g.version=valid_version(g.version);
    g.min_fw=valid_version(g.min_fw);
    g.source=source;
    if(g.category!="GAME"&&g.category!="UTILITY"&&g.category!="VR_GAME")g.category="UNKNOWN";
    if(g.vr!="optional"&&g.vr!="required")g.vr.clear();
    if(g.title.find("[PS VR Only]")!=S::npos||g.title.find("[PS4 VR Only]")!=S::npos)g.vr="required";
    if(g.vr.empty()&&g.title.find("[VR Compatible]")!=S::npos)g.vr="optional";
    if(!g.vr.empty()||g.title.find(" PSVR ")!=S::npos||g.title.find("[PS VR]")!=S::npos||
       g.title.find(" VR ")!=S::npos||(g.title.size()>3&&g.title.substr(g.title.size()-3)==" VR"))
        g.category="VR_GAME";
    else if(g.category=="UNKNOWN"&&g.title_id.rfind("CUSA",0)==0)g.category="GAME";
    g.key=g.title_id.empty()?g.title:g.title_id;
    g.key+="|"+g.version+"|"+g.region+"|"+g.package_type;
    for(const auto& x:out)if(x.key==g.key)return;
    out.push_back(std::move(g));
}
bool game_type(json_object* j){if(!j||!json_object_is_type(j,json_type_object))return false;json_object* t=nullptr;if(!json_object_object_get_ex(j,"@type",&t)||!t)return false;auto match=[](json_object* v){if(!v||json_object_get_type(v)!=json_type_string)return false;S s=json_object_get_string(v);return s=="VideoGame"||s=="https://schema.org/VideoGame"||s=="http://schema.org/VideoGame";};if(json_object_get_type(t)==json_type_array){for(size_t i=0;i<json_object_array_length(t);++i)if(match(json_object_array_get_idx(t,i)))return true;return false;}return match(t);}
S imageUrl(json_object* value){
    if(json_object_is_type(value,json_type_array)){
        for(size_t i=0;i<json_object_array_length(value);++i){
            auto image=json_object_array_get_idx(value,i);
            if(json_object_is_type(image,json_type_array))continue;
            auto result=imageUrl(image);if(!result.empty())return result;
        }
    }
    if(json_object_is_type(value,json_type_string))return clip(json_object_get_string(value));
    auto result=jstr(value,"contentUrl");return result.empty()?jstr(value,"url"):result;
}
void json_games(json_object* j,std::vector<GameMetadata>& out,const S& source,unsigned depth=0){if(!j||depth>32||out.size()>=500)return;if(json_object_get_type(j)==json_type_array){for(size_t i=0;i<json_object_array_length(j);++i)json_games(json_object_array_get_idx(j,i),out,source,depth+1);}else if(json_object_get_type(j)==json_type_object){if(game_type(j)){GameMetadata g;g.title=jstr(j,"name");g.description=jstr(j,"description");g.cover=imageUrl(json_object_object_get(j,"image"));g.title_id=jstr(j,"identifier");g.version=jstr(j,"softwareVersion");g.category="GAME";add(out,std::move(g),source);}json_object_object_foreach(j,k,v){(void)k;json_games(v,out,source,depth+1);}}}
void walk(xmlNode* n,std::vector<GameMetadata>& out,GameMetadata& page,const S& source,S& heading,S& doc_title,unsigned depth=0){if(depth>128)return;for(;n;n=n->next){if(n->type!=XML_ELEMENT_NODE)continue;if(tag(n,"meta")){S k=prop(n,"property");if(k.empty())k=prop(n,"name");S v=prop(n,"content");if(k=="og:title")page.title=v;else if(k=="og:description"||(k=="description"&&page.description.empty()))page.description=v;else if(k=="og:image")page.cover=v;}if(tag(n,"h1")&&heading.empty())heading=clip(content(n));if(tag(n,"title")&&doc_title.empty())doc_title=clip(content(n));S title=prop(n,"data-game-title");
    if(!title.empty()){
        GameMetadata g;
        g.title=title;g.description=prop(n,"data-description");g.cover=prop(n,"data-cover");
        g.title_id=prop(n,"data-title-id");g.version=prop(n,"data-version");g.min_fw=prop(n,"data-min-fw");
        g.category=prop(n,"data-category");g.vr=prop(n,"data-vr");g.developer=prop(n,"data-developer");
        g.region=prop(n,"data-region");g.package_type=prop(n,"data-package-type");
        if(source==projectCatalog)readCatalogTorrent(n,g);
        add(out,std::move(g),source);
    }
    if(tag(n,"script")&&prop(n,"type")=="application/ld+json"){auto s=content(n);auto tok=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(32),json_tokener_free);if(tok){auto obj=std::unique_ptr<json_object,decltype(&json_object_put)>(json_tokener_parse_ex(tok.get(),s.data(),static_cast<int>(s.size())),json_object_put);if(json_tokener_get_error(tok.get())==json_tokener_success)json_games(obj.get(),out,source);}}walk(n->children,out,page,source,heading,doc_title,depth+1);}}
}
namespace {
using Json=std::unique_ptr<json_object,decltype(&json_object_put)>;
S nested(json_object* obj,const char* key,const char* field) {
    json_object* value=nullptr;
    return json_object_object_get_ex(obj,key,&value)&&json_object_is_type(value,json_type_object)?jstr(value,field):S();
}
void jsonRecord(json_object* obj,const S& source,std::vector<GameMetadata>& out) {
    if(!json_object_is_type(obj,json_type_object))return;
    GameMetadata g;
    g.title=jstr(obj,"title");g.description=jstr(obj,"description");
    g.title_id=jstr(obj,"title_id");g.version=jstr(obj,"version");g.min_fw=jstr(obj,"min_fw");
    g.cover=jstr(obj,"cover");g.developer=jstr(obj,"developer");g.vr=jstr(obj,"vr");
    g.category=jstr(obj,"category");g.region=jstr(obj,"region");g.license=jstr(obj,"license");
    g.original=jstr(obj,"original");g.content_id=jstr(obj,"content_id");g.package_type=jstr(obj,"package_type");
    if(source.rfind("https://api.github.com/",0)==0) {
        json_object* flag=nullptr;
        if(json_object_object_get_ex(obj,"draft",&flag)&&json_object_get_boolean(flag))return;
        auto name=jstr(obj,"full_name");
        g.title=name.empty()?jstr(obj,"name"):name;
        auto tag=jstr(obj,"tag_name");
        if(g.title.empty())g.title=tag;
        g.developer=nested(obj,"owner","login");g.license=nested(obj,"license","spdx_id");
        if(!tag.empty()){
            g.developer=nested(obj,"author","login");
            bool pre=json_object_object_get_ex(obj,"prerelease",&flag)&&json_object_get_boolean(flag);
            const auto date=jstr(obj,"published_at");
            g.package_type=pre?"github-prerelease":"github-release";
            if(!date.empty())g.description=clip(date,32)+" ";
            g.description+=(pre?"Предварительная ":"Релиз ")+tag+" "+jstr(obj,"body");
            g.version=tag[0]=='v'?tag.substr(1):tag;
        }
    }
    add(out,std::move(g),source);
}
void xmlRecords(xmlNode* node,const S& location,std::vector<GameMetadata>& out,unsigned depth=0) {
    if(depth>32)return;
    for(;node&&out.size()<500;node=node->next) {
        if(node->type!=XML_ELEMENT_NODE)continue;
        if(tag(node,"item")||tag(node,"entry")||tag(node,"game")){
            GameMetadata g;
            for(auto* c=node->children;c;c=c->next) {
                if(tag(c,"title")||tag(c,"name"))g.title=content(c);
                if(tag(c,"summary")||tag(c,"description"))g.description=content(c);
                if(tag(c,"version"))g.version=content(c);
                if(tag(c,"title_id"))g.title_id=content(c);
                if(tag(c,"developer"))g.developer=clip(content(c),256);
                if(tag(c,"category"))g.category=content(c);
                if(tag(c,"vr"))g.vr=content(c);
                if(tag(c,"cover"))g.cover=content(c);
            }
            add(out,std::move(g),location);
        }else xmlRecords(node->children,location,out,depth+1);
    }
}
}
namespace {
bool loveGamesCard(const S& location){
    return location.rfind("https://love-games1.net/load/igry_dlja_konsolej/igry_dlja_playstation_4/",0)==0||
           location.rfind("https://love-games1.net/load/igry_dlja_konsolej/playstation_4_vr/",0)==0;
}
GameMetadata parseLoveGamesCard(xmlDoc* doc){
    std::unique_ptr<xmlXPathContext,decltype(&xmlXPathFreeContext)> ctx(xmlXPathNewContext(doc),xmlXPathFreeContext);
    check(bool(ctx),"XPath initialization failed");
    auto value=[&](const char* expression){
        std::unique_ptr<xmlXPathObject,decltype(&xmlXPathFreeObject)> obj(xmlXPathEvalExpression(BAD_CAST expression,ctx.get()),xmlXPathFreeObject);
        check(bool(obj)&&obj->type==XPATH_STRING,"Invalid metadata selector");
        return obj->stringval?clip(reinterpret_cast<const char*>(obj->stringval)):S();
    };
    auto title=value("string((//meta[@name='title']/@content)[1])");
    static const std::regex pattern(R"(^\[PS4(\s*VR( Only|\s*\+\s*PS Move)?)?\]\s*(.+) \((CUSA[0-9]{5})\)(?: \[([0-9]{1,2}\.[0-9]{1,2})\])?$)",std::regex::icase);
    std::smatch m;
    check(title.size()<=600&&std::regex_match(title,m,pattern),"Love Games: неизвестный формат названия PS4");
    GameMetadata game;
    game.title=m[3];game.title_id=m[4];game.version=m[5];
    if(!game.version.empty()&&game.version.size()-game.version.find('.')==2)
        game.version.insert(game.version.find('.')+1,1,'0');
    game.category=m[1].matched?"VR_GAME":"GAME";
    const auto story=value("normalize-space(//div[contains(@class,'fstory-content')])");
    if(game.title_id!="CUSA24767"&&game.title_id!="CUSA00001"&&game.title_id!="CUSA11650"&&game.title_id!="CUSA27005"){
        if(m[2].str()==" Only"||game.title_id=="CUSA07210"||story.find("PS VR: Требуется")!=S::npos)
            game.vr="required";
        else if(story.find("PS VR: Поддерживается")!=S::npos)game.vr="optional";
    }
    game.description=value("string((//meta[@name='description']/@content)[1])");
    game.cover=value("string((//link[@rel='image_src']/@href)[1])");
    return game;
}
}
std::vector<GameMetadata> parse_metadata(const std::string& html,const std::string& location) {
 check(!html.empty()&&html.size()<=limit&&html.find('\0')==S::npos,"Invalid metadata size or encoding");
 auto pos=html.find_first_not_of(" \r\n\t");check(pos!=S::npos,"Empty metadata");
 std::vector<GameMetadata> out;
 if(html[pos]=='{'||html[pos]=='[') {
    auto t=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(32),json_tokener_free);
    check(bool(t),"JSON initialization failed");
    json_tokener_set_flags(t.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    Json data(json_tokener_parse_ex(t.get(),html.data(),static_cast<int>(html.size())),json_object_put);
    check(data&&json_tokener_get_error(t.get())==json_tokener_success&&json_tokener_get_parse_end(t.get())==html.size(),"Invalid JSON");
    auto* items=data.get();
    if(json_object_is_type(items,json_type_object)){
        json_object* arr=nullptr;
        if(json_object_object_get_ex(items,"items",&arr))items=arr;
    }
    if(json_object_is_type(items,json_type_array)){
        check(json_object_array_length(items)<=500,"Too many items");
        for(size_t i=0;i<json_object_array_length(items);++i)jsonRecord(json_object_array_get_idx(items,i),location,out);
    }else jsonRecord(items,location,out);
    if(out.empty())json_games(data.get(),out,location);
 }else if(html.compare(pos,5,"<?xml")==0||html.compare(pos,4,"<rss")==0||html.compare(pos,5,"<feed")==0||
          html.compare(pos,6,"<games")==0||html.compare(pos,8,"<catalog")==0) {
    check(html.find("<!DOCTYPE")==S::npos&&html.find("<!ENTITY")==S::npos,"DTD forbidden");
    std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> doc(xmlReadMemory(html.data(),html.size(),nullptr,"UTF-8",XML_PARSE_NONET|XML_PARSE_NOERROR|XML_PARSE_NOWARNING),xmlFreeDoc);
    check(doc&&!doc->intSubset&&!doc->extSubset,"Invalid XML");
    xmlRecords(xmlDocGetRootElement(doc.get()),location,out);
 }else {
    std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)> doc(htmlReadMemory(html.data(),html.size(),nullptr,"UTF-8",HTML_PARSE_NONET|HTML_PARSE_NOERROR|HTML_PARSE_NOWARNING|HTML_PARSE_COMPACT),xmlFreeDoc);
    check(bool(doc),"HTML parse failed");
    if(loveGamesCard(location)){
        add(out,parseLoveGamesCard(doc.get()),location);
        return out;
    }
    GameMetadata page;S heading,doc_title;
    walk(xmlDocGetRootElement(doc.get()),out,page,location,heading,doc_title);
    if(out.empty()){if(page.title.empty())page.title=heading.empty()?doc_title:heading;add(out,std::move(page),location);}
 }
 check(!out.empty(),"no metadata found");return out;
}
// Process a bounded JSON line at a time, independent of the public feed limits.
void visitProject(const S& data,const ProjectRow& consume){
    check(data.size()<=projectLimit&&data.find('\0')==S::npos,"Ошибка размера каталога");
    size_t records=0;
    auto t=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(6),json_tokener_free);
    check(bool(t),"JSON initialization failed");
    json_tokener_set_flags(t.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    size_t count=0;
    for(size_t start=0;start<data.size();){
        auto end=data.find('\n',start);
        if(end==S::npos)end=data.size();
        auto n=end-start;
        check(n>0&&n<=16384,"Повреждена строка каталога");
        json_tokener_reset(t.get());
        auto line=dementre::asciiJson(std::string_view(data.data()+start,n));
        Json row(json_tokener_parse_ex(t.get(),line.data(),int(line.size())),json_object_put);
        check(row&&json_tokener_get_error(t.get())==json_tokener_success&&json_tokener_get_parse_end(t.get())==line.size()&&
              json_object_is_type(row.get(),json_type_object),"Повреждён JSON каталога");
        start=end+1;
        auto get=[&](const char* key){return json_object_object_get(row.get(),key);};
        if(!count){
            count=json_object_get_int(get("count"));
            check(json_object_get_int(get("schema"))==1&&count&&count<=6000,"Ошибка версии каталога");
            continue;
        }
        check(records<count,"Лишняя карточка в каталоге");
        GameMetadata g;
        g.source=projectCatalog;g.title=jstr(row.get(),"title");g.title_id=jstr(row.get(),"title_id");
        g.description=jstr(row.get(),"description");g.cover=jstr(row.get(),"cover");
        // The project feed has only absolute cover addresses, with no HTML base.
        if(g.cover.rfind("https://",0)!=0)g.cover.clear();
        g.version=valid_version(jstr(row.get(),"version"));g.min_fw=valid_version(jstr(row.get(),"min_fw"));
        g.region=jstr(row.get(),"region");
        json_object* mode=nullptr;
        if(json_object_object_get_ex(row.get(),"vr",&mode)){
            g.vr=jstr(row.get(),"vr");
            check(g.vr=="optional"||g.vr=="required","Неверный режим PS VR");
        }
        g.category=(!g.vr.empty()||jstr(row.get(),"category")=="VR_GAME")?"VR_GAME":"GAME";
        check(!g.title.empty()&&g.title.size()<=600&&g.title_id.size()<=16&&g.region.size()<=12,"Неверная карточка");
        g.key=g.title_id+"|"+g.version+"|"+g.region+"|"+g.title;
        if(auto* choices=get("choices")){
            check(json_object_is_type(choices,json_type_array)&&json_object_array_length(choices)<=32,"Ошибка вариантов раздачи");
            for(size_t i=0;i<json_object_array_length(choices);++i){
                auto* item=json_object_array_get_idx(choices,i);
                auto file=jstr(item,"url"),sum=jstr(item,"sha256"),label=jstr(item,"label");
                namespace http=dementre::platform::http;
                check((http::isCatalogReference(file)&&sum.empty())||
                    (http::isCatalogTorrent(file)&&sum.size()==64&&sum.find_first_not_of("0123456789abcdef")==S::npos),
                    "Недопустимая ссылка на раздачу");
                check(label.size()<=150,"Ошибка описания раздачи");
                addTorrentChoice(g.choices,{file,sum,label});
            }
        }
        // Keep magnets outside the HTTP choices so pre-30 clients can
        // continue importing the same index and its existing HTTPS links.
        if(auto* magnets=get("magnets")){
            check(json_object_is_type(magnets,json_type_array)&&
                  json_object_array_length(magnets)+g.choices.size()<=32,"Ошибка вариантов magnet");
            for(size_t i=0;i<json_object_array_length(magnets);++i){
                auto* item=json_object_array_get_idx(magnets,i);
                auto url=S(btihPrefix)+jstr(item,"btih"),label=jstr(item,"label");
                check(catalogMagnet(url)&&!label.empty()&&label.size()<=150,"Ошибка magnet в каталоге");
                addTorrentChoice(g.choices,{url,{},label});
            }
        }
        if(!g.choices.empty()){g.torrent=g.choices.front().url;g.digest=g.choices.front().digest;}
        row.reset();
        consume(std::move(g),count);
        ++records;
    }
    check(count&&records==count,"Каталог загружен не полностью");
}
std::vector<GameMetadata> parseProject(const S& data){
    std::vector<GameMetadata> out;
    std::unordered_set<S> keys;
    visitProject(data,[&](GameMetadata&& g,size_t count){
        if(out.empty())out.reserve(count);
        check(keys.insert(g.key).second,"Повторная карточка в индексе");
        out.push_back(std::move(g));
    });
    return out;
}
enum class Document { Metadata, Poster, Torrent };
static const char* transferError(int value){
    switch(value){
    case CURLE_COULDNT_RESOLVE_HOST:return "Ошибка DNS источника";
    case CURLE_COULDNT_CONNECT:return "Нет соединения с источником";
    case CURLE_OPERATION_TIMEDOUT:return "Истекло время ожидания источника";
    case CURLE_PEER_FAILED_VERIFICATION:return "Не подтверждён TLS сертификат источника";
    case CURLE_SSL_CACERT_BADFILE:return "Не удалось прочитать сертификаты TLS";
    case CURLE_SSL_CONNECT_ERROR:return "Не удалось установить соединение TLS";
    case CURLE_WRITE_ERROR:return "Слишком большой ответ или ошибка записи";
    case CURLE_ABORTED_BY_CALLBACK:return "Запрос отменён";
    default:return "Ошибка загрузки данных источника";
    }
}
DocumentTransferError::DocumentTransferError(int value)
    :std::runtime_error(S(transferError(value))+"  CURL "+std::to_string(value)),code(value){}
static bool torrentType(const S& header){
    auto type=header.substr(0,header.find(';'));
    return type=="application/x-bittorrent"||type=="application/octet-stream"||type=="text/plain";
}
static S torrentRedirect(S dest){
    if(dest.rfind("/_ld/",0)==0)dest="https://love-games1.net"+dest;
    check(dementre::platform::http::isCatalogTorrent(dest),"Неизвестный адрес файла раздачи");
    return dest;
}
static SourceResponse fetchDocument(const S& location,const S& etag,Document kind,const dementre::platform::Checkpoint& step={},const std::atomic<bool>* cancel=nullptr){
    if(cancel&&*cancel)throw std::runtime_error("Запрос отменён");
    const bool reference=kind==Document::Torrent&&dementre::platform::http::isCatalogReference(location);
    check(location.rfind("https://",0)==0&&location.find_first_of("\r\n")==S::npos,"HTTPS page required");
    check(etag.size()<=250&&etag.find_first_of("\r\n")==S::npos,"Invalid ETag");
    if(!etag.empty())check(dementre::platform::http::validTag(etag),"Invalid ETag");
#ifdef DEMENTRE_ORBIS
    if(reference||(kind==Document::Torrent&&(dementre::platform::http::isCatalogTorrent(location)||
                                             dementre::platform::endpoints::homebrewTorrent(location)))){
        if(auto r=dementre::platform::http::open(location,{},0,step)){
            if(reference&&(r->status==301||r->status==302||r->status==303||r->status==307||r->status==308)){
                if(step)step("torrent-redirect");
                auto dest=torrentRedirect(r->headers.location);
                r.reset();
                return fetchDocument(dest,"",kind,step,cancel);
            }
            if(r->status!=200)throw dementre::platform::NativeError("Торрент HTTP",r->status);
            check(torrentType(r->headers.contentType),"Сервер не вернул .torrent");
            if(step)step("http_read");
            auto bytes=r->body(limit,cancel);
            if(step)step("http_close");
            return {std::move(bytes),{},false};
        }
    }
    if(kind==Document::Metadata&&dementre::platform::http::isFeed(location)){
        if(auto r=dementre::platform::http::open(location,etag)){
            if(r->status==304&&!etag.empty())return {{},etag,true};
            check(r->status!=403&&r->status!=429,"Лимит запросов или отказ в доступе");
            if(r->status!=200)throw dementre::platform::NativeError("GitHub HTTP",r->status);
            const auto& type=r->headers.contentType;
            check(type.substr(0,type.find(';'))=="application/json","Ожидался JSON GitHub");
            return {r->body(limit,cancel),r->headers.etag,false};
        }
    }
#endif
    dementre::initialize_network();
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> c(curl_easy_init(),curl_easy_cleanup);
    check(bool(c),"curl handle");
    SourceResponse doc;
    std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> headers(nullptr,curl_slist_free_all);
    if(!etag.empty()){
        headers.reset(curl_slist_append(nullptr,("If-None-Match: "+etag).c_str()));
        check(bool(headers),"Invalid header");curl_easy_setopt(c.get(),CURLOPT_HTTPHEADER,headers.get());
    }
    curl_easy_setopt(c.get(),CURLOPT_URL,location.c_str());
    curl_easy_setopt(c.get(),CURLOPT_PROTOCOLS_STR,"https");
    curl_easy_setopt(c.get(),CURLOPT_FOLLOWLOCATION,0L);
    curl_easy_setopt(c.get(),CURLOPT_CONNECTTIMEOUT,10L);
    curl_easy_setopt(c.get(),CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(c.get(),CURLOPT_TIMEOUT,30L);
    dementre::platform::tls::configure(c.get());
    curl_easy_setopt(c.get(),CURLOPT_USERAGENT,"DementreStore/" DEMENTRE_VERSION);
    curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,location==dementre::platform::endpoints::index?append<projectLimit>:append<>);
    curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&doc.bytes);
    curl_easy_setopt(c.get(),CURLOPT_HEADERFUNCTION,header);
    curl_easy_setopt(c.get(),CURLOPT_HEADERDATA,&doc.etag);
    if(step)step("curl-request");
    if(cancel){
        curl_easy_setopt(c.get(),CURLOPT_TIMEOUT,15L);
        curl_easy_setopt(c.get(),CURLOPT_CONNECTTIMEOUT,6L);
        curl_easy_setopt(c.get(),CURLOPT_NOPROGRESS,0L);
        curl_easy_setopt(c.get(),CURLOPT_XFERINFOFUNCTION,+[](void* flag,curl_off_t,curl_off_t,curl_off_t,curl_off_t)->int{
            return static_cast<const std::atomic<bool>*>(flag)->load()?1:0;
        });
        curl_easy_setopt(c.get(),CURLOPT_XFERINFODATA,cancel);
    }
    auto rc=curl_easy_perform(c.get());
    if(rc!=CURLE_OK)throw DocumentTransferError(rc);
    long status=0;curl_easy_getinfo(c.get(),CURLINFO_RESPONSE_CODE,&status);
    if(reference&&(status==301||status==302||status==303||status==307||status==308)){
        if(step)step("torrent-redirect");
        char* dest=nullptr;
        curl_easy_getinfo(c.get(),CURLINFO_REDIRECT_URL,&dest);
        return fetchDocument(torrentRedirect(dest?dest:""),"",kind,step,cancel);
    }
    if(kind==Document::Torrent&&status!=200)throw dementre::platform::NativeError("Торрент HTTP",int(status));
    if(status==304&&!etag.empty()){doc.unchanged=true;return doc;}
    check(status!=403&&status!=429,"Лимит запросов или отказ в доступе");
    check(status==200,"Сервер не вернул данные");
    char* type=nullptr;curl_easy_getinfo(c.get(),CURLINFO_CONTENT_TYPE,&type);
    check(type&&(kind==Document::Torrent?torrentType(type):kind==Document::Poster?(S(type)=="image/png"||S(type)=="image/jpeg"||S(type)=="image/webp"||S(type)=="application/octet-stream"):(S(type).rfind("text/",0)==0||S(type).rfind("application/json",0)==0||
        S(type).rfind("application/xml",0)==0||S(type).rfind("application/rss+xml",0)==0||
        S(type).rfind("application/atom+xml",0)==0||S(type).rfind("application/xhtml+xml",0)==0)),"Unsupported content type");
    if(!doc.etag.empty()&&!dementre::platform::http::validTag(doc.etag))doc.etag.clear();
    return doc;
}
std::vector<GameMetadata> parse_site(const std::string& location,bool remote) {
 return parse_metadata(remote?fetch_metadata(location,"").bytes:local(location),location);
}

SourceResponse fetch_metadata(const S& url,const S& etag,const std::atomic<bool>* cancel){return fetchDocument(url,etag,Document::Metadata,{},cancel);}
// Do not run network poster decoding and torrent requests in parallel on Orbis.
// Do not register a global mutex destructor before Orbis enters main.
static std::mutex& mediaNetwork(){
    static std::mutex gate;
    return gate;
}
std::string fetchPoster(const S& url){
    std::lock_guard<std::mutex> guard(mediaNetwork());
    return fetchDocument(url,"",Document::Poster).bytes;
}

std::string fetchTorrent(const S& location,const dementre::platform::Checkpoint& step,const std::atomic<bool>* cancel){
    // A cover can still be in flight when the user presses Cross. Do not
    // block cancellation behind the cover's DNS or TLS timeout.
    std::unique_lock<std::mutex> guard(mediaNetwork(),std::defer_lock);
    auto deadline=dementre::platform::Clock::now()+std::chrono::seconds(6);
    bool waiting=false;
    for(;;){
        check(!cancel||!cancel->load(),"Запрос отменён");
        if(guard.try_lock())break;
        if(!waiting&&step)step("torrent-wait");
        waiting=true;
        check(dementre::platform::Clock::now()<deadline,"Сеть занята загрузкой обложки. Повторите запрос");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    return fetchDocument(location,"",Document::Torrent,step,cancel).bytes;
}
namespace {
using Doc=std::unique_ptr<xmlDoc,decltype(&xmlFreeDoc)>;
std::vector<xmlNode*> selectNodes(xmlDoc* doc,const char* expression){
    std::unique_ptr<xmlXPathContext,decltype(&xmlXPathFreeContext)> ctx(xmlXPathNewContext(doc),xmlXPathFreeContext);
    check(bool(ctx),"XPath initialization failed");
    std::unique_ptr<xmlXPathObject,decltype(&xmlXPathFreeObject)> obj(xmlXPathEvalExpression(BAD_CAST expression,ctx.get()),xmlXPathFreeObject);
    check(bool(obj),"XPath evaluation failed");
    std::vector<xmlNode*> nodes;
    if(auto set=obj->nodesetval)for(int i=0;i<set->nodeNr;++i)nodes.push_back(set->nodeTab[i]);
    return nodes;
}
S origin(const S& address){
    if(address.rfind("https://",0)!=0||address.find_first_of("\\ \r\n\t")!=S::npos)return {};
    auto host=address.substr(8,address.find_first_of("/?#",8)-8);
    auto colon=host.find(':');
    auto name=host.substr(0,colon);
    if(colon!=S::npos){
        auto port=host.substr(colon+1);
        if(port.empty()||port.size()>5||port.find_first_not_of("0123456789")!=S::npos||std::stoi(port)>65535)return {};
    }
    if(name.empty()||name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")!=S::npos)return {};
    return "https://"+host;
}
}
std::vector<GameMetadata> crawlCatalog(const S& index,const PageReader& read){
    const auto host=origin(index);
    check(!host.empty(),"Требуется адрес HTTPS каталога издателя");
    auto listing=read(index);
    check(listing.size()<=limit&&listing.find("<!ENTITY")==S::npos,"Invalid index");
    auto start=listing.find_first_not_of(" \t\n\r");
    check(start!=S::npos,"Empty index");
    bool feed=listing.compare(start,5,"<?xml")==0||listing.compare(start,4,"<rss")==0||listing.compare(start,5,"<feed")==0;
    if(feed)check(listing.find("<!DOCTYPE")==S::npos,"DTD forbidden");
    Doc doc(feed?xmlReadMemory(listing.data(),listing.size(),nullptr,nullptr,XML_PARSE_NONET):
        htmlReadMemory(listing.data(),listing.size(),nullptr,"UTF-8",HTML_PARSE_NONET|HTML_PARSE_NOERROR|HTML_PARSE_NOWARNING),xmlFreeDoc);
    check(bool(doc),"Ошибка страницы каталога");
    // Torrent feeds often point <link> straight at a descriptor or a magnet.
    // Read the item's public metadata without following that download URL.
    auto torrents=selectNodes(doc.get(),"//*[local-name()='item'][*[local-name()='enclosure' and @type='application/x-bittorrent'] or *[local-name()='attr' and @name='infohash']]");
    if(feed&&!torrents.empty()){
        std::vector<GameMetadata> result;
        for(auto* item:torrents){
            GameMetadata game;
            bool ps4=false;
            for(auto* child=item->children;child;child=child->next){
                if(tag(child,"title"))game.title=clip(content(child),300);
                if(tag(child,"description"))game.description=clip(content(child));
                if(tag(child,"category")&&clip(content(child))=="PS4")ps4=true;
                if(tag(child,"attr")&&prop(child,"name")=="category"&&prop(child,"value")=="1180")ps4=true;
            }
            if(ps4)game.category="GAME";
            add(result,std::move(game),index);
            if(result.size()==500)break;
        }
        check(!result.empty(),"В RSS трекера нет названий");
        return result;
    }
    auto links=selectNodes(doc.get(),feed?"//*[local-name()='item']/*[local-name()='link'] | //*[local-name()='entry']/*[local-name()='link' and (not(@rel) or @rel='alternate')]":"//a[@data-game-card or @itemprop='url']");
    std::unordered_set<S> visited{index},keys;
    std::vector<GameMetadata> games;
    size_t bytes=listing.size();
    for(auto* link:links){
        auto href=prop(link,"href");
        if(href.empty()&&feed)href=clip(content(link));
        if(href.empty())continue;
        auto page=url(href,index);
        page=page.substr(0,page.find('#'));
        if(origin(page)!=host||!visited.insert(page).second)continue;
        if(visited.size()>13)break;
        auto raw=read(page);
        bytes+=raw.size();check(bytes<=12*1024*1024,"Превышен размер обхода");
        auto cards=parse_metadata(raw,page);
        // File declarations apply only to a single publisher card. A license
        // for its description alone does not grant file distribution rights.
        if(cards.size()==1&&!loveGamesCard(page)){
            Doc detail(htmlReadMemory(raw.data(),raw.size(),nullptr,"UTF-8",HTML_PARSE_NONET|HTML_PARSE_NOERROR|HTML_PARSE_NOWARNING),xmlFreeDoc);
            if(detail)for(auto* a:selectNodes(detail.get(),"//a[@type='application/x-bittorrent' and @data-redistribution='allowed']")){
                auto file=url(prop(a,"href"),page),sum=prop(a,"data-sha256");
                if(origin(file)==host&&sum.size()==64&&sum.find_first_not_of("0123456789abcdef")==S::npos){
                    auto& card=cards.front();
                    if(card.torrent.empty()){card.torrent=file;card.digest=sum;}
                    auto label=clip(content(a),120);
                    addTorrentChoice(card.choices,{file,sum,label.empty()?file:label});
                }
            }
        }
        for(auto& card:cards){
            if(!keys.insert(card.key).second){
                auto prior=std::find_if(games.begin(),games.end(),[&](const auto& game){return game.key==card.key;});
                if(prior!=games.end())for(const auto& choice:card.choices)addTorrentChoice(prior->choices,choice);
                continue;
            }
            check(games.size()<500,"Слишком много карточек");
            games.push_back(std::move(card));
        }
    }
    check(!games.empty(),"В списке нет ссылок на карточки");
    return games;
}

const std::string& archiveGameIndex(){
    static const S endpoint="https://archive.org/advancedsearch.php";
    return endpoint;
}
std::vector<GameMetadata> crawlArchiveGames(const PageReader& read){
    const S query="q=mediatype%3Asoftware+AND+%28subject%3A%22PS4+Games%22+OR+subject%3A%22PlayStation+4+Games%22+OR+%28%28subject%3A%22PlayStation+4%22+OR+subject%3APS4%29+AND+%28subject%3A%22video+games%22+OR+subject%3A%22video+game%22+OR+subject%3A%22PS4+homebrew%22%29%29%29+AND+format%3A%22Archive+BitTorrent%22&output=json&rows=50&sort%5B%5D=identifier+asc&fl%5B%5D=identifier&fl%5B%5D=title&fl%5B%5D=description";
    std::vector<GameMetadata> records;
    std::unordered_set<S> seen;
    for(int page=1;page<=10;++page){
        auto raw=read(archiveGameIndex()+"?"+query+"&page="+std::to_string(page));
        check(!raw.empty()&&raw.size()<=limit,"Некорректный ответ Internet Archive");
        std::unique_ptr<json_tokener,decltype(&json_tokener_free)> parser(json_tokener_new_ex(24),json_tokener_free);
        check(bool(parser),"JSON initialization failed");
        json_tokener_set_flags(parser.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
        Json doc(json_tokener_parse_ex(parser.get(),raw.data(),int(raw.size())),json_object_put);
        check(doc&&json_tokener_get_error(parser.get())==json_tokener_success&&json_tokener_get_parse_end(parser.get())==raw.size(),"Ошибка JSON Internet Archive");
        auto response=json_object_object_get(doc.get(),"response");
        auto docs=json_object_object_get(response,"docs");
        auto total=json_object_object_get(response,"numFound");
        auto start=json_object_object_get(response,"start");
        check(json_object_is_type(docs,json_type_array)&&json_object_is_type(total,json_type_int)&&
              json_object_get_int64(total)>=0&&json_object_is_type(start,json_type_int)&&
              json_object_get_int64(start)==(page-1)*50,"Неверная страница Internet Archive");
        auto count=json_object_array_length(docs);
        check(count<=50&&int64_t(count)>=std::min<int64_t>(50,std::max<int64_t>(0,json_object_get_int64(total)-(page-1)*50)),"Неполная страница Internet Archive");
        for(size_t i=0;i<count;++i){
            auto item=json_object_array_get_idx(docs,i);
            auto key=jstr(item,"identifier"),title=jstr(item,"title");
            if(title.empty()||key.empty()||key.size()>100||key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")!=S::npos||
               key=="."||key==".."||!seen.insert(key).second)continue;
            GameMetadata game;
            game.key=key;game.title=clip(title,300);game.description=jstr(item,"description");
            game.category="UNKNOWN";game.source=archiveGameIndex();
            game.cover="https://archive.org/services/img/"+key;
            records.push_back(std::move(game));
        }
        if(page*50>=json_object_get_int64(total))break;
    }
    return records;
}
