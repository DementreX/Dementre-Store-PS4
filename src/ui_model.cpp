#include "ui_model.hpp"
#include "text.hpp"
#include <algorithm>
#include <set>
#include <utility>
namespace dementre {
namespace {
using S=std::string;
const char* state(const S& s) {
    if(s=="queued")return "В очереди";
    if(s=="downloading")return "Загрузка";
    if(s=="verifying")return "Проверка";
    if(s=="verified")return "Файл проверен";
    if(s=="paused")return "Приостановлено";
    return "Ошибка";
}
S meta(const S& id,const S& v,const S& fw){
    S result=id;
    if(!v.empty())result+="  версия "+v;
    if(!fw.empty())result+="  от FW "+fw;
    return result;
}
const char* category(const S& type,const S& vr){
    if(type=="UTILITY")return "Утилита";
    if(type=="VR_GAME")return vr=="optional"?"PS VR по желанию":vr=="required"?"Нужна PS VR":"PS VR";
    if(type=="GAME")return "Игра PS4";
    return "Категория не указана";
}
bool section(Tab tab,const S& type,const S& vr){
    return tab==Tab::Search||(tab==Tab::Games&&(type=="GAME"||vr=="optional"))||
           (tab==Tab::VR&&type=="VR_GAME")||(tab==Tab::Utilities&&type=="UTILITY");
}
}
std::vector<Row> UiModel::rows() const {
 std::vector<Row> out;
 if(logs)return {{"Сеансы приложения",logActive?"Запись включена":"Запись недоступна","Последние 10 запусков, по 512 КиБ"},
                  {"Экспорт на USB","Журналы и отчёт JSON","Носитель USB0"},
                  {"Открыть диагностику","Тесты компонентов"}};
 switch(tab){
 case Tab::Home:{
    auto active=std::count_if(data.sources.begin(),data.sources.end(),[](auto& x){return x.enabled;});
    out={{"Игры PlayStation 4",std::to_string(data.games.size())+" пакетов в каталоге","Открыть список игр"},
         {"Игры PS VR","Обязательная и дополнительная поддержка"},
         {"Утилиты","Приложения и инструменты"},
         {"Поиск по всем записям",std::to_string(data.discovered.size())+" описаний","Включая записи без категории"},
         {"Загрузки",std::to_string(data.jobs.size())+" в очереди"},
         {"Источники",std::to_string(active)+" пользовательских включено","Встроенный каталог доступен без сети"},
         {"Проверить обновления","Dementre Store  " DEMENTRE_VERSION,"GitHub Releases"}};
    break;
 }
 case Tab::Games:case Tab::VR:case Tab::Utilities:case Tab::Search:{
    auto term=tab==Tab::Search?folded(query):std::u32string();
    auto match=[&](const S& text){return term.empty()||folded(text).find(term)!=std::u32string::npos;};
    if(tab==Tab::Search)out.emplace_back(query.empty()?"Ввести запрос":query,"Экранная клавиатура","Название, описание, ID, категория, регион или разработчик");
    for(auto& x:data.games) {
        if(!section(tab,x.category,""))continue;
        S info=meta(x.id,x.version,x.firmware);
        S desc=category(x.category,"");
        desc+="  "+x.developer+"  "+x.license;
        if(!match(x.title+" "+info+" "+desc))continue;
        if(x.id=="OTYR00001")desc+=". Две версии Tyrian с бесплатными данными.";
        if(x.id=="JZEP01994"||x.id=="PSYD00001")desc+=". Нужны собственные игровые данные.";
        if(x.id=="PSYD00001")desc+=" Тестовая сборка.";
        out.emplace_back(x.title,std::to_string(x.size/1048576)+" МиБ  "+info,desc,x.id);
    }
    std::set<S> seen;
    if(!packagesOnly)for(auto& x:data.discovered) {
        if(!section(tab,x.category,x.vr))continue;
        auto info=meta(x.title_id,x.version,x.firmware);
        S desc=category(x.category,x.vr);
        desc+="  "+x.developer+" "+x.region+" "+x.license+" "+x.description+"  "+x.source;
        if(!match(x.title+" "+x.original+" "+x.content_id+" "+info+" "+desc))continue;
        if(!x.title_id.empty()&&!seen.insert(x.title_id+"|"+x.region+"|"+x.version+"|"+x.package_type).second)continue;
        out.emplace_back(x.title,"Описание  "+info,desc);
    }
    if(out.empty()&&tab!=Tab::Search)out.emplace_back("Записей нет",packagesOnly?"Квадрат - показать описания":"Проверьте источники","Нет доступных записей в категории");
    break;
 }
 case Tab::Queue:
    for(auto& x:data.jobs)out.emplace_back(x.title,x.id+"  "+state(x.state),x.error.empty()?(x.state=="verified"?"PKG проверен. Системная установка не подтверждена":"Крест - загрузить"):x.error,x.id);
    break;
 case Tab::Installed:
    out.emplace_back("Системный список недоступен","AppInstUtil не проверен","Проверенный файл не означает установку");break;
 case Tab::Sources:
    out.emplace_back("Индекс PS4 на GitHub","Встроенный источник описаний","Обновить без изменения списка пакетов");
    for(auto& x:data.sources)out.emplace_back(x.name,x.enabled?"Включён":"Отключён",x.error.empty()?x.last_sync:x.error,x.name);
    out.emplace_back("Добавить проект GitHub","Введите владелец/проект","Только данные релизов. Загрузка файлов не включается");
    break;
 case Tab::Settings:
    out={{"Журнал и экспорт","10 последних запусков"},{"Проверить обновления","GitHub Releases"},
    {"Скачать обновление","Проверить подпись, версию и SHA-256"},{"Автопроверка",data.autoCheck?"Включена":"Отключена"},
    {"Автозагрузка",data.autoDownload?"Включена":"Отключена"},{"Импорт с подписью","catalog-inbox.json + catalog-inbox.sig"},
    {"Импорт источников","sources-inbox.json"},{"Восстановить очередь","Проверить прерванные задания"},
    {"Обновить список","Локальная база"},{"Канал обновлений",data.channel},{"Закрыть магазин","Завершить работу"},{"Восстановить базу","Из store.db.bak","Текущая база будет сохранена отдельно"}};
    break;
 case Tab::Diagnostics:
    out={{"Запустить все тесты","Без установки и изменения системных файлов","Результаты сохранятся в diagnostics.json","all"},
         {"Версия системы","","","firmware"},{"Графика","","","graphics"},{"Контроллер","","","pad"},
         {"Файловая система","","","storage"},{"Свободное место","","","space"},{"SQLite","","","sqlite"},
         {"Целостность каталога","","","catalog"},{"Поиск на русском","","","search"},{"Парсер описаний","","","parser"},
         {"Системная энтропия","","","entropy"},{"Сеть","","","network"},{"DNS GitHub","","","dns"},
         {"Сертификаты OpenSSL","","","tls_ca"},{"Ключ обновления","","","update_key"},
         {"GitHub по HTTPS","","","github"},
         {"Журнал и экспорт","Последние 10 запусков","","logs"}};
    for(auto& r:report)out.emplace_back(r.name,statusRu(r.status)+"  "+(r.backend=="NATIVE"?"Системный":r.backend=="FALLBACK"?"Альтернатива":"Недоступно"),r.detail+"  Код "+std::to_string(r.code),"result");
    break;
 }
 return out;
}
void UiModel::replace(Snapshot next){
    data=std::move(next);auto count=rows().size();selected=count?std::min(selected,count-1):0;
}
void UiModel::finish(Result r){
    busy=false;
    if(r.message=="Completed")r.message="Готово";
    status=(r.ok?"":"Ошибка  ")+r.message;
}
void UiModel::open(Tab next){
    focus[static_cast<size_t>(tab)]=selected;
    tab=next;selected=focus[static_cast<size_t>(tab)];
    card.reset();exportId.clear();keyboard=logs=false;
    if(selected>=rows().size())selected=0;
}
S UiModel::letter(size_t i)const{
    static const S ru="АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ";
    static const S en="ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if(i==48)return "Пробел";
    if(i==49)return "Готово";
    if(i>=38)return std::to_string(i-38);
    if(!latin&&i<33)return ru.substr(i*2,2);
    if(latin&&i<26)return en.substr(i,1);
    return i==33?"-":i==34?".":i==35?"/":i==36?"_":" ";
}
std::optional<Command> UiModel::input(Input k){
 if(confirmRestore) {
    if(k==Input::Back){confirmRestore=false;status="Восстановление отменено";}
    if(k==Input::Secondary&&!busy){confirmRestore=false;return Command{"restore-db"};}
    return {};
 }
 if(!removeSource.empty()){
    if(k==Input::Back){removeSource.clear();status="Удаление отменено";}
    if(k==Input::Confirm&&!busy){auto id=removeSource;removeSource.clear();return Command{"source-remove",id};}
    return {};
 }
 if(!exportId.empty()){
    if(k==Input::Back){exportId.clear();status="Экспорт отменён";}
    if(k==Input::Confirm&&!busy){auto id=exportId;exportId.clear();return Command{"export-pkg",id,firmware};}
    return {};
 }
 if(keyboard){
    auto& value=editingRepo?repository:query;
    if(k==Input::Left)key=(key+49)%50;
    if(k==Input::Right)key=(key+1)%50;
    if(k==Input::Up)key=(key+40)%50;
    if(k==Input::Down)key=(key+10)%50;
    if(k==Input::Refresh)latin=!latin;
    if(k==Input::Secondary&&!value.empty()){
        size_t pos=value.size()-1;while(pos&&(value[pos]&192)==128)--pos;value.erase(pos);
    }
    if(k==Input::Back||k==Input::Options||(k==Input::Confirm&&key==49)){keyboard=false;
        if(editingRepo){
            editingRepo=false;
            if(k!=Input::Back&&!value.empty())return Command{"github-source",value};
            return {};
        }
        selected=rows().size()>1?1:0;}
    else if(k==Input::Confirm&&value.size()<100)value+=key==48?" ":letter(key);
    return {};
 }
 if(card){
    if(k==Input::Back){card.reset();return {};}
    if(k==Input::Confirm&&!busy){
        if(card->id.empty()){status="Нет разрешённого пакета для этой записи";return {};}
        if(firmware.empty()){status="Версия прошивки неизвестна";return {};}
        auto id=card->id;card.reset();return Command{"enqueue",id,firmware};
    }
    return {};
 }
 if(k==Input::Back){if(logs){logs=false;selected=0;}else if(tab!=Tab::Home)open(Tab::Home);else if(!busy)exit=true;return {};}
 if(!logs&&tab==Tab::Sources&&selected>0&&selected<=data.sources.size()&&!busy){
    if(k==Input::Options)return Command{"source-priority",data.sources[selected-1].name};
    if(k==Input::Touch){
        removeSource=data.sources[selected-1].name;
        status="Удалить источник "+removeSource+" и его описания?";
        return {};
    }
 }
 if(k==Input::Options){open(Tab::Settings);return {};}
 if(k==Input::Touch){open(Tab::Search);selected=0;keyboard=true;return {};}
 if(k==Input::Left||k==Input::Right){open(static_cast<Tab>((static_cast<int>(tab)+(k==Input::Left?9:1))%10));return {};}
 auto list=rows();
 if(k==Input::Up||k==Input::PageUp){auto jump=k==Input::Up?1u:7u;selected=selected>jump?selected-jump:0;return {};}
 if(k==Input::Down||k==Input::PageDown){if(!list.empty())selected=std::min(list.size()-1,selected+(k==Input::Down?1u:7u));return {};}
 if(busy||selected>=list.size())return {};
 if(logs){
    if(k==Input::Confirm&&selected==1)return Command{"export"};
    if(k==Input::Confirm&&selected==2)open(Tab::Diagnostics);
    return {};
 }
 if(k==Input::Refresh)return Command{tab==Tab::Sources?"source-sync":"@refresh"};
 auto& row=list[selected];
 if(tab==Tab::Home&&k==Input::Confirm){
    constexpr Tab dest[]={Tab::Games,Tab::VR,Tab::Utilities,Tab::Search,Tab::Queue,Tab::Sources};
    if(selected==6)return Command{"update-check",firmware};
    open(dest[selected]);return {};
 }
 if(tab==Tab::Search||tab==Tab::Games||tab==Tab::VR||tab==Tab::Utilities){
    if(k==Input::Secondary){packagesOnly=!packagesOnly;selected=0;status=packagesOnly?"Только загрузки":"Все записи";return {};}
    if(k==Input::Confirm){
        if(tab==Tab::Search&&!selected){keyboard=true;key=0;}
        else if(row.title!="Записей нет")card=row;
    }
 }
 if(tab==Tab::Queue){
    auto& j=data.jobs[selected];
    if(k==Input::Confirm&&(j.state=="queued"||j.state=="failed"||j.state=="paused"))return Command{"fetch",j.id};
    if(k==Input::Confirm&&j.state=="verified"){
        exportId=j.id;status="Скопировать "+j.id+" в /data/pkg для установки через GoldHEN?";
    }
    if(k==Input::Secondary)return Command{"remove",j.id};
 }
 if(tab==Tab::Sources){
    if(!selected){if(k==Input::Confirm)return Command{"catalog-sync"};return {};}
    if(selected>data.sources.size()){
        if(k==Input::Confirm){keyboard=editingRepo=latin=true;key=0;repository.clear();}
        return {};
    }
    auto& x=data.sources[selected-1];
    if(k==Input::Confirm&&x.enabled)return Command{"source-sync",x.name};
    if(k==Input::Secondary)return Command{"source-enable",x.name,x.enabled?"0":"1"};
 }
 if(tab==Tab::Settings&&k==Input::Confirm)switch(selected){
    case 0:logs=true;selected=0;break;
    case 1:return Command{"update-check",firmware};
    case 2:return Command{"update-stage",firmware};
    case 3:return Command{"update-toggle"};
    case 4:return Command{"update-auto-download"};
    case 5:return Command{"import-signed",(root/"catalog-inbox.json").string(),(root/"catalog-inbox.sig").string()};
    case 6:return Command{"source-import",(root/"sources-inbox.json").string()};
    case 7:return Command{"recover"};
    case 8:return Command{"@refresh"};
    case 9:return Command{"update-channel"};
    case 10:exit=true;break;
    case 11:confirmRestore=true;status="Вернуть прошлое состояние базы? Текущий файл будет сохранён";break;
 }
 if(tab==Tab::Diagnostics&&k==Input::Confirm){
    if(row.id=="logs"){logs=true;selected=0;}
    else if(row.id!="result")return Command{"diagnostics",row.id};
 }
 return {};
}
S UiModel::actions()const{
 if(confirmRestore)return "Квадрат - восстановить базу   Круг - отменить";
 if(!removeSource.empty())return "Крест - удалить источник   Круг - отменить";
 if(!exportId.empty())return "Крест - подтвердить экспорт   Круг - отменить";
 if(keyboard)return "Крест - ввод   Квадрат - стереть   Треугольник - язык   Options - готово";
 if(card)return card->id.empty()?"Только описание   Круг - назад":"Крест - в очередь   Круг - назад";
 if(busy)return "Выполняется операция. Можно просматривать другие разделы";
 if(logs)return "Крест - выбрать   Круг - назад";
 switch(tab){
 case Tab::Search:case Tab::Games:case Tab::VR:case Tab::Utilities:return "Крест - открыть   Квадрат - фильтр загрузок   L2/R2 - листать";
 case Tab::Queue:return "Крест - загрузить   Квадрат - убрать из очереди";
 case Tab::Sources:return selected&&selected<=data.sources.size()?"Крест - обновить   Квадрат - вкл/выкл   Options - первым   Сенсор - удалить":"Крест - выбрать   Треугольник - обновить пользовательские источники";
 default:return "Крест - выбрать   Круг - назад   L1/R1 - разделы   Options - настройки";
 }
}
}
