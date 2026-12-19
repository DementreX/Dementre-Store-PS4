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
constexpr const char* api="https://api.github.com/repos/" DEMENTRE_UPDATE_REPO "/releases/latest";
constexpr const char* releases="https://github.com/" DEMENTRE_UPDATE_REPO "/releases/download/";
constexpr uint64_t max_package=512ULL*1024*1024;
void need(bool x,const S& s){if(!x)throw std::runtime_error(s);}
using Json=std::unique_ptr<json_object,decltype(&json_object_put)>;
Json parse(const S& s){
 auto t=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(24),json_tokener_free);
 need(bool(t),"JSON initialization failed");
 json_tokener_set_flags(t.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
 Json j(json_tokener_parse_ex(t.get(),s.data(),static_cast<int>(s.size())),json_object_put);
 need(j&&json_tokener_get_error(t.get())==json_tokener_success&&json_tokener_get_parse_end(t.get())==s.size()&&json_object_get_type(j.get())==json_type_object,"Invalid update JSON");return j;
}
json_object* field(json_object* j,const char* k,json_type t){
 json_object* p=nullptr;need(json_object_object_get_ex(j,k,&p)&&p&&json_object_get_type(p)==t,S("Invalid update field: ")+k);return p;
}
S str(json_object* j,const char* k){auto p=field(j,k,json_type_string);S s(json_object_get_string(p),json_object_get_string_len(p));need(!s.empty()&&s.size()<=256&&s.find('\0')==S::npos,S("Invalid update text: ")+k);return s;}
std::array<int,3> version(S s){
 need(std::regex_match(s,std::regex("v?(0|[1-9][0-9]{0,3})\\.(0|[1-9][0-9]{0,3})\\.(0|[1-9][0-9]{0,3})")),"Invalid release version");
 if(s[0]=='v')s.erase(0,1);
 std::array<int,3> v{};std::stringstream in(s);S p;for(auto& i:v){std::getline(in,p,'.');i=std::stoi(p);}return v;
}
int fw(const S& s){need(std::regex_match(s,std::regex("[0-9]{1,2}\\.[0-9]{2}")),"Invalid firmware");auto n=s.find('.');return std::stoi(s.substr(0,n))*100+std::stoi(s.substr(n+1));}
S read(const fs::path& p,size_t limit){need(fs::is_regular_file(p)&&!fs::is_symlink(p),"Missing or unsafe file: "+p.filename().string());std::ifstream f(p,std::ios::binary);need(bool(f),"Cannot read file");S s(limit+1,'\0');f.read(s.data(),static_cast<std::streamsize>(s.size()));need(!f.bad(),"Read failed");s.resize(static_cast<size_t>(f.gcount()));need(s.size()<=limit,"File exceeds limit");return s;}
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
 need(!tag.empty()&&tag[0]=='v'&&version(tag)>version(DEMENTRE_VERSION),"Update is not newer than installed version");
 need("v"+str(j.get(),"version")==tag,"Release and manifest version mismatch");
 need(fw(firmware)>=fw(str(j.get(),"min_fw")),"Update firmware incompatible");
 need(str(j.get(),"filename")==filename,"Wrong update filename");
 auto hash=str(j.get(),"sha256");need(std::regex_match(hash,std::regex("[0-9a-f]{64}")),"Invalid update SHA-256");
 auto n=json_object_get_int64(field(j.get(),"size",json_type_int));need(n>=4096&&static_cast<uint64_t>(n)<=max_package,"Update size outside limits");
 return {tag,hash,static_cast<uint64_t>(n)};
}
struct CurlGlobal{CurlGlobal(){need(curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK,"Network initialization failed");}~CurlGlobal(){curl_global_cleanup();}};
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
S get(const S& url,size_t limit,bool follow){Buffer b{{},limit};auto c=connect(url,12,follow);curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,append);curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&b);perform(c.get());return b.bytes;}
struct Sink{std::ofstream f;uint64_t left;};
size_t write(char* p,size_t a,size_t b,void* arg){auto& x=*static_cast<Sink*>(arg);if(a&&b>SIZE_MAX/a)return 0;auto n=a*b;if(n>x.left)return 0;x.f.write(p,n);if(!x.f)return 0;x.left-=n;return n;}
void validate_file(const fs::path& p,const Manifest& m){
 need(fs::is_regular_file(p)&&!fs::is_symlink(p)&&fs::file_size(p)==m.size,"Update file size mismatch");
 std::ifstream f(p,std::ios::binary);need(bool(f),"Cannot open update package");char magic[4]{};f.read(magic,4);need(f.gcount()==4&&magic[0]==0x7f&&magic[1]=='C'&&magic[2]=='N'&&magic[3]=='T',"Not a PS4 PKG header");f.seekg(0);
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 need(ctx&&EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"Hash initialization failed");char b[65536];while(f.read(b,sizeof b)||f.gcount())need(EVP_DigestUpdate(ctx.get(),b,static_cast<size_t>(f.gcount()))==1,"Hash update failed");need(f.eof()&&!f.bad(),"Package read failed");
 unsigned char out[EVP_MAX_MD_SIZE];unsigned n=0;need(EVP_DigestFinal_ex(ctx.get(),out,&n)==1,"Hash finalization failed");std::ostringstream s;for(unsigned i=0;i<n;++i)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(out[i]);need(s.str()==m.sha,"Update SHA-256 mismatch");
}
bool missing(const fs::path& p){return fs::symlink_status(p).type()==fs::file_type::not_found;}
void safe_directory(const fs::path& p){if(missing(p))fs::create_directory(p);need(fs::is_directory(p)&&!fs::is_symlink(p),"Unsafe update directory");}
void save(const fs::path& p,const S& bytes){
 std::ofstream f(p,std::ios::binary|std::ios::trunc);need(bool(f),"Cannot write update metadata");f.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));f.close();need(bool(f),"Cannot save update metadata");
}
void stage(const fs::path& root,const Manifest& m,const S& url,const S& manifest,const S& sig){
 auto dir=root/"updates";safe_directory(dir);auto final=dir/m.tag;
 if(!missing(final)){need(fs::is_directory(final)&&!fs::is_symlink(final),"Unsafe update destination");validate_file(final/filename,m);need(read(final/"dementre-update.json",65536)==manifest&&read(final/"dementre-update.sig",64)==sig,"Staged metadata mismatch");return;}
 auto tmp=dir/(m.tag+".partial");need(fs::create_directory(tmp),"Update staging already exists");
 struct Cleanup{fs::path p;~Cleanup(){std::error_code e;fs::remove_all(p,e);}} cleanup{tmp};
 need(fs::space(tmp).available>=m.size,"Insufficient space for update");
 auto p=tmp/filename;Sink s{std::ofstream(p,std::ios::binary|std::ios::trunc),m.size};need(bool(s.f),"Cannot create update package");
 {auto c=connect(url,600,true);curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,write);curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&s);perform(c.get());}
 s.f.close();need(bool(s.f)&&s.left==0,"Incomplete update download");validate_file(p,m);save(tmp/"dementre-update.json",manifest);save(tmp/"dementre-update.sig",sig);need(missing(final),"Update destination already exists");fs::rename(tmp,final);
}
}
Result verify_local_update(const fs::path& root,const S& tag,const S& firmware,const fs::path& manifest,const fs::path& sig,const fs::path& package){
 try{auto m=verify(update_key(root),tag,firmware,read(manifest,65536),read(sig,64));if(!package.empty())validate_file(package,m);return {true,package.empty()?"Verified manifest for "+m.tag:"Verified package for "+m.tag};}catch(const std::exception& e){return {false,e.what()};}
}
Result github_update(const fs::path& root,const S& firmware,bool download){
 try{
  need(fs::is_regular_file(update_key(root))&&!fs::is_symlink(update_key(root)),"Update trust key is not provisioned");
  fw(firmware);CurlGlobal global;auto release=parse(get(api,1024*1024,false));
  need(!json_object_get_boolean(field(release.get(),"draft",json_type_boolean))&&!json_object_get_boolean(field(release.get(),"prerelease",json_type_boolean)),"Not a stable published release");
  auto tag=str(release.get(),"tag_name");need(tag[0]=='v',"Invalid release tag");if(version(tag)<=version(DEMENTRE_VERSION))return {true,"No newer stable release"};
  auto base=S(releases)+tag+"/";auto manifest=get(base+"dementre-update.json",65536,true);auto sig=get(base+"dementre-update.sig",64,true);
  auto m=verify(update_key(root),tag,firmware,manifest,sig);
  if(!download)return {true,"Verified update available: "+m.tag};
  stage(root,m,base+filename,manifest,sig);return {true,"Update staged: "+m.tag+"; console installer not implemented"};
 }catch(const std::exception& e){return {false,e.what()};}
}
}
