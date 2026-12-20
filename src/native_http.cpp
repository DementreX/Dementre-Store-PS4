#include "platform.hpp"
#include <stdexcept>
#ifdef DEMENTRE_ORBIS
#include <orbis/Net.h>
#include <orbis/Sysmodule.h>
#include <orbis/Ssl.h>
#include <orbis/Http.h>
#endif
namespace dementre::platform {
std::string nativeMetadata(const std::string& url,size_t limit) {
#ifdef DEMENTRE_ORBIS
    // Fixed GitHub endpoints only. No SSL exception callback, cookies or credentials.
    if(url.rfind("https://api.github.com/repos/DementreX/Dementre-Store-PS4/",0)!=0 &&
       url.rfind("https://raw.githubusercontent.com/DementreX/Dementre-Store-PS4/",0)!=0)
        throw std::runtime_error("Недопустимый источник");
    struct Context {
        int net=-1,ssl=-1,http=-1;
        Context() {
            if(systemInfo().networkError)return;
            net=sceNetPoolCreate("Dementre",512*1024,0);
            if(net<0)return;
            ssl=static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SSL));
            if(ssl<0)return;
            ssl=sceSslInit(512*1024);
            if(ssl<0)return;
            http=static_cast<int32_t>(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_HTTP));
            if(http>=0)http=sceHttpInit(net,ssl,1024*1024);
        }
    };
    // These pools are shared for the lifetime of the app. No guessed sceSslTerm ABI.
    static const Context ctx;
    auto check=[](int code,const char* stage) {
        if(code<0)throw std::runtime_error(std::string(stage)+" "+std::to_string(code));
        return code;
    };
    check(systemInfo().networkError,"SceNet");
    check(ctx.net,"SceNetPool");check(ctx.ssl,"SceSsl");check(ctx.http,"SceHttp");
    struct Request {
        int tmpl=-1,conn=-1,req=-1;
        ~Request(){
            if(req>=0)sceHttpDeleteRequest(req);
            if(conn>=0)sceHttpDeleteConnection(conn);
            if(tmpl>=0)sceHttpDeleteTemplate(tmpl);
        }
    } r;
    r.tmpl=check(sceHttpCreateTemplate(ctx.http,"DementreStore/" DEMENTRE_VERSION,ORBIS_HTTP_VERSION_1_1,0),"HTTP template");
    r.conn=check(sceHttpCreateConnectionWithURL(r.tmpl,url.c_str(),false),"HTTPS connect");
    r.req=check(sceHttpCreateRequestWithURL(r.conn,ORBIS_METHOD_GET,url.c_str(),0),"HTTPS request");
    check(sceHttpSendRequest(r.req,nullptr,0),"HTTPS send");
    int32_t status=0;
    check(sceHttpGetStatusCode(r.req,&status),"HTTP status");
    if(status!=200)throw std::runtime_error("GitHub HTTP "+std::to_string(status));
    std::string result,buffer(16384,'\0');
    for(;;) {
        int n=check(sceHttpReadData(r.req,buffer.data(),buffer.size()),"HTTPS read");
        if(!n)break;
        if(size_t(n)>buffer.size()||size_t(n)>limit-result.size())throw std::runtime_error("Превышен размер ответа");
        result.append(buffer.data(),n);
    }
    return result;
#else
    (void)url;(void)limit;
    throw std::runtime_error("Требуется Orbis");
#endif
}
}
