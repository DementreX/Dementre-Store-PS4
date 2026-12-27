#include "endpoints.hpp"
#include "native_http.hpp"
#include "peer_download.hpp"
#include "network_runtime.hpp"
#include "site_parser.hpp"
#include "store.hpp"
#include "updater.hpp"
#include "utilities.hpp"
#include "waiting.hpp"
#include <sqlite3.h>
#include <json-c/json.h>
#include <curl/curl.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <regex>
#include <vector>
#include <cstdint>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <algorithm>
#include <mutex>
#include <thread>
#include <chrono>
#include "platform.hpp"
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
#endif
namespace io=dementre::platform::storage;
namespace fs=std::filesystem;
using S=std::string;
static void require(bool b,const S& s){if(!b)throw std::runtime_error(s);}
struct SqliteError : std::runtime_error {
 int code;
 SqliteError(int rc,const S& message)
  : std::runtime_error(
     "SQLite ["+std::to_string(rc)+"]: "+message),
    code(rc) {}
 bool corrupted() const noexcept {
  return (code & 255)==SQLITE_CORRUPT ||
         (code & 255)==SQLITE_NOTADB;
 }
};

struct DB {
 sqlite3* p=nullptr;
 fs::path file;
 bool image=false;
 bool catalogWritten=false;
 explicit DB(const fs::path& path,const S* snapshot=nullptr,bool readOnly=false,
             dementre::Transfer* progress=nullptr):file(path) {
#ifdef DEMENTRE_ORBIS
    // The local catalog regression uses SQLite's special in-memory name.
    image=path!=":memory:";
#else
    image=snapshot||std::getenv("DEMENTRE_TEST_DB_IMAGE")!=nullptr;
#endif
    try {
        int rc=readOnly&&!image?sqlite3_open_v2(file.c_str(),&p,SQLITE_OPEN_READONLY,nullptr):
                                sqlite3_open(image?":memory:":file.c_str(),&p);
        if(rc!=SQLITE_OK)throw SqliteError(rc,p?sqlite3_errmsg(p):"open database");
        if(progress)progress->trace("db-handle");
        sqlite3_busy_timeout(p,5000);
        sqlite3_db_config(p,SQLITE_DBCONFIG_DEFENSIVE,1,nullptr);
        exec("PRAGMA trusted_schema=OFF; PRAGMA temp_store=MEMORY; PRAGMA foreign_keys=ON");
        if(image&&(snapshot||io::exists(file))){
            for(auto ext:{"-wal","-shm","-journal"})
                require(!io::exists(file.string()+ext),"SQLite: требуется восстановление журнала");
            std::unique_ptr<unsigned char,decltype(&sqlite3_free)> mem(nullptr,sqlite3_free);
            auto allocate=[&](size_t size){
                if(progress)progress->trace("db-allocate",int(size>>10));
                mem.reset(static_cast<unsigned char*>(sqlite3_malloc64(size)));
                if(size&&!mem)throw std::bad_alloc();
                if(progress)progress->trace("db-read");
                return reinterpret_cast<char*>(mem.get());
            };
            const auto size=snapshot?snapshot->size():io::readInto(file,32*1024*1024,allocate);
            if(snapshot&&size)std::memcpy(allocate(size),snapshot->data(),size);
            require(size>=100&&std::memcmp(mem.get(),"SQLite format 3",16)==0,
                    "SQLite: повреждён заголовок, файл сохранён");
            if(progress)progress->trace("db-attach");
            // With FREEONCLOSE, SQLite also owns the buffer on failure.
            rc=sqlite3_deserialize(p,"main",mem.release(),size,size,
                                   SQLITE_DESERIALIZE_FREEONCLOSE|(readOnly?SQLITE_DESERIALIZE_READONLY:SQLITE_DESERIALIZE_RESIZEABLE));
            if(rc!=SQLITE_OK)throw SqliteError(rc,sqlite3_errmsg(p));
        }
        if(readOnly)exec("PRAGMA query_only=ON");
    } catch(...) {sqlite3_close(p);throw;}
 }
 DB(const DB&)=delete;
 ~DB(){sqlite3_close(p);}
 void save(){
    if(!image)return;
    require(sqlite3_get_autocommit(p),"SQLite: незавершённая транзакция");
    sqlite3_int64 bytes=0;
    // A deserialized image is contiguous. Borrow it until the next DB write.
    auto* data=sqlite3_serialize(p,"main",&bytes,SQLITE_SERIALIZE_NOCOPY);
    std::unique_ptr<unsigned char,decltype(&sqlite3_free)> copy(nullptr,sqlite3_free);
    if(!data){
        copy.reset(sqlite3_serialize(p,"main",&bytes,0));
        data=copy.get();
    }
    require(data&&bytes>=100&&bytes<=32*1024*1024,"SQLite: недопустимый размер");
    if(io::exists(file))io::backup(file,file.string()+".bak",32*1024*1024);
    io::replace(file,reinterpret_cast<const char*>(data),bytes);
 }
 void exec(const char* q){char* e=nullptr; int rc=sqlite3_exec(p,q,nullptr,nullptr,&e);if(rc!=SQLITE_OK){S msg=e?e:"SQL error";sqlite3_free(e);throw SqliteError(rc,msg);}}};
struct St{sqlite3_stmt* p=nullptr;DB& db;St(DB& d,const char* q):db(d){int rc=sqlite3_prepare_v2(d.p,q,-1,&p,nullptr);if(rc!=SQLITE_OK){S msg=sqlite3_errmsg(d.p);sqlite3_finalize(p);throw SqliteError(rc,msg);}}~St(){sqlite3_finalize(p);}void set(int i,const S& s){require(sqlite3_bind_text(p,i,s.c_str(),-1,SQLITE_TRANSIENT)==SQLITE_OK,"bind");}void set(int i,int64_t n){require(sqlite3_bind_int64(p,i,n)==SQLITE_OK,"bind");}bool step(){int r=sqlite3_step(p);if(r!=SQLITE_ROW&&r!=SQLITE_DONE)throw SqliteError(r,sqlite3_errmsg(db.p));return r==SQLITE_ROW;}S str(int i){auto v=sqlite3_column_text(p,i);return v?reinterpret_cast<const char*>(v):"";}int64_t num(int i){return sqlite3_column_int64(p,i);}};
struct Item{S id,title,version,fw,license,kind,uri,sha;int64_t size=0;};
static bool match(const S& s,const char* p){return std::regex_match(s,std::regex(p));}
static int firmware(const S& s){require(match(s,"[0-9]{1,2}\\.[0-9]{2}"),"invalid firmware");auto n=s.find('.');return std::stoi(s.substr(0,n))*100+std::stoi(s.substr(n+1));}
static json_object* field(json_object* j,const char* k,json_type t){json_object* v=nullptr;require(json_object_object_get_ex(j,k,&v)&&v&&json_object_get_type(v)==t,S("invalid field: ")+k);return v;}
static S str(json_object* j,const char* k){auto v=field(j,k,json_type_string);S s(json_object_get_string(v),json_object_get_string_len(v));require(!s.empty()&&s.size()<=4096&&s.find('\0')==S::npos,S("invalid text: ")+k);return s;}
static void check_database(DB& d){
 St q(d,"PRAGMA quick_check(1)");
 require(q.step(),"Database check returned no result");
 auto result=q.str(0);
 if(result!="ok")throw SqliteError(SQLITE_CORRUPT,"Database check failed: "+result);
}

static void schema(DB& d){d.exec("PRAGMA foreign_keys=ON; CREATE TABLE IF NOT EXISTS items(id TEXT PRIMARY KEY,title TEXT NOT NULL,version TEXT NOT NULL,fw TEXT NOT NULL,license TEXT NOT NULL,kind TEXT NOT NULL,uri TEXT NOT NULL,sha TEXT NOT NULL,size INTEGER NOT NULL); CREATE TABLE IF NOT EXISTS queue(id TEXT PRIMARY KEY REFERENCES items(id),state TEXT NOT NULL,error TEXT NOT NULL DEFAULT '');");}
static Item parse(json_object* j){require(j&&json_object_get_type(j)==json_type_object,"entry must be object");Item x{str(j,"id"),str(j,"title"),str(j,"version"),str(j,"min_fw"),str(j,"license"),str(j,"kind"),str(j,"uri"),str(j,"sha256"),json_object_get_int64(field(j,"size",json_type_int))};require(match(x.id,"[A-Za-z0-9][A-Za-z0-9._-]{0,79}"),"invalid id");firmware(x.fw);require(match(x.sha,"[0-9a-f]{64}"),"invalid SHA-256");require(x.size>=4,"invalid size");require(x.kind=="local"||x.kind=="https"||x.kind=="torrent"||x.kind=="magnet","unsupported kind");if(x.kind=="https")require(x.uri.rfind("https://",0)==0,"HTTPS required");if(x.kind=="magnet")require(x.uri.rfind("magnet:?",0)==0,"invalid magnet");if(x.kind=="local"||x.kind=="torrent")require(fs::path(x.uri).is_absolute(),"local source requires absolute path");return x;}
static S read_bounded(const fs::path& path,size_t limit){return io::read(path,limit);}
static void import_bytes(DB& d,const S& bytes,bool builtin=false){
 auto tok=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(32),json_tokener_free);
 require(bool(tok),"JSON parser init");json_tokener_set_flags(tok.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
 std::unique_ptr<json_object,decltype(&json_object_put)> j(json_tokener_parse_ex(tok.get(),bytes.data(),static_cast<int>(bytes.size())),json_object_put);
 require(json_tokener_get_error(tok.get())==json_tokener_success && json_tokener_get_parse_end(tok.get())==bytes.size(),"invalid catalog JSON");
require(j&&json_object_get_type(j.get())==json_type_object,"invalid JSON");require(json_object_get_int(field(j.get(),"schema",json_type_int))==1,"unsupported schema");auto arr=field(j.get(),"items",json_type_array);require(json_object_array_length(arr)<=10000,"too many entries");d.exec("BEGIN IMMEDIATE");try{for(size_t i=0;i<json_object_array_length(arr);++i){auto x=parse(json_object_array_get_idx(arr,i));
 if(builtin&&x.id!="OTYR00001"&&x.id!="JZEP01994"&&x.id!="PSYD00001")continue;
 St s(d,"INSERT INTO items(id,title,version,fw,license,kind,uri,sha,size) VALUES(?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET title=excluded.title,version=excluded.version,fw=excluded.fw,license=excluded.license,kind=excluded.kind,uri=excluded.uri,sha=excluded.sha,size=excluded.size WHERE NOT EXISTS(SELECT 1 FROM queue WHERE queue.id=excluded.id)");s.set(1,x.id);s.set(2,x.title);s.set(3,x.version);s.set(4,x.fw);s.set(5,x.license);s.set(6,x.kind);s.set(7,x.uri);s.set(8,x.sha);s.set(9,x.size);s.step();if(builtin&&!sqlite3_changes(d.p))continue;
 St origin(d,"UPDATE items SET catalog_origin=? WHERE id=?");origin.set(1,builtin?"builtin":"inbox");origin.set(2,x.id);
 require(sqlite3_changes(d.p)==1,"entry already queued; remove queue entry first: "+x.id);origin.step();}d.exec("COMMIT");}catch(...){d.exec("ROLLBACK");throw;}}
static void import(DB& d,const fs::path& path){import_bytes(d,read_bounded(path,8*1024*1024));}
static void verify_catalog_bytes(const fs::path& root,const S& bytes,const S& sig,bool builtin) {
 require(sig.size()==64,"expected raw 64-byte Ed25519 signature");
 const auto pem=read_bounded(root/(builtin?"homebrew.pem":"catalog-trust.pem"),16384);
 auto bio=std::unique_ptr<BIO,decltype(&BIO_free)>(BIO_new_mem_buf(pem.data(),static_cast<int>(pem.size())),BIO_free);
 require(bool(bio),"key buffer init");
 auto key=std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>(PEM_read_bio_PUBKEY(bio.get(),nullptr,nullptr,nullptr),EVP_PKEY_free);
 require(key&&EVP_PKEY_base_id(key.get())==EVP_PKEY_ED25519,"expected pinned Ed25519 public key");
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 require(ctx&&EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,key.get())==1,"signature init failed");
 require(EVP_DigestVerify(ctx.get(),reinterpret_cast<const unsigned char*>(sig.data()),sig.size(),reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size())==1,"catalog signature invalid");
 }
