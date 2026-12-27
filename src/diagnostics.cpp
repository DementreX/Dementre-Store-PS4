#include <algorithm>
#include "idle.hpp"
#include "controller.hpp"
#include "keyboard.hpp"
#include "endpoints.hpp"
#include "native_http.hpp"
#include "diagnostics.hpp"
#include "store.hpp"
#include "peer_download.hpp"
#include "ui_model.hpp"
#include "site_parser.hpp"
#include "text.hpp"
#include <chrono>
#include <cerrno>
#include <ctime>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <json-c/json.h>
#include <openssl/rand.h>
#include "trust.hpp"
#include "access.hpp"
#include <openssl/pem.h>
#include "updater.hpp"
#include <sqlite3.h>
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
#endif
#ifndef DEMENTRE_GIT_SHA
#define DEMENTRE_GIT_SHA "unknown"
#endif
namespace dementre {
namespace fs=std::filesystem;
namespace io=platform::storage;
namespace {
constexpr size_t limit=512*1024;
// Preserve the session identity and recent complete lines. Replace the log
// atomically under its existing mutex, without rotating other sessions.
bool compactSession(std::string& data){
    auto header=data.find('\n');
    auto cut=data.find('\n',data.size()/2);
    if(header==data.npos||header>160||cut==data.npos||cut<=header)return false;
    data.erase(header+1,cut-header);
    return true;
}
std::string filename(int n){return n?"session."+std::to_string(n)+".log":"session.log";}
std::string now(){return std::to_string(static_cast<long long>(std::time(nullptr)));}
using Json=std::unique_ptr<json_object,decltype(&json_object_put)>;
void field(json_object* j,const char* key,const std::string& value) {
    json_object_object_add(j,key,json_object_new_string(value.c_str()));
}
}
Log::Log(const fs::path& root) noexcept {
    try {
        dir=root/"logs";
        io::directory(dir);
        for(int i=9;i>0;--i){
            auto prev=dir/filename(i-1);
            if(io::exists(prev))fs::rename(prev,dir/filename(i));
        }
        auto header=now()+" start " DEMENTRE_VERSION " " DEMENTRE_GIT_SHA "\n";
        session=dir/filename(0);
        io::replace(session,header);
        written=header.size();
        enabled=true;
    } catch(...) { enabled=false; }
}
bool Log::previousExit() noexcept {
    if(!enabled)return false;
    try{
        auto path=dir/filename(1);
        if(!io::exists(path))return false;
        auto previous=io::read(path,limit);
        constexpr std::string_view end=" shutdown 0\n";
        if(previous.size()<end.size()||previous.compare(previous.size()-end.size(),end.size(),end)!=0)
            event("previous-incomplete",-1);
        return interruptedSchedule(previous);
    }catch(...){event("previous-read",-1);return false;}
}
void Log::error(std::string_view message) noexcept {
    // Match fixed categories only. Never copy exception text or command arguments.
    struct Rule{std::string_view key,event;};
    static constexpr Rule rules[]={
        {"Лимит GitHub","error-http"},{"HTTP","error-http"},{"TLS","error-tls"},{"SSL","error-tls"},{"DNS","error-dns"},
        {"JSON","error-json"},{"json","error-json"},{"SQLite","error-db"},{"sqlite","error-db"},
        {"signature","error-signature"},{"подпис","error-signature"},{"SHA","error-hash"},
        {"хеш","error-hash"},{"мест","error-space"},{"space","error-space"},{"пир","error-peer"},
        {"Пиры","error-peer"},{"энтропии","error-peer"},{"DHT","error-peer"},{"UDP","error-peer"},{"TCP","error-peer"},{"торрент","error-torrent"},{"torrent","error-torrent"},
        {"PKG","error-pkg"},{"файл","error-file"},{"file","error-file"},{"тайм","error-timeout"}};
    for(auto rule:rules)if(message.find(rule.key)!=message.npos){event(rule.event,-1);return;}
    event("error-other",-1);
}
void Log::requested(std::string_view id) noexcept {
    // Log the selection from the UI thread, before creating the worker.
    // Never persist arbitrary command arguments.
    constexpr std::string_view tests[]={"all","firmware","graphics","pad","pad_reconnect","storage",
        "permissions","space","sqlite","catalog","search","parser","entropy","network","dns",
        "update_key","https","github","ca_bundle","torrent","queue_launch","p2p_sockets","peer_retry","peer_buffers","peer_session","magnet_metadata","catalog_sizes","catalog_vr","index_sync","download_checks","preview_policy","idle_policy","release_https"};
    for(auto test:tests)if(test==id){
        record(test,0,true);return;
    }
}
void Log::event(std::string_view action,int result) noexcept {record(action,result,false);}
void Log::record(std::string_view action,int result,bool request) noexcept {
    if(!enabled)return;
    if(!level&&result>=0&&action!="quit"&&action!="shutdown")return;
    if(level<2&&(action=="section"||action=="focus"))return;
    try {
        std::lock_guard<std::mutex> lock(guard);
        if(!enabled)return;
        // Never log arguments, user-provided strings, exception messages or URLs.
        static constexpr std::string_view events[]={
            "catalog-open","catalog-check","catalog-links","catalog-count","api-wait","api-pending","api-delay",
            "idle-api","api-clock-ms",
            "release-retry","preview-copy","preview-offer","preview-save","preview-save-copy","preview-existing",
            "preview-sums","preview-resume","preview-download","preview-hash","preview-save-file","preview-partial","preview-ready",
            "preview_policy","preview-fixture","preview-integrity","preview-boundary","preview-controls",
            "preview-schedule","preview-cached","update-resume","update-scheduled","update-alpha-cache",
            "preview-headers","release_https","probe-sums","probe-compare","probe-manifest","probe-signature","probe-tamper","update-cache-invalid",
            "idle_policy","idle-clock","idle-schedule","idle-recover","idle-seconds","idle-draws","idle-sdl","idle-wake","auto-hold","auto-resume","space-idle-stop",
            "catalog-auto","index-probe","index-hit","index-miss","sync-probe",
            "index-hash","index-compare","index-unchanged","index-parse","index-rows","db-rollback",
            "download_checks","index_sync","sync-fixture","sync-import","sync-hit","sync-rollback","sync-changed",
            "db-handle","db-allocate","db-read","db-attach","queue-saved","queue-shown",
            "fetch-reuse","fetch-item","fetch-path","fetch-space","fetch-saved","fetch-descriptor","fetch-paused",
            "queue_launch","queue-fixture","queue-launch","queue-handoff","queue-reopen","queue-backup","queue-recovery","queue-waiting","queue-packages","queue-cleanup",
            "http_redirect","http_redirect_denied","http_manual","http_timeout_denied","torrent-redirect",
            "http_headers","http_default","http-limit","http-template-rc","http-result","http-size",
            "http-hop","http-oversize","http-fallback","http-curl-hop",
            "store-dir","store-lock","db-open","db-check","db-ready","snapshot-begin","snapshot-index","snapshot-space","catalog-kept","torrent-lookup","torrent-cache",
            "ui-wait","release-bytes","update-recent","update-start","update-found","update-manual","update-save","update-hash","torrent-save","torrent-wait","dht-poll","peer-flush",
            "space-module","space-symbol","space-call","space-values","space-user","space-path-code","space-total-mib",
            "space-list","space-service","space-user-path","space-user-code",
            "space-packages","space-db","space-root","space-loaded-sys","space-loaded-util",
            "space-sysmodule","space-mount","space-app-util","space-app-sys","space-common-util","space-common-sys",
            "p2p_sockets","p2p-tcp","p2p-udp","p2p-bind","p2p-empty","p2p-loop","catalog_sizes","catalog_vr",
            "vr-parser","vr-sections","vr-filter",
            "peer-budget","peer-connect-wait","peer-data-wait","peer-handshake","peer-choked","peer-missing",
            "peer-eof","peer-recv","peer-refused","peer-protocol","peer-bad-piece",
            "peer-seen","peer-frame","peer-window","peer-request","peer-block","peer-hash",
            "peer-control-limit","peer-oversize","piece-written",
            "peer-retry-wait","peer-retry-stop","peer-retry",
            "piece-begin","piece-resume","piece-verified","piece-io-error","piece-synced-mib",
            "ime-open","ime-fallback","ime-done","ime-cancel",
            "waiting-load","waiting-saved","waiting-next","waiting-skipped","waiting-save-error",
            "pkg-checked-mib","pkg-rename","fetch-memory","fetch-preserved",
            "transfer-sdl","transfer-part-kib","transfer-draws",
            "peer_retry","retry-clock","retry-pause","retry-permanent","retry-ms",
            "peer_buffers","blocks-window","blocks-restart",
            "peer_session","session-order","session-frames","session-switch",
            "magnet_metadata","magnet-frame","magnet-hash","magnet-card",
            "magnet-start","magnet-peers","magnet-bytes","magnet-cache","peer-metadata-wait",
            "udp-open","udp-nbio","udp-mode","tcp-open","tcp-nbio","tcp-mode",
            "p2p-mode","udp-length","udp-value","udp-dontwait","udp-loop-ok","tcp-length","tcp-value","tcp-timeout",
            "dht-hosts","dht-sent","dht-replies","dht-first-send","dht-first-result","queue-descriptor",
            "descriptor-open","descriptor-sha256","descriptor-parse","descriptor-ready",
            "rng-device","rng-module","rng-call","rng-ready","rng-device-error","rng-module-error",
            "dht-send","dht-recv","tcp-connect","tcp-error","tcp-send","tcp-recv",
            "error-http","error-tls","error-dns","error-json","error-db","error-signature","error-hash","error-space","error-peer","error-torrent","error-pkg","error-file","error-timeout","error-other",
            "previous-incomplete","previous-read","attempt","curl-code","http-code","curl-request","torrent-parse","poster-local","poster-web","op","elapsed-ms","cards","queue-size","sources","free-mib","source-index","source-request","source-result","db-write","db-commit","db-save","index-bytes","torrent-read","torrent-bytes","pkg-mib","resume-mib","pkg-verify","dht-socket","dht-dns","dht-nonce","dht-start","dht-found","peer-connect","peer-drop","peer-ready","transfer-mib","speed-kib","pause","cancel","auto","card-open","card-close","variant","page","filter","search-open","menu","poster-start","poster-end","usb-export","release-list","manifest","verify-update","stage-update","@refresh","sync_minutes","log_level","download_kib","upload_kib","reset",
            "all","db","video","pad","section","focus","disconnect","quit","worker","finish","open",
            "pad-error","pad-sdl","pad-shared","pad-return","pad-input","pad_reconnect",
            "pad-sleep","pad-rebind","pad-buttons",
            "pkg-delete","pkg-delete-check","pkg-delete-file","pkg-migrate","pkg-move-error","pkg-moved","pkg-scan","source-sync","crawl-source","torrent-pkg","torrent-file","source-import","source-enable","source-remove","recover","restore-db","fetch","remove","enqueue",
            "import","import-signed","catalog-sync","update-check","update-stage","update-auto-stage","command-result","update-export","update-toggle","update-auto-download",
            "github-source","source-priority","source-config","update-channel","diagnostics","export","exit","shutdown","snapshot","bootstrap","test","settings","failure",
            "firmware","graphics","storage","permissions","space","space-open","space-stat","space-data","sqlite","catalog","search","parser","entropy","network","dns",
            "tls_ca","ca_bundle","update_key","https","github","torrent","installer","installed_apps","sleep",
            "http_init","http_template","http_connect","http_send","http_status","http_read","http_close",
            "ca_read","ca_digest","ca_parse","ca_store","ca_free",
            "fetch-sce","fetch-peer","fetch-curl","diag-enter","diag-services","diag-network","diag-rotate","diag-save","worker-sce","worker-fallback","mode-start","mode-applied","mode-verified","mode-unconfirmed",
            "mode-parent","mode-root","mode-read","mode-open","mode-stat","mode-record","mode-change",
            "mode-verify","mode-budget","mode-memory","mode-errors","mode-skipped","mode-code",
            "display-width","display-height","render-width","render-height"};
        const char* name="event";
        for(auto e:events)if(e==action){name=e.data();break;}
        // No temporary string or path allocation in the worker's first write.
        char line[96];
        int n=std::snprintf(line,sizeof(line),"%lld %s%s %d\n",
            static_cast<long long>(std::time(nullptr)),request?"request-":"",name,result);
        if(n<=0||size_t(n)>=sizeof(line))return;
        if(written+size_t(n)>limit){
            auto recent=io::read(session,limit);
            if(recent.size()!=written||!compactSession(recent))return;
            recent.append(line,size_t(n));
            io::replace(session,recent);
            written=recent.size();
            return;
        }
        io::Writer out(session,written);
        // Preserve the last boundary reached even if a platform call aborts the process.
        const bool durable=request||result<0||action=="shutdown"||action=="idle-seconds"||action=="auto-hold"||
            action=="disconnect"||action=="pad-return"||action=="pad-input"||
            action=="catalog-auto"||action=="index-hit"||action=="index-miss"||action=="torrent-read"||
            action=="torrent-parse"||action=="http_headers"||action=="http_send"||action=="dht-socket"||
            action=="fetch-reuse"||action=="fetch-saved"||action=="index-bytes"||
            action=="index-hash"||action=="index-compare"||action=="index-parse"||
            action=="preview-download"||action=="preview-hash"||action=="preview-save-file"||
            action=="preview-ready"||action=="preview-cached"||action=="preview-partial"||action=="release-retry"||
            action=="index-rows"||action=="db-rollback"||action=="db-commit"||
            action=="descriptor-open"||action=="descriptor-sha256"||action=="descriptor-parse"||
            action=="descriptor-ready"||action=="rng-device"||action=="rng-module"||action=="rng-call"||
            action=="rng-ready"||action=="dht-first-send"||action=="dht-first-result"||
            action=="dht-dns"||action=="dht-nonce"||action=="peer-connect"||action=="pkg-verify"||
            action=="peer-ready"||action=="peer-window"||action=="peer-request"||action=="peer-block"||
            action=="peer-hash"||action=="piece-written"||
            action=="piece-resume"||action=="piece-synced-mib"||action=="pkg-checked-mib"||
            action=="pkg-rename"||action=="peer-retry-wait"||action=="peer-retry-stop";
        enabled=out.write(line,size_t(n))&&(!durable||out.sync())&&out.close();
        if(enabled)written+=size_t(n);
    }catch(...){enabled=false;}
}
void Log::exportTo(const fs::path& usb)const {
    if(!enabled)throw std::runtime_error("Журнал недоступен");
    const auto target=usb/("Dementre-" DEMENTRE_VERSION "-"+now());
    if(!io::exists(usb)||io::exists(target))throw std::runtime_error("Проверьте USB");
    io::directory(target);
    for(int i=0;i<10;++i) {
        auto name=filename(i);
        if(io::exists(dir/name))io::replace(target/name,io::read(dir/name,limit));
    }
    for(auto name:{"diagnostics.json","diagnostics.previous.json","inventory.json"}){
        auto report=dir.parent_path()/"diagnostics"/name;
        if(io::exists(report))io::replace(target/report.filename(),io::read(report,limit));
    }
}
std::string statusRu(const std::string& status) {
    if(status=="PASS")return "Пройден";
    if(status=="FAIL")return "Ошибка";
    if(status=="BLOCKED")return "Недоступно";
    if(status=="BUILD ONLY")return "Только сборка";
    return "Не проверено";
}
std::vector<ReportRow> diagnose(const fs::path& root,const std::string& test,Device device,
                                const ProbeStarted& started,Log* log) {
    using namespace std::chrono;
    if(log)log->event("diag-enter");
    std::vector<ReportRow> results;
    Json doc(json_object_new_object(),json_object_put);
    auto* rows=json_object_new_array();
    json_object_object_add(doc.get(),"tests",rows);
    auto* services=json_object_new_array();
    json_object_object_add(doc.get(),"services",services);
    if(log)log->event("diag-services");
    json_object_object_add(doc.get(),"ime_opened",json_object_new_int64(device.imeOpened));
    json_object_object_add(doc.get(),"ime_accepted",json_object_new_int64(device.imeAccepted));
    json_object_object_add(doc.get(),"ime_error",json_object_new_int(device.imeError));
    for(const auto& service:platform::services(device.pad,device.sdlPad,device.video,device.imeOpened&&!device.imeError)) {
        auto* j=json_object_new_object();
        field(j,"id",service.name);field(j,"backend",platform::label(service.backend));
        field(j,"implementation",service.implementation);field(j,"reason",service.reason);
        json_object_array_add(services,j);
    }
    auto* worker=json_object_new_object();
    field(worker,"id","worker");
    field(worker,"backend",device.nativeWorker?"NATIVE":"FALLBACK");
    field(worker,"implementation",device.nativeWorker?"scePthreadCreate":"std::async");
    field(worker,"reason",device.workerError?"Не удалось запустить системный поток":"");
    json_object_object_add(worker,"code",json_object_new_int(device.workerError));
    json_object_array_add(services,worker);
    if(log)log->event("diag-network");
    auto sys=platform::currentNetwork();
#ifdef DEMENTRE_ORBIS
    field(doc.get(),"target","orbis");
    const char* os="NATIVE";
#else
    field(doc.get(),"target","host");
    const char* os="FALLBACK";
#endif
    const auto directory=root/"diagnostics";
    const auto report=directory/"diagnostics.json";
#ifdef DEMENTRE_ORBIS
    auto permissions=io::modeResult();
    auto* access=json_object_new_object();
    json_object_object_add(doc.get(),"permissions",access);
    field(access,"requested","0777");
    json_object_object_add(access,"applied",json_object_new_int(permissions.applied));
    json_object_object_add(access,"verified",json_object_new_int(permissions.verified));
    json_object_object_add(access,"unconfirmed",json_object_new_int(permissions.unconfirmed));
    field(access,"last_stage",permissions.lastStage);
    json_object_object_add(access,"skipped",json_object_new_int(permissions.skipped));
    json_object_object_add(access,"errors",json_object_new_int(permissions.failed));
    json_object_object_add(access,"last_code",json_object_new_int(permissions.lastError));
#endif
    field(doc.get(),"version",DEMENTRE_VERSION);
    field(doc.get(),"commit",DEMENTRE_GIT_SHA);
    field(doc.get(),"firmware",sys.firmware.empty()?"unknown":sys.firmware);
    field(doc.get(),"phase","running");
    field(doc.get(),"requested_test",test);
    json_object_object_add(doc.get(),"pad_returns",json_object_new_int64(device.padReturns));
    json_object_object_add(doc.get(),"pad_input_returns",json_object_new_int64(device.padInputs));
    json_object_object_add(doc.get(),"started_at",json_object_new_int64(std::time(nullptr)));
    auto save=[&]{
        const char* json=json_object_to_json_string_ext(doc.get(),JSON_C_TO_STRING_PLAIN);
        if(!json||std::char_traits<char>::length(json)>limit)
            throw std::runtime_error("Не удалось сформировать отчёт");
        io::replace(report,json);
    };
    platform::Checkpoint step=[&](const char* stage){
        field(doc.get(),"active_step",stage);
        save();
        if(log)log->event(stage);
    };
    auto selected=[&](const std::string& id){
        return test=="all"||test==id||(test=="download_checks"&&
            (id=="space"||id=="catalog_sizes"||id=="index_sync"||id=="p2p_sockets"||id=="peer_retry"||id=="peer_buffers"||id=="peer_session"||id=="magnet_metadata"||id=="entropy"||id=="queue_launch"));
    };
    auto run=[&](const char* id,const char* name,const char* backend,auto fn) {
        if(!selected(id))return;
        // A native fault can terminate the process before the next C++ statement.
        // Publish only completed results and the next step, never a speculative PASS.
        if(results.empty()){
            if(log)log->event("diag-rotate");
            io::directory(directory);
            if(io::exists(report))io::replace(directory/"diagnostics.previous.json",io::read(report,limit));
        }
        if(results.empty()&&log)log->event("diag-save");
        field(doc.get(),"active_test",id);
        save();
        if(log)log->event(id);
        if(started)started(name);
        auto start=platform::Clock::now();
        ReportRow row{name,"NOT TESTED","",backend,0,id};
        try{fn(row);}
        catch(const platform::http::RateLimited& e){
            row.status="BLOCKED";row.code=e.code;
            row.detail="Лимит GitHub. Повтор через "+std::to_string(e.retrySeconds)+" с";
        }
        catch(const platform::NativeError& e){row.status="FAIL";row.detail=e.what();row.code=e.code;}
        catch(const DocumentTransferError& e){
            row.status="FAIL";row.detail=e.what();row.code=e.code;
            if(log)log->event("curl-code",e.code);
        }
        catch(const std::exception&){
            row.status="FAIL";row.detail="Ошибка выполнения";row.code=-1;
            if(auto* stage=json_object_object_get(doc.get(),"active_step"))
                row.detail+="  "+std::string(json_object_get_string(stage));
        }
        json_object_object_del(doc.get(),"active_step");
        if(log)log->event("test",row.code?row.code:row.status=="PASS"?0:row.status=="BLOCKED"?1:-1);
        auto* j=json_object_new_object();
        field(j,"id",id);field(j,"name",name);field(j,"status",row.status);
        field(j,"backend",row.backend);field(j,"detail",row.detail);
        field(j,"version",DEMENTRE_VERSION);field(j,"commit",DEMENTRE_GIT_SHA);
        field(j,"firmware",sys.firmware.empty()?"unknown":sys.firmware);
        json_object_object_add(j,"unix_time",json_object_new_int64(std::time(nullptr)));
        json_object_object_add(j,"duration_ms",json_object_new_int64(duration_cast<milliseconds>(platform::Clock::now()-start).count()));
        json_object_object_add(j,"code",json_object_new_int(row.code));
        json_object_array_add(rows,j);
        results.push_back(row);
    };
    run("firmware","Версия системы",os,[&](auto& r){
        r.code=sys.versionError;r.status=sys.firmware.empty()?"BLOCKED":"PASS";r.detail=sys.firmware;
    });
    run("graphics","Размер экрана","FALLBACK",[&](auto& r){
        if(!device.video||device.width<=0||device.height<=0){r.status="BLOCKED";return;}
        r.status=device.width==device.renderWidth&&device.height==device.renderHeight?"PASS":"FAIL";
        r.detail="Экран "+std::to_string(device.width)+"x"+std::to_string(device.height)+
            "  Вывод "+std::to_string(device.renderWidth)+"x"+std::to_string(device.renderHeight);
    });
    run("pad","Контроллер",device.pad?"NATIVE":device.sdlPad?"FALLBACK":"UNAVAILABLE",[&](auto& r){
        r.status=device.pad||device.sdlPad?"PASS":"BLOCKED";r.code=device.padError;
        r.detail=device.pad?"ScePad":device.sdlPad?"SDL2":"Нет данных контроллера";
        r.detail+="  Возвратов "+std::to_string(device.padReturns)+"  С вводом "+std::to_string(device.padInputs);
    });
    run("pad_reconnect","Переподключение DS4","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        // Use the production state machine with isolated samples. The worker
        // must never read or close the UI thread's physical controller.
        struct Samples {
            int openResult=17,readResult=0,opens=0,closes=0,lookups=0;
            bool connected=true;
            int open(){++opens;return openResult;}
            int existing(){++lookups;return 23;}
            int read(int,OrbisPadData& state){
                state.connected=connected;
                state.buttons=ORBIS_PAD_BUTTON_CROSS;
                state.analogButtons.r2=200;
                state.leftStick.x=state.leftStick.y=128;
                return readResult;
            }
            void close(int){++closes;}
            void resetInit(){}
        } sample;
        auto expect=[](bool ok){if(!ok)throw std::runtime_error("Pad state");};
        platform::Buttons keys{};
        constexpr uint32_t t=0xffffffc0u;
        step("pad-sleep");
        {
            platform::PadSession<Samples&> pad(sample);
            expect(pad.read(keys,t)&&keys[4]&&keys[9]&&!keys[8]);
            sample.connected=false;
            expect(!pad.read(keys,t+1)&&!keys[4]&&!pad.fallbackAllowed());
            sample.connected=true;
            expect(!pad.read(keys,t+100)&&pad.read(keys,t+101)&&sample.opens==1&&!sample.closes);
            sample.readResult=int32_t(ORBIS_PAD_ERROR_DEVICE_NOT_CONNECTED);
            expect(!pad.read(keys,t+102)&&!pad.read(keys,t+5102)&&sample.closes==1);
            expect(!pad.read(keys,t+5202)&&!pad.read(keys,t+10502)&&sample.closes==1);
            sample.readResult=0;
            pad.wake();
            expect(pad.read(keys,t+10503)&&sample.opens==2);
            step("pad-rebind");
            sample.readResult=int32_t(ORBIS_PAD_ERROR_INVALID_HANDLE);
            expect(!pad.read(keys,t+10504)&&sample.closes==2&&!pad.fallbackAllowed());
            sample.readResult=0;
            sample.openResult=int32_t(ORBIS_PAD_ERROR_ALREADY_OPENED);
            expect(pad.read(keys,t+11004)&&pad.borrowed()&&sample.lookups==1);
        }
        expect(sample.closes==2);
        sample.openResult=int32_t(ORBIS_PAD_ERROR_NOT_PERMITTED);
        platform::PadSession<Samples&> unavailable(sample);
        expect(!unavailable.read(keys,0)&&!unavailable.read(keys,500)&&!unavailable.fallbackAllowed());
        expect(!unavailable.read(keys,1000)&&unavailable.fallbackAllowed());
        step("pad-buttons");
        platform::Edges edges;
        keys[2]=keys[4]=keys[5]=true;
        edges.reset(keys);
        expect(!edges.pressed(2,true,1000)&&!edges.pressed(4,true,1000)&&!edges.pressed(5,true,1000));
        expect(!edges.pressed(4,false,1100)&&edges.pressed(4,true,1200)&&!edges.pressed(4,true,1201));
        expect(!edges.pressed(2,true,2000)&&!edges.pressed(2,false,2100)&&edges.pressed(2,true,2200));
        expect(!edges.pressed(2,true,2589)&&edges.pressed(2,true,2590));
        edges.reset();
        expect(edges.pressed(9,true,t)&&!edges.pressed(9,true,t+319)&&edges.pressed(9,true,t+320));
        expect(edges.pressed(9,true,t+1500)&&edges.pressed(9,true,t+1565));
        UiModel games({},"12.00");games.tab=Tab::Games;
        std::vector<Row> rows(16,Row("Игра"));
        games.input(Input::PageDown,&rows);expect(games.selected==7);
        games.input(Input::PageDown,&rows);expect(games.selected==14);
        games.input(Input::PageDown,&rows);expect(games.selected==15);
        games.input(Input::PageUp,&rows);expect(games.selected==8);
        platform::Keyboard text;
        std::string original="Поиск Ёж 42 🎮",decoded;
        text.prefill(original);
        expect(text.decode(decoded)&&original==decoded);
        r.status="PASS";r.detail="Модель порта, кнопки, страницы и кодировка текста. Физический ввод проверяется отдельно";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("storage","Запись и чтение",os,[&](auto& r){
        auto path=root/"diagnostics"/"check.bin";
        io::directory(path.parent_path());
        if(io::exists(path)){r.status="BLOCKED";r.detail="Файл проверки занят";return;}
        io::replace(path,"Dementre");
        bool valid=io::read(path,8)=="Dementre";
        if(!fs::remove(path)||!valid)throw std::runtime_error("io");
        r.status="PASS";
    });
    run("permissions","Права рабочих файлов",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        r.code=permissions.lastError;
        r.status=permissions.failed?"FAIL":permissions.unconfirmed||!permissions.verified||permissions.skipped?"BLOCKED":"PASS";
        r.detail="0777 подтверждено "+std::to_string(permissions.verified)+
            "  Пропусков "+std::to_string(permissions.skipped)+"  Ошибок "+std::to_string(permissions.failed);
        if(r.code)r.detail+="  "+std::string(permissions.lastStage);
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("space","Свободное место",os,[&](auto& r){
        auto info=io::displaySpace(root,step);
        r.code=info.code;
        r.status=info.available?"PASS":"BLOCKED";
        field(doc.get(),"space_stage",info.stage);
        auto* attempts=json_object_new_array();
        json_object_object_add(doc.get(),"space_attempts",attempts);
        for(const auto& item:info.attempts){
            auto* probe=json_object_new_object();
            field(probe,"stage",item.stage);
            json_object_object_add(probe,"code",json_object_new_int(item.code));
            json_object_array_add(attempts,probe);
            if(log)log->event(item.stage,item.code);
        }
        if(info.pathCode)json_object_object_add(doc.get(),"space_path_code",json_object_new_int(info.pathCode));
        if(info.userPathCode)json_object_object_add(doc.get(),"space_user_path_code",json_object_new_int(info.userPathCode));
        if(log&&info.pathCode)log->event("space-path-code",info.pathCode);
        if(log&&info.userPathCode)log->event("space-user-code",info.userPathCode);
        if(log)log->event(info.stage,info.code);
        if(info.available){
            json_object_object_add(doc.get(),"space_available_bytes",json_object_new_int64(*info.available));
            json_object_object_add(doc.get(),"space_total_bytes",json_object_new_int64(info.total));
            r.detail=io::spaceLabel(info);
            return;
        }
        if((std::string_view(info.stage)=="space-stat"&&info.code==EPERM)||info.pathCode==EPERM)
            r.detail="ОС ограничила запрос. Откройте Настройки PS4 - Хранилище";
        else r.detail="ОС не вернула размер. Этап "+std::string(info.stage);
    });
    run("sqlite","Проверка SQLite","FALLBACK",[](auto& r){
        sqlite3* db=nullptr;
        int code=sqlite3_open(":memory:",&db);
        if(!code)code=sqlite3_exec(db,"CREATE TABLE verify(x INTEGER); INSERT INTO verify VALUES(7);",nullptr,nullptr,nullptr);
        sqlite3_stmt* q=nullptr;
        if(!code)code=sqlite3_prepare_v2(db,"SELECT x FROM verify",-1,&q,nullptr);
        if(!code&&(sqlite3_step(q)!=SQLITE_ROW||sqlite3_column_int(q,0)!=7))code=SQLITE_ERROR;
        sqlite3_finalize(q);sqlite3_close(db);
        r.code=code;r.status=code?"FAIL":"PASS";
    });
    run("idle_policy","Простой и таймеры","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        step("idle-clock");
        const uint32_t base=UINT32_MAX-4000u;
        IdleClock clock(base);
        bool ok=!clock.quiet(base+9999)&&clock.quiet(base+10000)&&
                !clock.checkpoint(base+59999)&&clock.checkpoint(base+60000)&&
                !clock.checkpoint(base+60001);
        clock.active(base+60005);
        ok=ok&&!clock.quiet(base+60006);
        Transfer sample;
        auto idle=sample.display();
        sample.transport=Transport::Peer;
        sample.peerAttempt=17;
        auto waiting=sample.display();
        ok=ok&&idle!=waiting&&waiting==sample.display();
        sample.peerStage=PeerStage::Requested;
        auto requested=sample.display();
        sample.retrySeconds=10;
        auto retry=sample.display();
        sample.pause=true;
        ok=ok&&requested!=waiting&&retry!=requested&&retry!=sample.display();
        sample.reset();
        ok=ok&&sample.display()==idle;
        // Check a private cooldown, never alter the live GitHub rate limit.
        step("idle-api");
        platform::http::ApiCooldown limit;
        const auto start=platform::Clock::now();
        const int paused=limit.defer(start,60);
        UiModel timer({},"12.00");
        timer.finish({false,"",{},false,uint32_t(paused)},base);
        ok=ok&&paused==60&&limit.remaining(start+4s)==56&&timer.apiWait(base+4000)==56&&
           limit.defer(start+10s,1)==50&&limit.remaining(start+59999ms)==1&&
           !limit.remaining(start+60s)&&!timer.apiWait(base+60000)&&
           !limit.remaining(start+89s)&&!timer.reuseUpdateCheck({"update-check"},base+89000);
        platform::http::ApiCooldown live;
        const auto before=platform::Clock::now();
        live.defer(before,1);
        const int rc=sceKernelUsleep(150000);
        if(rc)throw platform::NativeError("Таймер libkernel",rc);
        const auto after=platform::Clock::now();
        const auto ms=duration_cast<milliseconds>(after-before).count();
        if(log)log->event("api-clock-ms",int(ms));
        ok=ok&&ms>=125&&live.remaining(after)==int(ms<1000);
        step("idle-schedule");
        UiModel screen({},"12.00");
        screen.data.prefs.syncMinutes=15;
        screen.data.projectDigest=std::string(64,'a');
        ok=ok&&!screen.scheduled(base)&&!screen.scheduled(base+899999);
        auto cmd=screen.scheduled(base+900000);
        ok=ok&&cmd&&*cmd==Command{"catalog-auto",screen.data.projectDigest}&&
              !screen.scheduled(base+900001);
        screen.holdSchedule=true;
        ok=ok&&!screen.scheduled(base+1800000);
        screen.resumeSchedule();
        ok=ok&&!screen.scheduled(base+1800001)&&bool(screen.scheduled(base+2700001));
        step("idle-recover");
        const std::string cut="0 auto 0\n0 op 1\n0 catalog-sync 0\n1 index-bytes 1684476\n";
        ok=ok&&interruptedSchedule(cut)&&!interruptedSchedule(cut+"2 finish -1\n")&&
              !interruptedSchedule("0 catalog-sync 0\n")&&
              interruptedSchedule("0 auto 0\n0 catalog-auto 0\n");
        std::string recent="1 start v sha\n2 connect 0\n3 connect 0\n4 connect 0\n5 shutdown 0\n";
        ok=ok&&compactSession(recent)&&recent=="1 start v sha\n4 connect 0\n5 shutdown 0\n";
        r.status=ok?"PASS":"FAIL";
        r.detail=ok?"Таймеры, пауза API и восстановление проверены локально":"Ошибка таймера";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("queue_launch","Запуск загрузки из карточки","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        checkQueueLaunch(directory,step,log);
        UiModel list({},"12.00");
        list.busy=list.downloading=true;
        list.data.jobs.push_back({"A","Alpha","downloading","","https"});
        list.data.games.push_back({"B","Bravo","1.00","","https",123,"","UTILITY"});
        list.data.discovered.resize(1);
        auto& next=list.data.discovered[0];
        next.title="Charlie";next.category="GAME";
        next.choices={{"first","abc","1"},{"second","def","2"}};
        auto expect=[](bool b){if(!b)throw std::runtime_error("Ошибка последовательной очереди");};
        list.open(Tab::Utilities);
        list.input(Input::Confirm);
        expect(!list.input(Input::Confirm)&&list.waiting.size()==1&&!list.nextWaiting());
        list.open(Tab::Games);
        list.input(Input::Confirm);list.input(Input::Next);
        expect(!list.input(Input::Confirm)&&list.waiting.size()==2);
        auto restored=restoreWaiting({list.waiting[0].key(),list.waiting[1].key()},list.data);
        expect(restored.size()==2&&restored[1].url=="second");
        list.data.jobs[0].state="paused";list.busy=false;
        list.completed("A",true);expect(!list.nextWaiting());
        list.downloading=true;list.data.jobs[0].state="verified";
        list.completed("A",true);expect(list.nextWaiting()==Command{"enqueue","B","12.00"}&&!list.nextWaiting());
        list.data.jobs.push_back({"B","Bravo","verified","","https"});
        list.accepted("B");list.downloading=true;list.completed("B",true);
        expect(list.nextWaiting()==Command{"torrent-pkg","def","second"});
        list.selected=0;
        expect(!list.input(Input::Secondary)&&!list.input(Input::Back)&&list.exportId.empty());
        list.data.jobs[0].inPkg=true;
        expect(!list.input(Input::Secondary)&&list.input(Input::Confirm)==Command{"pkg-delete","A","pkg"});
        r.status="PASS";
        r.detail="Очередь по порядку, пауза, проверка частей, перенос и удаление PKG";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("catalog_sizes","Размеры игр","FALLBACK",[](auto& r){
#ifdef DEMENTRE_ORBIS
        // Isolated UI model. No database or download commands.
        UiModel sample({},"12.00");
        sample.tab=Tab::Games;
        auto& cards=sample.data.discovered;
        cards.resize(5);
        for(auto& c:cards)c.category="GAME";
        cards[0].choices={{"a","","#123  1.76 GB"}};
        cards[1].choices={{"b","","#12  2,3 гб"},{"c","","#11  573мб"}};
        cards[2].choices={{"d","","#456  2.3.4 GB"}};
        cards[3].choices={{"e","","#789"}};
        cards[4].category="VR_GAME";
        cards[4].choices={{"f","","#1  163.9 MB"}};
        Job job{};
        job.size=3ull<<30;job.sourceUrl="e";sample.data.jobs.push_back(job);
        auto rows=sample.rows();
        bool ok=rows.size()==4&&rows[0].sizeText=="1,76 ГБ"&&rows[0].size==1760000000&&
            rows[1].sizeText=="от 573 МБ"&&rows[1].choices.size()==2&&
            rows[2].sizeText=="н/д"&&!rows[2].size&&rows[3].sizeText=="3,00 ГиБ";
        sample.tab=Tab::VR;
        rows=sample.rows();
        ok=ok&&rows.size()==1&&rows[0].sizeText=="163,9 МБ";
        sample.tab=Tab::Search;
        sample.filters=true;sample.selected=5;
        sample.input(Input::Confirm);sample.input(Input::Confirm);sample.input(Input::Back);
        rows=sample.rows();
        ok=ok&&rows.size()==6&&rows.front().sizeText.empty()&&rows[1].size==job.size&&
           rows[2].size==1760000000&&rows[3].size==573000000&&rows[4].size==163900000&&!rows[5].size;
        sample.data.jobs[0].id="one";sample.data.jobs[0].saved=1ull<<30;
        job.id="two";job.state="verified";sample.data.jobs.push_back(job);
        ok=ok&&sample.queueRemaining("",0)==(2ull<<30)&&sample.queueRemaining("one",2ull<<30)==(1ull<<30);
        r.status=ok?"PASS":"FAIL";r.code=ok?0:-1;
        r.detail=ok?"Размеры, варианты и сортировка проверены":"Ошибка размера в списке или порядке поиска";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("catalog_vr","Каталог PS VR","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        step("vr-parser");
        auto detail=parse_metadata(R"(<html><head><meta name="title" content="[PS4 VR] Пример (CUSA10010) [1.01]"></head><body><div class="fstory-content">PS VR: Требуется</div></body></html>)",
            "https://love-games1.net/load/igry_dlja_konsolej/playstation_4_vr/example/43-1-0-1");
        bool ok=detail.size()==1&&detail[0].category=="VR_GAME"&&detail[0].vr=="required";
        step("vr-sections");
        UiModel sample({},"12.00");
        auto& cards=sample.data.discovered;
        cards.resize(3);
        cards[0].title="Обычная";cards[0].category="GAME";
        cards[1].title="В шлеме";cards[1].category="VR_GAME";cards[1].vr="required";
        cards[2].title="Два режима";cards[2].category="VR_GAME";cards[2].vr="optional";
        cards[2].choices={{"a","","#123  1.76 GB"}};
        sample.tab=Tab::Games;
        auto rows=sample.rows();
        ok=ok&&rows.size()==2&&rows[0].title==cards[0].title&&rows[1].title==cards[2].title;
        sample.tab=Tab::VR;
        rows=sample.rows();
        ok=ok&&rows.size()==2&&rows[0].title==cards[1].title&&rows[1].title==cards[2].title;
        step("vr-filter");
        auto next=[&](Input key){
            if(sample.input(key,&rows))ok=false;
            rows=sample.rows();
        };
        next(Input::Refresh);
        ok=ok&&rows.size()==1&&rows[0].title==cards[1].title;
        next(Input::Refresh);
        ok=ok&&rows.size()==1&&rows[0].title==cards[2].title&&rows[0].sizeText=="1,76 ГБ";
        next(Input::Refresh);
        ok=ok&&rows.size()==2;
        next(Input::Secondary);
        ok=ok&&rows.size()==1&&rows[0].title==cards[2].title;
        sample.input(Input::Confirm,&rows);
        ok=ok&&sample.card&&sample.card->hasTorrent()&&sample.card->subtitle.find("по желанию")!=std::string::npos;
        r.status=ok?"PASS":"FAIL";r.code=ok?0:-1;
        r.detail=ok?"Режимы PS VR, карточки и фильтры проверены":"Ошибка разделения PS4 и PS VR";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("index_sync","Синхронизация индекса","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        checkIndexSync(step);
        r.status="PASS";
        r.detail="Импорт, повтор, откат и обновление проверены в памяти";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("catalog","Целостность каталога","FALLBACK",[&](auto& r){
        if(!io::exists(root/"store.db")){r.status="BLOCKED";return;}
        const auto count=checkCatalog(root,step);
        r.status="PASS";r.detail=std::to_string(count)+" записей";
    });
    run("search","Поиск на русском","FALLBACK",[](auto& r){
        Snapshot sample;
        sample.discovered.resize(2);
        sample.discovered[0].title="Космическая станция";
        sample.discovered[0].developer="Тестовая студия";
        sample.discovered[1].title="Другая станция";
        SearchIndex index(sample);
        if(!index.indexed()){r.status="BLOCKED";r.detail="FTS5 недоступен";return;}
        const auto& hits=index.matches("СТАНЦ тестов");
        const bool ok=hits.size()==2&&hits[0]&&!hits[1]&&folded("Игры ПС4").find(folded("игры"))==0;
        r.status=ok?"PASS":"FAIL";r.detail="FTS5 и поиск по подстроке";
    });
    run("parser","Парсер описаний","FALLBACK",[](auto& r){
        auto rows=parse_metadata("<rss><channel><item><title>Тест</title></item></channel></rss>","diagnostic");
        r.status=rows.size()==1&&rows[0].title=="Тест"?"PASS":"FAIL";
    });
    bool randomObserved=false;
    int randomError=0;
    run("entropy","Системная энтропия P2P",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        std::array<uint8_t,352> bytes{};
        const auto result=platform::peerEntropy(bytes.data(),bytes.size(),step);
        randomError=result.moduleError;
        auto* entropy=json_object_new_object();
        json_object_object_add(doc.get(),"p2p_entropy",entropy);
        field(entropy,"source",result.source?result.source:"UNAVAILABLE");
        json_object_object_add(entropy,"device_code",json_object_new_int(result.deviceError));
        json_object_object_add(entropy,"module_code",json_object_new_int(result.moduleError));
        if(!result.source){
            r.status="BLOCKED";r.backend="UNAVAILABLE";r.code=randomError;
            r.detail="Системная энтропия недоступна";return;
        }
        randomObserved=std::string_view(result.source)=="libSceRandom";
        const bool constant=std::all_of(bytes.begin(),bytes.end(),[&](uint8_t b){return b==bytes.front();});
        r.status=constant?"FAIL":"PASS";
        r.detail=constant?"Получены одинаковые байты":std::string(result.source)+"  352 байта";
        if(constant){r.code=-1;if(randomObserved)randomError=-1;}
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("network","Сетевой интерфейс",os,[&](auto& r){
        r.code=sys.networkError?sys.networkError:sys.linkError;
        r.status=r.code?"FAIL":sys.link?(*sys.link?"PASS":"FAIL"):"BLOCKED";
    });
    run("dns","DNS для api.github.com",os,[](auto& r){
#ifdef DEMENTRE_ORBIS
        platform::resolveGithub();r.status="PASS";
#else
        r.status="BLOCKED";r.detail="Требуется SceNet";
#endif
    });
    run("preview_policy","Обновления GitHub","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        checkPreviewPolicy(step);
        step("preview-controls");
        UiModel screen({},"12.00");
        screen.data.channel="alpha";screen.tab=Tab::Settings;screen.selected=2;
        const PreviewOffer offer{"v0.7.0-alpha.25",std::string(64,'a'),75366400,false};
        auto show=[&]{screen.finish({true,"",{},false,0,offer});};
        show();
        if(!screen.preview||screen.input(Input::Confirm)||!screen.preview||
           screen.input(Input::Back)||screen.preview)throw std::runtime_error("Cancel");
        show();
        auto cmd=screen.input(Input::Secondary);
        if(screen.preview||!cmd||*cmd!=Command{"preview-save","12.00",offer.identity()})
            throw std::runtime_error("Confirm");
        step("preview-schedule");
        screen.selected=4;
        auto cache=screen.input(Input::Secondary);
        if(!cache||*cache!=Command{"update-alpha-cache"})throw std::runtime_error("Alpha opt-in");
        constexpr uint32_t now=0xffff0000u;
        if(screen.scheduledUpdate(now))throw std::runtime_error("Disabled");
        screen.data.autoCheck=true;
        screen.busy=true;
        if(screen.scheduledUpdate(now))throw std::runtime_error("Busy");
        screen.busy=false;
        screen.preview=offer;
        if(screen.scheduledUpdate(now))throw std::runtime_error("Confirmation");
        screen.preview.reset();
        auto check=screen.scheduledUpdate(now);
        if(!check||*check!=Command{"update-check","12.00"}||screen.scheduledUpdate(now))
            throw std::runtime_error("Scheduled check");
        screen.finish({true,""},now);
        if(screen.scheduledUpdate(now+3599999u)||!screen.scheduledUpdate(now+3600000u))
            throw std::runtime_error("Hourly interval");
        const uint32_t limited=now+3600000u;
        screen.finish({false,"",{},false,120},limited);
        if(screen.scheduledUpdate(limited+119999u)||!screen.scheduledUpdate(limited+120000u))
            throw std::runtime_error("GitHub limit");
        screen.finish({true,""},limited+120000u);
        ViewChanges changes;
        changes.autoDownload=true;
        screen.apply(std::move(changes));
        auto stage=screen.scheduledUpdate(limited+120001u);
        if(!stage||*stage!=Command{"update-auto-stage","12.00"}||screen.data.alphaCache)
            throw std::runtime_error("Signed-only mode");
        r.status="PASS";r.detail="Таймер, лимит API, выбор выпуска и подтверждение. Без сети";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("update_key","Ключ автономной проверки","FALLBACK",[&](auto& r){
        const auto key=update_key(root);
        if(!io::exists(key)){r.status="BLOCKED";r.detail="Ключ отсутствует";return;}
        auto pem=io::read(key,16384);
        std::unique_ptr<BIO,decltype(&BIO_free)> bio(BIO_new_mem_buf(pem.data(),int(pem.size())),BIO_free);
        std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> pk(bio?PEM_read_bio_PUBKEY(bio.get(),nullptr,nullptr,nullptr):nullptr,EVP_PKEY_free);
        r.status=pk&&EVP_PKEY_base_id(pk.get())==EVP_PKEY_ED25519?"PASS":"FAIL";
        r.detail="Ed25519 для автономной проверки. Подпись GitHub проверяется в тесте файлов";
    });
    bool httpsOK=false,githubOK=false,releaseOK=false;
    run("release_https","Файлы GitHub Releases",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        auto* events=json_object_new_array();
        json_object_object_add(doc.get(),"release_http",events);
        checkReleaseHeaders([&](const char* stage){
            if(std::string_view(stage)=="curl-request")r.backend="FALLBACK";
            step(stage);
        },[&](const char* event,int value){
            if(log)log->event(event,value);
            auto* entry=json_object_new_object();
            field(entry,"event",event);
            json_object_object_add(entry,"value",json_object_new_int(value));
            json_object_array_add(events,entry);
        });
        releaseOK=r.backend=="NATIVE";
        r.status="PASS";
        r.detail=std::string(releaseOK?"SceHttp":"libcurl")+"  SHA256SUMS, Sigstore, Ed25519, отказ при подмене";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("https","HTTPS через SceHttp и SceSsl",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        auto expected=io::read("/app0/homebrew.sig",64);
        auto body=platform::nativeMetadata(platform::endpoints::probe,64,step);
        httpsOK=expected.size()==64&&body==expected;
        r.status=httpsOK?"PASS":"FAIL";
        r.detail=httpsOK?"SceHttp и SceSsl. Файл совпал":"Ответ не совпадает с пакетом";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("github","GitHub API по HTTPS",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        auto body=platform::nativeMetadata(platform::endpoints::repository,256*1024,step);
        Json repo(json_tokener_parse(body.c_str()),json_object_put);
        json_object* id=nullptr;
        r.status=repo&&json_object_object_get_ex(repo.get(),"full_name",&id)&&json_object_is_type(id,json_type_string)&&
            std::string(json_object_get_string(id))==DEMENTRE_UPDATE_REPO?"PASS":"FAIL";
        githubOK=r.status=="PASS";
        r.detail=githubOK?"SceHttp + SceSsl, ответ GitHub проверен":"Неверный ответ GitHub";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    // Only the package digest is verified on the device. Parsing the full
    // trust store is a build check, never report that as a device PASS.
    run("ca_bundle","Целостность набора CA","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        platform::tls::readBundle(platform::tls::bundle,step);
        r.status="PASS";
        r.detail="SHA-256 совпадает с пакетом. Разбор X.509 при сборке";
#else
        (void)step;
        r.status="BLOCKED";r.detail="Требуется пакет PS4";
#endif
    });
    run("magnet_metadata","Magnet и варианты раздач","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        step("magnet-card");
        const std::string first(40,'a'),second(40,'b');
        auto fixture=[&](const std::string& hash){
            return parseProject("{\"schema\":1,\"count\":1}\n{\"title\":\"Demo\",\"magnets\":["
                "{\"label\":\"A\",\"btih\":\""+first+"\"},{\"label\":\"A\",\"btih\":\""+first+
                "\"},{\"label\":\"B\",\"btih\":\""+hash+"\"}]}\n");
        };
        auto rows=fixture(second);
        bool invalid=false;
        try{fixture(second+"&tr=bad");}catch(const std::runtime_error&){invalid=true;}
        if(!invalid||rows.size()!=1||rows[0].choices.size()!=2)throw std::runtime_error("magnet parser");
        UiModel sample({},"12.00");
        Row item("Demo");item.choices=rows[0].choices;sample.card.emplace(item);
        sample.input(Input::Next);
        const std::string url=std::string(btihPrefix)+second;
        if(!sample.card->magnet()||sample.input(Input::Confirm)!=Command{"torrent-pkg","",url}||
            sample.input(Input::Secondary)!=Command{"torrent-file","",url})
            throw std::runtime_error("magnet choice");
        sample.input(Input::Previous);
        if(sample.card->choice!=0)throw std::runtime_error("magnet navigation");
        checkMagnetMetadata(step);
        r.status="PASS";r.detail="Варианты, блоки и хеш проверены локально. Пиры не опрашивались";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("peer_session","Смена пиров","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        checkPeerSession(step);
        r.status="PASS";r.detail="Порядок адресов, первый блок и смена пира проверены без сети";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("peer_buffers","Буфер торрента","FALLBACK",[&](auto& r){
#ifdef DEMENTRE_ORBIS
        checkPeerBuffers(step);
        r.status="PASS";r.detail="128 частей, смена пира и отбраковка неверных блоков. Без сети";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("peer_retry","Автоповтор торрента",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        auto ms=checkPeerRetry(step);
        if(log)log->event("retry-ms",int(ms));
        r.status="PASS";
        r.detail="Таймер "+std::to_string(ms)+" мс. Пауза и отмена проверены без сети";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("p2p_sockets","Сокеты P2P",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        checkPeerSockets(step,log,[&](bool udp,int code,uint32_t length,int32_t value){
            auto* mode=json_object_new_object();
            json_object_object_add(mode,"code",json_object_new_int(code));
            json_object_object_add(mode,"length",json_object_new_int64(length));
            json_object_object_add(mode,"value",json_object_new_int(value));
            json_object_object_add(doc.get(),udp?"udp_nbio":"tcp_nbio",mode);
        });
        r.status="PASS";
        r.detail="Локальный обмен UDP прошёл. Сокет TCP настроен";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    run("torrent","Получение и разбор .torrent",os,[&](auto& r){
#ifdef DEMENTRE_ORBIS
        step("torrent-read");
        auto bytes=fetchTorrent(std::string(platform::endpoints::homebrewBase)+"JZEP01994.torrent",
            [&](const char* stage){
                if(std::string_view(stage)=="curl-request")r.backend="FALLBACK";
                step(stage);
            });
        if(log)log->event("torrent-bytes",int(bytes.size()));
        step("torrent-parse");
        verifyTorrentProbe(bytes);
        r.status="PASS";
        r.detail="OpenJazz  802 байта  SHA-256 и 29 частей. Пиры не проверялись";
#else
        r.status="BLOCKED";r.detail="Требуется Orbis";
#endif
    });
    struct Pending{const char* id;const char* name;};
    for(auto item:{Pending{"installer","Установщик"},Pending{"installed_apps","Список приложений"},Pending{"sleep","Режим сна"}})
        run(item.id,item.name,"UNAVAILABLE",[](auto& r){r.status="BLOCKED";r.detail="Требуется отдельная проверка на PS4";});
    auto* libs=json_object_new_array();
    json_object_object_add(doc.get(),"libraries",libs);
    for(const char* name:{"libkernel","libSceLibcInternal","libSceSysmodule","libSceNet","libSceNetCtl",
        "libSceHttp","libSceSsl","libSceRandom","libScePad","libSceUserService","libSceSystemService",
        "libSceVideoOut","libSceGnmDriver","libSceAudioOut","libSceIme","libSceImeDialog","libSceMsgDialog",
        "libSceCommonDialog","libSceAppInstUtil","libSceBgft"}){
        auto* j=json_object_new_object();
        field(j,"library",name);
        std::string observed;
        int code=0;
        const std::string lib(name);
        if(lib=="libSceRandom"){
            code=randomError;
            if(randomObserved)observed="sceRandomGetRandomNumber";
        }
        if(lib=="libSceNet")code=sys.networkError;
        if(lib=="libSceNetCtl")code=sys.linkError;
        if(lib=="libScePad")code=device.padError;
        if(lib=="libkernel")code=sys.versionError;
        if(lib=="libSceHttp"&&(githubOK||httpsOK||releaseOK))observed="sceHttpReadData";
        if(lib=="libSceSsl"&&(githubOK||httpsOK||releaseOK))observed="sceSslInit";
#ifdef DEMENTRE_ORBIS
        if(std::string(name)=="libkernel"&&!sys.firmware.empty())observed="sceKernelGetSystemSwVersion";
        if(std::string(name)=="libSceNet"&&!sys.networkError)observed="sceNetInit";
        if(std::string(name)=="libSceNetCtl"&&sys.link)observed="sceNetCtlGetInfo";
        if(device.pad&&std::string(name)=="libScePad")observed="scePadReadState";
        if(device.pad&&std::string(name)=="libSceUserService")observed="sceUserServiceGetInitialUser";
#endif
        field(j,"observed_function",observed);
        field(j,"status",lib=="libSceRandom"&&code&&!randomObserved?"BLOCKED":
              code<0?"FAIL":observed.empty()?"NOT TESTED":"PASS");
        field(j,"firmware",sys.firmware.empty()?"unknown":sys.firmware);
        field(j,"loaded",observed.empty()?"NOT TESTED":"PASS");
        field(j,"backend",observed.empty()?"UNAVAILABLE":"NATIVE");
        json_object_object_add(j,"code",json_object_new_int(code));
        json_object_array_add(libs,j);
    }
    if(results.empty())throw std::runtime_error("Неизвестный тест");
    json_object_object_del(doc.get(),"active_test");
    field(doc.get(),"phase","complete");
    save();
    return results;
}
}
