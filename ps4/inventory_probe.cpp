// Isolated, opt-in read-only test. This TU is never linked to the store.
#include "display.hpp"
#include "screen.hpp"
#include "controller.hpp"
#include "platform.hpp"
#include <orbis/AppInstUtil.h>
#include <orbis/Sysmodule.h>
#include <json-c/json.h>
#include <chrono>
#include <memory>
#include <ctime>
#include <string>
#include <vector>

using namespace dementre;
namespace io=platform::storage;
namespace fs=std::filesystem;
namespace {
const fs::path path="/data/DementreStore/preview/diagnostics/inventory.json";
const char* ids[]={"DMTR00701","DMTR00700","DMTR00600","OTYR00001","JZEP01994","PSYD00001"};

struct Report {
    std::unique_ptr<json_object,decltype(&json_object_put)> doc{json_object_new_object(),json_object_put};
    json_object* items=json_object_new_array();
    std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    std::vector<std::string> lines;
    Report(){
        auto* j=doc.get();
        json_object_object_add(j,"applications",items);
        json_object_object_add(j,"id",json_object_new_string("installed_apps"));
        json_object_object_add(j,"backend",json_object_new_string("NATIVE"));
        json_object_object_add(j,"version",json_object_new_string(DEMENTRE_VERSION));
        json_object_object_add(j,"commit",json_object_new_string(DEMENTRE_GIT_SHA));
        json_object_object_add(j,"unix_time",json_object_new_int64(std::time(nullptr)));
    }
    void record(const char* stage,const char* status,int code=0){
        auto* j=doc.get();
        json_object_object_add(j,"stage",json_object_new_string(stage));
        json_object_object_add(j,"status",json_object_new_string(status));
        json_object_object_add(j,"code",json_object_new_int(code));
        json_object_object_add(j,"duration_ms",json_object_new_int64(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-start).count()));
        io::replace(path,json_object_to_json_string_ext(j,JSON_C_TO_STRING_PRETTY));
    }
    std::string run(){
        io::directory("/data/DementreStore");
        io::directory("/data/DementreStore/preview");
        io::directory(path.parent_path());
        record("system","NOT TESTED");
        json_object_object_add(doc.get(),"firmware",json_object_new_string(platform::systemInfo().firmware.c_str()));
        record("sceSysmoduleLoadModuleInternal","NOT TESTED");
        int code=int32_t(sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_APP_INST_UTIL));
        if(code<0){
            record("sceSysmoduleLoadModuleInternal","BLOCKED",code);
            return "Модуль недоступен. Код "+std::to_string(code);
        }
        record("sceAppInstUtilInitialize","NOT TESTED");
        code=sceAppInstUtilInitialize();
        if(code!=0){
            record("sceAppInstUtilInitialize","FAIL",code);
            return "Ошибка запуска. Код "+std::to_string(code);
        }
        int failure=0;
        for(auto id:ids){
            auto* item=json_object_new_object();
            json_object_object_add(item,"id",json_object_new_string(id));
            json_object_array_add(items,item);
            record("sceAppInstUtilAppExists","NOT TESTED");
            int32_t exists=-1;
            code=sceAppInstUtilAppExists(id,&exists);
            json_object_object_add(item,"code",json_object_new_int(code));
            if(code||!(exists==0||exists==1)||(id==ids[0]&&exists!=1)){
                failure=code?code:-1;
                lines.push_back(std::string(id)+"   Нет подтверждения");
                break;
            }
            json_object_object_add(item,"installed",json_object_new_boolean(exists));
            lines.push_back(std::string(id)+(exists?"   Установлено":"   Не найдено"));
        }
        record("sceAppInstUtilTerminate","NOT TESTED");
        code=sceAppInstUtilTerminate();
        if(code||failure){
            record(code?"sceAppInstUtilTerminate":"sceAppInstUtilAppExists","FAIL",code?code:failure);
            return "Проверка прервана. Код "+std::to_string(code?code:failure);
        }
        record("complete","PASS");
        return "Проверены только шесть указанных идентификаторов";
    }
};
}
int main()try{
    if(SDL_Init(SDL_INIT_VIDEO)!=0)return 1;
    display::Screen screen;
    auto* window=display::openScreen("Dementre Inventory Test",screen,true);
    if(!window)return 1;
    auto* r=SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);
    if(!r)r=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    if(!r)return 1;
    if(!display::fitScreen(r,screen))return 1;
    platform::Controller pad;
    platform::Edges edges;
    Report report;
    bool confirm=false,done=false;
    std::string status="Крест - подготовить проверку   Круг - выход";
    while(true){
        SDL_PumpEvents();
        if(SDL_HasEvent(SDL_QUIT))break;
        SDL_FlushEvents(SDL_FIRSTEVENT,SDL_LASTEVENT);
        auto now=SDL_GetTicks();
        platform::Buttons keys{};
        bool connected=pad.read(keys,now);
        if(edges.pressed(7,keys[7],now))break;
        bool cross=edges.pressed(4,keys[4],now);
        bool square=edges.pressed(5,keys[5],now);
        if(!done&&confirm&&square){
            done=true;
            try{status=report.run();}catch(...){status="Не удалось сохранить отчёт. Тест остановлен";}
        }else if(!done&&cross){
            confirm=true;
            status="Квадрат - запустить один раз   Круг - отменить";
        }
        SDL_SetRenderDrawColor(r,10,19,34,255);SDL_RenderClear(r);
        display::text(r,64,76,"ПРОВЕРКА ПРИЛОЖЕНИЙ",4,1152);
        display::text(r,64,155,"Отдельный тест AppInstUtil. Установка и удаление отключены",2,1152);
        display::text(r,64,190,"Возможен вылет. Обычная работа магазина не требует этого теста",2,1152,246,188,121);
        int y=265;
        for(const auto& line:report.lines){display::text(r,64,y,line,3,1152);y+=43;}
        display::text(r,64,574,connected?status:"Подключите DualShock 4",2,1152,109,225,199);
        if(done)display::text(r,64,620,"Круг - выход",2,1152);
        SDL_RenderPresent(r);
        SDL_Delay(16);
    }
    SDL_DestroyRenderer(r);SDL_DestroyWindow(window);SDL_Quit();
    return 0;
}catch(...){return 1;}
