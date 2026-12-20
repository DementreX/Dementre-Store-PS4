// Optional libtorrent 2.x adapter. Not available on Orbis until the socket ABI is verified.
#include "torrent.hpp"
#include "platform.hpp"
#include <libtorrent/session.hpp>
#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/torrent_flags.hpp>
#include <libtorrent/settings_pack.hpp>
#include <algorithm>
#include <thread>
#include <chrono>
#include <limits>
#include <stdexcept>

namespace dementre {
namespace lt=libtorrent;
namespace fs=std::filesystem;
using namespace std::chrono_literals;
namespace {
void requireSingle(const lt::torrent_info& info,int64_t size){
    if(info.num_files()!=1||info.files().file_size(lt::file_index_t{0})!=size||
       (info.files().file_flags(lt::file_index_t{0})&lt::file_storage::flag_symlink))
        throw std::runtime_error("Ожидается один PKG заданного размера");
}
int rate(uint64_t bytes){return static_cast<int>(std::min<uint64_t>(bytes,std::numeric_limits<int>::max()));}
void safePartial(const fs::path& p,int64_t size){
    auto status=fs::symlink_status(p);
    if(status.type()==fs::file_type::not_found)return;
    if(!fs::is_regular_file(status)||fs::hard_link_count(p)!=1||fs::file_size(p)>static_cast<uint64_t>(size))
        throw std::runtime_error("Недопустимый файл P2P");
}
}
DownloadResult torrent_download(const std::string& uri,bool magnet,const fs::path& target,
                                int64_t size,Transfer& progress,unsigned short loopbackPort){
    if(size<4||platform::storage::exists(target))throw std::runtime_error("Недопустимый путь P2P");
    const auto work=fs::path(target.string()+".torrent-work");
    const auto payload=work/"payload.pkg";
    // Re-open only our controlled file. A new session re-hashes pieces from
    // disk. Never restore paths, peers or trust flags from serialized input.
    platform::storage::directory(work);
    for(const auto& item:fs::directory_iterator(work))
        if(item.path()!=payload)throw std::runtime_error("Неизвестный файл в каталоге P2P");
    safePartial(payload,size);
    progress.total=size;
    bool cancelled=false;
    {
        lt::settings_pack settings;
        settings.set_bool(lt::settings_pack::enable_dht,!loopbackPort);
        settings.set_bool(lt::settings_pack::enable_lsd,false);
        settings.set_bool(lt::settings_pack::enable_upnp,false);
        settings.set_bool(lt::settings_pack::enable_natpmp,false);
        settings.set_int(lt::settings_pack::connections_limit,32);
        settings.set_int(lt::settings_pack::download_rate_limit,rate(progress.limit));
        settings.set_int(lt::settings_pack::upload_rate_limit,rate(progress.uploadLimit));
        if(loopbackPort){
            settings.set_str(lt::settings_pack::listen_interfaces,"127.0.0.1:0");
            settings.set_str(lt::settings_pack::outgoing_interfaces,"127.0.0.1");
            settings.set_bool(lt::settings_pack::enable_outgoing_utp,false);
        }
        lt::error_code ec;
        lt::add_torrent_params p;
        if(magnet)p=lt::parse_magnet_uri(uri,ec);
        else {
            if(platform::storage::size(uri)>4*1024*1024)throw std::runtime_error("Слишком большой torrent");
            p.ti=std::make_shared<lt::torrent_info>(uri,ec);
        }
        if(ec)throw std::runtime_error(ec.message());
        if(p.ti)requireSingle(*p.ti,size);
        if(loopbackPort&&(!p.trackers.empty()||!p.url_seeds.empty()||!p.http_seeds.empty()||!p.peers.empty()||
           (p.ti&&(!p.ti->trackers().empty()||!p.ti->web_seeds().empty()))))
            throw std::runtime_error("Ожидается автономный тестовый файл");
        p.save_path=fs::absolute(work).string();
        p.renamed_files[lt::file_index_t{0}]="payload.pkg";
        p.flags &= ~(lt::torrent_flags::paused|lt::torrent_flags::auto_managed|lt::torrent_flags::seed_mode);
        p.flags |= lt::torrent_flags::upload_mode;
        lt::session ses(settings);
        auto h=ses.add_torrent(std::move(p),ec);
        if(ec)throw std::runtime_error(ec.message());
        if(loopbackPort)h.connect_peer({lt::make_address("127.0.0.1"),loopbackPort});
        auto last=std::chrono::steady_clock::now();
        int64_t previous=-1;
        bool metadata=false;
        for(;;){
            auto s=h.status();
            if(s.errc)throw std::runtime_error(s.errc.message());
            if(progress.cancel){cancelled=true;break;}
            if(progress.pause){h.pause();return DownloadResult::Paused;}
            progress.peers=s.num_peers;progress.speed=s.download_payload_rate;
            progress.upload=s.upload_payload_rate;
            if(!metadata&&s.has_metadata){
                auto info=h.torrent_file();
                if(!info)throw std::runtime_error("Нет метаданных");
                requireSingle(*info,size);
                h.unset_flags(lt::torrent_flags::upload_mode);
                metadata=true;
            }
            if(metadata){
                progress.bytes=s.total_wanted_done;
                if(s.is_seeding&&s.total_wanted_done==size)break;
                if(s.total_wanted_done>previous){previous=s.total_wanted_done;last=std::chrono::steady_clock::now();}
            }
            if(std::chrono::steady_clock::now()-last>(metadata?10min:2min))
                throw std::runtime_error("Нет ответа от пиров");
            std::this_thread::sleep_for(150ms);
        }
        h.pause();
    }
    safePartial(payload,size);
    if(cancelled){
        fs::remove(payload);fs::remove(work);
        return DownloadResult::Cancelled;
    }
    if(!fs::is_regular_file(payload)||fs::file_size(payload)!=static_cast<uint64_t>(size)||platform::storage::exists(target))
        throw std::runtime_error("Размер результата P2P не совпадает");
    fs::rename(payload,target);
    std::error_code ec;
    fs::remove(work,ec);
    return DownloadResult::Complete;
}
}
