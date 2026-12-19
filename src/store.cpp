#include "site_parser.hpp"
#include "store.hpp"
#include "updater.hpp"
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
#include <ctime>
namespace fs=std::filesystem;
using S=std::string;

static void diagnostic_log(const fs::path& root,
                           const S& message) noexcept {
 try {
  auto dir=root/"logs";
  fs::create_directories(dir);
  auto path=dir/"store.log";
  std::error_code ec;
  auto size=fs::file_size(path,ec);
  if(!ec && size>=1024*1024){
   fs::rename(path,dir/"store.log.old",ec);
  }
  std::ofstream out(path,std::ios::app);
  if(out){
   auto now=std::time(nullptr);
   out<<static_cast<long long>(now)
      <<" | "<<message<<'\n';
  }
 }catch(...){}
}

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

struct DB{sqlite3* p=nullptr; explicit DB(const fs::path& f){int rc=sqlite3_open(f.string().c_str(),&p);if(rc!=SQLITE_OK){S e=p?sqlite3_errmsg(p):"open database";sqlite3_close(p);throw SqliteError(rc,e);}sqlite3_busy_timeout(p,5000);}~DB(){sqlite3_close(p);}void exec(const char* q){char* e=nullptr; int rc=sqlite3_exec(p,q,nullptr,nullptr,&e);if(rc!=SQLITE_OK){S msg=e?e:"SQL error";sqlite3_free(e);throw SqliteError(rc,msg);}}};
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

static fs::path backup_database(const fs::path& root){
 const auto base=root/"backups";
 fs::create_directories(base);

 const auto stamp=std::to_string(
  static_cast<long long>(std::time(nullptr)));

 fs::path dest;
 bool created=false;

 for(unsigned i=0;i<1000;++i){
  dest=base/("sqlite-"+stamp+"-"+std::to_string(i));
  if(fs::create_directory(dest)){
   created=true;
   break;
  }
 }

 if(!created)
  throw std::runtime_error("Cannot create backup directory");

 const char* names[]={
  "store.db",
  "store.db-wal",
  "store.db-shm",
  "store.db-journal"
 };

 unsigned copied=0;

 try{
  for(const auto* name:names){
   auto src=root/name;
   auto status=fs::symlink_status(src);

   if(status.type()==fs::file_type::not_found)
    continue;

   if(!fs::is_regular_file(status))
    throw std::runtime_error("Unsafe database file");

   if(!fs::copy_file(src,dest/name))
    throw std::runtime_error("Database backup failed");

   if(fs::file_size(src)!=fs::file_size(dest/name))
    throw std::runtime_error("Backup size mismatch");

   ++copied;
  }

  if(!copied || !fs::is_regular_file(dest/"store.db"))
   throw std::runtime_error("Database backup is incomplete");

  diagnostic_log(root,"Database backup created: "+dest.string());
  return dest;

 }catch(const std::exception& e){
  diagnostic_log(root,"Database backup failed: "+S(e.what()));
  throw;
 }
}


static void verify_database(const fs::path& root){
 try{
  DB d(root/"store.db");
  check_database(d);
 }catch(const SqliteError& e){
  if(!e.corrupted())throw;

  diagnostic_log(root,
   "Database corruption detected: "+S(e.what()));

  auto backup=backup_database(root);

  for(const auto* name:{
   "store.db-wal",
   "store.db-shm",
   "store.db-journal"
  }){
   if(fs::symlink_status(root/name).type()
      !=fs::file_type::not_found){
    throw std::runtime_error(
     "Recovery deferred: SQLite sidecar exists; backup: "
     +backup.string());
   }
  }

  auto sync_path=[](const fs::path& path){
   int fd=::open(path.c_str(),O_RDONLY);
   if(fd<0)
    throw std::runtime_error("Cannot open recovery file");
   int rc=::fsync(fd);
   ::close(fd);
   if(rc!=0)
    throw std::runtime_error("Cannot sync recovery file");
  };

  sync_path(backup/"store.db");
  sync_path(backup);
  sync_path(backup.parent_path());
  sync_path(root);

  auto fresh=backup/"replacement.db";

  {
   DB d(fresh);
   d.exec("PRAGMA user_version=1;");
   check_database(d);
  }

  sync_path(fresh);

  fs::rename(fresh,root/"store.db");
  sync_path(root);
  sync_path(backup);

  diagnostic_log(root,
   "Database recreated successfully; original saved: "
   +backup.string());
 }
}

