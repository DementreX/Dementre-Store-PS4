#include "platform.hpp"
#include "network_runtime.hpp"
#include "updater.hpp"
#include <curl/curl.h>
#include <json-c/json.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <fstream>
#include <memory>
#include <regex>
#include <array>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <cstdint>
namespace fs=std::filesystem;
namespace dementre {
fs::path update_key(const fs::path& root){
#ifdef DEMENTRE_ORBIS
 (void)root; return "/app0/update-trust.pem";
#else
 return root/"update-trust.pem";
#endif
}
namespace {
using S=std::string;
constexpr const char* filename="Dementre-Store-PS4.pkg";
constexpr const char* api="https://api.github.com/repos/" DEMENTRE_UPDATE_REPO "/releases?per_page=20";
constexpr const char* releases="https://github.com/" DEMENTRE_UPDATE_REPO "/releases/download/";
constexpr uint64_t max_package=512ULL*1024*1024;
void need(bool x,const S& s){if(!x)throw std::runtime_error(s);}
using Json=std::unique_ptr<json_object,decltype(&json_object_put)>;
Json parse(const S& s,json_type type=json_type_object){
 auto t=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(24),json_tokener_free);
 need(bool(t),"JSON initialization failed");
 json_tokener_set_flags(t.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
 Json j(json_tokener_parse_ex(t.get(),s.data(),static_cast<int>(s.size())),json_object_put);
 need(j&&json_tokener_get_error(t.get())==json_tokener_success&&json_tokener_get_parse_end(t.get())==s.size()&&json_object_get_type(j.get())==type,"Invalid update JSON");return j;
}
json_object* field(json_object* j,const char* k,json_type t){
 json_object* p=nullptr;need(json_object_object_get_ex(j,k,&p)&&p&&json_object_get_type(p)==t,S("Invalid update field: ")+k);return p;
}
S str(json_object* j,const char* k){auto p=field(j,k,json_type_string);S s(json_object_get_string(p),json_object_get_string_len(p));need(!s.empty()&&s.size()<=256&&s.find('\0')==S::npos,S("Invalid update text: ")+k);return s;}
std::array<int,5> version(const S& text){
 static const std::regex pattern(R"(^v?(0|[1-9][0-9]{0,3})\.(0|[1-9][0-9]{0,3})\.(0|[1-9][0-9]{0,3})(?:-(alpha|beta)\.([1-9][0-9]{0,3}))?$)");
 std::smatch m;
 need(std::regex_match(text,m,pattern),"Invalid release version");
 return {std::stoi(m[1].str()),std::stoi(m[2].str()),std::stoi(m[3].str()),
         m[4]=="alpha"?0:m[4]=="beta"?1:2,m[5].matched?std::stoi(m[5].str()):0};
}
S channel(const S& tag){return std::array<S,3>{"alpha","beta","stable"}[version(tag)[3]];}
S installed(){
#ifdef DEMENTRE_ORBIS
 return DEMENTRE_VERSION "-alpha.1";
#else
 return DEMENTRE_VERSION;
#endif
}
int fw(const S& s){need(std::regex_match(s,std::regex("[0-9]{1,2}\\.[0-9]{2}")),"Invalid firmware");auto n=s.find('.');return std::stoi(s.substr(0,n))*100+std::stoi(s.substr(n+1));}
S read(const fs::path& p,size_t limit){return platform::storage::read(p,limit);}
void signature(const fs::path& keyfile,const S& bytes,const S& sig){
 need(sig.size()==64,"Expected 64-byte Ed25519 signature");auto pem=read(keyfile,16384);
 auto bio=std::unique_ptr<BIO,decltype(&BIO_free)>(BIO_new_mem_buf(pem.data(),static_cast<int>(pem.size())),BIO_free);
 need(bool(bio),"Key buffer failure");
 auto key=std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>(PEM_read_bio_PUBKEY(bio.get(),nullptr,nullptr,nullptr),EVP_PKEY_free);
 need(key&&EVP_PKEY_base_id(key.get())==EVP_PKEY_ED25519,"Expected trusted Ed25519 update key");
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 need(ctx&&EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,key.get())==1,"Signature initialization failed");
 need(EVP_DigestVerify(ctx.get(),reinterpret_cast<const unsigned char*>(sig.data()),sig.size(),reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size())==1,"Update signature invalid");
}
struct Manifest{S tag,sha;uint64_t size;};
Manifest verify(const fs::path& key,const S& tag,const S& firmware,const S& bytes,const S& sig){
 signature(key,bytes,sig);auto j=parse(bytes);
 need(json_object_get_int64(field(j.get(),"schema",json_type_int))==1,"Unknown update schema");
 need(str(j.get(),"app")=="Dementre-Store-PS4"&&str(j.get(),"platform")=="ps4","Wrong update application or platform");
 need(!tag.empty()&&tag[0]=='v'&&version(tag)>version(installed()),"Update is not newer than installed version");
 need("v"+str(j.get(),"version")==tag,"Release and manifest version mismatch");
 json_object* declared=nullptr;
 if(json_object_object_get_ex(j.get(),"channel",&declared)||channel(tag)!="stable")
    need(str(j.get(),"channel")==channel(tag),"Wrong update channel");
 need(fw(firmware)>=fw(str(j.get(),"min_fw")),"Update firmware incompatible");
 need(str(j.get(),"filename")==filename,"Wrong update filename");
 auto hash=str(j.get(),"sha256");need(std::regex_match(hash,std::regex("[0-9a-f]{64}")),"Invalid update SHA-256");
 auto n=json_object_get_int64(field(j.get(),"size",json_type_int));need(n>=4096&&static_cast<uint64_t>(n)<=max_package,"Update size outside limits");
 return {tag,hash,static_cast<uint64_t>(n)};
}

using Curl=std::unique_ptr<CURL,decltype(&curl_easy_cleanup)>;
Curl connect(const S& url,long timeout,bool follow){
 Curl c(curl_easy_init(),curl_easy_cleanup);need(bool(c),"Network handle initialization failed");
 curl_easy_setopt(c.get(),CURLOPT_URL,url.c_str());
 curl_easy_setopt(c.get(),CURLOPT_PROTOCOLS_STR,"https");
 curl_easy_setopt(c.get(),CURLOPT_REDIR_PROTOCOLS_STR,"https");
 curl_easy_setopt(c.get(),CURLOPT_FOLLOWLOCATION,follow?1L:0L);
 curl_easy_setopt(c.get(),CURLOPT_MAXREDIRS,4L);
 curl_easy_setopt(c.get(),CURLOPT_SSL_VERIFYPEER,1L);
 curl_easy_setopt(c.get(),CURLOPT_SSL_VERIFYHOST,2L);
#ifdef DEMENTRE_ORBIS
  curl_easy_setopt(c.get(),CURLOPT_CAINFO,"/app0/ssl/cacert.pem");
#endif
 curl_easy_setopt(c.get(),CURLOPT_NOSIGNAL,1L);
 curl_easy_setopt(c.get(),CURLOPT_CONNECTTIMEOUT,5L);
 curl_easy_setopt(c.get(),CURLOPT_TIMEOUT,timeout);
 curl_easy_setopt(c.get(),CURLOPT_FAILONERROR,1L);
 curl_easy_setopt(c.get(),CURLOPT_USERAGENT,"Dementre-Store/" DEMENTRE_VERSION);
 curl_easy_setopt(c.get(),CURLOPT_LOW_SPEED_LIMIT,128L);
 curl_easy_setopt(c.get(),CURLOPT_LOW_SPEED_TIME,15L);
 return c;
}
void perform(CURL* c){auto rc=curl_easy_perform(c);long status=0;curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);if(status==404)throw std::runtime_error("GitHub release unavailable: repository is private or has no release");need(rc==CURLE_OK,curl_easy_strerror(rc));need(status==200,"Expected HTTP 200");}
struct Buffer{S bytes;size_t limit;};
size_t append(char* p,size_t a,size_t b,void* arg){auto& x=*static_cast<Buffer*>(arg);if(a&&b>SIZE_MAX/a)return 0;auto n=a*b;if(n>x.limit-x.bytes.size())return 0;try{x.bytes.append(p,n);return n;}catch(...){return 0;}}
S get(const S& url,size_t limit,bool follow){
#ifdef DEMENTRE_ORBIS
 if(!follow)return platform::nativeMetadata(url,limit);
#endif
 initialize_network();
 Buffer b{{},limit};auto c=connect(url,12,follow);curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,append);curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&b);perform(c.get());return b.bytes;}
