#pragma once
#include <cstdint>
#include <string_view>

namespace dementre {
// Developer release assets only. PSPx and PSXCore are discovery references.
// The package archive contains these pins, never third-party executables.
struct UtilityRelease {
    const char *id,*title,*developer,*license,*version,*description,*url,*sha;
    int64_t size;
};
inline constexpr UtilityRelease utilities[]={
    {"APOL00004","Apollo Save Tool","bucanero","GPL-3.0","2.5.0",
     "Управление сохранениями PS4. Просмотр, резервное копирование и перенос сохранений на USB. Источники обзора: PSPx и PSXCore.",
     "https://github.com/bucanero/apollo-ps4/releases/download/v2.5.0/IV0000-APOL00004_00-APOLLO0000000PS4.pkg",
     "69c4c07adb3ce651cf8e609c10e036e50fe7af55c5a90131f08c2c3b6bf299e4",23330816},
    {"BTAD00001","BTAudio4","alexutzusoft","MIT","3.1.0",
     "Передача звука PS4 на Bluetooth-наушники или колонку. Поддержка зависит от устройства и конфигурации консоли.",
     "https://github.com/alexutzusoft/btaudio4/releases/download/v3.1.0/BTAudio4-3.1.0.pkg",
     "6ce47a3476b00d9949855d4e429b7dc5debcb94c2afa9357c172a79050c5d51d",6619136},
    {"RMTC00001","ezRemote Client","cy33hc","GPL-2.0","2.16",
     "Файловый менеджер с доступом к сетевым папкам. Копирование файлов между PS4 и удалённым хранилищем. Упоминается в PSXCore.",
     "https://github.com/cy33hc/ps4-ezremote-client/releases/download/2.16/ezremote_client.pkg",
     "cba0142e19560902af027764c38c30a6c4cd00053b1fda2337e91a97c7654dc0",64290816},
    {"BREW00084","PS4 Download Manager","kelvinries","GPL-3.0","0.16.60",
     "Менеджер загрузок для PS4 с GoldHEN. Позволяет управлять загрузкой и распаковкой файлов через браузер в локальной сети.",
     "https://github.com/kelvinries/PS4-Download-Manager/releases/download/v0.16.60/PS4DM-0.16.60.pkg",
     "65b54b00ba3bd6f1ec55fadae360d76a855c68fcdfaa7d883ce1d8d6cb0778a5",13697024},
    {"SDVR00001","SysDVR Client PS4","ayka-667","GPL-2.0","1.2.0",
     "Клиент для просмотра видеопотока с Nintendo Switch на экране PS4. На передающем устройстве нужен SysDVR.",
     "https://github.com/ayka-667/SysDVRClient-PS4/releases/download/v1.2.0/IV0000-SDVR00001_00-SYSDVRPS4CLIENT0.pkg",
     "fad1952fab228deaece8325dd3b6feb8e2e676a2726670cf1e642f06f2f73043",6619136}
};
inline const UtilityRelease* utilityRelease(std::string_view id){
    for(auto& u:utilities)if(id==u.id)return &u;
    return nullptr;
}
}