static void schema(DB& d){d.exec("PRAGMA foreign_keys=ON; CREATE TABLE IF NOT EXISTS items(id TEXT PRIMARY KEY,title TEXT NOT NULL,version TEXT NOT NULL,fw TEXT NOT NULL,license TEXT NOT NULL,kind TEXT NOT NULL,uri TEXT NOT NULL,sha TEXT NOT NULL,size INTEGER NOT NULL); CREATE TABLE IF NOT EXISTS queue(id TEXT PRIMARY KEY REFERENCES items(id),state TEXT NOT NULL,error TEXT NOT NULL DEFAULT '');");}
static Item parse(json_object* j){require(j&&json_object_get_type(j)==json_type_object,"entry must be object");Item x{str(j,"id"),str(j,"title"),str(j,"version"),str(j,"min_fw"),str(j,"license"),str(j,"kind"),str(j,"uri"),str(j,"sha256"),json_object_get_int64(field(j,"size",json_type_int))};require(match(x.id,"[A-Za-z0-9][A-Za-z0-9._-]{0,79}"),"invalid id");firmware(x.fw);require(match(x.sha,"[0-9a-f]{64}"),"invalid SHA-256");require(x.size>=4,"invalid size");require(x.kind=="local"||x.kind=="https"||x.kind=="torrent"||x.kind=="magnet","unsupported kind");if(x.kind=="https")require(x.uri.rfind("https://",0)==0,"HTTPS required");if(x.kind=="magnet")require(x.uri.rfind("magnet:?",0)==0,"invalid magnet");if(x.kind=="local"||x.kind=="torrent")require(fs::path(x.uri).is_absolute(),"local source requires absolute path");return x;}
static S read_bounded(const fs::path& path,size_t limit){
 require(fs::is_regular_file(path),"expected regular file");
 std::ifstream f(path,std::ios::binary);require(bool(f),"cannot open file");
 S bytes(limit+1,'\0');f.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
 require(!f.bad(),"file read error");bytes.resize(static_cast<size_t>(f.gcount()));
 require(bytes.size()<=limit,"file exceeds size limit");return bytes;
}
static void import_bytes(DB& d,const S& bytes){
 auto tok=std::unique_ptr<json_tokener,decltype(&json_tokener_free)>(json_tokener_new_ex(32),json_tokener_free);
 require(bool(tok),"JSON parser init");json_tokener_set_flags(tok.get(),JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
 std::unique_ptr<json_object,decltype(&json_object_put)> j(json_tokener_parse_ex(tok.get(),bytes.data(),static_cast<int>(bytes.size())),json_object_put);
 require(json_tokener_get_error(tok.get())==json_tokener_success && json_tokener_get_parse_end(tok.get())==bytes.size(),"invalid catalog JSON");
require(j&&json_object_get_type(j.get())==json_type_object,"invalid JSON");require(json_object_get_int(field(j.get(),"schema",json_type_int))==1,"unsupported schema");auto arr=field(j.get(),"items",json_type_array);require(json_object_array_length(arr)<=10000,"too many entries");d.exec("BEGIN IMMEDIATE");try{for(size_t i=0;i<json_object_array_length(arr);++i){auto x=parse(json_object_array_get_idx(arr,i));St s(d,"INSERT INTO items VALUES(?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET title=excluded.title,version=excluded.version,fw=excluded.fw,license=excluded.license,kind=excluded.kind,uri=excluded.uri,sha=excluded.sha,size=excluded.size WHERE NOT EXISTS(SELECT 1 FROM queue WHERE queue.id=excluded.id)");s.set(1,x.id);s.set(2,x.title);s.set(3,x.version);s.set(4,x.fw);s.set(5,x.license);s.set(6,x.kind);s.set(7,x.uri);s.set(8,x.sha);s.set(9,x.size);s.step();require(sqlite3_changes(d.p)==1,"entry already queued; remove queue entry first: "+x.id);}d.exec("COMMIT");}catch(...){d.exec("ROLLBACK");throw;}}
static void import(DB& d,const fs::path& path){import_bytes(d,read_bounded(path,8*1024*1024));}
static void import_signed(DB& d,const fs::path& root,const fs::path& path,const fs::path& sigpath){
 const auto bytes=read_bounded(path,8*1024*1024);const auto sig=read_bounded(sigpath,64);
 require(sig.size()==64,"expected raw 64-byte Ed25519 signature");
 const auto pem=read_bounded(root/"catalog-trust.pem",16384);
 auto bio=std::unique_ptr<BIO,decltype(&BIO_free)>(BIO_new_mem_buf(pem.data(),static_cast<int>(pem.size())),BIO_free);
 require(bool(bio),"key buffer init");
 auto key=std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)>(PEM_read_bio_PUBKEY(bio.get(),nullptr,nullptr,nullptr),EVP_PKEY_free);
 require(key&&EVP_PKEY_base_id(key.get())==EVP_PKEY_ED25519,"expected pinned Ed25519 public key");
 auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);
 require(ctx&&EVP_DigestVerifyInit(ctx.get(),nullptr,nullptr,nullptr,key.get())==1,"signature init failed");
 require(EVP_DigestVerify(ctx.get(),reinterpret_cast<const unsigned char*>(sig.data()),sig.size(),reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size())==1,"catalog signature invalid");
 import_bytes(d,bytes);
}
static Item get(DB& d,const S& id){St s(d,"SELECT * FROM items WHERE id=?");s.set(1,id);require(s.step(),"unknown item");return {s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.str(5),s.str(6),s.str(7),s.num(8)};}
static void state(DB& d,const S& id,const S& status,const S& error=""){St s(d,"UPDATE queue SET state=?,error=? WHERE id=?");s.set(1,status);s.set(2,error);s.set(3,id);s.step();}
static S sha256(const fs::path& p){std::ifstream f(p,std::ios::binary);require(bool(f),"cannot read package");auto ctx=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(),EVP_MD_CTX_free);require(ctx&&EVP_DigestInit_ex(ctx.get(),EVP_sha256(),nullptr)==1,"SHA init");char b[65536];while(f.read(b,sizeof b)||f.gcount()){require(EVP_DigestUpdate(ctx.get(),b,static_cast<size_t>(f.gcount()))==1,"SHA update");}require(f.eof()&&!f.bad(),"read error");unsigned char out[EVP_MAX_MD_SIZE];unsigned n=0;require(EVP_DigestFinal_ex(ctx.get(),out,&n)==1,"SHA final");std::ostringstream s;for(unsigned i=0;i<n;++i)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(out[i]);return s.str();}
struct Sink{std::ofstream f;uint64_t left;};
static size_t write_cb(char* ptr,size_t a,size_t b,void* arg){auto& s=*static_cast<Sink*>(arg);if(a&&b>SIZE_MAX/a)return 0;size_t n=a*b;if(n>s.left)return 0;s.f.write(ptr,n);if(!s.f)return 0;s.left-=n;return n;}
static void https(const Item& x,const fs::path& dst){require(curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK,"curl global init");struct Cleanup{~Cleanup(){curl_global_cleanup();}} cleanup;auto c=std::unique_ptr<CURL,decltype(&curl_easy_cleanup)>(curl_easy_init(),curl_easy_cleanup);require(bool(c),"curl init");Sink sink{std::ofstream(dst,std::ios::binary|std::ios::trunc),static_cast<uint64_t>(x.size)};require(bool(sink.f),"cannot open staging file");curl_easy_setopt(c.get(),CURLOPT_URL,x.uri.c_str());curl_easy_setopt(c.get(),CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(c.get(),CURLOPT_REDIR_PROTOCOLS_STR,"https");curl_easy_setopt(c.get(),CURLOPT_FOLLOWLOCATION,1L);curl_easy_setopt(c.get(),CURLOPT_MAXREDIRS,5L);curl_easy_setopt(c.get(),CURLOPT_FAILONERROR,1L);curl_easy_setopt(c.get(),CURLOPT_CONNECTTIMEOUT,30L);curl_easy_setopt(c.get(),CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(c.get(),CURLOPT_SSL_VERIFYHOST,2L);if(const char* ca=std::getenv("DEMENTRE_CA_BUNDLE"))curl_easy_setopt(c.get(),CURLOPT_CAINFO,ca);curl_easy_setopt(c.get(),CURLOPT_LOW_SPEED_LIMIT,1024L);curl_easy_setopt(c.get(),CURLOPT_LOW_SPEED_TIME,60L);curl_easy_setopt(c.get(),CURLOPT_WRITEFUNCTION,write_cb);curl_easy_setopt(c.get(),CURLOPT_WRITEDATA,&sink);auto r=curl_easy_perform(c.get());require(r==CURLE_OK,curl_easy_strerror(r));long status=0;require(curl_easy_getinfo(c.get(),CURLINFO_RESPONSE_CODE,&status)==CURLE_OK&&status==200,"expected HTTP 200");sink.f.close();require(bool(sink.f)&&sink.left==0,"incomplete download");}
#ifdef DEMENTRE_TORRENT
void torrent_download(const S&,bool,const fs::path&,int64_t);
#endif
static void run(DB& d,const fs::path& root,const S& id){auto x=get(d,id);{St s(d,"SELECT state FROM queue WHERE id=?");s.set(1,id);require(s.step(),"enqueue first");require(s.str(0)=="queued"||s.str(0)=="failed","item not ready to fetch");}auto dir=root/"packages";fs::create_directories(dir);require(fs::space(dir).available>=static_cast<uint64_t>(x.size),"insufficient space");auto dst=dir/(x.id+".pkg");auto tmp=dir/(x.id+".part");require(fs::symlink_status(dst).type()==fs::file_type::not_found,"destination exists; inspect manually");require(fs::symlink_status(tmp).type()==fs::file_type::not_found,"staging exists; recover or inspect manually");state(d,id,"downloading");try{if(x.kind=="local"){require(fs::is_regular_file(x.uri)&&fs::file_size(x.uri)==static_cast<uint64_t>(x.size),"local size mismatch");fs::copy_file(x.uri,tmp,fs::copy_options::overwrite_existing);}else if(x.kind=="https")https(x,tmp);else{
#ifdef DEMENTRE_TORRENT
 torrent_download(x.uri,x.kind=="magnet",tmp,x.size);
#else
 throw std::runtime_error("torrent backend not built");
#endif
}state(d,id,"verifying");require(fs::file_size(tmp)==static_cast<uint64_t>(x.size),"size mismatch");require(sha256(tmp)==x.sha,"SHA-256 mismatch");std::ifstream f(tmp,std::ios::binary);unsigned char magic[4]{};f.read(reinterpret_cast<char*>(magic),4);require(f.gcount()==4&&magic[0]==0x7f&&magic[1]=='C'&&magic[2]=='N'&&magic[3]=='T',"not a PS4 PKG header");f.close();fs::rename(tmp,dst);state(d,id,"verified");std::cout<<"Verified staging file: "<<dst<<"\nNot installed; PS4 installer backend is not implemented.\n";}catch(const std::exception& e){state(d,id,"failed",e.what());std::error_code ec;fs::remove(tmp,ec);throw;}}
static void discovered_schema(DB& d){d.exec("CREATE TABLE IF NOT EXISTS discovered(source TEXT NOT NULL, item_key TEXT NOT NULL, title TEXT NOT NULL, description TEXT NOT NULL, cover TEXT NOT NULL, title_id TEXT NOT NULL, version TEXT NOT NULL, fw TEXT NOT NULL, PRIMARY KEY(source,item_key));");}
static void discover(DB& d,const S& location,bool remote){auto entries=parse_site(location,remote);discovered_schema(d);d.exec("BEGIN IMMEDIATE");try{St del(d,"DELETE FROM discovered WHERE source=?");del.set(1,location);del.step();for(const auto& x:entries){St s(d,"INSERT INTO discovered VALUES(?,?,?,?,?,?,?,?)");s.set(1,x.source);s.set(2,x.key);s.set(3,x.title);s.set(4,x.description);s.set(5,x.cover);s.set(6,x.title_id);s.set(7,x.version);s.set(8,x.min_fw);s.step();}d.exec("COMMIT");}catch(...){d.exec("ROLLBACK");throw;}std::cout<<"Metadata records: "<<entries.size()<<"; no download entries imported.\n";}
static void list_discovered(DB& d,const S& query){discovered_schema(d);St s(d,"SELECT title,title_id,version,fw,source FROM discovered WHERE instr(lower(title),lower(?))>0 OR ?='' ORDER BY title,source");s.set(1,query);s.set(2,query);while(s.step())std::cout<<s.str(0)<<'\t'<<s.str(1)<<'\t'<<s.str(2)<<'\t'<<s.str(3)<<'\t'<<s.str(4)<<'\n';}

// A single writer protects package staging and queue transitions on Linux.
struct StoreLock {
 int fd=-1;
 explicit StoreLock(const fs::path& root){fd=::open((root/".lock").c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);require(fd>=0,"cannot open store lock");if(flock(fd,LOCK_EX|LOCK_NB)!=0){::close(fd);fd=-1;throw std::runtime_error("store is busy");}}
 ~StoreLock(){if(fd>=0)::close(fd);}
};
static void source_schema(DB& d){d.exec("CREATE TABLE IF NOT EXISTS sources(name TEXT PRIMARY KEY,location TEXT NOT NULL,kind TEXT NOT NULL,enabled INTEGER NOT NULL DEFAULT 1,last_sync TEXT NOT NULL DEFAULT '',last_error TEXT NOT NULL DEFAULT '');");}
static void source_add(DB& d,const S& name,const S& kind,const S& location){
 require(match(name,"[A-Za-z0-9][A-Za-z0-9._-]{0,79}"),"invalid source name");
 require(location.size()<=4096,"source location too long");
 require(kind=="file"||kind=="https","source kind must be file or https");
 if(kind=="https")require(location.rfind("https://",0)==0,"HTTPS required");
 else require(fs::path(location).is_absolute(),"absolute file path required");
 St s(d,"INSERT INTO sources(name,location,kind) VALUES(?,?,?)");s.set(1,name);s.set(2,location);s.set(3,kind);s.step();
}
static void source_import(DB& d,const fs::path& path){
 require(fs::file_size(path)<=1024*1024,"source manifest exceeds 1 MiB");
 std::unique_ptr<json_object,decltype(&json_object_put)> j(json_object_from_file(path.c_str()),json_object_put);
 require(j&&json_object_get_type(j.get())==json_type_object,"invalid source JSON");
 require(json_object_get_int(field(j.get(),"schema",json_type_int))==1,"unsupported source schema");
 auto arr=field(j.get(),"sources",json_type_array);require(json_object_array_length(arr)<=200,"too many sources");
 d.exec("BEGIN IMMEDIATE");try{for(size_t i=0;i<json_object_array_length(arr);++i){auto e=json_object_array_get_idx(arr,i);require(e&&json_object_get_type(e)==json_type_object,"invalid source entry");source_add(d,str(e,"name"),str(e,"kind"),str(e,"location"));}d.exec("COMMIT");}catch(...){d.exec("ROLLBACK");throw;}
}
static void source_enable(DB& d,const S& name,bool enabled){St s(d,"UPDATE sources SET enabled=? WHERE name=?");s.set(1,int64_t(enabled));s.set(2,name);s.step();require(sqlite3_changes(d.p)==1,"unknown source");}
static void source_list(DB& d){St s(d,"SELECT name,kind,enabled,location,last_sync,last_error FROM sources ORDER BY name");while(s.step())std::cout<<s.str(0)<<'\t'<<s.str(1)<<'\t'<<s.num(2)<<'\t'<<s.str(3)<<'\t'<<s.str(4)<<'\t'<<s.str(5)<<'\n';}
static int source_sync(DB& d,const S& name){
 struct Source{S name,kind,location;};std::vector<Source> all;
 {St s(d,"SELECT name,kind,location FROM sources WHERE enabled=1 AND (?='' OR name=?) ORDER BY name");s.set(1,name);s.set(2,name);while(s.step())all.push_back({s.str(0),s.str(1),s.str(2)});}
 if(!name.empty())require(!all.empty(),"source missing or disabled");
 int failures=0;
 for(const auto& x:all){S error;try{discover(d,x.location,x.kind=="https");}catch(const std::exception& e){error=e.what();++failures;}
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
static void recover(DB& d,const fs::path& root){
 std::vector<S> ids;{St s(d,"SELECT id FROM queue WHERE state IN ('downloading','verifying')");while(s.step())ids.push_back(s.str(0));}
 for(const auto& id:ids){auto x=get(d,id);auto dst=root/"packages"/(id+".pkg");auto tmp=root/"packages"/(id+".part");
  if(fs::is_regular_file(dst)&&!fs::is_symlink(dst)&&fs::file_size(dst)==static_cast<uint64_t>(x.size)&&sha256(dst)==x.sha){std::ifstream f(dst,std::ios::binary);char magic[4]{};f.read(magic,4);if(f.gcount()==4&&std::memcmp(magic,"\x7f" "CNT",4)==0){state(d,id,"verified");continue;}}
  std::error_code ec;fs::remove(tmp,ec);if(ec){state(d,id,"failed","interrupted; cannot remove partial file");continue;}
  state(d,id,"failed","interrupted; restart explicitly; inspect existing package if present");
 }
 std::cout<<"Recovered interrupted records: "<<ids.size()<<'\n';
}
static void storage(const fs::path& root){auto s=fs::space(root);std::cout<<"capacity\t"<<s.capacity<<"\navailable\t"<<s.available<<"\n";}
static void help(){std::cout<<"Dementre Store " DEMENTRE_VERSION " (desktop prototype)\n"
 "import FILE | import-signed FILE SIGNATURE | list [QUERY] | enqueue ID FW | queue | fetch ID | fetch-all | recover | remove ID | storage\n"
 "update-check FW | update-stage FW | update-verify TAG FW MANIFEST SIGNATURE [PACKAGE] | update-toggle | update-auto-download\n"
 "discover HTTPS_URL | discover-file HTML | discovered [QUERY]\n"
 "source-add NAME file|https LOCATION | source-import FILE | sources | source-enable NAME 0|1 | source-sync [NAME] | source-remove NAME\n";}
namespace dementre {
static int dispatch(DB& d,const fs::path& root,const std::vector<S>& a){
 require(!a.empty(),"missing command");const auto& cmd=a[0];auto n=a.size();
 if(cmd=="discover"&&n==2)discover(d,a[1],true);
 else if(cmd=="discover-file"&&n==2)discover(d,a[1],false);
 else if(cmd=="discovered"&&(n==1||n==2))list_discovered(d,n==2?a[1]:"");
 else if(cmd=="import"&&n==2)import(d,a[1]);
 else if(cmd=="import-signed"&&n==3)import_signed(d,root,a[1],a[2]);
 else if(cmd=="list"&&(n==1||n==2))list_items(d,n==2?a[1]:"");
 else if(cmd=="enqueue"&&n==3)enqueue(d,a[1],a[2]);
 else if(cmd=="queue"&&n==1)queue_list(d);
 else if(cmd=="fetch"&&n==2)run(d,root,a[1]);
 else if(cmd=="fetch-all"&&n==1)return fetch_all(d,root)?1:0;
 else if(cmd=="recover"&&n==1)recover(d,root);
 else if(cmd=="storage"&&n==1)storage(root);
 else if(cmd=="source-add"&&n==4)source_add(d,a[1],a[2],a[3]);
 else if(cmd=="source-import"&&n==2)source_import(d,a[1]);
 else if(cmd=="sources"&&n==1)source_list(d);
 else if(cmd=="source-enable"&&n==3){require(a[2]=="0"||a[2]=="1","use 0 or 1");source_enable(d,a[1],a[2]=="1");}
 else if(cmd=="source-sync"&&(n==1||n==2))return source_sync(d,n==2?a[1]:"")?1:0;
 else if(cmd=="source-remove"&&n==2)source_remove(d,a[1]);
 else if(cmd=="remove"&&n==2){St s(d,"DELETE FROM queue WHERE id=? AND state NOT IN ('downloading','verifying')");s.set(1,a[1]);s.step();require(sqlite3_changes(d.p)==1,"not removable");}
 else throw std::runtime_error("invalid command or arguments");
 return 0;
}
Result command(const fs::path& root,const std::vector<S>& args){
 try{fs::create_directories(root);StoreLock lock(root);
 if(args.size()==1&&(args[0]=="update-toggle"||args[0]=="update-auto-download")){
 bool check=args[0]=="update-toggle";auto p=root/(check?"updates.disabled":"updates.auto-download");
 if(fs::symlink_status(p).type()!=fs::file_type::not_found){require(fs::is_regular_file(p)&&!fs::is_symlink(p),"Unsafe update setting");require(fs::remove(p),"Cannot remove update setting");return {true,check?"Automatic checks enabled":"Automatic downloads disabled"};}
 std::ofstream f(p);require(bool(f),"Cannot save update setting");f<<"1\n";f.close();require(bool(f),"Cannot save update setting");return {true,check?"Automatic checks disabled":"Automatic downloads enabled"};}
 if(args.size()==2&&(args[0]=="update-check"||args[0]=="update-stage")){auto r=github_update(root,args[1],args[0]=="update-stage");if(r.ok)std::cout<<r.message<<'\n';return r;}
 if((args.size()==5||args.size()==6)&&args[0]=="update-verify"){auto r=verify_local_update(root,args[1],args[2],args[3],args[4],args.size()==6?fs::path(args[5]):fs::path{});if(r.ok)std::cout<<r.message<<'\n';return r;}
 verify_database(root);DB d(root/"store.db");schema(d);source_schema(d);int rc=dispatch(d,root,args);return {rc==0,rc==0?"Completed":"One or more tasks failed; see queue or sources"};}
 catch(const std::exception& e){diagnostic_log(root,e.what());return {false,e.what()};}
}
Snapshot snapshot(const fs::path& root){
 fs::create_directories(root);StoreLock lock(root);verify_database(root);DB d(root/"store.db");schema(d);source_schema(d);discovered_schema(d);Snapshot v;
 {St s(d,"SELECT id,title,version,fw,kind,size FROM items ORDER BY title,id");while(s.step())v.games.push_back({s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.num(5)});}
 {St s(d,"SELECT title,title_id,version,fw,source FROM discovered ORDER BY title,source");while(s.step())v.discovered.push_back({s.str(0),s.str(1),s.str(2),s.str(3),s.str(4)});}
 {St s(d,"SELECT queue.id,items.title,state,error FROM queue JOIN items USING(id) ORDER BY queue.rowid");while(s.step())v.jobs.push_back({s.str(0),s.str(1),s.str(2),s.str(3)});}
 {St s(d,"SELECT name,kind,location,last_sync,last_error,enabled FROM sources ORDER BY name");while(s.step())v.sources.push_back({s.str(0),s.str(1),s.str(2),s.str(3),s.str(4),s.num(5)!=0});}
 std::error_code ec; auto space=fs::space(root,ec);
 v.storage_known=!ec && space.available!=static_cast<uintmax_t>(-1);
 if(v.storage_known)v.available=space.available;
 return v;
}
int cli(int argc,char** argv){
 if(argc==2&&S(argv[1])=="--version"){std::cout<<"Dementre Store " DEMENTRE_VERSION "\n";return 0;}
 if(argc==2&&S(argv[1])=="--help"){help();return 0;}
 if(argc<3){std::cerr<<"Error: usage: dementre ROOT COMMAND (use --help)\n";return 1;}
 std::vector<S> a;for(int i=2;i<argc;++i)a.emplace_back(argv[i]);auto r=command(argv[1],a);if(!r.ok)std::cerr<<"Error: "<<r.message<<'\n';return r.ok?0:1;
}
}