static S verified_catalog(const fs::path& root,const fs::path& path,const fs::path& sigpath,bool builtin) {
 const auto bytes=read_bounded(path,8*1024*1024);const auto sig=read_bounded(sigpath,64);
 verify_catalog_bytes(root,bytes,sig,builtin);
 return bytes;
}
static void import_signed(DB& d,const fs::path& root,const fs::path& path,const fs::path& sigpath,bool builtin=false){
 import_bytes(d,verified_catalog(root,path,sigpath,builtin),builtin);
}
static Item get(DB& d,const S& id){St s(d,"SELECT * FROM items WHERE id=?");s.set(1,id);require(s.step(),"unknown item");return {s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.str(5),s.str(6),s.str(7),s.num(8)};}
static void state(DB& d,const S& id,const S& status,const S& error=""){St s(d,"UPDATE queue SET state=?,error=? WHERE id=?");s.set(1,status);s.set(2,error);s.set(3,id);s.step();}
static S sha256(const fs::path& path,uint64_t size,dementre::Transfer* progress){
 io::Reader file(path,size);
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 require(ctx&&EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"SHA init");
 std::vector<char> buf(65536);
 for(uint64_t left=size;left;){
    if(progress)progress->checkCancel();
    auto n=std::min<uint64_t>(left,buf.size());
    file.read(buf.data(),n);
    require(EVP_DigestUpdate(ctx.get(),buf.data(),n)==1,"SHA update");
    left-=n;
    if(progress)progress->checkedBytes=size-left;
 }
 unsigned char out[EVP_MAX_MD_SIZE];unsigned n=0;
 require(EVP_DigestFinal_ex(ctx.get(),out,&n)==1,"SHA final");
 std::ostringstream s;for(unsigned i=0;i<n;++i)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(out[i]);
 return s.str();
}
#ifdef DEMENTRE_TORRENT
#include "torrent.hpp"
#endif
// A diagnostic root always receives a private destination. No torrent name,
// URL or caller-provided filename can select a path in the installer folder.
static fs::path packageDir(const fs::path& root){
#ifdef DEMENTRE_ORBIS
 if(root=="/data/DementreStore/preview")return "/data/pkg";
#endif
 return root/"pkg";
}
struct PackagePaths {
 fs::path dir,work,legacy;
 explicit PackagePaths(const fs::path& root):dir(packageDir(root)),work(dir/".dementre"),legacy(root/"packages"){
    io::directory(dir);io::directory(work);io::directory(legacy);
 }
 fs::path part(const S& id)const{
    auto old=legacy/(id+".part");
    return io::exists(old)?old:work/(id+".part");
 }
};
static bool packageId(const S& id){
 constexpr auto chars="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
 return !id.empty()&&id.size()<=80&&id.find_first_of(chars)==0&&
        id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")==S::npos&&
        id.rfind("Dementre-Store-PS4",0)!=0;
}
static void checkUtility(const Item& x,const dementre::UtilityRelease& u){
 require(x.kind=="https"&&x.uri==u.url&&x.sha==u.sha&&x.size==u.size&&x.version==u.version&&
         dementre::platform::http::isReleaseFile(x.uri),"Пакет не совпадает с релизом разработчика");
}
static void checkBuiltin(DB& d,const fs::path& root,const Item& x,const fs::path& path){
 St job(d,"SELECT catalog_origin FROM items WHERE id=?");job.set(1,x.id);
 require(job.step(),"Нет записи пакета");
 if(auto u=dementre::utilityRelease(x.id)){
    require(job.str(0)=="utility","Конфликт ID утилиты");
    checkUtility(x,*u);
    io::Reader in(path,uint64_t(x.size));
    char header[100]{};
    in.read(header,sizeof(header));
    require(S(header+71,9)==x.id,"Не совпадает ID утилиты");
    return;
 }
 require(job.str(0)!="utility","Неизвестный выпуск утилиты");
 if(job.str(0)!="builtin")return;
 const auto& id=x.id;
 require(id=="JZEP01994"||id=="PSYD00001"||id=="OTYR00001","Нет разрешения на экспорт");
#ifdef DEMENTRE_ORBIS
 const fs::path app="/app0";
 const auto& fw=dementre::platform::systemInfo().firmware;
#else
 const fs::path app=root/"resources";
 const auto& fw=x.fw;
#endif
 auto data=verified_catalog(app,app/"homebrew.json",app/"homebrew.sig",true);
 std::unique_ptr<json_object,decltype(&json_object_put)> j(json_tokener_parse(data.c_str()),json_object_put);
 require(bool(j),"Ошибка каталога");
 auto* arr=field(j.get(),"items",json_type_array);
 Item item;
 for(size_t i=0;i<json_object_array_length(arr);++i){
    auto x=parse(json_object_array_get_idx(arr,i));
    if(x.id==id){item=x;break;}
 }
 require(item.id==id&&firmware(fw)>=firmware(item.fw),"Пакет несовместим");
 require(item.size==x.size&&item.sha==x.sha,"Файл не совпадает с подписанным каталогом");
 io::Reader in(path,uint64_t(x.size));
 char header[100]{};
 in.read(header,sizeof(header));
 require(std::memcmp(header,"\x7f" "CNT",4)==0&&S(header+64,36).substr(7,9)==id,"Не совпадает идентификатор PKG");
}

static bool validDigest(const S& digest){
 return digest.size()==64&&digest.find_first_not_of("0123456789abcdef")==S::npos;
}
static S descriptorDigest(const S& bytes){
 unsigned char hash[EVP_MAX_MD_SIZE];unsigned n=0;
 require(EVP_Digest(bytes.data(),bytes.size(),hash,&n,EVP_sha256(),nullptr)==1&&n==32,"Ошибка SHA-256");
 constexpr char hex[]="0123456789abcdef";
 S result(64,'0');
 for(unsigned i=0;i<32;++i){result[2*i]=hex[hash[i]>>4];result[2*i+1]=hex[hash[i]&15];}
 return result;
}
static dementre::TorrentPackage load_descriptor(const fs::path& root,const Item& x,dementre::Transfer* progress=nullptr){
 require(validDigest(x.sha)&&x.id=="bt-"+x.sha,"Неверный ID раздачи");
 if(progress)progress->trace("descriptor-open");
 auto bytes=io::read(root/"torrents"/(x.sha+".torrent"),2*1024*1024);
 if(progress){progress->checkCancel();progress->trace("descriptor-sha256",int(bytes.size()));}
 require(descriptorDigest(bytes)==x.sha,"Файл .torrent изменился");
 if(progress)progress->trace("descriptor-parse");
 auto result=dementre::DescriptorReader(bytes).parse();
 if(catalogMagnet(x.uri))require(!result.privateTorrent&&matchesMagnet(x.uri,result.infoHash),
     "Метаданные не совпадают с magnet");
 if(progress)progress->trace("descriptor-ready",int(result.pieces.size()/20));
 require(result.size==uint64_t(x.size),"Размер раздачи изменился");
 return result;
}
static void verify_download(const fs::path& root,const fs::path& path,const Item& x,dementre::Transfer* progress=nullptr) {
 require(packageId(x.id)&&x.size>=4&&validDigest(x.sha),"Некорректная запись PKG");
 require(io::size(path)==static_cast<uint64_t>(x.size),"size mismatch");
 if(progress){progress->checkedBytes=0;progress->total=uint64_t(x.size);progress->verifying=true;}
 if(x.kind=="descriptor"){
    uint64_t reported=0;
    dementre::verifyTorrentPieces(path,load_descriptor(root,x),[&](uint64_t bytes){
        if(!progress)return;
        if(progress->pause||progress->cancel)throw dementre::TransferInterrupted("Проверка остановлена");
        progress->checkedBytes=bytes;
        if(bytes-reported>=(512ull<<20)||bytes==uint64_t(x.size)){
            progress->trace("pkg-checked-mib",int(bytes>>20));
            reported=bytes;
        }
    },root/"packages");
 }
 else require(sha256(path,x.size,progress)==x.sha,"SHA-256 не совпадает");
 io::Reader f(path,uint64_t(x.size));
 char magic[4]{};
 f.read(magic,sizeof(magic));
 require(std::memcmp(magic,"\x7f" "CNT",4)==0,"not a PS4 PKG header");
}

