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
using Buttons=std::array<bool,14>;
class Edges {
    Buttons held{},untilRelease{};
    std::array<uint32_t,14> next{},since{};
public:
    // Never replay Cross, Square or held navigation on a new input source.
    // Release each control independently, so a held stick cannot lock the UI.
    void reset(const Buttons& sample={}) {
        held={};next={};untilRelease=sample;
    }
    bool pressed(size_t key, bool down, uint32_t now) {
        if(untilRelease[key]){
            untilRelease[key]=down;
            return false;
        }
        const bool repeat=key==2||key==3||key==8||key==9;
        bool fire=down&&(!held[key]||(repeat&&static_cast<int32_t>(now-next[key])>=0));
        if(fire){
            if(!held[key])since[key]=now;
            const bool trigger=key==8||key==9;
            next[key]=now+(trigger?(!held[key]?320u:now-since[key]>=1400u?65u:125u):(held[key]?95u:390u));
        }
        held[key]=down;
        return fire;
    }
};
#ifdef DEMENTRE_ORBIS
class ScePadPort {
    bool ownUser=false,userReady=false,padReady=false;
    int32_t user=-1;
public:
    ScePadPort()=default;
    ScePadPort(const ScePadPort&)=delete;
    int open(){
        if(!userReady){
            OrbisUserServiceInitializeParams param{};
            param.priority=ORBIS_KERNEL_PRIO_FIFO_LOWEST;
            const int rc=sceUserServiceInitialize(&param);
            if(rc<0&&uint32_t(rc)!=ORBIS_USER_SERVICE_ERROR_ALREADY_INITIALIZED)return rc;
            ownUser=rc==0;
            userReady=true;
        }
        if(!padReady){
            // A process may have initialized ScePad before the frontend.
            padReady=scePadInit()>=0;
        }
        int rc=sceUserServiceGetInitialUser(&user);
        if(rc<0){
            if(uint32_t(rc)==ORBIS_USER_SERVICE_ERROR_NOT_INITIALIZED)userReady=false;
            return rc;
        }
        return scePadOpen(user,ORBIS_PAD_PORT_TYPE_STANDARD,0,nullptr);
    }
    int existing(){return scePadGetHandle(user,ORBIS_PAD_PORT_TYPE_STANDARD,0);}
    int read(int handle,OrbisPadData& state){return scePadReadState(handle,&state);}
    void close(int handle){scePadClose(handle);}
    void resetInit(){padReady=false;}
    ~ScePadPort(){if(ownUser)sceUserServiceTerminate();}
};

// A standard port belongs to the user. A sleeping DS4 does not invalidate
// the port. SDL's Orbis joystick driver also opens it, so only yield it on
// repeated native failures, never on a normal disconnected sample.
template<class Port> class PadSession {
    Port port;
    int handle=-1;
    bool owns=false,waiting=false,refreshed=false;
    uint32_t lastPoll=0,delay=0,absentSince=0;
    unsigned failures=0;
    void release(){
        if(handle>=0&&owns)port.close(handle);
        handle=-1;owns=false;
    }
    bool failed(int rc,uint32_t now){
        error=rc;
        const auto code=uint32_t(rc);
        if(code==ORBIS_PAD_ERROR_DEVICE_NOT_CONNECTED||code==ORBIS_PAD_ERROR_SEND_AGAIN){
            failures=0;
            delay=handle<0?500:100;
            if(!waiting){waiting=true;absentSince=now;}
            // Give a stale owned port a single chance to rebind per outage.
            if(owns&&!refreshed&&now-absentSince>=5000u){
                release();refreshed=true;
            }
        }else{
            release();
            if(code==ORBIS_PAD_ERROR_NOT_INITIALIZED)port.resetInit();
            if(failures<3)++failures;
            delay=failures<3?500:2000;
        }
        return false;
    }
public:
    int error=0;
    PadSession()=default;
    explicit PadSession(Port& source):port(source){}
    PadSession(const PadSession&)=delete;
    ~PadSession(){release();}
    bool fallbackAllowed()const{return handle<0&&failures>=3;}
    bool borrowed()const{return handle>=0&&!owns;}
    void wake(){delay=0;}
    bool read(Buttons& keys,uint32_t now) {
        keys={};
        if(now-lastPoll<delay)return false;
        lastPoll=now;delay=0;
        if(handle<0){
            int rc=port.open();
            owns=rc>=0;
            if(uint32_t(rc)==ORBIS_PAD_ERROR_ALREADY_OPENED)rc=port.existing();
            if(rc<0)return failed(rc,now);
            handle=rc;
        }
        OrbisPadData state{};
        int rc=port.read(handle,state);
        if(rc<0)return failed(rc,now);
        if(!state.connected)return failed(int32_t(ORBIS_PAD_ERROR_DEVICE_NOT_CONNECTED),now);
        failures=0;waiting=false;refreshed=false;error=0;
        static constexpr uint32_t bits[]={
            ORBIS_PAD_BUTTON_LEFT,ORBIS_PAD_BUTTON_RIGHT,
            ORBIS_PAD_BUTTON_UP,ORBIS_PAD_BUTTON_DOWN,ORBIS_PAD_BUTTON_CROSS,ORBIS_PAD_BUTTON_SQUARE,
            ORBIS_PAD_BUTTON_TRIANGLE,ORBIS_PAD_BUTTON_CIRCLE,ORBIS_PAD_BUTTON_L2,ORBIS_PAD_BUTTON_R2,
            ORBIS_PAD_BUTTON_OPTIONS,ORBIS_PAD_BUTTON_TOUCH_PAD,ORBIS_PAD_BUTTON_L1,ORBIS_PAD_BUTTON_R1};
        for(size_t i=0;i<keys.size();++i)keys[i]=(state.buttons&bits[i])!=0;
        keys[8]|=state.analogButtons.l2>=128;keys[9]|=state.analogButtons.r2>=128;
        keys[0]|=state.leftStick.x<55;keys[1]|=state.leftStick.x>201;
        keys[2]|=state.leftStick.y<55;keys[3]|=state.leftStick.y>201;
        return true;
    }
};
using Controller=PadSession<ScePadPort>;
#else
class Controller {
public:
    int error=0;
    bool fallbackAllowed()const{return true;}
    bool borrowed()const{return false;}
    void wake(){}
    bool read(Buttons&,uint32_t){return false;}
};
#endif
}
