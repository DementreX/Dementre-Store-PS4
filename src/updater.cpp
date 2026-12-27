#include "endpoints.hpp"
#include "platform.hpp"
#include "network_runtime.hpp"
#include "native_http.hpp"
#include "release_get.hpp"
#include "trust.hpp"
#include "updater.hpp"
#include "update_proof.hpp"
#include "json_text.hpp"
#include <curl/curl.h>
#include <json-c/json.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <fstream>
#include <memory>
#include <regex>
#include <sqlite3.h>
#include <array>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <thread>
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
constexpr const char* contentId="IV0000-DMTR00700_00-DEMENTRESTORE000";
constexpr const char* filename="Dementre-Store-PS4.pkg";
constexpr const char* api=platform::endpoints::releases;
constexpr const char* releases="https://github.com/" DEMENTRE_UPDATE_REPO "/releases/download/";
constexpr uint64_t max_package=512ULL*1024*1024;
void need(bool x,const S& s){if(!x)throw std::runtime_error(s);}
using Json=std::unique_ptr<json_object,decltype(&json_object_put)>;
Json parse(const S& s,json_type type=json_type_object){
 auto t=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(24),json_tokener_free);
 need(bool(t),"JSON initialization failed");
 const S source=type==json_type_array?"Список релизов GitHub":"Манифест обновления";
 if(s.empty())throw std::runtime_error(source+" пуст");
 if(s.size()>=2&&static_cast<unsigned char>(s[0])==0x1f&&static_cast<unsigned char>(s[1])==0x8b)
    throw std::runtime_error(source+" получен в формате gzip");
 const auto first=s.find_first_not_of(" \t\n\r");
 if(first!=S::npos&&s[first]=='<')throw std::runtime_error(source+" содержит HTML или XML");
 auto ascii=asciiJson(s);
 json_tokener_set_flags(t.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
 Json j(json_tokener_parse_ex(t.get(),ascii.data(),static_cast<int>(ascii.size())),json_object_put);
 const auto end=json_tokener_get_parse_end(t.get());
 need(j&&json_tokener_get_error(t.get())==json_tokener_success&&end==ascii.size(),
      source+" содержит ошибку JSON на байте "+std::to_string(end)+" из "+std::to_string(ascii.size()));
 need(json_object_get_type(j.get())==type,source+" имеет неверную структуру");
 return j;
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
 return DEMENTRE_VERSION;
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
struct PackageSpec{S tag,sha;uint64_t size;};
enum class Purpose {Update,Local,CurrentCopy};
PackageSpec verify(const fs::path& key,const S& tag,const S& firmware,const S& bytes,const S& sig,Purpose use=Purpose::Update){
 const bool offline=use==Purpose::Local;
 if(offline&&sig.size()==64)signature(key,bytes,sig);
 else proof::verify(tag,bytes,sig);
 auto j=parse(bytes);
 need(json_object_get_int64(field(j.get(),"schema",json_type_int))==1,"Unknown update schema");
 need(str(j.get(),"app")=="Dementre-Store-PS4"&&str(j.get(),"platform")=="ps4","Wrong update application or platform");
 if(use==Purpose::CurrentCopy)need(tag=="v"+installed()&&channel(tag)=="alpha","Требуется текущая Alpha");
 else need(!tag.empty()&&tag[0]=='v'&&version(tag)>version(installed()),"Update is not newer than installed version");
 need("v"+str(j.get(),"version")==tag,"Release and manifest version mismatch");
 json_object* declared=nullptr;
 if(json_object_object_get_ex(j.get(),"channel",&declared)||channel(tag)!="stable")
    need(str(j.get(),"channel")==channel(tag),"Wrong update channel");
 need(fw(firmware)>=fw(str(j.get(),"min_fw")),"Update firmware incompatible");
 need(str(j.get(),"filename")==filename,"Wrong update filename");
 json_object* id=nullptr;
 if(!offline||json_object_object_get_ex(j.get(),"content_id",&id))
    need(str(j.get(),"content_id")==contentId,"Wrong update Content ID");
 auto hash=str(j.get(),"sha256");need(std::regex_match(hash,std::regex("[0-9a-f]{64}")),"Invalid update SHA-256");
 auto n=json_object_get_int64(field(j.get(),"size",json_type_int));need(n>=4096&&static_cast<uint64_t>(n)<=max_package,"Update size outside limits");
 return {tag,hash,static_cast<uint64_t>(n)};
}

using Curl=std::unique_ptr<CURL,decltype(&curl_easy_cleanup)>;
Curl connect(const S& url,long timeout){
 Curl c(curl_easy_init(),curl_easy_cleanup);need(bool(c),"Network handle initialization failed");
 curl_easy_setopt(c.get(),CURLOPT_URL,url.c_str());
 curl_easy_setopt(c.get(),CURLOPT_PROTOCOLS_STR,"https");
 curl_easy_setopt(c.get(),CURLOPT_REDIR_PROTOCOLS_STR,"https");
 curl_easy_setopt(c.get(),CURLOPT_FOLLOWLOCATION,0L);
    dementre::platform::tls::configure(c.get());
 curl_easy_setopt(c.get(),CURLOPT_NOSIGNAL,1L);
 curl_easy_setopt(c.get(),CURLOPT_CONNECTTIMEOUT,5L);
 curl_easy_setopt(c.get(),CURLOPT_TIMEOUT,timeout);
 curl_easy_setopt(c.get(),CURLOPT_FAILONERROR,1L);
 curl_easy_setopt(c.get(),CURLOPT_USERAGENT,"Dementre-Store/" DEMENTRE_VERSION);
 curl_easy_setopt(c.get(),CURLOPT_LOW_SPEED_LIMIT,128L);
 curl_easy_setopt(c.get(),CURLOPT_LOW_SPEED_TIME,15L);
 return c;
}
struct Buffer{S bytes;size_t limit;};
size_t append(char* p,size_t a,size_t b,void* arg){auto& x=*static_cast<Buffer*>(arg);if(a&&b>SIZE_MAX/a)return 0;auto n=a*b;if(n>x.limit-x.bytes.size())return 0;try{x.bytes.append(p,n);return n;}catch(...){return 0;}}
S get(const S& url,size_t limit,bool release,Transfer* progress,bool native=true,
      const platform::Checkpoint& checkpoint={},const platform::HttpTrace& observe={}){
 if(progress)progress->checkCancel();
 auto step=[&](const char* name){
    if(progress){progress->checkCancel();progress->trace(name);}
    if(checkpoint)checkpoint(name);
 };
 auto trace=[&](const char* name,int code){
    if(progress)progress->trace(name,code);
    if(observe)observe(name,code);
 };
#ifdef DEMENTRE_ORBIS
 auto* cancel=progress?&progress->cancel:nullptr;
 if(native)try{
    if(!release)return platform::nativeMetadata(url,limit,step,cancel,trace);
    if(auto r=platform::http::open(url,{},0,step,false,trace)){
        if(r->status!=200)throw platform::NativeError("GitHub HTTP",r->status);
        step("http_read");
        auto bytes=r->body(limit,cancel);
        step("http_close");
        return bytes;
    }
 }catch(const platform::http::OversizedHeaders& e){
    // SendRequest failed before the body. The next GET starts at the
    // repository URL, never at an unverified redirect or on a TLS error.
    trace("http-fallback",e.code);
 }
#endif
 (void)native;
 step("curl-request");
 initialize_network();
 Buffer b{{},limit};auto c=connect(url,12);
 curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,append);
 curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&b);
 if(progress){
    curl_easy_setopt(c.get(),CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(c.get(),CURLOPT_XFERINFOFUNCTION,+[](void* arg,curl_off_t,curl_off_t,curl_off_t,curl_off_t)->int{
        return static_cast<Transfer*>(arg)->cancel.load()?1:0;
    });
    curl_easy_setopt(c.get(),CURLOPT_XFERINFODATA,progress);
 }
 auto rc=release?platform::http::releaseGet(c.get(),url,append,nullptr,&b,trace)
                :curl_easy_perform(c.get());
 if(progress)progress->checkCancel();
 long status=0;
 curl_easy_getinfo(c.get(),CURLINFO_RESPONSE_CODE,&status);
 if(rc!=CURLE_OK)trace("curl-code",-int(rc));
 if(status>=400)throw platform::NativeError("GitHub HTTP",int(status));
 need(rc==CURLE_OK,curl_easy_strerror(rc));
 need(status==200,"Ожидался ответ HTTP 200");
 return std::move(b.bytes);
}
void validate_file(const fs::path& p,const PackageSpec& m,const Transfer* progress=nullptr){
 need(platform::storage::size(p)==m.size,"Update file size mismatch");
 std::ifstream f(p,std::ios::binary);need(bool(f),"Cannot open update package");char magic[4]{};f.read(magic,4);need(f.gcount()==4&&magic[0]==0x7f&&magic[1]=='C'&&magic[2]=='N'&&magic[3]=='T',"Not a PS4 PKG header");
 char cid[36]{};
 f.seekg(64);f.read(cid,sizeof(cid));
 need(f.gcount()==sizeof(cid)&&std::memcmp(cid,contentId,sizeof(cid))==0,"Wrong update Content ID");
 f.seekg(0);
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 need(ctx&&EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"Hash initialization failed");
 std::vector<char> b(65536);
 while(f.read(b.data(),b.size())||f.gcount()){
    if(progress)progress->checkCancel();
    need(EVP_DigestUpdate(ctx.get(),b.data(),static_cast<size_t>(f.gcount()))==1,"Hash update failed");
 }
 need(f.eof()&&!f.bad(),"Package read failed");
 unsigned char out[EVP_MAX_MD_SIZE];unsigned n=0;need(EVP_DigestFinal_ex(ctx.get(),out,&n)==1,"Hash finalization failed");std::ostringstream s;for(unsigned i=0;i<n;++i)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(out[i]);need(s.str()==m.sha,"Update SHA-256 mismatch");
}
bool missing(const fs::path& p){return !platform::storage::exists(p);}
void safe_directory(const fs::path& p){platform::storage::directory(p);}
void discardPart(const fs::path& path){
 if(missing(path))return;
 platform::storage::size(path);
 need(!::unlink(path.c_str()),"Не удалось очистить временный PKG");
}
void stage(const fs::path& root,const PackageSpec& m,const S& url,const S& manifest,const S& sig,Transfer& transfer){
 auto dir=root/"updates";safe_directory(dir);auto final=dir/m.tag;
 if(!missing(final)){
    transfer.phase(RequestPhase::Hash,"update-hash");
    safe_directory(final);validate_file(final/filename,m,&transfer);
    need(read(final/"dementre-update.json",65536)==manifest&&read(final/"dementre-update.sig",proof::limit)==sig,"Staged metadata mismatch");
    transfer.checkCancel();
    return;
 }
 auto tmp=dir/(m.tag+".partial");
 safe_directory(tmp);
 const auto p=tmp/filename,meta=tmp/"dementre-update.json",proof=tmp/"dementre-update.sig";
 uint64_t offset=0;
 // Only resume bytes bound to the exact authenticated manifest. Never use
 // the unsigned Preview cache as a prefix for a signed update.
 if(!missing(p)){
    if(!missing(meta)&&!missing(proof)&&read(meta,65536)==manifest&&read(proof,dementre::proof::limit)==sig)
        offset=platform::storage::size(p);
    if(!offset||offset>m.size){discardPart(p);offset=0;}
 }
 if(auto space=platform::storage::space(tmp))need(*space>=m.size-offset,"Недостаточно места для обновления");
 if(!offset){
    platform::storage::replace(meta,manifest);
    platform::storage::replace(proof,sig);
 }else transfer.trace("update-resume",int(offset>>20));
 transfer.checkCancel();
 auto result=dementre::download(url,p,m.size,offset,transfer);
 if(result==DownloadResult::Cancelled)discardPart(p);
 need(result==DownloadResult::Complete,"Загрузка обновления прервана");
 transfer.phase(RequestPhase::Hash,"update-hash");
 try{validate_file(p,m,&transfer);}
 catch(...){transfer.checkCancel();discardPart(p);throw;}
 transfer.phase(RequestPhase::Commit,"update-save");
 need(read(meta,65536)==manifest&&read(proof,dementre::proof::limit)==sig,"Staged metadata mismatch");
 platform::storage::publishNew(tmp,final);
}
}
Result verify_local_update(const fs::path& root,const S& tag,const S& firmware,const fs::path& manifest,const fs::path& sig,const fs::path& package){
 try{auto m=verify(update_key(root),tag,firmware,read(manifest,65536),read(sig,proof::limit),Purpose::Local);if(!package.empty())validate_file(package,m);return {true,package.empty()?"Verified manifest for "+m.tag:"Verified package for "+m.tag};}catch(const std::exception& e){return {false,e.what()};}
}
std::string update_channel(const fs::path& root){
 auto path=root/"updates.channel";
 if(!platform::storage::exists(path))return channel(installed());
 auto value=read(path,12);need(value=="stable"||value=="beta"||value=="alpha","Неверный канал");
 return value;
}
bool alpha_cache_enabled(const fs::path& root){
 auto path=root/"updates.auto-download";
 return !missing(path)&&platform::storage::size(path)==sizeof(alphaCacheMode)-1&&read(path,32)==alphaCacheMode;
}
class InvalidReleaseList : public std::runtime_error { using std::runtime_error::runtime_error; };
ReleaseSelection selectReleases(const S& bytes,const S& selected,const S& current,bool copy){
 // The release API includes long descriptions, uploader objects and large
 // numeric IDs. Project only the fields used for discovery in SQLite JSON1.
 need(!bytes.empty()&&bytes.size()<=1024*1024&&bytes.find('\0')==S::npos,"Некорректный размер списка релизов");
 sqlite3* raw=nullptr;
 int rc=sqlite3_open(":memory:",&raw);
 std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,sqlite3_close);
 need(rc==SQLITE_OK,"Не удалось открыть обработчик списка релизов");
 auto query=[&](const char* sql){
     sqlite3_stmt* stmt=nullptr;
     int result=sqlite3_prepare_v2(db.get(),sql,-1,&stmt,nullptr);
     std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> q(stmt,sqlite3_finalize);
     need(result==SQLITE_OK,"Недоступна обработка JSON SQLite");
     need(sqlite3_bind_text(stmt,1,bytes.data(),int(bytes.size()),SQLITE_STATIC)==SQLITE_OK,"Ошибка чтения списка релизов");
     return q;
 };
 auto valid=query("SELECT CASE WHEN json_valid(?1) THEN json_type(?1)='array' ELSE 0 END");
 if(sqlite3_step(valid.get())!=SQLITE_ROW||!sqlite3_column_int(valid.get(),0))throw InvalidReleaseList("GitHub вернул некорректный список релизов");
 auto rows=query(R"SQL(
 SELECT r.value ->> '$.tag_name', json_type(r.value,'$.prerelease'),
   (SELECT sum(DISTINCT CASE a.value ->> '$.name'
       WHEN 'Dementre-Store-PS4.pkg' THEN 1 WHEN 'dementre-update.json' THEN 2
       WHEN 'dementre-update.sig' THEN 4 WHEN 'SHA256SUMS' THEN 8 ELSE 0 END)
    FROM json_each(r.value,'$.assets') a
    WHERE CASE WHEN a.type='object' THEN
      coalesce(a.value ->> '$.state','uploaded')='uploaded' END),
   json_array_length(r.value,'$.assets'),
   (SELECT a.value ->> '$.size' FROM json_each(r.value,'$.assets') a
    WHERE CASE WHEN a.type='object' THEN a.value ->> '$.name'='Dementre-Store-PS4.pkg'
       AND json_type(a.value,'$.size')='integer' AND a.value ->> '$.state'='uploaded' END),
   (SELECT a.value ->> '$.digest' FROM json_each(r.value,'$.assets') a
    WHERE CASE WHEN a.type='object' THEN a.value ->> '$.name'='Dementre-Store-PS4.pkg' END),
   (SELECT count(*) FROM json_each(r.value,'$.assets') a
    WHERE CASE WHEN a.type='object' THEN a.value ->> '$.state'='uploaded'
       AND a.value ->> '$.browser_download_url'=(?2 || (r.value ->> '$.tag_name') || '/' || (a.value ->> '$.name')) END)
 FROM json_each(?1) r
 WHERE CASE WHEN r.type='object' THEN
   json_type(r.value,'$.tag_name')='text' AND json_type(r.value,'$.draft')='false'
   AND json_type(r.value,'$.assets')='array'
 END)SQL");
 need(sqlite3_bind_text(rows.get(),2,releases,-1,SQLITE_STATIC)==SQLITE_OK,"Ошибка адреса GitHub");
 ReleaseSelection found;
 constexpr int pkg=1,manifest=2,signature=4,checksums=8,complete=pkg|manifest|signature;
 const auto installedVersion=version(current);
 while((rc=sqlite3_step(rows.get()))==SQLITE_ROW){
     auto pre=sqlite3_column_text(rows.get(),1);
     if(!pre||S(reinterpret_cast<const char*>(pre))!=(selected=="stable"?"false":"true"))continue;
     auto text=sqlite3_column_text(rows.get(),0);
     if(!text||sqlite3_column_bytes(rows.get(),0)>32)continue;
     S tag(reinterpret_cast<const char*>(text),sqlite3_column_bytes(rows.get(),0));
     try{
         if(tag.empty()||tag.front()!='v'||channel(tag)!=selected)continue;
         if(copy?tag!="v"+current:version(tag)<=installedVersion)continue;
         const int assets=sqlite3_column_int(rows.get(),2);
         // Never route an incomplete or failed signature check to a manual install.
         if((assets&complete)==complete){
             if(found.update.empty()||version(tag)>version(found.update))found.update=tag;
         }else if(assets==(pkg|checksums)){
             if(!found.manual.empty()&&version(tag)<version(found.manual))continue;
             const bool duplicate=tag==found.manual;
             found.manual=tag;
             found.preview.reset();
             // Only the dedicated two-file Alpha publication is eligible.
             // Partial signing, drafts, extra assets and missing GitHub digests
             // must not enter this path, even if SHA256SUMS exists.
             if(duplicate||selected!="alpha"||sqlite3_column_int(rows.get(),3)!=2||
                sqlite3_column_int(rows.get(),6)!=2||sqlite3_column_type(rows.get(),4)!=SQLITE_INTEGER)continue;
             const auto size=sqlite3_column_int64(rows.get(),4);
             const auto digest=sqlite3_column_text(rows.get(),5);
             if(size<4096||uint64_t(size)>max_package||!digest||sqlite3_column_bytes(rows.get(),5)!=71)continue;
             const S value(reinterpret_cast<const char*>(digest),71);
             if(value.compare(0,7,"sha256:")||value.find_first_not_of("0123456789abcdef",7)!=S::npos)continue;
             found.preview=PreviewOffer{tag,value.substr(7),uint64_t(size),copy};
         }
     }catch(const std::runtime_error&){continue;}
 }
 need(rc==SQLITE_DONE,"Ошибка чтения списка релизов GitHub");
 return found;
}
namespace {
fs::path installerDirectory(const fs::path& root){
#ifdef DEMENTRE_ORBIS
    (void)root;
    return "/data/pkg";
#else
    return root/"pkg";
#endif
}
bool retryDiscovery(int status){
    return status==502||status==504;
}
bool matchesChecksums(const PreviewOffer& offer,const S& bytes){
    return bytes==offer.sha+"  "+filename+"\n";
}
bool canOffer(const ReleaseSelection& found,const S& selected,const S& floor){
    return selected=="alpha"&&found.update.empty()&&found.preview&&
           (floor.empty()||version(found.preview->tag)>version(floor));
}
enum class PreviewDestination {Cache,ConfirmedExport};
// A cached Preview has no authority to enter the installer directory. A
// separate command must rediscover the exact offer and revalidate the file.
Result savePreview(const fs::path& root,const PreviewOffer& offer,Transfer& transfer,PreviewDestination destination){
    namespace io=platform::storage;
    const bool cache=destination==PreviewDestination::Cache;
    need(!cache||(!offer.copy&&alpha_cache_enabled(root)&&io::exists(root/"updates.enabled")),
         "Автозагрузка Alpha отключена");
    const PackageSpec spec{offer.tag,offer.sha,offer.size};
    const S base=S(releases)+offer.tag+"/";
    transfer.phase(RequestPhase::Checksums,"preview-sums");
    need(matchesChecksums(offer,get(base+"SHA256SUMS",256,true,&transfer)),
         "SHA256SUMS не совпадает с данными GitHub");
    const auto dest=installerDirectory(root);
    const auto target=dest/("Dementre-Store-PS4-"+offer.tag+".pkg");
    if(!cache)safe_directory(dest);
    if(io::exists(dest)&&io::exists(target)){
        transfer.phase(RequestPhase::Hash,"preview-existing");
        try{validate_file(target,spec,&transfer);}
        catch(const std::exception&){
            transfer.checkCancel();
            throw std::runtime_error("Другой файл с этим именем в /data/pkg. Файл сохранён без изменений");
        }
        return {true,"PKG "+offer.tag+" уже в /data/pkg. SHA-256 совпадает"};
    }
    const auto dir=root/(offer.copy?"manual-copy":"manual-preview");
    safe_directory(dir);
    const auto tmp=dir/"package.part",id=dir/"package.id";
    uint64_t offset=0;
    if(io::exists(tmp)){
        if(io::exists(id)&&read(id,160)==offer.identity())offset=io::size(tmp);
        if(!offset||offset>offer.size){discardPart(tmp);offset=0;}
    }
    if(!offset)io::replace(id,offer.identity());
    if(auto space=io::space(dir))need(*space>=offer.size-offset,"Недостаточно места для PKG");
    transfer.phase(RequestPhase::Package,"preview-download");
    if(offset)transfer.trace("preview-resume",int(offset>>20));
    try{
        const auto result=download(base+filename,tmp,offer.size,offset,transfer);
        if(result==DownloadResult::Cancelled){discardPart(tmp);return {true,"Загрузка PKG отменена"};}
        if(result==DownloadResult::Paused)return {true,"Загрузка PKG приостановлена"};
        transfer.phase(RequestPhase::Hash,"preview-hash");
        validate_file(tmp,spec,&transfer);
        transfer.phase(RequestPhase::Commit,"preview-save-file");
    }catch(const TransferInterrupted&){
        transfer.trace("preview-partial");
        throw;
    }catch(...){transfer.checkCancel();discardPart(tmp);throw;}
    if(cache){
        transfer.trace("preview-cached");
        return {true,offer.tag+" в кеше. Выберите Скачать обновление и подтвердите передачу"};
    }
    io::publishNew(tmp,target);
    transfer.trace("preview-ready");
    return {true,"PKG "+offer.tag+" в /data/pkg. Закройте магазин и откройте Package Installer"};
}
}
#ifdef DEMENTRE_ORBIS
void checkReleaseHeaders(const platform::Checkpoint& step,const platform::HttpTrace& trace){
    // Same path as manual saving, including the GitHub CDN. This published
    // reference never depends on which version is newest or the REST quota.
    const S expected="44ad3cccb4a6010f5c45344412df23b65496012c4c7fc6889e26f461518e4fd8  Dementre-Store-PS4.pkg\n";
    const S url=S(releases)+"v0.7.0-alpha.27/SHA256SUMS";
    step("probe-sums");
    const auto bytes=get(url,256,true,nullptr,true,step,trace);
    step("probe-compare");
    need(bytes==expected,"SHA256SUMS");
    // Check an actual public release without staging it or changing the
    // anti-rollback floor. This works even after the signing cert expires.
    const S tag="v0.7.0-alpha.38";
    const auto base=S(releases)+tag+"/";
    step("probe-manifest");
    const auto json=get(base+"dementre-update.json",65536,true,nullptr,true,step,trace);
    const auto sig=get(base+"dementre-update.sig",proof::limit,true,nullptr,true,step,trace);
    step("probe-signature");
    proof::verify(tag,json,sig);
    auto rejected=[&](const S& t,const S& bytes,const S& envelope){
        try{proof::verify(t,bytes,envelope);}
        catch(const std::runtime_error&){return true;}
        return false;
    };
    step("probe-tamper");
    need(rejected(tag,json+" ",sig)&&rejected(tag+"0",json,sig)&&rejected(tag,json,sig.substr(0,64)),
         "Нарушена проверка выпуска");
}
void checkPreviewPolicy(const platform::Checkpoint& step){
    step("preview-fixture");
    const S tag="v0.7.0-alpha.25",current="0.7.0-alpha.24";
    const S digest="6bf1c7c1efe0a10fc2777dda60f710223d3a74c60440d31d9b834f0635e52191";
    const S base=S(releases)+tag+"/";
    auto asset=[&](const S& name){
        return R"({"name":")"+name+R"(","state":"uploaded","size":75366400,"digest":"sha256:)"+
            digest+R"(","browser_download_url":")"+base+name+R"("})";
    };
    auto feed=[&](const S& extra){
        return R"([{"tag_name":")"+tag+R"(","draft":false,"prerelease":true,"assets":[)"+
            asset(filename)+","+asset("SHA256SUMS")+extra+"]}]";
    };
    auto select=[&](const S& bytes){return selectReleases(bytes,"alpha",current);};
    auto bytes=feed("");
    auto found=select(bytes);
    need(canOffer(found,"alpha","")&&found.preview->size==75366400&&found.preview->sha==digest&&
         !found.preview->copy&&found.preview->tag==tag,"Alpha release");
    step("preview-integrity");
    const S sums=digest+"  "+filename+"\n";
    need(matchesChecksums(*found.preview,sums)&&!matchesChecksums(*found.preview,sums+sums)&&
         !matchesChecksums(*found.preview,"0"+sums.substr(1)),"SHA256SUMS");
    auto changed=bytes;
    changed[changed.find(digest)]='0';
    auto other=select(changed);
    need(other.preview&&other.preview->identity()!=found.preview->identity(),"Changed digest");
    changed=bytes;
    changed[changed.find(base)]='x';
    need(!select(changed).preview,"Wrong URL");
    step("preview-boundary");
    need(!canOffer(found,"alpha",tag)&&!canOffer(found,"stable","")&&
         !selectReleases(bytes,"alpha",tag.substr(1)).preview&&
         !selectReleases(bytes,"alpha","0.7.0-alpha.26",true).preview,"Version or channel");
    auto copy=selectReleases(bytes,"alpha",tag.substr(1),true);
    need(copy.preview&&copy.preview->copy,"Current Alpha");
    const S manifest=","+asset("dementre-update.json"),sig=","+asset("dementre-update.sig");
    need(!select(feed(manifest)).preview&&!select(feed(sig)).preview,"Incomplete update");
    auto complete=select(feed(manifest+sig));
    need(!complete.preview&&complete.update==tag,"Signed route");
    const auto signedCopy=selectReleases(feed(manifest+sig),"alpha",tag.substr(1),true);
    need(signedCopy.update==tag&&!signedCopy.preview,"Signed copy route");
    auto authenticated=*copy.preview;
    authenticated.authenticated=true;
    need(authenticated.identity()!=copy.preview->identity(),"Copy authorization");
    need(retryDiscovery(504)&&retryDiscovery(502)&&!retryDiscovery(403)&&!retryDiscovery(429),"Retry policy");
    step("preview-headers");
    using namespace platform::http;
    int calls=0;
    auto limited=[&](int32_t id,uint64_t size){
        ++calls;
        return id==7&&size==16384?0:-1;
    };
    need(responseLimit(7,limited,false)==16384&&calls==3,"Header limit");
    calls=0;
    need(responseLimit(8,limited,false)<0&&calls==4,"Default header limit");
    calls=0;
    need(responseLimit(8,limited,true)<0&&calls==1,"Template header limit");
    const S assetURL="https://release-assets.githubusercontent.com/github-production-release-asset/1/2?x="+S(1900,'a');
    const S raw="HTTP/1.1 302 Found\r\nX-Probe: "+S(14000,'b')+"\r\nLocation: "+assetURL+"\r\n\r\n";
    need(parseHeaders(raw).location==assetURL&&isAssetRedirect(assetURL)&&
         !isAssetRedirect("https://example.org/github-production-release-asset/1/2")&&
         !isAssetRedirect(assetURL+"#fragment"),"Redirect policy");
    for(const auto& invalid:{S(headerLimit+1,'a'),S("Location: a\r\nLocation: b\r\n")}){
        bool rejected=false;
        try{parseHeaders(invalid);}catch(const std::runtime_error&){rejected=true;}
        need(rejected,"Invalid header accepted");
    }
}
#endif
Result export_update(const fs::path& root,const S& firmware){
 try{
    namespace io=platform::storage;
    auto tag=read(root/"updates.highest",64);
    need(channel(tag)==update_channel(root)&&tag.front()=='v',"Проверьте канал обновлений");
    auto dir=root/"updates";
    need(io::exists(dir),"Сначала скачайте обновление");safe_directory(dir);
    dir/=tag;need(io::exists(dir),"Нет проверенного обновления этой версии");safe_directory(dir);
    const auto manifest=read(dir/"dementre-update.json",65536);
    auto m=verify(update_key(root),tag,firmware,manifest,read(dir/"dementre-update.sig",proof::limit));
    const auto src=dir/filename;
    validate_file(src,m);
    const auto dest=installerDirectory(root);
    safe_directory(dest);
    const auto target=dest/("Dementre-Store-PS4-"+tag+".pkg");
    if(io::exists(target))validate_file(target,m);
    else{
        if(auto free=io::space(dest))need(*free>=m.size,"Недостаточно места для копии");
        // Never open a public destination for truncation. Recheck the copy
        // inside preview storage before handing it to the system installer.
        const auto tmp=dir/"handoff.tmp";
        io::copyNew(src,tmp,m.size);
        try{
            validate_file(tmp,m);
            io::publishNew(tmp,target);
        }catch(...){::unlink(tmp.c_str());throw;}
    }
    return {true,"PKG "+tag+" в /data/pkg. Закройте магазин и откройте установщик"};
 }catch(const std::exception& e){return {false,e.what()};}
}
Result github_update(const fs::path& root,const S& firmware,UpdateAction action,Transfer* progress,const S& approval){
 try{
  const bool download=action==UpdateAction::Stage||action==UpdateAction::AutoStage;
  const bool copy=action==UpdateAction::Copy||action==UpdateAction::SaveCopy;
  const bool approved=action==UpdateAction::SavePreview||action==UpdateAction::SaveCopy;
  if(progress)progress->phase(RequestPhase::Update,"update-start");
  fw(firmware);
  auto selected=update_channel(root);
  auto highest=root/"updates.highest";
  auto checked=root/"updates.github.checked";
  auto stageChecked=[&](const PackageSpec& m,const S& manifest,const S& sig){
      Transfer local;
      auto& transfer=progress?*progress:local;
      if(action==UpdateAction::AutoStage){
          const auto target=installerDirectory(root)/("Dementre-Store-PS4-"+m.tag+".pkg");
          if(!missing(target)){
              transfer.phase(RequestPhase::Hash,"update-hash");
              validate_file(target,m,&transfer);
              return Result{true,m.tag+" уже в /data/pkg. Закройте магазин для установки"};
          }
      }
      transfer.phase(RequestPhase::Package,"stage-update");
      stage(root,m,S(releases)+m.tag+"/"+filename,manifest,sig,transfer);
      if(action==UpdateAction::AutoStage){
          transfer.checkCancel();
          transfer.phase(RequestPhase::Commit,"update-export");
          return export_update(root,firmware);
      }
      return Result{true,"Пакет проверен "+m.tag+". Выберите передачу в /data/pkg"};
  };
  if(action==UpdateAction::Stage&&!missing(highest)&&!missing(checked)){
      auto tag=read(highest,64);
      // A damaged or interrupted cache can only trigger fresh discovery.
      // Keep binary signatures after the NUL delimiter, outside JSON.
      std::optional<PackageSpec> cached;
      S manifest,sig;
      if(channel(tag)==selected&&version(tag)>version(installed())){
          if(progress)progress->phase(RequestPhase::Signature,"verify-update");
          try{
              const auto bytes=read(checked,65536+1+proof::limit);
              auto end=bytes.find('\0');
              if(end<=65536){
                  manifest=bytes.substr(0,end);
                  sig=bytes.substr(end+1);
                  cached=verify(update_key(root),tag,firmware,manifest,sig);
              }
          }catch(const std::runtime_error&){if(progress)progress->trace("update-cache-invalid");}
      }
      if(cached)return stageChecked(*cached,manifest,sig);
  }
  ReleaseSelection found;
  if(progress)progress->phase(RequestPhase::Releases,"release-list");
  auto discover=[&](bool native){
      auto bytes=get(api,1024*1024,false,progress,native);
      if(progress){progress->checkCancel();progress->trace("release-bytes",int(bytes.size()));}
      return selectReleases(bytes,selected,installed(),copy);
  };
  try{found=discover(true);}
  catch(const platform::NativeError& e){
      if(!retryDiscovery(e.code))throw;
      if(progress)progress->phase(RequestPhase::Retry,"release-retry");
      if(progress)progress->trace("http-code",e.code);
      for(int i=0;i<20;++i){
          if(progress)progress->checkCancel();
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
      }
      if(progress)progress->phase(RequestPhase::Releases,"release-list");
      found=discover(true);
  }
  catch(const InvalidReleaseList&){
#ifdef DEMENTRE_ORBIS
      // Only retry discovery after a completed but unparsable system response.
      found=discover(false);
#else
      throw;
#endif
  }
  const auto& tag=found.update;
  if(progress){progress->checkCancel();progress->trace("update-found",tag.empty()?0:1);}
  const auto floor=missing(highest)?S{}:read(highest,64);
  const bool eligible=canOffer(found,selected,floor);
  const bool signedCopy=copy&&!tag.empty();
  if(approved&&!signedCopy){
      need(eligible&&found.preview->identity()==approval,"Выпуск изменился. Проверьте обновления заново");
      need(fw(firmware)>=1200,"Для Preview нужна прошивка от 12.00");
      Transfer local;
      return savePreview(root,*found.preview,progress?*progress:local,PreviewDestination::ConfirmedExport);
  }
  if(copy)need(eligible||signedCopy,"Копия этой Alpha недоступна на GitHub");
  if(tag.empty()&&!found.manual.empty()&&(floor.empty()||version(found.manual)>version(floor))){
      if(progress)progress->trace("update-manual");
      if(!eligible)return {true,"GitHub "+found.manual+". Только ручная установка с сайта выпуска",{},true};
      if(action==UpdateAction::AutoStage&&alpha_cache_enabled(root)){
          need(fw(firmware)>=1200,"Для Preview нужна прошивка от 12.00");
          Transfer local;
          return savePreview(root,*found.preview,progress?*progress:local,PreviewDestination::Cache);
      }
      if(action==UpdateAction::Stage||copy){
          need(fw(firmware)>=1200,"Для Preview нужна прошивка от 12.00");
          if(progress)progress->trace("preview-offer");
          return {true,"Подтвердите ручное сохранение PKG",{},false,0,found.preview};
      }
      // Do not cache this as "no update": the next explicit press must open
      // confirmation. Checks and unattended staging cannot authorize a Preview.
      return {true,"GitHub "+found.manual+". Для ручного PKG выберите Скачать обновление"};
  }
  if(tag.empty())return {true,"Канал "+selected+". Новых подписанных обновлений нет"+(download?". PKG не скачан":""),{},true};
  if(!floor.empty())need(version(tag)>=version(floor),"Откат версии запрещён");
  if(progress)progress->phase(RequestPhase::Manifest,"manifest");
  auto base=S(releases)+tag+"/";
  auto manifest=get(base+"dementre-update.json",65536,true,progress);
  auto sig=get(base+"dementre-update.sig",proof::limit,true,progress);
  if(progress)progress->phase(RequestPhase::Signature,"verify-update");
  auto m=verify(update_key(root),tag,firmware,manifest,sig,signedCopy?Purpose::CurrentCopy:Purpose::Update);
  if(signedCopy){
      // A copy must never advance the floor or consume a pending update.
      PreviewOffer offer{tag,m.sha,m.size,true,true};
      if(!approved)return {true,"Подтвердите копию текущей Alpha",{},false,0,offer};
      need(offer.identity()==approval,"Выпуск изменился. Проверьте копию заново");
      Transfer local;
      return savePreview(root,offer,progress?*progress:local,PreviewDestination::ConfirmedExport);
  }
  if(progress)progress->phase(RequestPhase::Commit,"update-save");
  platform::storage::replace(highest,tag);
  platform::storage::replace(checked,manifest+'\0'+sig);
  auto metadata=parse(manifest);json_object* changes=nullptr;
  S notes;
  if(json_object_object_get_ex(metadata.get(),"changes",&changes))notes=" "+str(metadata.get(),"changes");
  if(!download)return {true,"Доступно обновление "+m.tag+notes};
  return stageChecked(m,manifest,sig);
 }catch(const platform::http::RateLimited& e){
    if(progress){
        if(e.code)progress->trace("http-code",e.code);
        progress->trace("api-wait",e.retrySeconds);
    }
    return {false,e.what(),{},false,uint32_t(e.retrySeconds)};
 }catch(const platform::NativeError& e){
    if(progress)progress->trace("http-code",e.code);
    return {false,e.what()};
 }catch(const std::exception& e){return {false,e.what()};}
}
}