// A matching filename in the shared folder is never an ownership record.
static bool managedPackage(DB& d,const Item& x){
 St q(d,"SELECT 1 FROM app_settings WHERE key=? AND value=?");
 q.set(1,"pkg:"+x.id);q.set(2,x.sha);return q.step();
}
static void clearPackageMark(DB& d,const S& id){
 St q(d,"DELETE FROM app_settings WHERE key=?");q.set(1,"pkg:"+id);q.step();
}
static void rememberPackage(DB& d,const Item& x){
 St q(d,"INSERT OR REPLACE INTO app_settings(key,value) VALUES(?,?)");
 q.set(1,"pkg:"+x.id);q.set(2,x.sha);q.step();
 St job(d,"INSERT INTO queue(id,state) VALUES(?,'verified') ON CONFLICT(id) DO UPDATE SET state='verified',error=''");
 job.set(1,x.id);job.step();
}
static void publishPackage(DB& d,const fs::path& root,const PackagePaths& files,
                           const fs::path& src,const Item& x,dementre::Transfer* progress){
 const auto dst=files.dir/(x.id+".pkg");
 require(!io::exists(dst),"Одноимённый файл в /data/pkg. Оба файла сохранены");
 verify_download(root,src,x,progress);
 checkBuiltin(d,root,x,src);
 if(progress){progress->checkCancel();progress->trace("pkg-rename");}
 // Persist the intent before rename. Even an old file whose queue entry
 // was removed can be reconciled after a power loss between rename and save.
 {St q(d,"INSERT OR REPLACE INTO app_settings(key,value) VALUES(?,?)");
  q.set(1,"pkg:"+x.id);q.set(2,"moving:"+x.sha);q.step();}
 d.save();
 if(progress)progress->checkCancel();
 io::publishNew(src,dst);
 rememberPackage(d,x);
}
static void run(DB& d,const fs::path& root,const S& id,dementre::Transfer* progress=nullptr){
 if(progress)progress->phase(dementre::RequestPhase::Preparing,"fetch-item");
 auto x=get(d,id);
 require(packageId(x.id),"invalid id");
 if(auto u=dementre::utilityRelease(id))checkUtility(x,*u);
 bool resume=false;
 {St s(d,"SELECT state FROM queue WHERE id=?");s.set(1,id);require(s.step(),"enqueue first");
  resume=s.str(0)=="paused"&&(x.kind=="descriptor"||x.kind=="https"||x.kind=="magnet"||x.kind=="torrent");
  require(resume||s.str(0)=="queued"||s.str(0)=="failed","item not ready to fetch");}
 if(progress&&progress->pause){
    state(d,id,"paused");
    progress->trace("fetch-paused");
    return;
 }
 require(!progress||!progress->localOnly,"Передача отключена для локальной проверки");
 if(progress)progress->trace("fetch-path");
 PackagePaths files(root);
 const auto dst=files.dir/(x.id+".pkg"),old=files.legacy/(x.id+".pkg");
 auto tmp=files.part(x.id);
 if(io::exists(old)){
    publishPackage(d,root,files,old,x,progress);return;
 }
 if(io::exists(dst)){
    require(managedPackage(d,x),"Имя PKG уже занято в /data/pkg. Файл сохранён без изменений");
    verify_download(root,dst,x,progress);
    checkBuiltin(d,root,x,dst);
    state(d,id,"verified");return;
 }
 if(resume&&tmp.parent_path()==files.legacy){
    auto moved=files.work/tmp.filename();
    io::publishNew(tmp,moved);
    tmp=moved;
 }
 require(resume||!io::exists(tmp),"staging exists; recover or inspect manually");
 uint64_t offset=resume&&(x.kind=="https"||x.kind=="descriptor")&&io::exists(tmp)?io::size(tmp):0;
 require(offset<=static_cast<uint64_t>(x.size),"Invalid partial file");
 if(progress)progress->trace("fetch-space");
 auto free=io::space(files.dir);if(free)require(*free>=static_cast<uint64_t>(x.size)-offset,"insufficient space");
 if(progress)progress->trace("resume-mib",int(offset>>20));
 if(progress)progress->checkCancel();
 state(d,id,"downloading");d.save();
 try{
    if(progress){
        progress->trace("fetch-saved");
        progress->request=dementre::RequestPhase::Idle;
    }
    if(x.kind=="local"){
        require(io::size(x.uri)==static_cast<uint64_t>(x.size),"local size mismatch");
        io::copyNew(x.uri,tmp,uint64_t(x.size));
    }else if(x.kind=="descriptor"){
        if(progress)progress->trace("fetch-descriptor");
        auto pkg=load_descriptor(root,x,progress);
        dementre::Transfer local;auto& transfer=progress?*progress:local;
        dementre::DownloadResult result;
        if(catalogMagnet(x.uri)||dementre::platform::http::isCatalogReference(x.uri)||dementre::platform::http::isCatalogTorrent(x.uri))
            result=dementre::downloadPeers(pkg,tmp,offset,transfer,files.legacy);
        else if(!pkg.seed.empty())result=dementre::download(pkg.seed,tmp,x.size,offset,transfer);
        else{
#ifdef DEMENTRE_TORRENT
            result=dementre::torrent_download((root/"torrents"/(x.sha+".torrent")).string(),false,tmp,x.size,transfer);
#else
            result=dementre::downloadPeers(pkg,tmp,offset,transfer,files.legacy);
#endif
        }
        if(result!=dementre::DownloadResult::Complete){
            if(result==dementre::DownloadResult::Cancelled&&io::exists(tmp))fs::remove(tmp);
            state(d,id,result==dementre::DownloadResult::Paused?"paused":"queued");return;
        }
    }else if(x.kind=="https"){
        dementre::Transfer local;
        auto result=dementre::download(x.uri,tmp,x.size,offset,progress?*progress:local);
        if(result==dementre::DownloadResult::Paused){state(d,id,"paused");return;}
        if(result==dementre::DownloadResult::Cancelled){
            fs::remove(tmp);state(d,id,"queued");return;
        }
    }else{
#ifdef DEMENTRE_TORRENT
 dementre::Transfer local;
 auto result=dementre::torrent_download(x.uri,x.kind=="magnet",tmp,x.size,progress?*progress:local);
 if(result!=dementre::DownloadResult::Complete){
    state(d,id,result==dementre::DownloadResult::Paused?"paused":"queued");return;
 }
#else
 throw std::runtime_error("torrent backend not built");
#endif
    }
    if(progress)progress->trace("pkg-verify");
    state(d,id,"verifying");
    publishPackage(d,root,files,tmp,x,progress);
 }catch(const dementre::TransferInterrupted& e){
    if(progress&&progress->verifying&&(progress->cancel||progress->pause)){
        if(progress->cancel){fs::remove(tmp);state(d,id,"queued");}
        else state(d,id,"paused");
        return;
    }
    state(d,id,"paused",e.what());throw;
 }catch(const std::bad_alloc&){
    if(progress)progress->trace("fetch-memory",-1);
    state(d,id,"paused","Недостаточно памяти. Файл сохранён");
    throw dementre::TransferInterrupted("Не хватает памяти. Загрузка приостановлена");
 }catch(const std::exception& e){
    // Keep an incomplete or unverified torrent isolated in staging.
    // Only the explicit discard action removes a partial download.
    if(x.kind=="descriptor"||(x.kind=="https"&&io::exists(tmp)&&io::size(tmp)==uint64_t(x.size))){
        if(progress)progress->trace("fetch-preserved",-1);
        state(d,id,"paused",e.what());
        throw;
    }
    state(d,id,"failed",e.what());std::error_code ec;fs::remove(tmp,ec);throw;
 }
}
static void discovered_schema(DB& d){d.exec("CREATE TABLE IF NOT EXISTS discovered(source TEXT NOT NULL, item_key TEXT NOT NULL, title TEXT NOT NULL, description TEXT NOT NULL, cover TEXT NOT NULL, title_id TEXT NOT NULL, version TEXT NOT NULL, fw TEXT NOT NULL, PRIMARY KEY(source,item_key));");}
static void syncCheck(const dementre::Transfer* progress){
 if(progress&&progress->cancel)throw std::runtime_error("Синхронизация отменена");
}
static S indexStamp(const S& digest,size_t rows,size_t choices){
 // Earlier parsers ignored magnets even when the JSONL itself was current.
 return digest+"/"+std::to_string(rows)+"/"+std::to_string(choices)+"/btih1";
}
// Compile the statements once per batch. Only one project JSON record needs
// to be alive at a time, and the temp primary key rejects duplicates.
template<class Produce>
static void writeMetadata(DB& d,const S& location,dementre::Transfer* progress,
                          const S& indexDigest,Produce produce){
 syncCheck(progress);
 d.exec("BEGIN IMMEDIATE");
 size_t rows=0,choices=0;
 try{
    d.exec("CREATE TEMP TABLE IF NOT EXISTS seen(key TEXT PRIMARY KEY);DELETE FROM seen");
    St mark(d,"INSERT INTO seen VALUES(?)");
    St s(d,"INSERT INTO discovered(source,item_key,title,description,cover,title_id,version,fw,category,vr,developer,region,license,original,content_id,package_type,torrent,digest) "
           "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(source,item_key) DO UPDATE SET "
           "title=excluded.title,description=excluded.description,cover=excluded.cover,title_id=excluded.title_id,"
           "version=excluded.version,fw=excluded.fw,category=excluded.category,vr=excluded.vr,developer=excluded.developer,"
           "region=excluded.region,license=excluded.license,original=excluded.original,content_id=excluded.content_id,"
           "package_type=excluded.package_type,torrent=excluded.torrent,digest=excluded.digest");
    St clear(d,"DELETE FROM torrent_choices WHERE source=? AND item_key=?");
    St insert(d,"INSERT INTO torrent_choices(source,item_key,url,digest,label) VALUES(?,?,?,?,?)");
    auto execute=[](St& q){
        q.step();
        require(sqlite3_reset(q.p)==SQLITE_OK,"SQLite: сброс запроса каталога");
    };
    produce([&](const GameMetadata& x,size_t count){
        syncCheck(progress);
        if(!rows&&progress){
            progress->trace("db-write",int(count));
            progress->records=0;
            progress->recordCount=count;
            progress->sync=dementre::SyncPhase::Write;
        }
        mark.set(1,x.key);execute(mark);
        int i=0;
        for(auto* val:{&location,&x.key,&x.title,&x.description,&x.cover,&x.title_id,&x.version,&x.min_fw,
                      &x.category,&x.vr,&x.developer,&x.region,&x.license,&x.original,&x.content_id,&x.package_type,
                      &x.torrent,&x.digest})s.set(++i,*val);
        execute(s);
        clear.set(1,location);clear.set(2,x.key);execute(clear);
        for(const auto& choice:x.choices){
            insert.set(1,location);insert.set(2,x.key);insert.set(3,choice.url);
            insert.set(4,choice.digest);insert.set(5,choice.label);execute(insert);
            ++choices;
        }
        ++rows;
        if(progress){
            progress->records=rows;
            if(!indexDigest.empty()&&(rows==1||rows%256==0||rows==count))
                progress->trace("index-rows",int(rows));
        }
    });
    syncCheck(progress);
    St del(d,"DELETE FROM discovered WHERE source=? AND item_key NOT IN (SELECT key FROM seen)");
    del.set(1,location);del.step();
    if(!indexDigest.empty()){
        St stamp(d,"INSERT OR REPLACE INTO app_settings(key,value) VALUES('project_stamp_v1',?)");
        stamp.set(1,indexStamp(indexDigest,rows,choices));stamp.step();
    }
    syncCheck(progress);
    if(progress){
        progress->sync=dementre::SyncPhase::Refresh;
        progress->trace("db-commit",int(rows));
    }
    d.exec("COMMIT");
    d.catalogWritten=true;
 }catch(...){
    if(!sqlite3_get_autocommit(d.p))d.exec("ROLLBACK");
    if(progress)progress->trace("db-rollback",int(rows));
    throw;
 }
}
static void save_metadata(DB& d,const S& location,const std::vector<GameMetadata>& entries,dementre::Transfer* progress=nullptr){
 writeMetadata(d,location,progress,{},[&](auto put){for(const auto& x:entries)put(x,entries.size());});
}
static S knownProjectDigest(DB& d){
 St counts(d,"SELECT (SELECT count(*) FROM discovered WHERE source=?1),"
             "(SELECT count(*) FROM torrent_choices WHERE source=?1)");
 counts.set(1,projectCatalog);
 if(!counts.step()||!counts.num(0))return {};
 St stamp(d,"SELECT value FROM app_settings WHERE key='project_stamp_v1'");
 if(stamp.step()){
    const S saved=stamp.str(0),digest=saved.substr(0,64);
    if(validDigest(digest)&&saved==indexStamp(digest,counts.num(0),counts.num(1)))return digest;
    return {};
 }
 return {};
}
static bool sameProject(DB& d,const S& digest){
 return validDigest(digest)&&knownProjectDigest(d)==digest;
}
static S parseIndexDigest(S bytes){
 if(bytes.size()==65&&bytes.back()=='\n')bytes.pop_back();
 require(validDigest(bytes),"Недопустимая контрольная сумма индекса");
 return bytes;
}
static void importProject(DB& d,const S& bytes,dementre::Transfer* progress,const S& expected={}){
 syncCheck(progress);
 if(progress)progress->trace("index-hash");
 const auto digest=descriptorDigest(bytes);
 require(expected.empty()||expected==digest,"Индекс изменился во время синхронизации");
 syncCheck(progress);
 if(progress)progress->trace("index-compare");
 if(sameProject(d,digest)){
    syncCheck(progress);
    if(progress)progress->trace("index-unchanged");
    return;
 }
 if(progress)progress->trace("index-parse");
 writeMetadata(d,projectCatalog,progress,digest,[&](auto put){visitProject(bytes,put);});
}
static void discover(DB& d,const S& location,bool remote){
 save_metadata(d,location,parse_site(location,remote));
}
static void list_discovered(DB& d,const S& query){discovered_schema(d);St s(d,"SELECT title,title_id,version,fw,source FROM discovered WHERE instr(lower(title),lower(?))>0 OR ?='' ORDER BY title,source");s.set(1,query);s.set(2,query);while(s.step())std::cout<<s.str(0)<<'\t'<<s.str(1)<<'\t'<<s.str(2)<<'\t'<<s.str(3)<<'\t'<<s.str(4)<<'\n';}