struct Sink{std::ofstream f;uint64_t left;};
size_t write(char* p,size_t a,size_t b,void* arg){auto& x=*static_cast<Sink*>(arg);if(a&&b>SIZE_MAX/a)return 0;auto n=a*b;if(n>x.left)return 0;x.f.write(p,n);if(!x.f)return 0;x.left-=n;return n;}
void validate_file(const fs::path& p,const Manifest& m){
 need(platform::storage::size(p)==m.size,"Update file size mismatch");
 std::ifstream f(p,std::ios::binary);need(bool(f),"Cannot open update package");char magic[4]{};f.read(magic,4);need(f.gcount()==4&&magic[0]==0x7f&&magic[1]=='C'&&magic[2]=='N'&&magic[3]=='T',"Not a PS4 PKG header");f.seekg(0);
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 need(ctx&&EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"Hash initialization failed");std::vector<char> b(65536);while(f.read(b.data(),b.size())||f.gcount())need(EVP_DigestUpdate(ctx.get(),b.data(),static_cast<size_t>(f.gcount()))==1,"Hash update failed");need(f.eof()&&!f.bad(),"Package read failed");
 unsigned char out[EVP_MAX_MD_SIZE];unsigned n=0;need(EVP_DigestFinal_ex(ctx.get(),out,&n)==1,"Hash finalization failed");std::ostringstream s;for(unsigned i=0;i<n;++i)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(out[i]);need(s.str()==m.sha,"Update SHA-256 mismatch");
}
bool missing(const fs::path& p){return !platform::storage::exists(p);}
void safe_directory(const fs::path& p){platform::storage::directory(p);}
void save(const fs::path& p,const S& bytes){
 std::ofstream f(p,std::ios::binary|std::ios::trunc);need(bool(f),"Cannot write update metadata");f.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));f.close();need(bool(f),"Cannot save update metadata");
}
void stage(const fs::path& root,const Manifest& m,const S& url,const S& manifest,const S& sig){
 auto dir=root/"updates";safe_directory(dir);auto final=dir/m.tag;
 if(!missing(final)){safe_directory(final);validate_file(final/filename,m);need(read(final/"dementre-update.json",65536)==manifest&&read(final/"dementre-update.sig",64)==sig,"Staged metadata mismatch");return;}
 auto tmp=dir/(m.tag+".partial");
 safe_directory(tmp);
 for(auto name:{filename,"dementre-update.json","dementre-update.sig"}){
    auto old=tmp/name;
    if(!missing(old)){platform::storage::size(old);need(fs::remove(old),"Не удалось очистить загрузку");}
 }
 if(auto space=platform::storage::space(tmp))need(*space>=m.size,"Insufficient space for update");
 auto p=tmp/filename;Sink s{std::ofstream(p,std::ios::binary|std::ios::trunc),m.size};need(bool(s.f),"Cannot create update package");
 {auto c=connect(url,600,true);curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,write);curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&s);perform(c.get());}
 s.f.close();need(bool(s.f)&&s.left==0,"Incomplete update download");validate_file(p,m);save(tmp/"dementre-update.json",manifest);save(tmp/"dementre-update.sig",sig);need(missing(final),"Update destination already exists");fs::rename(tmp,final);
}
}
Result verify_local_update(const fs::path& root,const S& tag,const S& firmware,const fs::path& manifest,const fs::path& sig,const fs::path& package){
 try{auto m=verify(update_key(root),tag,firmware,read(manifest,65536),read(sig,64));if(!package.empty())validate_file(package,m);return {true,package.empty()?"Verified manifest for "+m.tag:"Verified package for "+m.tag};}catch(const std::exception& e){return {false,e.what()};}
}
std::string update_channel(const fs::path& root){
 auto path=root/"updates.channel";
 if(!platform::storage::exists(path))return "stable";
 auto value=read(path,12);need(value=="stable"||value=="beta"||value=="alpha","Неверный канал");
 return value;
}
std::string candidate(const S& bytes,const S& selected,const S& current){
 auto list=parse(bytes,json_type_array);S best=current;
 for(size_t i=0;i<json_object_array_length(list.get());++i){
    auto* entry=json_object_array_get_idx(list.get(),i);
    if(!json_object_is_type(entry,json_type_object))continue;
    try{
        if(json_object_get_boolean(field(entry,"draft",json_type_boolean)))continue;
        auto tag=str(entry,"tag_name");
        if(tag.front()!='v'||channel(tag)!=selected||version(tag)<=version(best))continue;
        if(bool(json_object_get_boolean(field(entry,"prerelease",json_type_boolean)))!=(selected!="stable"))continue;
        bool pkg=false,manifest=false,sig=false;
        auto assets=field(entry,"assets",json_type_array);
        for(size_t a=0;a<json_object_array_length(assets);++a){
            auto* file=json_object_array_get_idx(assets,a);
            if(!json_object_is_type(file,json_type_object))continue;
            auto name=str(file,"name");
            pkg|=name==filename;manifest|=name=="dementre-update.json";sig|=name=="dementre-update.sig";
        }
        if(pkg&&manifest&&sig)best=tag;
    }catch(const std::runtime_error&){continue;}
 }
 return best==current?S():best;
}
Result github_update(const fs::path& root,const S& firmware,bool download){
 try{
  need(platform::storage::exists(update_key(root)),"Update trust key is not provisioned");
  fw(firmware);
  auto selected=update_channel(root);
  auto tag=candidate(get(api,1024*1024,false),selected,installed());
  if(tag.empty())return {true,"Новых подписанных обновлений нет"};
  auto highest=root/"updates.highest";
  if(!missing(highest))need(version(tag)>=version(read(highest,64)),"Откат версии запрещён");
  auto base=S(releases)+tag+"/";auto manifest=get(base+"dementre-update.json",65536,true);auto sig=get(base+"dementre-update.sig",64,true);
  auto m=verify(update_key(root),tag,firmware,manifest,sig);
  platform::storage::replace(highest,tag);
  auto metadata=parse(manifest);json_object* changes=nullptr;
  S notes;
  if(json_object_object_get_ex(metadata.get(),"changes",&changes))notes=" "+str(metadata.get(),"changes");
  if(!download)return {true,"Доступно обновление "+m.tag+notes};
  stage(root,m,base+filename,manifest,sig);return {true,"Пакет проверен "+m.tag+". Требуется установка вручную"};
 }catch(const std::exception& e){return {false,e.what()};}
}
}
