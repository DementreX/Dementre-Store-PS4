#pragma once
#include "text.hpp"
#include <array>
#include <cerrno>
#include <cstring>
#ifdef DEMENTRE_ORBIS
#include <orbis/ImeDialog.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>
#endif

namespace dementre::platform {
// Keep the dialog, parameters and text alive together on the UI thread.
// The Orbis IME uses UTF-16 code units even with a 32-bit C++ wchar_t.
class Keyboard {
    static constexpr unsigned limit=100;
    alignas(wchar_t) std::array<char16_t,512> text{};
    bool running=false;
#ifdef DEMENTRE_ORBIS
    OrbisImeDialogSetting params{};
    decltype(&sceImeDialogInit) init=nullptr;
    decltype(&sceImeDialogGetStatus) status=nullptr;
    decltype(&sceImeDialogGetResult) result=nullptr;
    decltype(&sceImeDialogTerm) term=nullptr;
    decltype(&sceImeDialogAbort) abortDialog=nullptr;
    template<class T> int resolve(OrbisKernelModule handle,const char* name,T& fn){
        void* address=nullptr;
        int rc=sceKernelDlsym(handle,name,&address);
        if(rc||!address)return rc?rc:ENOENT;
        fn=reinterpret_cast<T>(address);
        return 0;
    }
    int load(){
        if(init)return 0;
        auto loaded=sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
        std::array<OrbisKernelModule,512> modules{};
        size_t count=0;
        int rc=sceKernelGetModuleList(modules.data(),modules.size(),&count);
        if(rc||count>modules.size())return rc?rc:EOVERFLOW;
        for(size_t i=0;i<count;++i){
            OrbisKernelModuleInfo info{};info.size=sizeof(info);
            auto handle=modules[i];
            if(sceKernelGetModuleInfo(handle,&info))continue;
            std::string_view name(info.name,strnlen(info.name,sizeof(info.name)));
            name.remove_prefix(name.rfind('/')+1);
            if(name!="libSceImeDialog"&&name!="libSceImeDialog.sprx")continue;
            if((rc=resolve(handle,"sceImeDialogGetStatus",status))||
               (rc=resolve(handle,"sceImeDialogGetResult",result))||
               (rc=resolve(handle,"sceImeDialogTerm",term))||
               (rc=resolve(handle,"sceImeDialogAbort",abortDialog)))return rc;
            return resolve(handle,"sceImeDialogInit",init);
        }
        return loaded?loaded:ENOENT;
    }
#endif
public:
    enum class State { Running, Accepted, Cancelled, Failed };
    bool active()const{return running;}
    int error=0;
    unsigned opened=0,accepted=0;
    void prefill(std::string_view value){
        text.fill(0);
        unsigned i=0;
        while(!value.empty()&&i<limit){
            auto cp=nextCodepoint(value);
            if(cp>0xffff){
                if(i+1==limit)break;
                cp-=0x10000;
                text[i++]=char16_t(0xd800+(cp>>10));
                cp=0xdc00+(cp&1023);
            }
            text[i++]=char16_t(cp);
        }
    }
    bool decode(std::string& value)const{
        std::string out;
        for(unsigned i=0;i<=limit;++i){
            uint32_t c=text[i];
            if(!c){value=std::move(out);return true;}
            if(c<32||c==127||i==limit)return false;
            if(c>=0xd800&&c<=0xdfff){
                if(c>=0xdc00||text[i+1]<0xdc00||text[i+1]>0xdfff)return false;
                c=0x10000+((c-0xd800)<<10)+(text[++i]-0xdc00);
            }
            if(c<128){out+=char(c);continue;}
            if(c>=0x10000){out+=char(0xf0|(c>>18));out+=char(0x80|((c>>12)&63));}
            else if(c>=0x800)out+=char(0xe0|(c>>12));
            else out+=char(0xc0|(c>>6));
            if(c>=0x800)out+=char(0x80|((c>>6)&63));
            out+=char(0x80|(c&63));
        }
        return false;
    }
    int open(std::string_view value,bool source,bool url){
#ifdef DEMENTRE_ORBIS
        if(running)return EBUSY;
        if((error=load()))return error;
        int32_t user=-1;
        if((error=sceUserServiceGetInitialUser(&user)))return error;
        prefill(value);
        params={};
        params.userId=user;
        params.type=url?ORBIS_TYPE_TYPE_URL:source?ORBIS_TYPE_BASIC_LATIN:ORBIS_TYPE_DEFAULT;
        params.enterLabel=source?ORBIS_BUTTON_LABEL_GO:ORBIS_BUTTON_LABEL_SEARCH;
        params.maxTextLength=limit;
        params.inputTextBuffer=reinterpret_cast<wchar_t*>(text.data());
        params.posx=960;params.posy=540;
        params.horizontalAlignment=ORBIS_H_CENTER;
        params.verticalAlignment=ORBIS_V_CENTER;
        alignas(wchar_t) static constexpr char16_t search[]=u"Поиск";
        alignas(wchar_t) static constexpr char16_t github[]=u"GitHub  автор/проект";
        alignas(wchar_t) static constexpr char16_t address[]=u"Адрес источника HTTPS";
        params.title=reinterpret_cast<const wchar_t*>(url?address:source?github:search);
        error=init(&params,nullptr);
        if(!error){running=true;++opened;}
        return error;
#else
        return error=ENOSYS;
#endif
    }
    State poll(std::string& value){
#ifdef DEMENTRE_ORBIS
        if(!running)return State::Failed;
        const auto phase=status();
        if(phase==ORBIS_DIALOG_STATUS_RUNNING)return State::Running;
        OrbisDialogResult answer{};
        error=phase==ORBIS_DIALOG_STATUS_STOPPED?result(&answer):EIO;
        int rc=term();
        running=false;
        if(!error)error=rc;
        if(error)return State::Failed;
        if(answer.endstatus!=ORBIS_DIALOG_OK)return State::Cancelled;
        if(!decode(value)){error=EINVAL;return State::Failed;}
        ++accepted;
        return State::Accepted;
#else
        return State::Failed;
#endif
    }
    ~Keyboard(){
#ifdef DEMENTRE_ORBIS
        if(running){abortDialog();term();}
#endif
    }
};
}