// A single writer protects package staging and queue transitions on Linux.
#ifdef DEMENTRE_ORBIS
// One native process. The SDK's flock shim is not a usable cross-thread lock.
struct StoreLock {
 inline static std::atomic_flag writer=ATOMIC_FLAG_INIT;
 explicit StoreLock(const fs::path&){
    if(writer.test_and_set(std::memory_order_acquire))throw std::runtime_error("База занята. Повторите запрос");
 }
 StoreLock(const StoreLock&)=delete;
 ~StoreLock(){writer.clear(std::memory_order_release);}
};
#else
struct StoreLock {
 int fd=-1;
 explicit StoreLock(const fs::path& root){fd=::open((root/".lock").c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);require(fd>=0,"cannot open store lock");if(flock(fd,LOCK_EX|LOCK_NB)!=0){::close(fd);fd=-1;throw std::runtime_error("store is busy");}}
 ~StoreLock(){if(fd>=0)::close(fd);}
};
#endif
static void source_schema(DB& d){d.exec("CREATE TABLE IF NOT EXISTS sources(name TEXT PRIMARY KEY,location TEXT NOT NULL,kind TEXT NOT NULL,enabled INTEGER NOT NULL DEFAULT 1,last_sync TEXT NOT NULL DEFAULT '',last_error TEXT NOT NULL DEFAULT '');");}
static bool migrate(DB& d) {
 check_database(d);
 int rev=0;
 {St q(d,"PRAGMA user_version");require(q.step(),"SQLite: версия схемы");rev=q.num(0);}
 require(rev<=5,"SQLite: база создана более новой версией");
 if(rev==5)return false;
 d.exec("BEGIN IMMEDIATE");
 try{
    if(rev<2){
    schema(d);source_schema(d);discovered_schema(d);
    d.exec("CREATE INDEX IF NOT EXISTS idx_content ON discovered(title_id,version);"
           "CREATE INDEX IF NOT EXISTS idx_sources ON sources(enabled,name);"
           "CREATE INDEX IF NOT EXISTS idx_jobs ON queue(state);"
           "CREATE TABLE IF NOT EXISTS app_settings(key TEXT PRIMARY KEY,value TEXT NOT NULL);"
           "CREATE TABLE IF NOT EXISTS sync_history(id INTEGER PRIMARY KEY, source TEXT NOT NULL, ok INTEGER NOT NULL, at INTEGER NOT NULL);"
           "ALTER TABLE items ADD COLUMN catalog_origin TEXT NOT NULL DEFAULT 'inbox';");
    for(auto name:{"category","vr","developer","region","license","original","content_id","package_type"})
        d.exec((S("ALTER TABLE discovered ADD COLUMN ")+name+" TEXT NOT NULL DEFAULT ''").c_str());
    d.exec("ALTER TABLE sources ADD COLUMN priority INTEGER NOT NULL DEFAULT 0;"
           "CREATE INDEX IF NOT EXISTS idx_category ON discovered(category,vr);"
           "PRAGMA user_version=2;");
    }
    if(rev<3)d.exec("ALTER TABLE sources ADD COLUMN etag TEXT NOT NULL DEFAULT '';"
           "ALTER TABLE sources ADD COLUMN retry_at INTEGER NOT NULL DEFAULT 0;"
           "PRAGMA user_version=3;");
    if(rev<4)d.exec("ALTER TABLE discovered ADD COLUMN torrent TEXT NOT NULL DEFAULT '';"
           "ALTER TABLE discovered ADD COLUMN digest TEXT NOT NULL DEFAULT '';PRAGMA user_version=4;");
    d.exec("CREATE TABLE game_details(id TEXT PRIMARY KEY REFERENCES items(id),description TEXT NOT NULL,torrent TEXT NOT NULL,digest TEXT NOT NULL); CREATE TABLE torrent_choices(source TEXT,item_key TEXT,url TEXT,digest TEXT,label TEXT,PRIMARY KEY(source,item_key,url,digest),FOREIGN KEY(source,item_key) REFERENCES discovered(source,item_key) ON DELETE CASCADE); INSERT INTO torrent_choices SELECT source,item_key,torrent,digest,torrent FROM discovered WHERE torrent<>''; PRAGMA user_version=5; COMMIT");
 }catch(...){d.exec("ROLLBACK");throw;}
 d.save();
 return true;
}
// Only invoked on explicit confirmation, with StoreLock held. Validate the very
// bytes we will use, never open a possibly damaged file for writing in SQLite.
static void restore_db(const fs::path& root) {
 const auto live=root/"store.db", backup=root/"store.db.bak";
 constexpr size_t limit=32*1024*1024;
 for(const auto* ext:{"-wal","-shm","-journal"})
    require(!io::exists(live.string()+ext),"Сначала сохраните базу и журнал SQLite");
 require(io::exists(backup),"Резервная копия не найдена");
 const S bytes=io::read(backup,limit);
 {
    DB candidate(backup,&bytes);
    check_database(candidate);
    St ver(candidate,"PRAGMA user_version");
    require(ver.step()&&(ver.num(0)==3||ver.num(0)==4||ver.num(0)==5),"Версия резервной копии не поддерживается");
    St layout(candidate,"SELECT i.catalog_origin,q.state,s.etag,d.category,a.value,h.ok FROM items i,queue q,sources s,discovered d,app_settings a,sync_history h LIMIT 0");
    layout.step();
    St fk(candidate,"PRAGMA foreign_key_check");
    require(!fk.step(),"Нарушена целостность связей в копии");
 }
 if(io::exists(live)){
    const S old=io::read(live,limit);
    if(bytes==old)return;
    if(old.size()>=64&&std::memcmp(old.data(),"SQLite format 3",16)==0){
        DB active(live,&old);
        St ver(active,"PRAGMA user_version");
        require(ver.step()&&ver.num(0)<=5,"Нельзя заменить более новую схему");
    }
    fs::path retained;
    for(int i=1;i<=10;++i){
        auto path=root/("store.db.before-restore."+std::to_string(i));
        if(!io::exists(path)){retained=path;break;}
    }
    require(!retained.empty(),"Сохраните предыдущие копии базы");
    io::replace(retained,old);
    require(io::read(retained,limit)==old,"Не удалось проверить сохранённую базу");
 }
 io::replace(live,bytes);
}
static void source_add(DB& d,const S& name,const S& kind,const S& location){
 require(match(name,"[A-Za-z0-9][A-Za-z0-9._-]{0,79}"),"invalid source name");
 require(location.size()<=4096,"source location too long");
 require(kind=="file"||kind=="https"||kind=="crawl","source kind must be file, https or crawl");
 if(kind!="file")require(location.rfind("https://",0)==0,"HTTPS required");
 else require(fs::path(location).is_absolute(),"absolute file path required");
 St s(d,"INSERT INTO sources(name,location,kind) VALUES(?,?,?)");s.set(1,name);s.set(2,location);s.set(3,kind);s.step();
}
static void source_import(DB& d,const fs::path& path){
 auto text=io::read(path,1024*1024);
 std::unique_ptr<json_object,decltype(&json_object_put)> j(json_tokener_parse(text.c_str()),json_object_put);
 require(j&&json_object_get_type(j.get())==json_type_object,"invalid source JSON");
 require(json_object_get_int(field(j.get(),"schema",json_type_int))==1,"unsupported source schema");
 auto arr=field(j.get(),"sources",json_type_array);require(json_object_array_length(arr)<=200,"too many sources");
 d.exec("BEGIN IMMEDIATE");try{for(size_t i=0;i<json_object_array_length(arr);++i){auto e=json_object_array_get_idx(arr,i);require(e&&json_object_get_type(e)==json_type_object,"invalid source entry");source_add(d,str(e,"name"),str(e,"kind"),str(e,"location"));}d.exec("COMMIT");}catch(...){d.exec("ROLLBACK");throw;}
}
static std::pair<S,S> githubLocation(const S& project){
 require(match(project,"[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9][A-Za-z0-9_.-]{0,38}"),"Укажите владелец/проект");
 S name=project;name[name.find('/')]='.';
 return {name,"https://api.github.com/repos/"+project+"/releases?per_page=20"};
}
static void applySources(DB& db,const fs::path& resources,const S& bytes,const S& sig){
 // The catalog public key is independent of the store release key.
 verify_catalog_bytes(resources,bytes,sig,true);
 std::unique_ptr<json_tokener,decltype(&json_tokener_free)> parser(json_tokener_new_ex(8),json_tokener_free);
 require(bool(parser),"Ошибка разбора");
 json_tokener_set_flags(parser.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
 std::unique_ptr<json_object,decltype(&json_object_put)> doc(json_tokener_parse_ex(parser.get(),bytes.data(),int(bytes.size())),json_object_put);
 require(doc&&json_tokener_get_error(parser.get())==json_tokener_success&&
         json_tokener_get_parse_end(parser.get())==bytes.size()&&json_object_is_type(doc.get(),json_type_object),"Ошибка конфигурации");
 require(str(doc.get(),"scope")=="Dementre-Store-PS4/metadata-sources/v1","Неверное назначение подписи");
 auto serial=json_object_get_int64(field(doc.get(),"revision",json_type_int));
 require(serial>0&&serial<=2147483647,"Неверная ревизия");
 auto arr=field(doc.get(),"projects",json_type_array);
 require(json_object_array_length(arr)>0&&json_object_array_length(arr)<=32,"Неверное число источников");
 db.exec("BEGIN IMMEDIATE");
 try{
    St update(db,"INSERT INTO app_settings(key,value) VALUES('sources_revision',?) ON CONFLICT(key) DO UPDATE SET value=excluded.value WHERE CAST(value AS INTEGER)<CAST(excluded.value AS INTEGER)");
    update.set(1,serial);update.step();require(sqlite3_changes(db.p)==1,"Эта или более новая версия уже применена");
    for(size_t i=0;i<json_object_array_length(arr);++i){
        auto* item=json_object_array_get_idx(arr,i);
        require(item&&json_object_is_type(item,json_type_object),"Неверное описание проекта");
        auto location=githubLocation(str(item,"repository"));
        St insert(db,"INSERT INTO sources(name,kind,location,enabled) SELECT ?,'https',?,0 WHERE NOT EXISTS(SELECT 1 FROM sources WHERE lower(location)=lower(?))");
        insert.set(1,location.first);insert.set(2,location.second);insert.set(3,location.second);insert.step();
    }
    db.exec("COMMIT");
 }catch(...){db.exec("ROLLBACK");throw;}
}
static void source_enable(DB& d,const S& name,bool enabled){St s(d,"UPDATE sources SET enabled=? WHERE name=?");s.set(1,int64_t(enabled));s.set(2,name);s.step();require(sqlite3_changes(d.p)==1,"unknown source");}
static void source_list(DB& d){St s(d,"SELECT name,kind,enabled,location,last_sync,last_error FROM sources ORDER BY name");while(s.step())std::cout<<s.str(0)<<'\t'<<s.str(1)<<'\t'<<s.num(2)<<'\t'<<s.str(3)<<'\t'<<s.str(4)<<'\t'<<s.str(5)<<'\n';}
static int source_sync(DB& d,const S& name,dementre::Transfer* progress){
 struct Source{S name,kind,location,etag;};std::vector<Source> all;
 {St s(d,"SELECT name,kind,location,etag FROM sources WHERE enabled=1 AND (?='' OR name=?) ORDER BY priority DESC,name");s.set(1,name);s.set(2,name);while(s.step())all.push_back({s.str(0),s.str(1),s.str(2),s.str(3)});}
 if(!name.empty())require(!all.empty(),"source missing or disabled");
 int failures=0;
 if(progress)progress->sourceCount=all.size();
 for(const auto& x:all){
 if(progress&&progress->cancel)throw std::runtime_error("Синхронизация отменена");
 const auto deadline=dementre::platform::Clock::now()+std::chrono::seconds(45);
 auto request=[&](const S& address,const S& tag){
    require(!progress||!progress->cancel,"Синхронизация отменена");
    require(dementre::platform::Clock::now()<deadline,"Истекло время опроса источника");
    if(progress)progress->trace("source-request",++progress->requests);
    auto doc=fetch_metadata(address,tag,progress?&progress->cancel:nullptr);
    require(!progress||!progress->cancel,"Синхронизация отменена");
    return doc;
 };
 if(progress){progress->requests=0;progress->sync=dementre::SyncPhase::Source;progress->trace("source-index",++progress->sourceIndex);}
 S error;
 try{
    if(x.kind=="https"||x.kind=="crawl"||x.kind=="archive"){
        St cooldown(d,"UPDATE sources SET retry_at=unixepoch()+30 WHERE name=? AND retry_at<=unixepoch()");
        cooldown.set(1,x.name);cooldown.step();
        require(sqlite3_changes(d.p)==1,"Повторите позже");
        if(x.kind=="archive"){
            auto entries=crawlArchiveGames([&](const S& address){return request(address,"").bytes;});
            save_metadata(d,x.location,entries,progress);
        }else if(x.kind=="crawl"){
            bool first=true;
            auto entries=crawlCatalog(x.location,[&](const S& address){
                if(!first)std::this_thread::sleep_for(std::chrono::seconds(1));
                first=false;
                return request(address,"").bytes;
            });
            save_metadata(d,x.location,entries,progress);
        }else{
        auto doc=request(x.location,x.etag);
        if(!doc.unchanged){
            save_metadata(d,x.location,parse_metadata(doc.bytes,x.location),progress);
            St cache(d,"UPDATE sources SET etag=? WHERE name=?");
            cache.set(1,doc.etag);cache.set(2,x.name);cache.step();
        }
        }
    }else save_metadata(d,x.location,parse_site(x.location,false),progress);
 }catch(const std::exception& e){if(progress&&progress->cancel)throw std::runtime_error("Синхронизация отменена");error=e.what();++failures;}
 if(progress){progress->trace("source-result",error.empty()?0:-1);if(progress->log&&!error.empty())progress->log->error(error);}
 St history(d,"INSERT INTO sync_history(source,ok,at) VALUES(?,?,strftime('%s','now'))");
 history.set(1,x.name);history.set(2,int64_t(error.empty()));history.step();
 d.exec("DELETE FROM sync_history WHERE id <= (SELECT max(id)-500 FROM sync_history)");
 St s(d,"UPDATE sources SET last_sync=CASE WHEN ?='' THEN datetime('now') ELSE last_sync END,last_error=? WHERE name=?");s.set(1,error);s.set(2,error);s.set(3,x.name);s.step();std::cout<<x.name<<": "<<(error.empty()?"OK":error)<<'\n';}
 return failures;
}
static void source_remove(DB& d,const S& name){
 d.exec("BEGIN IMMEDIATE");try{S loc;{St s(d,"SELECT location FROM sources WHERE name=?");s.set(1,name);require(s.step(),"unknown source");loc=s.str(0);}
 {St s(d,"DELETE FROM sources WHERE name=?");s.set(1,name);s.step();}
 discovered_schema(d);{St s(d,"DELETE FROM discovered WHERE source=? AND NOT EXISTS(SELECT 1 FROM sources WHERE location=?)");s.set(1,loc);s.set(2,loc);s.step();}d.exec("COMMIT");}catch(...){d.exec("ROLLBACK");throw;}
}
static void list_items(DB& d,const S& q){St s(d,"SELECT id,title,version,fw,kind,size FROM items WHERE instr(lower(title),lower(?))>0 OR ?='' ORDER BY title,id");s.set(1,q);s.set(2,q);while(s.step())std::cout<<s.str(0)<<'\t'<<s.str(1)<<'\t'<<s.str(2)<<'\t'<<s.str(3)<<'\t'<<s.str(4)<<'\t'<<s.num(5)<<'\n';}
static void enqueue(DB& d,const S& id,const S& fw){auto x=get(d,id);require(firmware(fw)>=firmware(x.fw),"firmware incompatible");St s(d,"INSERT INTO queue(id,state) VALUES(?,'queued')");s.set(1,x.id);s.step();}
static void queue_list(DB& d){St s(d,"SELECT id,state,error FROM queue ORDER BY rowid");while(s.step())std::cout<<s.str(0)<<'\t'<<s.str(1)<<'\t'<<s.str(2)<<'\n';}
static int fetch_all(DB& d,const fs::path& root){std::vector<S> ids;{St s(d,"SELECT id FROM queue WHERE state='queued' ORDER BY rowid");while(s.step())ids.push_back(s.str(0));}int failures=0;for(auto& id:ids){try{run(d,root,id);}catch(const std::exception& e){++failures;std::cerr<<id<<": "<<e.what()<<'\n';}}return failures;}
static S recover(DB& d,const fs::path& root,dementre::Transfer* progress=nullptr){
 if(progress)progress->phase(dementre::RequestPhase::Packages,"pkg-scan");
 PackagePaths files(root);
 struct Entry{S id,status,mark;};
 std::vector<Entry> rows;
 {St q(d,"SELECT items.id,queue.state,a.value FROM items LEFT JOIN queue USING(id) "
         "LEFT JOIN app_settings a ON a.key='pkg:'||items.id");
  while(q.step())rows.push_back({q.str(0),q.str(1),q.str(2)});}
 unsigned moved=0,errors=0;
 for(const auto& row:rows){
    if(progress)progress->checkCancel();
    const auto& id=row.id;
    if(!packageId(id))continue;
    const bool interrupted=row.status=="downloading"||row.status=="verifying";
    const auto old=files.legacy/(id+".pkg"),dst=files.dir/(id+".pkg");
    try{
        if(io::exists(old)){
            if(progress)progress->trace("pkg-migrate");
            publishPackage(d,root,files,old,get(d,id),progress);
            ++moved;continue;
        }
        if(!interrupted&&row.status!="verified"&&row.mark.rfind("moving:",0)!=0)continue;
        auto x=get(d,id);
        if(io::exists(dst)){
            if(row.mark=="moving:"+x.sha){
                verify_download(root,dst,x,progress);
                checkBuiltin(d,root,x,dst);
                rememberPackage(d,x);++moved;continue;
            }
            if(row.mark==x.sha&&io::size(dst)==uint64_t(x.size)){
                if(interrupted)state(d,id,"verified");
                continue;
            }
            throw std::runtime_error("В /data/pkg другой файл. Перезапись запрещена");
        }
        clearPackageMark(d,id);
        auto tmp=files.part(id);
        if(x.kind=="descriptor"||(x.kind=="https"&&io::exists(tmp))){
            auto saved=io::exists(tmp)?io::size(tmp):0;
            state(d,id,"paused",saved<=uint64_t(x.size)?"Загрузка прервана. Крест - продолжить":"Некорректный размер. Файл сохранён");
            continue;
        }
#ifdef DEMENTRE_TORRENT
        if((x.kind=="torrent"||x.kind=="magnet")&&io::exists(tmp.string()+".torrent-work")){
            state(d,id,"paused");continue;
        }
#endif
        state(d,id,"failed","Пакет отсутствует. Крест - скачать заново");
    }catch(const std::exception& e){
        if(progress){progress->checkCancel();progress->trace("pkg-move-error",-1);}
        ++errors;
        if(!row.status.empty())state(d,id,row.status=="verified"?"verified":interrupted?"paused":row.status,e.what());
    }
 }
 if(progress)progress->trace("pkg-moved",int(moved));
 if(!moved&&!errors)return "Каталог готов";
 return "Перенесено в /data/pkg  "+std::to_string(moved)+"   Ошибок  "+std::to_string(errors);
}
static void deletePackage(DB& d,const fs::path& root,const S& id,const S& location,dementre::Transfer* progress){
 require(packageId(id),"Недопустимый ID пакета");
 {St q(d,"SELECT 1 FROM queue WHERE id=? AND state='verified'");q.set(1,id);
  require(q.step(),"Выберите готовую загрузку");}
 const auto x=get(d,id);
 const bool published=managedPackage(d,x);
 require(location==(published?"pkg":"legacy"),"Положение файла изменилось. Обновите список");
 PackagePaths files(root);
 const auto path=(published?files.dir:files.legacy)/(id+".pkg");
 if(progress)progress->phase(dementre::RequestPhase::Packages,"pkg-delete-check");
 // The shared directory can change outside the store. Validate the selected
 // bytes, including boundary pieces, before removing only this package.
 const auto before=io::identity(path);
 verify_download(root,path,x,progress);
 if(progress)progress->phase(dementre::RequestPhase::Commit,"pkg-delete-file");
 require(io::identity(path)==before,"Файл изменился во время проверки");
#ifdef DEMENTRE_ORBIS
 const auto rc=sceKernelUnlink(path.c_str());
 if(rc)throw dementre::platform::NativeError("pkg-delete-file",rc);
#else
 require(::unlink(path.c_str())==0,"Не удалось удалить PKG");
#endif
 clearPackageMark(d,id);
 St q(d,"DELETE FROM queue WHERE id=?");q.set(1,id);q.step();
 if(x.kind=="descriptor"){
    for(const char* suffix:{".prefix",".suffix"})::unlink((files.legacy/(id+suffix)).c_str());
 }
}
static void storage(const fs::path& root){auto s=fs::space(root);std::cout<<"capacity\t"<<s.capacity<<"\navailable\t"<<s.available<<"\n";}
static void help(){std::cout<<"Dementre Store " DEMENTRE_VERSION " (desktop prototype)\n"
 "import FILE | import-signed FILE SIGNATURE | list [QUERY] | enqueue ID FW | queue | fetch ID | fetch-all | recover | remove ID | storage\n"
 "update-check FW | update-stage FW | update-verify TAG FW MANIFEST SIGNATURE [PACKAGE] | update-toggle | update-auto-download | update-alpha-cache\n"
 "discover HTTPS_URL | discover-file HTML | discovered [QUERY]\n"
 "source-add NAME file|https LOCATION | source-import FILE | sources | source-enable NAME 0|1 | source-sync [NAME] | source-remove NAME\n";}
namespace dementre {
static constexpr char jazzDigest[]="cc6f73186cb3a05f158a94b86df22a21d1a043628b20be6ea224ac5014ff1c10";
void verifyTorrentProbe(const S& bytes){
    require(bytes.size()==802&&descriptorDigest(bytes)==jazzDigest,"SHA-256 тестового .torrent не совпадает");
    const auto pkg=DescriptorReader(bytes).parse();
    require(pkg.size==7405568&&pkg.pieceSize==262144&&pkg.pieces.size()==29*20&&
            !pkg.multi&&!pkg.privateTorrent&&platform::http::isReleaseFile(pkg.seed),"Неверное содержимое .torrent");
}
namespace {
struct Setting {
    const char* name;
    unsigned Preferences::*member;
    std::vector<unsigned> options;
};
const std::vector<Setting>& choices(){
    static const std::vector<Setting> all={
        {"sync_minutes",&Preferences::syncMinutes,{0,15,60,360,1440}},
        {"download_kib",&Preferences::downloadKiB,{0,512,1024,2048,5120,10240}},
        {"upload_kib",&Preferences::uploadKiB,{0,64,128,256,512,1024}},
        {"log_level",&Preferences::logLevel,{1,2,0}}
    };
    return all;
}
Preferences preferences(DB& db){
    Preferences result;
    St s(db,"SELECT key,value FROM app_settings WHERE key IN ('sync_minutes','download_kib','upload_kib','log_level')");
    while(s.step()){
        for(const auto& item:choices())if(s.str(0)==item.name)
            for(unsigned value:item.options)if(s.str(1)==std::to_string(value))result.*item.member=value;
    }
    return result;
}
void changeSetting(DB& db,const S& key){
    if(key=="defaults"){
        db.exec("DELETE FROM app_settings WHERE key IN ('sync_minutes','download_kib','upload_kib','log_level')");
        return;
    }
    for(const auto& item:choices())if(key==item.name){
        const auto current=preferences(db).*item.member;
        auto pos=std::find(item.options.begin(),item.options.end(),current);
        if(pos==item.options.end()||++pos==item.options.end())pos=item.options.begin();
        St set(db,"INSERT OR REPLACE INTO app_settings(key,value) VALUES(?,?)");
        set.set(1,key);set.set(2,std::to_string(*pos));set.step();return;
    }
    throw std::runtime_error("Неизвестный параметр");
}
}
static int dispatch(DB& d,const fs::path& root,const std::vector<S>& a,Transfer* progress,S& queued){
 require(!a.empty(),"missing command");const auto& cmd=a[0];auto n=a.size();
 if(cmd=="settings"&&n==2)changeSetting(d,a[1]);
 else if((cmd=="catalog-sync"&&n==1)||(cmd=="catalog-auto"&&n==2&&validDigest(a[1]))){
    const S url=platform::endpoints::index;
#ifdef DEMENTRE_ORBIS
    auto bytes=platform::nativeMetadata(url,projectLimit,[&](const char* stage){
        if(progress)progress->trace(stage);
    },progress?&progress->cancel:nullptr);
#else
    auto bytes=fetch_metadata(url,"").bytes;
#endif
    if(progress){progress->trace("index-bytes",int(bytes.size()));progress->sync=dementre::SyncPhase::Parse;}
    importProject(d,bytes,progress,n==2?a[1]:S{});
 }
 else if(cmd=="discover"&&n==2)discover(d,a[1],true);
 else if(cmd=="discover-file"&&n==2)discover(d,a[1],false);
 else if(cmd=="discovered"&&(n==1||n==2))list_discovered(d,n==2?a[1]:"");
 else if(cmd=="import"&&n==2)import(d,a[1]);
 else if(cmd=="import-signed"&&n==3)import_signed(d,root,a[1],a[2]);
 else if(cmd=="list"&&(n==1||n==2))list_items(d,n==2?a[1]:"");
 else if(cmd=="enqueue"&&n==3)enqueue(d,a[1],a[2]);
 else if(cmd=="queue"&&n==1)queue_list(d);
 else if(cmd=="fetch"&&n==2){
    Transfer local;auto& transfer=progress?*progress:local;
    auto prefs=preferences(d);
    transfer.limit=prefs.downloadKiB*1024;
    transfer.uploadLimit=prefs.uploadKiB*1024;
    run(d,root,a[1],&transfer);
 }
 else if(cmd=="pkg-delete"&&n==3)deletePackage(d,root,a[1],a[2],progress);
 else if(cmd=="fetch-all"&&n==1)return fetch_all(d,root)?1:0;
 else if(cmd=="recover"&&n==1)queued=recover(d,root,progress);
 else if(cmd=="storage"&&n==1)storage(root);
 else if(cmd=="source-add"&&n==4)source_add(d,a[1],a[2],a[3]);
 else if(cmd=="crawl-source"&&n==2){
    St existing(d,"SELECT name FROM sources WHERE location=? AND kind='crawl'");
    existing.set(1,a[1]);require(!existing.step(),"Источник уже добавлен");
    S name="OpenTyrian-feed";
    if(a[1]!="https://github.com/NichlasEk/OpenTyrian_PS4/releases.atom"){
        for(unsigned i=1;;++i){
            name="feed-"+std::to_string(i);
            St q(d,"SELECT 1 FROM sources WHERE name=?");q.set(1,name);
            if(!q.step())break;
        }
    }
    source_add(d,name,"crawl",a[1]);
 }
 else if((cmd=="torrent-file"&&(n==2||n==3))||(cmd=="torrent-pkg"&&(n==2||n==3||n==4))){
    if(progress)progress->phase(RequestPhase::Torrent,"torrent-lookup");
    const bool magnet=n==3&&catalogMagnet(a[2])&&a[1].empty();
    const bool reference=magnet||(n==3&&platform::http::isCatalogReference(a[2])&&a[1].empty());
    require(reference||validDigest(a[1]),"Неверный идентификатор торрента");
    S digest=a[1];

    S location,title,builtin;
    bool fromIndex=false;
    {
    St q(d,"SELECT g.torrent,i.title,i.id,0 FROM game_details g JOIN items i ON i.id=g.id "
           "WHERE i.catalog_origin='builtin' AND g.digest=?1 AND (?2='' OR g.torrent=?2) "
           "UNION ALL SELECT t.url,d.title,'',d.source=?3 "
           "FROM torrent_choices t JOIN discovered d USING(source,item_key) "
           "WHERE t.digest=?1 AND (?2='' OR t.url=?2) AND "
           "CASE WHEN d.source=?3 THEN ?4 ELSE EXISTS("
           "SELECT 1 FROM sources s WHERE s.location=d.source AND s.kind='crawl' AND s.enabled=1) END LIMIT 1");
    q.set(1,a[1]);q.set(2,n==3?a[2]:"");q.set(3,projectCatalog);q.set(4,int64_t(n==3&&!a[2].empty()));
    require(q.step(),"Раздача недоступна");
    location=q.str(0);title=q.str(1);builtin=q.str(2);fromIndex=q.num(3)!=0;
    } // Release the statement before any network call or queue write.
    if(reference)require(fromIndex,"Неизвестная ссылка на раздачу");
    if(fromIndex)require(reference||platform::http::isCatalogTorrent(location),"Недопустимый адрес .torrent");
    if(progress)progress->trace("torrent-cache");
    auto dir=root/"torrents";io::directory(dir);
    // Locate the file saved with Square without asking the swarm twice.
    // Only a bounded, lowercase SHA-256 may be used as a filename.
    if(magnet){
        St saved(d,"SELECT value FROM app_settings WHERE key=?");
        saved.set(1,location);
        if(saved.step()&&validDigest(saved.str(0)))digest=saved.str(0);
    }
    auto path=dir/(digest+".torrent");
    S bytes;
    if(!digest.empty()&&io::exists(path)){
        bytes=io::read(path,2*1024*1024);
        if(descriptorDigest(bytes)!=digest)bytes.clear();
        if(magnet&&!bytes.empty()){
            const auto cached=dementre::DescriptorReader(bytes).parse();
            if(cached.privateTorrent||!matchesMagnet(location,cached.infoHash))bytes.clear();
            else if(progress)progress->trace("magnet-cache");
        }
    }
    if(bytes.empty()){
        require(!progress||!progress->localOnly,"Нет локального описателя раздачи");
        if(progress)progress->phase(RequestPhase::Descriptor,"torrent-read");
        try{
            if(magnet){
                require(progress,"Для magnet требуется активное задание");
                progress->phase(RequestPhase::Magnet,"magnet-start");
                bytes=resolveCatalogMagnet(location,*progress);
                progress->checkCancel();
            }else bytes=fetchTorrent(location,[progress](const char* stage){
                if(progress){progress->checkCancel();progress->trace(stage);}
            },progress?&progress->cancel:nullptr);
        }catch(const DocumentTransferError& e){
            if(progress)progress->trace("curl-code",e.code);
            throw;
        }catch(const dementre::platform::NativeError& e){
            if(progress)progress->trace("http-code",e.code);
            throw;
        }
        if(progress){progress->checkCancel();progress->trace("torrent-bytes",int(bytes.size()));}
        require(bytes.size()>8&&bytes.front()=='d'&&bytes.back()=='e'&&bytes.find("4:infod")!=S::npos,"Ответ не похож на файл BitTorrent");
        auto actual=descriptorDigest(bytes);
        if(reference){
            digest=actual;
            path=dir/(digest+".torrent");
        }
        require(actual==digest,"SHA-256 файла .torrent не совпадает");
        if(progress&&cmd=="torrent-file")progress->phase(RequestPhase::Commit,"torrent-save");
        io::replace(path,bytes);
        if(magnet){
            St saved(d,"INSERT OR REPLACE INTO app_settings(key,value) VALUES(?,?)");
            saved.set(1,location);saved.set(2,digest);saved.step();
        }
    }
    if(cmd=="torrent-pkg"){
        if(progress)progress->phase(RequestPhase::Parsing,"torrent-parse");
        auto pkg=dementre::DescriptorReader(bytes).parse();
        if(progress){
            progress->trace("pkg-mib",int(pkg.size>>20));
            progress->phase(RequestPhase::QueueSave,"torrent-save");
        }
        if(fromIndex){
            require(!pkg.privateTorrent,"Файл сохранён. Закрытая раздача не поддерживается");
            require(pkg.pieceSize<=16*1024*1024,"Файл сохранён. Часть торрента больше 16 МиБ");
        }
        if(!builtin.empty()){
            require(n==4&&a[2]==builtin,"Выберите пакет в каталоге");
            auto item=get(d,a[2]);
            require(pkg.seed==item.uri&&pkg.size==uint64_t(item.size),"Раздача не совпадает с подписанным пакетом");
            enqueue(d,a[2],a[3]);queued=a[2];
            return 0;
        }
        require(n<=3,"Неверная карточка");
        S id="bt-"+digest;
        St item(d,"INSERT OR IGNORE INTO items(id,title,version,fw,license,kind,uri,sha,size,catalog_origin) VALUES(?,?,'','0.00','','descriptor',?,?,?,'descriptor')");
        item.set(1,id);item.set(2,title);item.set(3,location);item.set(4,digest);item.set(5,int64_t(pkg.size));item.step();
        auto saved=get(d,id);require(saved.kind=="descriptor"&&saved.sha==digest&&saved.size==int64_t(pkg.size),"Конфликт ID раздачи");
        St queue(d,"INSERT OR IGNORE INTO queue(id,state) VALUES(?,'queued')");
        queue.set(1,id);queue.step();queued=id;
    }
 }
 else if(cmd=="github-source"&&n==2){
    auto location=githubLocation(a[1]);
    source_add(d,location.first,"https",location.second);
 }
 else if(cmd=="source-config"&&n==1){
#ifdef DEMENTRE_ORBIS
    auto bytes=platform::nativeMetadata(platform::endpoints::config,65536);
    auto sig=platform::nativeMetadata(platform::endpoints::signature,64);
    applySources(d,"/app0",bytes,sig);
#else
    applySources(d,root/"resources",io::read(root/"sources.json",65536),io::read(root/"sources.sig",64));
#endif
 }
 else if(cmd=="source-priority"&&n==2){
    St rank(d,"UPDATE sources SET priority=(SELECT coalesce(max(priority),0)+1 FROM sources) WHERE name=?");
    rank.set(1,a[1]);rank.step();require(sqlite3_changes(d.p)==1,"Не найден источник");
 }
 else if(cmd=="source-import"&&n==2)source_import(d,a[1]);
 else if(cmd=="sources"&&n==1)source_list(d);
 else if(cmd=="source-enable"&&n==3){require(a[2]=="0"||a[2]=="1","use 0 or 1");source_enable(d,a[1],a[2]=="1");}
 else if(cmd=="source-sync"&&(n==1||n==2))return source_sync(d,n==2?a[1]:"",progress)?1:0;
 else if(cmd=="source-remove"&&n==2)source_remove(d,a[1]);
 else if(cmd=="remove"&&n==2){
    require(match(a[1],"[A-Za-z0-9][A-Za-z0-9._-]{0,79}"),"invalid id");
    {St q(d,"SELECT state FROM queue WHERE id=?");q.set(1,a[1]);
     if(q.step()&&q.str(0)=="paused"){
        PackagePaths files(root);
        fs::remove(files.part(a[1]));
        if(a[1].rfind("bt-",0)==0&&validDigest(a[1].substr(3))){
            fs::remove(root/"packages"/(a[1]+".prefix"));
            fs::remove(root/"packages"/(a[1]+".suffix"));
        }
     }}
    St s(d,"DELETE FROM queue WHERE id=? AND state NOT IN ('downloading','verifying')");s.set(1,a[1]);s.step();require(sqlite3_changes(d.p)==1,"not removable");}
 else throw std::runtime_error("invalid command or arguments");
 return 0;
}
static Snapshot readCatalog(DB& db,const fs::path& root,Transfer* progress);
static std::vector<Job> readJobs(DB& d,const fs::path& root);
static std::vector<Source> readSources(DB& d,unsigned minutes);
static void collectChanges(DB& d,const fs::path& root,const S& cmd,ViewChanges& view,Transfer* progress){
 // A failed sync can still commit earlier sources. Source errors and HTTP 304
 // only change bookkeeping. Never rebuild all cards for these cases.
 if(d.catalogWritten||cmd=="import"||cmd=="import-signed"||cmd=="source-remove"||
    cmd=="source-enable"||cmd=="source-priority"||cmd=="source-config"||
    cmd=="source-import"||cmd=="source-add"||cmd=="github-source"||cmd=="crawl-source"){
    if(progress&&progress->sync!=SyncPhase::Idle)progress->sync=SyncPhase::Refresh;
    view.catalog=readCatalog(d,root,progress);
 }else if(cmd=="source-sync"||cmd=="settings"){
    auto prefs=preferences(d);
    if(cmd=="settings")view.prefs=prefs;
    view.sources=readSources(d,prefs.syncMinutes);
 }else if(cmd=="enqueue"||cmd=="torrent-pkg"||cmd=="remove"||cmd=="pkg-delete"||cmd=="recover"||cmd=="fetch"||cmd=="fetch-all"){
    view.jobs=readJobs(d,root);
 }
}
Result command(const fs::path& root,const std::vector<S>& args,Transfer* progress,ViewChanges* changes,
               const QueueReady& onQueued){
 try{
 if(changes)*changes={};
 require(!args.empty(),"missing command");
 const auto& cmd=args[0];
 if(progress)progress->trace("store-dir");
 io::directory(root);
 if(progress)progress->trace("store-lock");
 StoreLock lock(root);
 if(args.size()==1&&cmd=="restore-db"){
    restore_db(root);
    return {true,"Копия восстановлена. Проверьте очередь"};
 }
 if(args.size()==1&&cmd=="update-channel"){
    auto current=update_channel(root);
    S next=current=="stable"?"alpha":current=="alpha"?"beta":"stable";
    io::replace(root/"updates.channel",next);
    if(changes)changes->channel=next;
    return {true,"Канал "+next};
 }
 if(args.size()==1&&(cmd=="update-toggle"||cmd=="update-auto-download"||cmd=="update-alpha-cache")){
    const auto check=root/"updates.enabled",download=root/"updates.auto-download";
    auto disable=[](const fs::path& path){
        io::size(path);require(!::unlink(path.c_str()),"Не удалось сохранить настройку");
    };
    if(cmd=="update-toggle"){
        const bool enable=!io::exists(check);
        if(enable)io::replace(check,"1\n");else disable(check);
        if(changes)changes->autoCheck=enable;
        return {true,enable?"Автопроверка включена":"Автопроверка и автозагрузка на паузе"};
    }
    const bool cacheButton=cmd=="update-alpha-cache";
    if(cacheButton)require(update_channel(root)=="alpha","Выберите канал Alpha");
    const bool cache=cacheButton&&!alpha_cache_enabled(root);
    const bool enable=cacheButton||!io::exists(download);
    if(enable){
        if(!io::exists(check))io::replace(check,"1\n");
        if(changes)changes->autoCheck=true;
        io::replace(download,cache?alphaCacheMode:"1\n");
    }else disable(download);
    if(changes){changes->autoDownload=enable;changes->alphaCache=cache;}
    if(cache)return {true,"Без подписи Alpha попадёт только в кеш. Передача PKG вручную"};
    return {true,enable?"Автозагрузка только подписанных выпусков":"Автозагрузка отключена"};
 }
 if(args.size()==2&&cmd=="update-export")return export_update(root,args[1]);
 if(args.size()==3&&(cmd=="preview-save"||cmd=="preview-save-copy"))
    return github_update(root,args[1],cmd=="preview-save"?UpdateAction::SavePreview:UpdateAction::SaveCopy,progress,args[2]);
 if(args.size()==2&&(cmd=="update-check"||cmd=="update-stage"||cmd=="update-auto-stage"||cmd=="preview-copy")){
    auto action=cmd=="update-check"?UpdateAction::Check:cmd=="update-stage"?UpdateAction::Stage:
                cmd=="preview-copy"?UpdateAction::Copy:UpdateAction::AutoStage;
    auto r=github_update(root,args[1],action,progress);
    if(r.ok&&!changes)std::cout<<r.message<<'\n';
    return r;
 }
 if((args.size()==5||args.size()==6)&&cmd=="update-verify"){auto r=verify_local_update(root,args[1],args[2],args[3],args[4],args.size()==6?fs::path(args[5]):fs::path{});if(r.ok)std::cout<<r.message<<'\n';return r;}
 // The renderer passes the stamp of the visible catalog. An unchanged
 // scheduled check never opens or copies the SQLite image. Manual sync
 // always reads the index itself, even if the sidecar is missing or stale.
 std::vector<S> scheduled;
 if(cmd=="catalog-auto"){
    require(args.size()==2,"Некорректная проверка индекса");
    if(progress)progress->trace("index-probe");
    const S url=platform::endpoints::indexDigest;
#ifdef DEMENTRE_ORBIS
    auto bytes=platform::nativeMetadata(url,65,[&](const char* stage){
        if(progress)progress->trace(stage);
    },progress?&progress->cancel:nullptr);
#else
    auto bytes=fetch_metadata(url,"").bytes;
#endif
    const auto expected=parseIndexDigest(std::move(bytes));
    syncCheck(progress);
    if(expected==args[1]){
        if(progress)progress->trace("index-hit");
        return {true,"Каталог уже актуален"};
    }
    if(progress)progress->trace("index-miss");
    scheduled={cmd,expected};
 }
 if(progress)progress->trace("db-open");
 DB d(root/"store.db",nullptr,false,progress);
 if(progress)progress->trace("db-check");
 migrate(d);
 if(progress)progress->trace("db-ready");
 int savedChanges=sqlite3_total_changes(d.p);
 auto persist=[&]{
    if(!sqlite3_get_autocommit(d.p)||sqlite3_total_changes(d.p)==savedChanges)return;
    if(progress)progress->trace("db-save");
    d.save();
    savedChanges=sqlite3_total_changes(d.p);
    if(changes)collectChanges(d,root,cmd,*changes,progress);
 };
 int rc;S queued;
 try{rc=dispatch(d,root,scheduled.empty()?args:scheduled,progress,queued);}
 catch(...){
    // sqlite3_total_changes includes writes rolled back by an interrupted import.
    if(cmd!="catalog-sync"&&cmd!="catalog-auto")persist();
    throw;
 }
 persist();
 if((cmd=="catalog-sync"||cmd=="catalog-auto")&&!d.catalogWritten)return {true,"Каталог уже актуален"};
 if(rc==0&&onQueued&&(cmd=="enqueue"||cmd=="torrent-pkg")){
    if(cmd=="enqueue")queued=args.at(1);
    require(!queued.empty()&&progress&&changes,"Не удалось подготовить задание");
    if(!changes->jobs)changes->jobs=readJobs(d,root);
    const auto& jobs=*changes->jobs;
    auto it=std::find_if(jobs.begin(),jobs.end(),[&](const Job& job){return job.id==queued;});
    require(it!=jobs.end(),"Задание отсутствует в очереди");
    // A mirror can resolve to the same torrent as a manually paused job.
    // Only a direct fetch action on its queue row may resume it.
    const bool startable=it->state=="queued";
    progress->trace("queue-saved",int(jobs.size()));
    onQueued(queued,jobs);
    if(!startable)return {true,"Задание уже есть в очереди"};
    // Keep the StoreLock and SQLite image. The queue is durable even if the
    // transport fails. Manual resume and auto-start share the fetch path.
    progress->trace("fetch-reuse");
    S unused;
    try{rc=dispatch(d,root,{"fetch",queued},progress,unused);}
    catch(...){persist();throw;}
    persist();
    return {rc==0,rc==0?"Completed":"Ошибка загрузки"};
 }
 if(rc==0&&cmd=="recover")return {true,queued};
 if(rc==0&&!queued.empty())return {true,"PKG в очереди",queued};
 if(rc==0&&cmd=="torrent-file")return {true,"Файл .torrent сохранён в "+(root/"torrents").string()};
 if(rc==0&&cmd=="source-config")return {true,"Конфигурация проверена. Включите нужные источники вручную"};
 if(rc==0&&cmd=="settings")return {true,"Настройки сохранены"};
 if(rc==0&&cmd=="pkg-delete")return {true,"Файл PKG удалён. Установленные приложения не изменены"};
 return {rc==0,rc==0?"Completed":"One or more tasks failed; see queue or sources"};
 }catch(const std::exception& e){return {false,e.what()};}
}
static void seedUtilities(DB& d){
 const auto changes=sqlite3_total_changes(d.p);
 d.exec("BEGIN IMMEDIATE");
 try{
    for(auto& u:utilities){
        // 0.00 is the existing internal unknown value. Hide it on the card.
        St q(d,"INSERT INTO items(id,title,version,fw,license,kind,uri,sha,size,catalog_origin) "
               "VALUES(?,?,?,'0.00',?,'https',?,?,?,'utility') ON CONFLICT(id) DO UPDATE SET "
               "title=excluded.title,version=excluded.version,license=excluded.license,kind='https',"
               "uri=excluded.uri,sha=excluded.sha,size=excluded.size "
               "WHERE items.catalog_origin='utility' AND (items.sha<>excluded.sha OR items.uri<>excluded.uri "
               "OR items.size<>excluded.size OR items.version<>excluded.version) AND "
               "NOT EXISTS(SELECT 1 FROM queue WHERE queue.id=excluded.id)");
        q.set(1,u.id);q.set(2,u.title);q.set(3,u.version);q.set(4,u.license);
        q.set(5,u.url);q.set(6,u.sha);q.set(7,u.size);q.step();
    }
    d.exec("INSERT OR IGNORE INTO discovered(source,item_key,title,description,cover,title_id,version,fw,category,developer,license) "
           "VALUES('PSPx','115846','FPKGi','Менеджер пакетов PS4. Загрузка версии 1.10.0 отключена. "
           "При проверке PKG не совпали две внутренние контрольные суммы.','','PKGI13337','1.10.0','','UTILITY','ItsJokerZz','GPL-2.0');"
           "COMMIT");
 }catch(...){d.exec("ROLLBACK");throw;}
 if(changes!=sqlite3_total_changes(d.p))d.save();
}
Result bootstrap(const fs::path& root,const fs::path& resources,Transfer* progress) {
 try {
    io::directory(root);StoreLock lock(root);DB d(root/"store.db");migrate(d);
    // Older builds represented "off" by absence. Apply the new default
    // once, before the seed fast path, then respect later toggles forever.
    const auto policy=root/"updates.policy-v2";
    if(!io::exists(policy)){
        const auto check=root/"updates.enabled",download=root/"updates.auto-download";
        if(!io::exists(download)){
            if(!io::exists(check))io::replace(check,"1\n");
            io::replace(download,"1\n");
        }
        io::replace(policy,"1\n");
    }
    seedUtilities(d);
    S seed;
    {St q(d,"SELECT value FROM app_settings WHERE key='seed'");if(q.step())seed=q.str(0);}
    // Same bundled index. Preserve a potentially newer synchronized snapshot.
    if(seed==DEMENTRE_VERSION||seed=="0.7.0-alpha.30")return {true,"Каталог готов"};
    auto updateIndex=[&]{
        importProject(d,io::read(resources/"ps4-games.jsonl",projectLimit),progress);
        St q(d,"INSERT OR REPLACE INTO app_settings(key,value) VALUES('seed',?)");
        q.set(1,DEMENTRE_VERSION);q.step();
        d.save();
    };
    // These versions already provisioned the signed homebrew catalog and
    // user sources. Only replace the bundled project feed on their upgrade.
    for(int i=13;i<=29;++i)if(seed=="0.7.0-alpha."+std::to_string(i)){
        updateIndex();
        return {true,"Каталог PS4 и PS VR обновлён"};
    }
    // Provision once so deleting or disabling the source survives an upgrade.
    if(!St(d,"SELECT 1 FROM app_settings WHERE key='archive_tracker_seed'").step()){
        d.exec("BEGIN IMMEDIATE");
        try{
            St source(d,"INSERT OR IGNORE INTO sources(name,location,kind,priority) VALUES(?,?,'archive',1)");
            source.set(1,"Internet-Archive-PS4");source.set(2,archiveGameIndex());source.step();
            d.exec("INSERT OR IGNORE INTO app_settings(key,value) VALUES('sync_minutes','60');"
                   "INSERT INTO app_settings(key,value) VALUES('archive_tracker_seed','1');COMMIT");
        }catch(...){d.exec("ROLLBACK");throw;}
    }
    import_signed(d,resources,resources/"homebrew.json",resources/"homebrew.sig",true);
    struct Detail{const char* id;const char* description;const char* digest;};
    for(auto entry:std::initializer_list<Detail>{
        {"JZEP01994","Порт движка OpenJazz для платформера Jazz Jackrabbit. Для игры нужны собственные игровые данные.",jazzDigest},
        {"OTYR00001","Космический шутер с вертикальной прокруткой. В пакет входят Tyrian 2.1 и Tyrian 2000.","805d2a3cbc579d7b603ac3aa552f7d57c92c9a1cf9aa75e6bb745e3835af718c"},
        {"PSYD00001","Тестовый порт PsyDoom для PlayStation Doom. Для запуска нужны собственные игровые данные.","5ff22467c419547e35fa9c5f410316bd7b51bebeb9d6fd45a552cb3f3d858fa4"},
    }){
        St detail(d,"INSERT OR REPLACE INTO game_details SELECT id,?,?,? FROM items WHERE id=? AND catalog_origin='builtin'");
        detail.set(1,entry.description);
        detail.set(2,S(platform::endpoints::homebrewBase)+entry.id+".torrent");
        detail.set(3,entry.digest);detail.set(4,entry.id);detail.step();
    }
    updateIndex();return {true,"Каталог готов"};
 }catch(const std::exception& e){return {false,e.what()};}
}
// This local, historical report is for display only. It never authorizes
// installation, removal, or a change to the catalog or queue.
static Inventory readInventory(const fs::path& root){
    Inventory out;
    try{
        const auto path=root/"diagnostics"/"inventory.json";
        if(!io::exists(path))return out;
        const auto raw=io::read(path,16384);
        std::unique_ptr<json_object,decltype(&json_object_put)> j(json_tokener_parse(raw.c_str()),json_object_put);
        require(j&&json_object_is_type(j.get(),json_type_object)&&str(j.get(),"id")=="installed_apps","report");
        out.status=str(j.get(),"status");
        out.stage=str(j.get(),"stage");
        require(match(out.stage,"[A-Za-z0-9_]{1,64}"),"stage");
        out.unixTime=json_object_get_int64(field(j.get(),"unix_time",json_type_int));
        if(out.status!="PASS")return out;
        auto list=field(j.get(),"applications",json_type_array);
        const char* ids[]={"DMTR00701","DMTR00700","DMTR00600","OTYR00001","JZEP01994","PSYD00001"};
        require(out.stage=="complete"&&json_object_array_length(list)==6,"partial report");
        for(size_t i=0;i<6;++i){
            auto item=json_object_array_get_idx(list,i);
            require(item&&json_object_is_type(item,json_type_object)&&str(item,"id")==ids[i]&&
                    json_object_get_int64(field(item,"code",json_type_int))==0,"invalid item");
            bool present=json_object_get_boolean(field(item,"installed",json_type_boolean));
            require(i||present,"probe unavailable");
            if(present&&i)out.present.emplace_back(ids[i]);
        }
    }catch(const std::exception&){out={};out.status="FAIL";}
    return out;
}
static std::vector<Job> readJobs(DB& d,const fs::path& root){
 std::vector<Job> result;
 {St s(d,"SELECT queue.id,items.title,state,error,items.kind,items.size,items.uri,"
         "EXISTS(SELECT 1 FROM app_settings WHERE key='pkg:'||queue.id AND value=items.sha) "
         "FROM queue JOIN items USING(id) ORDER BY queue.rowid");
  while(s.step()){
    Job job{s.str(0),s.str(1),s.str(2),s.str(3),s.str(4)};
    job.inPkg=s.num(7)!=0;
    if(job.kind=="descriptor")job.sourceUrl=s.str(6);
    if(s.num(5)>0)job.size=static_cast<uint64_t>(s.num(5));
    if(job.state=="paused"&&(job.kind=="https"||job.kind=="descriptor")&&match(job.id,"[A-Za-z0-9][A-Za-z0-9._-]{0,79}")){
        try{
            auto partial=PackagePaths(root).part(job.id);
            auto bytes=io::exists(partial)?io::size(partial):0;
            if(bytes<=job.size)job.saved=bytes;
            else job.error="Некорректный размер частичного файла";
        }catch(const std::exception&){job.error="Не удалось прочитать частичный файл";}
    }
    result.push_back(std::move(job));
  }}
 return result;
}
static std::vector<Source> readSources(DB& d,unsigned minutes){
 std::vector<Source> result;
 {St s(d,"SELECT name,kind,location,last_sync,last_error,enabled,retry_at<=unixepoch() AND coalesce(unixepoch(last_sync),0)<=unixepoch()-? FROM sources ORDER BY priority DESC,name");s.set(1,int64_t(minutes)*60);while(s.step())result.push_back({s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.num(5)!=0,s.num(6)!=0});}
 return result;
}
static Snapshot readCatalog(DB& d,const fs::path& root,Transfer* progress){
 if(progress)progress->trace("snapshot-begin");
 Snapshot v;v.projectDigest=knownProjectDigest(d);v.inventory=readInventory(root);v.prefs=preferences(d);v.channel=update_channel(root);v.autoCheck=io::exists(root/"updates.enabled");v.autoDownload=io::exists(root/"updates.auto-download");
 v.alphaCache=alpha_cache_enabled(root);
 {St s(d,"SELECT items.id,title,version,fw,kind,size,license,catalog_origin,g.description,g.digest,g.torrent FROM items LEFT JOIN game_details g ON items.id=g.id AND catalog_origin='builtin' WHERE catalog_origin<>'descriptor' ORDER BY title,items.id");while(s.step()){
    if(s.str(7)=="utility"){
        if(auto u=utilityRelease(s.str(0))){
            v.games.push_back({s.str(0),s.str(1),s.str(2),"",s.str(4),s.num(5),s.str(6),"UTILITY",
                               u->developer,S(u->description)+"  GitHub Releases. Совместимость с прошивкой не проверена.","",""});
            continue;
        }
    }
    bool builtin=s.str(7)=="builtin";
    v.games.push_back({s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.num(5),s.str(6),builtin?"GAME":"UNKNOWN",builtin?"NichlasEk":"",s.str(8),s.str(9),s.str(10)});
 }}
 {St opts(d,"SELECT url,digest,label FROM torrent_choices WHERE source=? AND item_key=? ORDER BY rowid");
  St s(d,"SELECT title,title_id,version,fw,source,description,cover,category,vr,developer,region,license,original,content_id,package_type,digest,item_key "
    "FROM discovered AS d WHERE NOT EXISTS(SELECT 1 FROM sources s WHERE s.location=d.source AND s.enabled=0) "
    "ORDER BY title,coalesce((SELECT max(priority) FROM sources WHERE location=d.source),0) DESC,source");while(s.step()){v.discovered.push_back({s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.str(5),s.str(6),
    s.str(7),s.str(8),s.str(9),s.str(10),s.str(11),s.str(12),s.str(13),s.str(14),s.str(15),{}});
    sqlite3_reset(opts.p);
    opts.set(1,s.str(4));opts.set(2,s.str(16));
    while(opts.step())v.discovered.back().choices.push_back({opts.str(0),opts.str(1),opts.str(2)});
 }}
 v.jobs=readJobs(d,root);
 v.sources=readSources(d,v.prefs.syncMinutes);
 if(progress)progress->trace("snapshot-index",int(v.discovered.size()));
 v.search=std::make_shared<SearchIndex>(v);
 if(progress)progress->trace("snapshot-space");
 auto free=io::space(root);v.spaceKnown=bool(free);v.available=free.value_or(0);return v;
}
Snapshot snapshot(const fs::path& root,Transfer* progress){
 io::directory(root);StoreLock lock(root);DB d(root/"store.db");migrate(d);
 return readCatalog(d,root,progress);
}
int64_t checkCatalog(const fs::path& root,const platform::Checkpoint& step){
 if(step)step("catalog-open");
 StoreLock lock(root);
 DB db(root/"store.db",nullptr,true);
 if(step)step("catalog-check");
 check_database(db);
 {St rev(db,"PRAGMA user_version");require(rev.step()&&rev.num(0)==5,"SQLite: версия схемы");}
 if(step)step("catalog-links");
 {St links(db,"PRAGMA foreign_key_check");require(!links.step(),"SQLite: нарушены связи каталога");}
 if(step)step("catalog-count");
 St count(db,"SELECT (SELECT count(*) FROM items WHERE catalog_origin<>'descriptor') + "
             "(SELECT count(*) FROM discovered d WHERE NOT EXISTS "
             "(SELECT 1 FROM sources s WHERE s.location=d.source AND s.enabled=0))");
 require(count.step(),"SQLite: нет результата");
 return count.num(0);
}
#ifdef DEMENTRE_ORBIS
void checkIndexSync(const platform::Checkpoint& step){
    step("sync-fixture");
    DB test(":memory:");
    migrate(test);
    const S head=R"({"schema":1,"count":2})" "\n";
    const S first=R"({"title":"Игра 1","title_id":"CUSA10001","version":"1.00","vr":"required"})" "\n";
    const S second=R"({"title":"Игра 2","title_id":"CUSA10002","vr":"optional"})" "\n";
    const S source=head+first+second;
    step("sync-import");
    importProject(test,source,nullptr);
    // Simulate Alpha 28 having synced an identical JSONL without storing vr.
    test.exec("UPDATE discovered SET vr='',category='GAME';"
              "UPDATE app_settings SET value=substr(value,1,64)||'/2/0' WHERE key='project_stamp_v1'");
    importProject(test,source,nullptr);
    {
        St modes(test,"SELECT vr FROM discovered WHERE category='VR_GAME' ORDER BY title_id");
        require(modes.step()&&modes.str(0)=="required"&&modes.step()&&modes.str(0)=="optional","vr upgrade");
    }
    const auto changes=sqlite3_total_changes(test.p);
    step("sync-hit");
    test.catalogWritten=false;
    importProject(test,source,nullptr);
    require(!test.catalogWritten&&changes==sqlite3_total_changes(test.p),"cache miss");
    step("sync-rollback");
    const S changed=R"({"title":"Игра 1","title_id":"CUSA10001","version":"1.00","description":"Другая"})" "\n";
    const S invalidMode=R"({"title":"Игра 2","vr":"sometimes"})" "\n";
    for(const S& invalid:{head+changed,head+changed+first,head+changed+invalidMode}){
        bool rejected=false;
        try{importProject(test,invalid,nullptr);}
        catch(const std::runtime_error&){rejected=true;}
        require(rejected&&!test.catalogWritten&&sqlite3_get_autocommit(test.p)&&
                sameProject(test,descriptorDigest(source)),"index rollback");
        St q(test,"SELECT count(*) FROM discovered WHERE description=''");
        require(q.step()&&q.num(0)==2,"partial catalog write");
    }
    step("sync-probe");
    const auto digest=descriptorDigest(source);
    require(knownProjectDigest(test)==parseIndexDigest(digest+"\n"),"index stamp");
    for(const S& damaged:{digest+" ",digest.substr(1),digest+"\n\n"}){
        bool rejected=false;
        try{parseIndexDigest(damaged);}catch(const std::runtime_error&){rejected=true;}
        require(rejected,"invalid index digest");
    }
    bool stale=false;
    try{importProject(test,head+changed+second,nullptr,digest);}catch(const std::runtime_error&){stale=true;}
    require(stale&&!test.catalogWritten&&sameProject(test,digest),"index changed in transit");
    step("sync-changed");
    const S updated=head+changed+second;
    importProject(test,updated,nullptr);
    St q(test,"SELECT count(*) FROM discovered WHERE description='Другая'");
    require(test.catalogWritten&&q.step()&&q.num(0)==1&&sameProject(test,descriptorDigest(updated)),
            "changed catalog");
}
void checkQueueLaunch(const fs::path& directory,const platform::Checkpoint& step,Log* log){
 // Simulated metadata only. The size below is never allocated on disk.
 constexpr uint64_t size=1747ull<<20,piece=2ull<<20;
 const S hashes(((size+piece-1)/piece)*20,'x');
 const S bytes="d4:infod6:lengthi"+std::to_string(size)+"e4:name9:probe.pkg12:piece lengthi"+
               std::to_string(piece)+"e6:pieces"+std::to_string(hashes.size())+":"+hashes+"ee";
 const auto digest=descriptorDigest(bytes);
 const auto root=directory/("queue-"+std::to_string(sceKernelGetProcessTime()));
 const auto dbFile=root/"store.db",backup=root/"store.db.bak",cache=root/"torrents";
 const auto descriptor=cache/(digest+".torrent");
 const auto partial=root/"packages"/("bt-"+digest+".part");
 const auto prefix=root/"packages"/("bt-"+digest+".prefix");
 const auto suffix=root/"packages"/("bt-"+digest+".suffix");
 step("queue-fixture");
 const int rc=sceKernelMkdir(root.c_str(),0700);
 if(rc)throw platform::NativeError("queue-fixture",rc);
 auto cleanup=[&]{
     // Never recurse, and never adopt a directory left over from another run.
     sceKernelUnlink((root/"waiting.list").c_str());
     sceKernelUnlink(descriptor.c_str());
     sceKernelUnlink(partial.c_str());
     sceKernelUnlink(prefix.c_str());
     sceKernelUnlink(suffix.c_str());
     sceKernelUnlink(dbFile.c_str());
     sceKernelUnlink(backup.c_str());
     sceKernelRmdir(cache.c_str());
     sceKernelUnlink((root/"packages"/"demo.pkg").c_str());
     sceKernelUnlink((root/"pkg"/"demo.pkg").c_str());
     sceKernelRmdir((root/"pkg"/".dementre").c_str());
     sceKernelRmdir((root/"pkg").c_str());
     sceKernelRmdir((root/"packages").c_str());
     return sceKernelRmdir(root.c_str());
 };
 try{
    io::directory(cache);
    io::replace(descriptor,bytes);
    {
        DB fixture(dbFile);
        migrate(fixture);
        fixture.exec("INSERT INTO sources(name,location,kind) VALUES('probe','local-probe','crawl');"
                     "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<2834) "
                     "INSERT INTO discovered(source,item_key,title,description,cover,title_id,version,fw) "
                     "SELECT 'local-probe',i,'Probe',printf('%0640d',i),'','','','' FROM n");
        St row(fixture,"INSERT INTO torrent_choices(source,item_key,url,digest,label) "
                       "VALUES('local-probe','16','https://queue.invalid/probe.torrent',?,'local')");
        row.set(1,digest);row.step();
        fixture.save();
    }
    step("queue-launch");
    Transfer local;local.localOnly=true;local.log=log;
    ViewChanges changes;
    unsigned notices=0;
    auto result=command(root,{"torrent-pkg",digest,"https://queue.invalid/probe.torrent"},&local,&changes,
        [&](const S& id,const std::vector<Job>& jobs){
            require(++notices==1&&id=="bt-"+digest&&jobs.size()==1&&jobs[0].id==id&&
                    jobs[0].state=="queued"&&jobs[0].size==size,"queue notice");
            local.pause=true;
            step("queue-handoff");
        });
    require(result.ok&&notices==1&&local.transport==Transport::None&&
            changes.jobs&&changes.jobs->size()==1&&changes.jobs->front().state=="paused","queue launch");
    auto verify=[&](const fs::path& file,const char* expected){
        DB check(file,nullptr,true);
        check_database(check);
        auto jobs=readJobs(check,root);
        require(jobs.size()==1&&jobs.front().id=="bt-"+digest&&jobs.front().size==size&&
                jobs.front().state==expected,"queue persistence");
    };
    step("queue-reopen");
    verify(dbFile,"paused");
    step("queue-descriptor");
    {
        DB check(dbFile,nullptr,true);
        const auto pkg=load_descriptor(root,get(check,"bt-"+digest),&local);
        require(pkg.size==size&&pkg.pieceSize==piece&&pkg.infoHash.size()==20&&pkg.pieces==hashes,
                "queue descriptor");
    }
    step("queue-backup");
    verify(backup,"queued");
    step("queue-recovery");
    {
        io::directory(root/"packages");
        S data(70000,'z');
        for(size_t i=0;i<data.size();++i)data[i]=char(i%251);
        io::replace(partial,data);
        DB check(dbFile);
        state(check,"bt-"+digest,"downloading");
        recover(check,root);
        auto jobs=readJobs(check,root);
        require(jobs.size()==1&&jobs[0].state=="paused"&&jobs[0].saved==data.size(),"partial recovery");
        auto tail=std::string_view(data).substr(42000);
        checkPartialPiece(partial,data.size(),tail);
        bool mismatch=false;
        try{checkPartialPiece(partial,data.size(),"bad");}
        catch(const std::runtime_error&){mismatch=true;}
        require(mismatch&&io::read(partial,data.size())==data,"partial modified");
        // Verify two pieces spanning the PKG and both adjacent files.
        io::replace(prefix,"abc");io::replace(suffix,"12345");
        TorrentPackage pkg;
        pkg.size=data.size();pkg.pieceSize=65536;pkg.start=3;pkg.total=pkg.size+8;pkg.multi=true;
        const S all="abc"+data+"12345";
        for(size_t pos=0;pos<all.size();pos+=pkg.pieceSize){
            unsigned char hash[EVP_MAX_MD_SIZE];unsigned n=0;
            require(EVP_Digest(all.data()+pos,std::min<size_t>(all.size()-pos,pkg.pieceSize),
                               hash,&n,EVP_sha1(),nullptr)==1&&n==20,"fixture hash");
            pkg.pieces.append(reinterpret_cast<const char*>(hash),n);
        }
        uint64_t checked=0;
        verifyTorrentPieces(partial,pkg,[&](uint64_t n){checked=n;});
        require(checked==data.size(),"piece coverage");
        io::replace(suffix,"12346");
        mismatch=false;
        try{verifyTorrentPieces(partial,pkg);}catch(const std::runtime_error&){mismatch=true;}
        require(mismatch,"corrupt suffix");
        step("queue-waiting");
        const WaitingList plan={{"demo","","","Demo"},{"",digest,"https://example.invalid/a.torrent","A"}};
        writeWaiting(root,plan);
        auto keys=readWaiting(root);
        require(keys.size()==2&&keys[0]==plan[0].key()&&keys[1]==plan[1].key(),"waiting list order");
        step("queue-packages");
        const S sample="\x7f" "CNTdemo";
        auto old=root/"packages"/"demo.pkg",final=root/"pkg"/"demo.pkg";
        {St item(check,"INSERT INTO items(id,title,version,fw,license,kind,uri,sha,size) "
                       "VALUES('demo','Demo','1','0.00','','https','',?,?)");
         item.set(1,descriptorDigest(sample));item.set(2,int64_t(sample.size()));item.step();}
        io::replace(old,sample);
        io::replace(final,"foreign!");
        recover(check,root);
        require(io::read(final,8)=="foreign!"&&io::read(old,8)==sample,"package conflict");
        require(!sceKernelUnlink(final.c_str()),"clear fixture");
        recover(check,root);recover(check,root);
        jobs=readJobs(check,root);
        require(!io::exists(old)&&io::read(final,8)==sample&&jobs.size()==2&&jobs.back().inPkg,"migration");
        io::replace(final,"foreign!");
        bool refused=false;
        try{deletePackage(check,root,"demo","pkg",nullptr);}catch(const std::runtime_error&){refused=true;}
        require(refused&&io::read(final,8)=="foreign!"&&readJobs(check,root).size()==2,"foreign package");
        io::replace(final,sample);
        deletePackage(check,root,"demo","pkg",nullptr);
        require(!io::exists(final)&&readJobs(check,root).size()==1&&io::read(partial,data.size())==data,"delete package");
    }
    step("queue-cleanup");
 }catch(...){cleanup();throw;}
 const int removed=cleanup();
 if(removed)throw platform::NativeError("queue-cleanup",removed);
}
#endif
int cli(int argc,char** argv){
 if(argc==2&&S(argv[1])=="--version"){std::cout<<"Dementre Store " DEMENTRE_VERSION "\n";return 0;}
 if(argc==2&&S(argv[1])=="--help"){help();return 0;}
 if(argc<3){std::cerr<<"Error: usage: dementre ROOT COMMAND (use --help)\n";return 1;}
 std::vector<S> a;for(int i=2;i<argc;++i)a.emplace_back(argv[i]);auto r=command(argv[1],a);if(!r.ok)std::cerr<<"Error: "<<r.message<<'\n';return r.ok?0:1;
}
}
