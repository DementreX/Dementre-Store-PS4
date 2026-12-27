#include "ui_model.hpp"
#include "site_parser.hpp"
#include <map>
#include "text.hpp"
#include <algorithm>
#include <set>
#include <utility>
namespace dementre {
namespace {
using S=std::string;
constexpr const char* groups[]={"Все","Игры PS4","Все PS VR","Требуется PS VR","PS VR по желанию","Утилиты","Без категории"};
constexpr const char* sorts[]={"По умолчанию","По названию","Размер по убыванию","Размер по возрастанию"};
int versionNumber(const S& v){
    if((v.size()!=4&&v.size()!=5)||v[v.size()-3]!='.')return -1;
    int n=0;
    for(size_t i=0;i<v.size();++i)if(i!=v.size()-3){
        if(v[i]<'0'||v[i]>'9')return -1;
        n=n*10+(v[i]-'0');
    }
    return n;
}
const char* state(const S& s) {
    if(s=="queued")return "В очереди";
    if(s=="downloading")return "Загрузка";
    if(s=="verifying")return "Проверка";
    if(s=="verified")return "Файл проверен";
    if(s=="paused")return "Приостановлено";
    return "Ошибка";
}
S speed(unsigned limit){return limit?std::to_string(limit)+" КиБ/с":"Без ограничения";}
// Values from a listing are for display and sorting only. Never use them
// to allocate a file or to validate the length of a package.
struct ListedSize {
    uint64_t bytes=0;
    S text;
};
ListedSize listingSize(std::string_view label){
    // The local index stores e.g. "Love Games #123  1.76 GB". Parse only
    // an explicit number and unit at the end, never the ID or version.
    const auto end=label.find_last_not_of(" \t");
    if(end==label.npos||end>=150)return {};
    label=label.substr(0,end+1);
    auto last=label.find_last_of("0123456789");
    if(last==label.npos||label.size()-last>10)return {};
    auto unit=label.substr(last+1);
    while(!unit.empty()&&(unit.front()==' '||unit.front()=='\t'))unit.remove_prefix(1);
    auto name=folded(unit);
    bool gb=name==U"GB"||name==U"ГБ"||name==U"G";
    if(!gb&&name!=U"MB"&&name!=U"МБ")return {};
    auto start=label.find_last_of(" \t",last);
    start=start==label.npos?0:start+1;
    auto number=label.substr(start,last+1-start);
    if(number.empty()||number.size()>10||number.front()<'0'||number.front()>'9')return {};
    uint64_t value=0,scale=1;
    bool fraction=false;
    for(char c:number){
        if(!fraction&&(c=='.'||c==',')){fraction=true;continue;}
        if(c<'0'||c>'9')return {};
        value=value*10+unsigned(c-'0');
        if(fraction)scale*=10;
    }
    if(!value||scale>1000||value/scale>999999)return {};
    S text(number);
    std::replace(text.begin(),text.end(),'.',',');
    return {value*(gb?1000000000ull:1000000ull)/scale,text+(gb?" ГБ":" МБ")};
}
S packageSize(uint64_t bytes){
    if(!bytes)return "н/д";
    if(bytes<(1ull<<20))return std::to_string((bytes+1023)>>10)+" КиБ";
    if(bytes<(1ull<<30))return std::to_string((bytes+1048575)>>20)+" МиБ";
    const uint64_t hundredths=((bytes>>30)*100)+(((bytes%1073741824)*100+(1ull<<29))>>30);
    return std::to_string(hundredths/100)+","+(hundredths%100<10?"0":"")+std::to_string(hundredths%100)+" ГиБ";
}
void setListingSize(Row& row,const std::map<std::string_view,uint64_t>& queued){
    if(row.size){row.sizeText=packageSize(row.size);return;}
    bool different=false;
    for(const auto& choice:row.choices){
        auto current=listingSize(choice.label);
        if(!current.bytes){
            auto found=queued.find(choice.url);
            if(found==queued.end())continue;
            current={found->second,packageSize(found->second)};
        }
        if(row.size&&row.size!=current.bytes)different=true;
        if(!row.size||row.size>current.bytes){
            row.size=current.bytes;
            row.sizeText=std::move(current.text);
        }
    }
    if(!row.size)row.sizeText="н/д";
    else if(different)row.sizeText="от "+row.sizeText;
}
S meta(const S& id,const S& v,const S& fw){
    S result=id;
    if(!v.empty())result+="  версия "+v;
    if(!fw.empty())result+="  от FW "+fw;
    return result;
}
const char* category(const S& type,const S& vr){
    if(type=="UTILITY")return "Утилита";
    if(type=="VR_GAME")return vr=="optional"?"PS VR по желанию":vr=="required"?"Нужен PS VR":"PS VR";
    if(type=="GAME")return "Игра PS4";
    return "Категория не указана";
}
bool section(Tab tab,const S& type,const S& vr){
    return tab==Tab::Search||(tab==Tab::Games&&(type=="GAME"||vr=="optional"))||
           (tab==Tab::VR&&type=="VR_GAME")||(tab==Tab::Utilities&&type=="UTILITY");
}
// The bitmap renderer advances one cell per code point. Wrap once on opening
// the card, keeping UTF-8 characters intact even in long IDs without spaces.
std::vector<S> wrap(std::string_view input,size_t columns=66) {
    std::vector<S> lines;
    while(!input.empty()) {
        auto start=input.find_first_not_of(" \t\r\n");
        if(start==input.npos)break;
        input.remove_prefix(start);
        auto tail=input;
        size_t space=input.npos;
        for(size_t col=0;col<columns&&!tail.empty();++col){
            if(tail.front()=='\n'||tail.front()=='\r')break;
            if(tail.front()==' '||tail.front()=='\t')space=input.size()-tail.size();
            nextCodepoint(tail);
        }
        size_t length=input.size()-tail.size();
        if(!tail.empty()&&space!=input.npos&&std::string_view(" \t\r\n").find(tail.front())==input.npos)
            length=space;
        auto line=input.substr(0,length);
        lines.emplace_back(line.substr(0,line.find_last_not_of(" \t")+1));
        std::replace(lines.back().begin(),lines.back().end(),'\t',' ');
        input.remove_prefix(length);
    }
    return lines;
}
}
static std::string packageCover(const std::string& id){
    static constexpr std::pair<const char*,const char*> art[]={
        {"OTYR00001","OpenTyrian_PS4/035e4a9467cbb99f86546f1fa77f196b9c76b101/ps4/assets/icon0.png"},
        {"STMK03020","Stormakt3020_PS4/bf45d308d375daaf26255b859fc28977954f35d6/assets/stormakt-cover.png"},
        {"JZEP01994","Jazz_Jackrabbit_PS4/abe60895777a9e4d61d7f5e3e08253377aa6857b/OpenJazz/builds/ps4/assets/icon0.png"},
        {"CKEP01991","CKeen4_2_PS4/92b44468b824351e35e3ec2bfcb6bedb13a270e8/assets/icon0.png"},
        {"DOOM00001","Doom3-Ps4/ca02c5b8b0ffcc5a162f21b9f0c46a98ded4e125/assets/icon0.png"},
        {"PSYD00001","PsyDoom-PS4/f298ff8cda9d42abd154ce6a55514be4eba8a3d5/ps4/assets/icon0.png"}
    };
    for(auto& entry:art)if(id==entry.first)return std::string("https://raw.githubusercontent.com/NichlasEk/")+entry.second;
    return {};
}
Card::Card(const Row& row):Row(row),heading(wrap(title)){
    if(!id.empty()&&!sizeText.empty())subtitle=sizeText+"  "+subtitle;
    const size_t columns=cover.empty()?66:50;
    auto content=details;
    if(heading.size()>2){
        S overflow;
        for(size_t i=2;i<heading.size();++i)overflow+=heading[i]+"\n";
        content=overflow+content;
        heading.resize(2);
    }
    body=wrap(content,columns);
}
std::optional<size_t> UiModel::cardJob()const{
    if(!card)return {};
    S url=card->choices.empty()?"":card->choices[card->choice].url;
    S id=(!card->id.empty()&&(url.empty()||url==card->primaryUrl))?card->id:"bt-"+card->digest;
    for(size_t i=0;i<data.jobs.size();++i)
        if(data.jobs[i].id==id||(!url.empty()&&data.jobs[i].sourceUrl==url))return i;
    for(size_t i=0;i<waiting.size();++i){
        auto& w=waiting[i];
        if((!w.id.empty()&&w.id==id)||(!url.empty()&&w.url==url)||
           (!w.digest.empty()&&w.digest==card->digest))return data.jobs.size()+i;
    }
    return {};
}
void UiModel::accepted(const S& id){
    auto job=std::find_if(data.jobs.begin(),data.jobs.end(),[&](const Job& j){return j.id==id;});
    if(job==data.jobs.end())return;
    auto end=std::remove_if(waiting.begin(),waiting.end(),[&](const Waiting& w){return w.matches(*job);});
    if(end!=waiting.end()){waiting.erase(end,waiting.end());waitingChanged=true;}
}
void UiModel::completed(const S& id,bool success){
    // Completion of other commands, a retry, an explicit stop or a pause
    // must never start another transfer.
    advance=downloading&&success&&!waiting.empty()&&std::any_of(data.jobs.begin(),data.jobs.end(),
        [&](const Job& j){return j.id==id&&j.state=="verified";});
    downloading=false;
}
std::optional<Command> UiModel::nextWaiting(){
    if(!advance||busy||exit)return {};
    advance=false;
    if(waiting.empty())return {};
    return waiting.front().command(firmware);
}
std::optional<uint64_t> UiModel::queueRemaining(std::string_view active,uint64_t received)const{
    if(!waiting.empty())return {}; // The selected torrent size may still be unknown.
    uint64_t remaining=0;
    for(const auto& job:data.jobs){
        if(job.state=="verified")continue;
        if(!job.size||job.state=="failed")return {};
        const auto saved=!active.empty()&&job.id==active?received:job.saved;
        if(saved>job.size||job.size-saved>UINT64_MAX-remaining)return {};
        remaining+=job.size-saved;
    }
    return remaining;
}
std::vector<Row> UiModel::rows() const {
 std::vector<Row> out;
 if(filters)return {{"Категория",groups[filter]},{"Регион",region.empty()?"Все":region},
    {"Источник",source.empty()?"Все":source},{"Совместимость",compatible?"Только с известной подходящей FW":"Все прошивки"},
    {"Только с пакетом",packagesOnly?"Да":"Нет"},{"Порядок",sorts[sort]},{"Сбросить фильтры"},{"К результатам"}};
 if(logs)return {{"Сеансы приложения",logActive?"Запись включена":"Запись недоступна","Последние 10 запусков, по 512 КиБ"},
                  {"Экспорт на USB","Журналы и отчёт JSON","Носитель USB0"},
                  {"Открыть диагностику","Тесты компонентов"},
                  {"Уровень записи",data.prefs.logLevel==2?"Подробный":data.prefs.logLevel?"Обычный":"Только ошибки"}};
 switch(tab){
 case Tab::Home:{
    auto active=std::count_if(data.sources.begin(),data.sources.end(),[](auto& x){return x.enabled;});
    size_t tools=0,games=0,torrents=0,vrGames=0,vrChoices=0,required=0,optional=0;
    for(const auto& item:data.games){
        tools+=item.category=="UTILITY";
        games+=section(Tab::Games,item.category,"");
        vrGames+=section(Tab::VR,item.category,"");
    }
    for(const auto& item:data.discovered){
        if(section(Tab::Games,item.category,item.vr)){
            ++games;torrents+=item.choices.size();
        }
        if(section(Tab::VR,item.category,item.vr)){
            ++vrGames;vrChoices+=item.choices.size();
            required+=item.vr=="required";optional+=item.vr=="optional";
        }
    }
    out={{"Игры PlayStation 4","Карточек  "+std::to_string(games)+"   Раздач  "+std::to_string(torrents),"Открыть список игр"},
         {"Игры PS VR","Карточек  "+std::to_string(vrGames)+"   Раздач  "+std::to_string(vrChoices),
          "Нужен шлем  "+std::to_string(required)+"   Шлем по желанию  "+std::to_string(optional)},
         {"Утилиты","PKG с GitHub  "+std::to_string(tools),"Файлы, сохранения, звук и сеть"},
         {"Поиск по всем записям","Карточек  "+std::to_string(data.games.size()+data.discovered.size()),"Включая записи без категории"},
         {"Загрузки",std::to_string(queueSize())+" в очереди"},
         {"Источники","Подключено пользователем  "+std::to_string(active),"Встроенный каталог доступен без сети"},
         {"Проверить обновления","Dementre Store  " DEMENTRE_VERSION,updateNotice.empty()?"GitHub Releases":updateNotice}};
    break;
 }
 case Tab::Games:case Tab::VR:case Tab::Utilities:case Tab::Search:{
    auto term=tab==Tab::Search?folded(query):std::u32string();
    const auto* hits=(!term.empty()&&data.search&&!keyboard)?&data.search->matches(query):nullptr;
    size_t next=0;
    auto accept=[&](const S& type,const S& vr,const S& fw,const S& origin,const S& area){
        if(!section(tab,type,vr))return false;
        if(tab==Tab::VR&&vrFilter)return vr==(vrFilter==1?"required":"optional");
        if(tab!=Tab::Search)return true;
        if(!source.empty()&&source!=origin)return false;
        if(!region.empty()&&region!=area)return false;
        if(compatible&&(versionNumber(fw)<0||versionNumber(fw)>versionNumber(firmware)))return false;
        switch(filter){
          case 1:return section(Tab::Games,type,vr);
          case 2:return section(Tab::VR,type,vr);
          case 3:return vr=="required";
          case 4:return vr=="optional";
          case 5:return type=="UTILITY";
          case 6:return type=="UNKNOWN";
          default:return true;
        }
    };
    auto match=[&](size_t i,const S& text){
        return term.empty()||(hits&&i<hits->size()&&(*hits)[i])||folded(text).find(term)!=std::u32string::npos;
    };
    if(tab==Tab::Search)out.emplace_back(query.empty()?"Ввести запрос":query,"Клавиатура PS4","Название, описание, ID, категория, регион или разработчик");
    std::map<S,size_t> seen;
    for(auto& x:data.games) {
        size_t row=next++;
        if(!accept(x.category,"",x.firmware,"Пакеты",""))continue;
        S info=(x.category=="UTILITY"?"GitHub  ":"")+meta(x.id,x.version,x.firmware);
        S desc=category(x.category,"");
        desc+="  "+x.developer+"  "+x.license;

        if(!x.description.empty())desc=x.description+"  "+desc;
        if(!match(row,x.title+" "+info+" "+desc))continue;
        out.emplace_back(x.title,info,desc,x.id);
        out.back().size=x.size>0?uint64_t(x.size):0;
        out.back().cover=packageCover(x.id);out.back().digest=x.digest;
        if(!x.digest.empty()){
            if(x.kind=="https")out.back().primaryUrl=x.torrent;
            out.back().choices.push_back({x.torrent,x.digest,x.kind=="https"?"Прямая ссылка PKG по HTTPS":"Релиз разработчика"});
            seen.emplace(x.id+"||"+x.version+"|",out.size()-1);
        }
    }
    for(auto& x:data.discovered) {
        size_t row=next++;
        if(packagesOnly&&x.choices.empty())continue;
        if(!accept(x.category,x.vr,x.firmware,x.source,x.region))continue;
        auto info=meta(x.title_id,x.version,x.firmware);
        S desc=category(x.category,x.vr);
        desc+="  "+x.developer+" "+x.region+" "+x.license+" "+x.description+"  "+x.source;
        if(!match(row,x.title+" "+x.original+" "+x.content_id+" "+info+" "+desc))continue;
        if(!x.title_id.empty()){
            auto key=x.title_id+"|"+x.region+"|"+x.version+"|"+x.package_type;
            auto existing=seen.find(key);
            // The index already merges mirrors. Some unrelated ports share a disc ID.
            if(existing!=seen.end()&&x.source==projectCatalog&&out[existing->second].title!=x.title)
                key+="|"+x.title;
            auto slot=seen.emplace(key,out.size());
            if(!slot.second){
                auto& row=out[slot.first->second];
                for(const auto& choice:x.choices)addTorrentChoice(row.choices,choice);
                if(!row.choices.empty())row.digest=row.choices.front().digest;
                continue;
            }
        }
        S body=x.description;
        if(body.empty())body="Источник не передал описание. "+desc;
        else if(x.choices.empty())body+="\n"+S(category(x.category,x.vr))+"  "+x.source;
        auto label=x.category=="VR_GAME"?category(x.category,x.vr):x.choices.empty()?"Описание":"Торрент";
        out.emplace_back(x.title,S(label)+"  "+info,body);
        out.back().cover=x.cover;out.back().choices=x.choices;out.back().digest=x.choices.empty()?x.digest:x.choices.front().digest;
    }
    // Compute after merging mirrors, before sorting. Skip the search prompt.
    std::map<std::string_view,uint64_t> queued;
    for(const auto& job:data.jobs)if(job.size&&!job.sourceUrl.empty())queued.emplace(job.sourceUrl,job.size);
    for(size_t i=tab==Tab::Search?1:0;i<out.size();++i)setListingSize(out[i],queued);
    if(tab==Tab::Search){
        if(sort)std::stable_sort(out.begin()+1,out.end(),[&](const Row& a,const Row& b){
            if(sort==1)return folded(a.title)<folded(b.title);
            if(!a.size||!b.size)return a.size&&!b.size;
            return sort==2?a.size>b.size:a.size<b.size;
        });
        if(out.size()==1)out.front().details="Нет совпадений. Треугольник - проверить фильтры";
    }
    if(out.empty()&&tab!=Tab::Search)out.emplace_back("Записей нет",packagesOnly?"Квадрат - показать описания":"Проверьте источники","Нет доступных записей в категории");
    break;
 }
 case Tab::Queue:
    for(const auto& x:data.jobs){
        S info=(x.kind=="descriptor"?"":x.id+"  ")+state(x.state);
        if(x.kind=="https")info+="  HTTPS";
        else if(x.kind=="magnet"||x.kind=="torrent"||x.kind=="descriptor")info+="  BitTorrent";
        if(x.size){
            if(x.saved)info+="  "+std::to_string(int(100.0*x.saved/x.size))+"%";
            const auto left=x.size-std::min(x.saved,x.size);
            const bool pending=x.state=="paused"||x.state=="queued";
            auto bytes=pending?left:x.size;
            info+=pending?"  Осталось ":"  ";
            info+=std::to_string((bytes>>20)+bool(bytes%1048576))+" МиБ";
        }
        S detail=x.state=="verified"?(x.inPkg?"PKG сохранён в /data/pkg":"Старая папка. Крест - повторить перенос"):
                 x.state=="paused"?"Крест - продолжить загрузку":"Крест - загрузить";
        out.emplace_back(x.title,info,x.error.empty()?detail:x.error,x.id);
    }
    for(size_t i=0;i<waiting.size();++i){
        const auto& w=waiting[i];
        out.emplace_back(w.title,"В очереди  "+std::to_string(i+1)+(w.id.empty()?"  BitTorrent":"  HTTPS"),
            downloading?"После проверки предыдущего PKG. Квадрат - убрать":"Крест - начать   Квадрат - убрать");
    }
    break;
 case Tab::Installed:
    if(data.inventory.status=="PASS"){
        out.emplace_back("По последней проверке","Отчёт Inventory Test. Время Unix "+std::to_string(data.inventory.unixTime),
                         "Только известные ID. Состояние могло измениться");
        for(auto& id:data.inventory.present){
            S title=id=="DMTR00700"?"Dementre Store Preview":id=="DMTR00600"?"Dementre Store Alpha":id;
            for(auto& g:data.games)if(g.id==id)title=g.title;
            out.emplace_back(title,id,"Установленная версия не определена");
        }
    }else if(!data.inventory.status.empty()){
        out.emplace_back("Проверка не завершена",data.inventory.stage,"Экспортируйте журнал и отчёт на USB");
    }else out.emplace_back("Нет результатов проверки","Отдельная диагностика Inventory Test","Проверенный файл не означает установку");
    break;
 case Tab::Sources:
    out.emplace_back("Индекс PS4 на GitHub","Карточки игр и раздачи","Обновить описания, обложки и ссылки на торренты");
    for(auto& x:data.sources)out.emplace_back(x.name,x.enabled?"Включён":"Отключён",x.error.empty()?x.last_sync:x.error,x.name);
    out.emplace_back("Добавить проект GitHub","Введите владелец/проект","Только данные релизов. Загрузка файлов не включается");
    out.emplace_back("Добавить обход каталога","Введите домен и путь к RSS, Atom или HTML","Для источника, разрешающего автоматический сбор");
    out.emplace_back("Лента OpenTyrian","Добавить источник разработчика","После добавления нажмите крест на источнике");
    break;
 case Tab::Settings:
    out={{"Журнал и экспорт","10 последних запусков"},{"Проверить обновления","GitHub Releases  Канал "+data.channel,updateNotice},
    {"Скачать обновление",data.channel=="alpha"?"Подписанный выпуск или ручное сохранение Alpha":"Только с подписью Ed25519  Проверка SHA-256",
        data.channel=="alpha"?"После подтверждения магазин проверит кеш и сохранит PKG в /data/pkg":""},
    {"Автопроверка",data.autoCheck?"При запуске и каждый час":"Отключена","Проверять GitHub Releases, пока открыт магазин"},
    {"Автозагрузка",!data.autoDownload?"Отключена":!data.autoCheck?"На паузе. Включите автопроверку":
        data.channel=="alpha"&&data.alphaCache?"Подписанные выпуски и кеш Alpha":"Только подписанные выпуски",
        data.channel=="alpha"?"Alpha без подписи можно загрузить в кеш. Передача PKG вручную":"Только с подписью Ed25519"},
    {"Импорт с подписью","catalog-inbox.json + catalog-inbox.sig"},
    {"Импорт источников","sources-inbox.json"},{"Восстановить очередь","Проверить прерванные задания"},
    {"Обновить список","Локальная база"},{"Канал обновлений",data.channel},{"Закрыть магазин","Завершить работу"},{"Восстановить базу","Из store.db.bak","Текущая база будет сохранена отдельно"},
    {"Синхронизация каталога",holdSchedule?"Пауза до ручной синхронизации":data.prefs.syncMinutes?std::to_string(data.prefs.syncMinutes)+" мин":"Только вручную","Индекс и включённые источники, пока открыт магазин"},
    {"Скорость загрузки",speed(data.prefs.downloadKiB),"Для следующих загрузок из очереди"},
    {"Скорость отдачи P2P",speed(data.prefs.uploadKiB),"Только для доступного торрент-клиента"},
    {"Сброс параметров","Интервал, скорость и уровень журнала","Каталог, очередь и канал обновлений сохранятся"},
    {"Передать подписанное обновление в /data/pkg","Повторная проверка подписи и файла","Ручной PKG уже находится в /data/pkg"},
    {"Обновить список источников","Требуется публикация подписанного списка","Добавит отключённые проекты, не меняет ваши источники"}};
    break;
 case Tab::Diagnostics:
    out={{"Запустить все тесты","Без установки и изменения системных файлов","Результаты сохранятся в diagnostics.json","all"},
         {"Файлы GitHub Releases","Получить SHA256SUMS  89 байт","Проверить переходы и контрольную сумму Alpha 27. Без загрузки PKG","release_https"},
         {"Проверить загрузки","Очередь, индекс, сокеты, magnet и повтор","Десять проверок в одном отчёте. Без обращения к внешним пирам","download_checks"},
         {"Смена пиров","Выбор адреса и получение первого блока","Без сетевых подключений и записи файлов","peer_session"},
         {"Буфер торрента","128 частей, смена пира и проверка хеша","Без сетевых подключений и записи файлов","peer_buffers"},
         {"Автоповтор торрента","Таймер 10 с, пауза и отмена","Без внешних пиров и записи файлов раздачи","peer_retry"},
         {"Magnet и варианты раздач","Карточка, выбор и проверка метаданных","Без внешних пиров и записи файлов раздачи","magnet_metadata"},
         {"Простой и таймеры","Расписание и восстановление","Модель таймеров. Длительный простой проверяется отдельно","idle_policy"},
         {"Запуск загрузки из карточки","Тестовая очередь  2834 записи","Отдельная база, пауза и повторное чтение. Без сети","queue_launch"},
         {"Обновления GitHub","Таймер, выбор выпуска и подтверждение","Локальная проверка правил. Без скачивания PKG","preview_policy"},
         {"Сокеты P2P","UDP и TCP через SceNet","Проверка локального обмена UDP без подключения к пирам","p2p_sockets"},
         {"Размеры игр","Каталог и поиск","Проверка вариантов, единиц и сортировки без сети","catalog_sizes"},
         {"Каталог PS VR","Режимы шлема и карточки","Проверка разделов и фильтров без сети","catalog_vr"},
         {"Синхронизация индекса","Повтор и откат","Отдельная база в памяти. Без изменения каталога","index_sync"},
         {"Версия системы","","","firmware"},{"Графика","","","graphics"},{"Контроллер","","","pad"},
         {"Переподключение DS4","Порт, повторный вход и удержание кнопок","Проверка модели без отключения геймпада","pad_reconnect"},
         {"Файловая система","","","storage"},{"Права рабочих файлов","Результат применения 0777","","permissions"},
         {"Свободное место","Проверить хранилище PS4","При отказе системы откройте Настройки PS4 - Хранилище","space"},{"SQLite","","","sqlite"},
         {"Целостность каталога","","","catalog"},{"Поиск на русском","","","search"},{"Парсер описаний","","","parser"},
         {"Системная энтропия","","","entropy"},{"Сеть","","","network"},{"DNS GitHub","","","dns"},
         {"Ключ обновления","","","update_key"},{"HTTPS через SceHttp и SceSsl","Сверка файла текущей сборки","","https"},
         {"GitHub REST API","Статус репозитория и лимит запросов","","github"},
         {"Получение и разбор .torrent","OpenJazz  802 байта","Только файл .torrent. Без подключения к пирам","torrent"},
         {"Целостность набора CA","Сверка SHA-256 файла из пакета","","ca_bundle"},
         {"Журнал и экспорт","Последние 10 запусков","","logs"}};
    for(auto& r:report)out.emplace_back(r.name,statusRu(r.status)+"  "+(r.backend=="NATIVE"?"Системный":r.backend=="FALLBACK"?"Альтернатива":"Недоступно"),r.detail+"  Код "+std::to_string(r.code),"result");
    break;
 }
 return out;
}
void UiModel::replace(Snapshot next){
    data=std::move(next);auto count=rows().size();selected=count?std::min(selected,count-1):0;
}
bool UiModel::apply(ViewChanges changes){
    if(changes.catalog){
        data=std::move(*changes.catalog);
        return true;
    }
    if(changes.jobs)data.jobs=std::move(*changes.jobs);
    if(changes.sources)data.sources=std::move(*changes.sources);
    if(changes.prefs)data.prefs=*changes.prefs;
    if(changes.channel){data.channel=std::move(*changes.channel);updateNotice.clear();}
    if(changes.autoCheck)data.autoCheck=*changes.autoCheck;
    if(changes.autoDownload)data.autoDownload=*changes.autoDownload;
    if(changes.alphaCache)data.alphaCache=*changes.alphaCache;
    if(changes.channel||changes.autoCheck||changes.autoDownload||changes.alphaCache)nextUpdate.reset();
    return (changes.jobs&&(tab==Tab::Queue||tab==Tab::Home))||
           (changes.sources&&(tab==Tab::Sources||tab==Tab::Home))||
           ((changes.prefs||changes.channel||changes.autoCheck||changes.autoDownload||changes.alphaCache)&&
            (tab==Tab::Settings||logs));
}
uint32_t UiModel::apiWait(uint32_t now)const{
    const auto elapsed=uint32_t(now-limitedAt)/1000;
    return elapsed>=waitSeconds?0:waitSeconds-elapsed;
}
bool UiModel::updateCooldown(uint32_t now){
    if(!waitSeconds)return false;
    const auto remaining=apiWait(now);
    if(!remaining){waitSeconds=0;blockedStage.clear();}
    if(busy||status!=waitLabel||lastWait==remaining)return false;
    lastWait=remaining;
    waitLabel=remaining?"Лимит GitHub. Повтор через "+std::to_string(remaining)+" с":
                        "Можно снова проверить обновления";
    status=waitLabel;
    return true;
}
bool UiModel::reuseUpdateCheck(const Command& args,uint32_t now){
    const auto& cmd=args.at(0);
    checkingCache=cmd=="update-stage";
    // Let a manual download try the locally verified manifest once. Even
    // during a quota pause a cached release may still be staged over HTTPS.
    if(apiWait(now)&&(cmd=="update-check"||cmd=="update-auto-stage"||cmd.rfind("preview-",0)==0||
                      (checkingCache&&blockedStage==data.channel))){
        lastWait=0;status=waitLabel;updateCooldown(now);
        return true;
    }
    // Only reuse a negative result for a quick follow-up press. Explicit checks
    // always use GitHub. Never cache a package authorization or a failure.
    if(cmd=="update-stage"&&!checkedChannel.empty()&&checkedChannel==data.channel&&now-checkedAt<60000u){
        status=checkedMessage;
        if(status.find("PKG не скачан")==std::string::npos)status+=". PKG не скачан";
        return true;
    }
    if(cmd=="update-check"||cmd=="update-stage"||cmd=="update-auto-stage"||cmd=="update-channel")
        checkedChannel.clear();
    return false;
}
void UiModel::finish(Result r,uint32_t now){
    if(automaticRequest){
        automaticRequest=false;
        // Wait for the worker to finish before starting a new interval. On
        // throttling apiWait() will hold the next attempt until GitHub allows it.
        nextUpdate=now+(r.ok?3600000u:r.apiWaitSeconds?1000u:300000u);
    }
    if(r.ok&&r.noUpdate){checkedChannel=data.channel;checkedMessage=r.message;checkedAt=now;}
    busy=false;downloading=false;
    if(r.apiWaitSeconds){
        limitedAt=now;waitSeconds=r.apiWaitSeconds;lastWait=0;
        blockedStage=checkingCache?data.channel:"";
        status=waitLabel;updateCooldown(now);
        return;
    }
    if(r.message=="Completed")r.message="Готово";
    if(r.ok&&r.preview){
        if(tab==Tab::Settings&&selected==2&&!logs&&!menu)preview=std::move(r.preview);
        else r.message="Для подтверждения вернитесь к пункту Скачать обновление";
    }
    status=(r.ok?"":"Ошибка  ")+r.message;
}
void UiModel::open(Tab next){
    menu.reset();
    focus[static_cast<size_t>(tab)]=selected;
    tab=next;selected=focus[static_cast<size_t>(tab)];
    card.reset();exportId.clear();keyboard=logs=filters=false;
    if(selected>=rows().size())selected=0;
}
S UiModel::letter(size_t i)const{
    static const S ru="АБВГДЕЁЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ";
    static const S en="ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if(i==48)return "Пробел";
    if(i==49)return "Готово";
    if(i>=38)return std::to_string(i-38);
    if(!latin&&i<33)return ru.substr(i*2,2);
    if(latin&&i<26)return editingCrawl?std::string(1,"abcdefghijklmnopqrstuvwxyz"[i]):en.substr(i,1);
    if(editingCrawl&&i>=26&&i<=32)return std::string(1,"?=&%+~:"[i-26]);
    return i==33?"-":i==34?".":i==35?"/":i==36?"_":" ";
}
std::optional<Command> UiModel::scheduledUpdate(uint32_t now){
    if(!data.autoCheck||firmware.empty()||busy||automaticRequest||exit||menu||keyboard||
       card||preview||filters||logs||confirmRestore||!removeSource.empty()||!exportId.empty()||
       (nextUpdate&&static_cast<int32_t>(now-*nextUpdate)<0)||apiWait(now))return {};
    automaticRequest=true;
    return Command{data.autoDownload?"update-auto-stage":"update-check",firmware};
}
std::optional<Command> UiModel::scheduled(uint32_t now){
    if(data.prefs.syncMinutes!=interval){
        interval=data.prefs.syncMinutes;
        due=now+interval*60000u;
        syncCursor=0;
    }
    if(holdSchedule||!interval||busy||menu||keyboard||card||preview||filters||logs||confirmRestore||exit||
       !removeSource.empty()||!exportId.empty()||static_cast<int32_t>(now-due)<0)return {};
    // One operation per turn. Leave the UI available between sources and
    // never start a second worker during an existing transfer.
    Command result;
    if(!syncCursor)result={"catalog-auto",data.projectDigest};
    else if(syncCursor<=data.sources.size()&&data.sources[syncCursor-1].enabled)result={"source-sync",data.sources[syncCursor-1].name};
    ++syncCursor;
    while(syncCursor<=data.sources.size()&&!data.sources[syncCursor-1].enabled)++syncCursor;
    if(syncCursor>data.sources.size())syncCursor=0;
    due=now+(syncCursor?60000u:interval*60000u);
    if(result.empty())return {};
    return result;
}
void UiModel::changeFilter(){
    if(selected==0)filter=(filter+1)%7;
    if(selected==1||selected==2){
        std::set<S> options;
        auto& current=selected==1?region:source;
        if(selected==2&&!data.games.empty())options.insert("Пакеты");
        for(const auto& x:data.discovered){
            auto& field=selected==1?x.region:x.source;
            if(!field.empty())options.insert(field);
        }
        auto next=options.upper_bound(current);
        current=next==options.end()?S():*next;
    }
    if(selected==3)compatible=!compatible;
    if(selected==4)packagesOnly=!packagesOnly;
    if(selected==5)sort=(sort+1)%4;
    if(selected==6){filter=sort=0;region.clear();source.clear();packagesOnly=compatible=false;}
}
std::optional<Command> UiModel::input(Input k,const std::vector<Row>* visible){
 if(preview){
    if(k==Input::Back){preview.reset();status="Загрузка не начата";}
    else if(k==Input::Secondary&&!busy){
        Command action{preview->copy?"preview-save-copy":"preview-save",firmware,preview->identity()};
        preview.reset();
        return action;
    }
    return {};
 }
 if(menu){
    auto& cursor=*menu;
    if(k==Input::Up||k==Input::Previous)cursor=(cursor+sections.size()-1)%sections.size();
    if(k==Input::Down||k==Input::Next)cursor=(cursor+1)%sections.size();
    if(k==Input::Back)menu.reset();
    else if(k==Input::Options)open(Tab::Settings);
    else if(k==Input::Confirm||k==Input::Right)open(static_cast<Tab>(cursor));
    return {};
 }
 if(k==Input::Left&&!card&&!keyboard&&!filters&&!logs&&!confirmRestore&&removeSource.empty()&&exportId.empty()){
    menu=static_cast<size_t>(tab);return {};
 }
 if(k==Input::Previous)k=Input::Left;
 if(k==Input::Next)k=Input::Right;
 if(filters){
    if(k==Input::Up&&selected) --selected;
    if(k==Input::Down&&selected<7) ++selected;
    if(k==Input::Back||k==Input::Refresh||(k==Input::Confirm&&selected==7)){
        filters=false;selected=rows().size()>1?1:0;
    }else if(k==Input::Confirm)changeFilter();
    return {};
 }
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
    if(k==Input::Back){status=exportId=="@update"?"Экспорт отменён":"Удаление отменено";exportId.clear();}
    if(k==Input::Confirm&&!busy){
        auto id=exportId;exportId.clear();
        if(id=="@update")return Command{"update-export",firmware};
        if(tab==Tab::Queue&&selected<data.jobs.size()&&data.jobs[selected].id==id)
            return Command{"pkg-delete",id,data.jobs[selected].inPkg?"pkg":"legacy"};
        status="Выберите пакет повторно";
    }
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
            bool crawl=editingCrawl;editingCrawl=false;
            if(k!=Input::Back&&!value.empty()){
                if(crawl)return Command{"crawl-source",value.rfind("https://",0)==0?value:"https://"+value};
                if(value.rfind("https://github.com/",0)==0)value.erase(0,19);
                return Command{"github-source",value};
            }
            return {};
        }
        selected=rows().size()>1?1:0;}
    else if(k==Input::Confirm&&value.size()<100)value+=key==48?" ":letter(key);
    return {};
 }
 if(card){
    if(k==Input::Back){card.reset();return {};}
    if((k==Input::Up||k==Input::PageUp)&&card->page)--card->page;
    if((k==Input::Down||k==Input::PageDown)&&card->page+1<card->pages())++card->page;
    if(!card->choices.empty()&&(k==Input::Left||k==Input::Right)){
        auto n=card->choices.size();
        card->choice=(card->choice+(k==Input::Right?1:n-1))%n;
        card->digest=card->choices[card->choice].digest;
        return {};
    }
    if(busy&&downloading&&(k==Input::Confirm||(k==Input::Refresh&&card->directPkg()))){
        if(auto job=cardJob()){open(Tab::Queue);selected=*job;return {};}
        if(waiting.size()>=maxWaiting){status="Очередь заполнена";return {};}
        Waiting w;
        if(!card->id.empty()&&(!card->hasTorrent()||card->directPkg()||card->choices.empty())){
            w.id=card->id;
            if(card->hasTorrent()&&(!card->directPkg()||k==Input::Refresh))w.digest=card->digest;
        }else if(!card->choices.empty()){
            const auto& choice=card->choices[card->choice];
            w.digest=choice.digest;w.url=choice.url;
        }else {status="Нет ссылки для загрузки";return {};}
        if(!validWaitingKey(w.key())){status="Слишком длинная ссылка";return {};}
        w.title=card->title;
        waiting.push_back(std::move(w));waitingChanged=true;
        open(Tab::Queue);selected=queueSize()-1;
        return {};
    }
    if(!busy&&card->hasTorrent()&&k==Input::Secondary){
        if(!card->choices.empty())return Command{"torrent-file",card->digest,card->choices[card->choice].url};
        return Command{"torrent-file",card->digest};
    }
    if(!busy&&(k==Input::Confirm||(k==Input::Refresh&&card->directPkg()))){
        if(card->hasTorrent()){
            if(auto job=cardJob()){open(Tab::Queue);selected=*job;return {};}
            if(card->directPkg()&&k==Input::Confirm){
                if(firmware.empty()){status="Версия прошивки неизвестна";return {};}
                return Command{"enqueue",card->id,firmware};
            }
            if(!card->id.empty()&&(card->choices.empty()||card->choices[card->choice].url==card->primaryUrl))return Command{"torrent-pkg",card->digest,card->id,firmware};
            if(!card->choices.empty())return Command{"torrent-pkg",card->digest,card->choices[card->choice].url};
            return Command{"torrent-pkg",card->digest};
        }
        if(card->id.empty()){status="У карточки нет ссылки для загрузки";return {};}
        if(auto job=cardJob()){open(Tab::Queue);selected=*job;return {};}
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
 auto owned=visible?std::vector<Row>{}:rows();
 const auto& list=visible?*visible:owned;
 if(k==Input::Up||k==Input::PageUp){auto jump=k==Input::Up?1u:7u;selected=selected>jump?selected-jump:0;return {};}
 if(k==Input::Down||k==Input::PageDown){if(!list.empty())selected=std::min(list.size()-1,selected+(k==Input::Down?1u:7u));return {};}
 if(selected>=list.size())return {};
 if(tab==Tab::Queue&&selected>=data.jobs.size()){
    const auto i=selected-data.jobs.size();
    if(i>=waiting.size())return {};
    if(k==Input::Secondary&&(!busy||downloading)){
        waiting.erase(waiting.begin()+i);waitingChanged=true;
        if(selected&&selected==queueSize())--selected;
    }else if(k==Input::Confirm&&!busy)return waiting[i].command(firmware);
    return {};
 }
 if(busy){
    if(k==Input::Confirm&&tab==Tab::Search&&!selected){
        keyboard=true;key=0;return {};
    }
    if(k==Input::Confirm&&(tab==Tab::Games||tab==Tab::VR||tab==Tab::Utilities||(tab==Tab::Search&&selected))
       &&list[selected].title!="Записей нет")card.emplace(list[selected]);
    return {};
 }
 if(logs){
    if(k==Input::Confirm&&selected==1)return Command{"export"};
    if(k==Input::Confirm&&selected==2)open(Tab::Diagnostics);
    if(k==Input::Confirm&&selected==3)return Command{"settings","log_level"};
    return {};
 }
 if(k==Input::Refresh&&tab==Tab::Search){filters=true;selected=0;return {};}
 if(k==Input::Refresh&&tab==Tab::VR){
    vrFilter=(vrFilter+1)%3;selected=0;
    status=packagesOnly?"Только с загрузкой":"Все карточки выбранного режима";
    return {};
 }
 if(k==Input::Refresh&&tab==Tab::Queue&&selected<data.jobs.size()&&data.jobs[selected].state=="verified")
    return Command{"remove",data.jobs[selected].id};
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
        else if(row.title!="Записей нет")card.emplace(row);
    }
 }
 if(tab==Tab::Queue){
    auto& j=data.jobs[selected];
    if(k==Input::Confirm&&(j.state=="queued"||j.state=="failed"||j.state=="paused"))return Command{"fetch",j.id};
    if(j.state=="verified"){
        if(k==Input::Confirm){
            if(!j.inPkg)return Command{"recover"};
            status="/data/pkg/"+j.id+".pkg";
        }
        if(k==Input::Secondary){
            exportId=j.id;
            status=S("Удалить PKG из ")+(j.inPkg?"/data/pkg":"старой папки")+"?  "+j.title;
        }
        return {};
    }
    if(k==Input::Secondary)return Command{"remove",j.id};
 }
 if(tab==Tab::Sources){
    if(!selected){if(k==Input::Confirm)return Command{"catalog-sync"};return {};}
    if(selected==data.sources.size()+3){
        if(k==Input::Confirm)return Command{"crawl-source","https://github.com/NichlasEk/OpenTyrian_PS4/releases.atom"};
        return {};
    }
    if(selected>data.sources.size()){
        if(k==Input::Confirm){keyboard=editingRepo=latin=true;editingCrawl=selected==data.sources.size()+2;key=0;repository.clear();}
        return {};
    }
    auto& x=data.sources[selected-1];
    if(k==Input::Confirm&&x.enabled)return Command{"source-sync",x.name};
    if(k==Input::Secondary)return Command{"source-enable",x.name,x.enabled?"0":"1"};
 }
 if(tab==Tab::Settings&&selected==2&&data.channel=="alpha"&&k==Input::Secondary)
    return Command{"preview-copy",firmware};
 if(tab==Tab::Settings&&selected==4&&data.channel=="alpha"&&k==Input::Secondary)
    return Command{"update-alpha-cache"};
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
    case 12:return Command{"settings","sync_minutes"};
    case 13:return Command{"settings","download_kib"};
    case 14:return Command{"settings","upload_kib"};
    case 15:return Command{"settings","defaults"};
    case 17:return Command{"source-config"};
    case 16:exportId="@update";status="Проверить и передать обновление в /data/pkg?";break;
    case 11:confirmRestore=true;status="Вернуть прошлое состояние базы? Текущий файл будет сохранён";break;
 }
 if(tab==Tab::Diagnostics&&k==Input::Confirm){
    if(row.id=="logs"){logs=true;selected=0;}
    else if(row.id!="result")return Command{"diagnostics",row.id};
 }
 return {};
}
S UiModel::actions()const{
 if(preview)return "Квадрат - сохранить PKG    Круг - отменить";
 if(menu)return "Вверх/вниз - раздел   Крест - открыть   Круг - отмена";
 if(filters)return "Крест - изменить   Круг - к результатам";
 if(confirmRestore)return "Квадрат - восстановить базу   Круг - отменить";
 if(!removeSource.empty())return "Крест - удалить источник   Круг - отменить";
 if(!exportId.empty())return exportId=="@update"?"Крест - подтвердить экспорт   Круг - отменить":
        "Крест - удалить файл PKG   Круг - отменить";
 if(systemKeyboard)return "Ввод текста на системной клавиатуре PS4";
 if(keyboard)return "Крест - ввод   Квадрат - стереть   Треугольник - язык   Options - готово";
 if(card){
    if(downloading&&!cardJob()&&(card->hasTorrent()||!card->id.empty()))
        return "Крест - добавить в очередь   Круг - назад";
    if(card->directPkg()&&!cardJob())return "Крест - PKG по HTTPS   Квадрат - сохранить .torrent   Треугольник - через .torrent";
    S action=cardJob()?"Крест - к загрузке":card->magnet()?"Крест - PKG   Квадрат - собрать .torrent":
        card->hasTorrent()?"Крест - PKG   Квадрат - сохранить .torrent":card->id.empty()?"Только описание":"Крест - скачать";
    if(card->choices.size()>1)action+="   L1/R1 - вариант";
    if(card->pages()>1)action+="   Вверх/вниз - страницы";
    return action+"   Круг - назад";
 }
 if(tab==Tab::Queue&&selected>=data.jobs.size()&&selected<queueSize())
    return downloading?"Квадрат - убрать из очереди   Круг - назад":"Крест - начать   Квадрат - убрать из очереди";
 if(busy&&(tab==Tab::Games||tab==Tab::VR||tab==Tab::Utilities||tab==Tab::Search))
    return "Крест - открыть   L2/R2 - страницы   Удержание - быстрее";
 if(busy)return "Влево - меню   L1/R1 - сменить раздел";
 if(logs)return "Крест - выбрать   Круг - назад";
 if(tab==Tab::Settings&&selected==2&&data.channel=="alpha")
    return "Крест - новая версия   Квадрат - копия текущей Alpha   Круг - назад";
 if(tab==Tab::Settings&&selected==4&&data.channel=="alpha")
    return data.alphaCache?"Крест - отключить   Квадрат - только подписанные":"Крест - вкл/выкл   Квадрат - включить кеш Alpha без подписи";
 switch(tab){
 case Tab::Search:return "Крест - открыть   Треугольник - фильтры   Квадрат - с пакетом   L2/R2 - страницы";
 case Tab::VR:return "Крест - открыть   Треугольник - шлем   Квадрат - фильтр загрузок   L2/R2 - страницы";
 case Tab::Games:case Tab::Utilities:return "Крест - открыть   Квадрат - фильтр загрузок   L2/R2 - страницы";
 case Tab::Queue:
    if(selected<data.jobs.size()){
        const auto& job=data.jobs[selected];
        if(job.state=="paused")return "Крест - продолжить   Квадрат - удалить частичную загрузку";
        if(job.state=="verified")return S(job.inPkg?"Крест - путь":"Крест - перенос")+
            "   Квадрат - удалить PKG   Треугольник - убрать строку";
    }
    return "Крест - загрузить   Квадрат - убрать из очереди";
 case Tab::Sources:return selected&&selected<=data.sources.size()?"Крест - обновить   Квадрат - вкл/выкл   Options - первым   Сенсор - удалить":"Крест - выбрать   Треугольник - обновить пользовательские источники";
 default:return "Крест - выбрать   Круг - назад   Влево - меню   L1/R1 - разделы   Options - настройки";
 }
}
}
