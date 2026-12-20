#pragma once
#include <cstddef>
#include <array>
#include <cstdint>
#ifdef DEMENTRE_ORBIS
#include <orbis/libkernel.h>
#include <orbis/UserService.h>
#include <orbis/Pad.h>
#endif
namespace dementre::platform {
// Same logical order as Input and the SDL fallback.
using Buttons=std::array<bool,12>;
class Edges {
    Buttons held{};
    std::array<uint32_t,12> next{};
public:
    bool pressed(size_t key, bool down, uint32_t now) {
        const bool repeat=key==2||key==3||key==8||key==9;
        bool fire=down&&(!held[key]||(repeat&&static_cast<int32_t>(now-next[key])>=0));
        if(fire)next[key]=now+(held[key]?95:390);
        held[key]=down;
        return fire;
    }
};
class Controller {
    int handle=-1;
#ifdef DEMENTRE_ORBIS
    bool ownUser=false;
    uint32_t retry=0;
    bool started=false;
#endif
public:
    int error=0;
    Controller()=default;
    Controller(const Controller&)=delete;
    bool active()const{return handle>=0;}
    bool read(Buttons& keys,uint32_t now) {
#ifdef DEMENTRE_ORBIS
        if(handle<0) {
            if(static_cast<int32_t>(now-retry)<0)return false;
            retry=now+2000;
            if(!started) {
                OrbisUserServiceInitializeParams param{};
                param.priority=ORBIS_KERNEL_PRIO_FIFO_LOWEST;
                ownUser=sceUserServiceInitialize(&param)==0;
                error=scePadInit();
                started=true;
            }
            int32_t user=-1;
            error=sceUserServiceGetInitialUser(&user);
            if(error<0)return false;
            handle=scePadOpen(user,ORBIS_PAD_PORT_TYPE_STANDARD,0,nullptr);
            if(handle<0){error=handle;return false;}
        }
        OrbisPadData state{};
        error=scePadReadState(handle,&state);
        if(error<0||!state.connected){
            scePadClose(handle);handle=-1;retry=now+1500;
            return false;
        }
        static constexpr uint32_t bits[]={
            ORBIS_PAD_BUTTON_LEFT|ORBIS_PAD_BUTTON_L1,ORBIS_PAD_BUTTON_RIGHT|ORBIS_PAD_BUTTON_R1,
            ORBIS_PAD_BUTTON_UP,ORBIS_PAD_BUTTON_DOWN,ORBIS_PAD_BUTTON_CROSS,ORBIS_PAD_BUTTON_SQUARE,
            ORBIS_PAD_BUTTON_TRIANGLE,ORBIS_PAD_BUTTON_CIRCLE,ORBIS_PAD_BUTTON_L2,ORBIS_PAD_BUTTON_R2,
            ORBIS_PAD_BUTTON_OPTIONS,ORBIS_PAD_BUTTON_TOUCH_PAD};
        for(size_t i=0;i<keys.size();++i)keys[i]=(state.buttons&bits[i])!=0;
        keys[0]|=state.leftStick.x<55;keys[1]|=state.leftStick.x>201;
        keys[2]|=state.leftStick.y<55;keys[3]|=state.leftStick.y>201;
        return true;
#else
        (void)keys;(void)now;
        return false;
#endif
    }
    ~Controller(){
#ifdef DEMENTRE_ORBIS
        if(handle>=0)scePadClose(handle);
        if(ownUser)sceUserServiceTerminate();
#endif
    }
};
}
