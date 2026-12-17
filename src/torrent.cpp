// Experimental desktop backend. Requires libtorrent 2.x; not tested on PS4.
#include <libtorrent/session.hpp>
#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/torrent_flags.hpp>
#include <libtorrent/settings_pack.hpp>
#include <filesystem>
#include <thread>
#include <chrono>
#include <stdexcept>
#include <string>
#include <cstdint>
namespace lt=libtorrent;
namespace fs=std::filesystem;
using namespace std::chrono_literals;
void torrent_download(const std::string& uri,bool magnet,const fs::path& target,int64_t size){
    const auto work=fs::path(target.string()+".torrent-work");
    if(fs::exists(work)) throw std::runtime_error("torrent staging exists; inspect and remove manually");
    fs::create_directory(work);
    struct Cleanup {fs::path p; ~Cleanup(){std::error_code e;fs::remove_all(p,e);}} cleanup{work};
    fs::path downloaded;
    {
        lt::settings_pack settings;
        settings.set_bool(lt::settings_pack::enable_dht,true);
        lt::session ses(settings);
        lt::error_code ec;
        lt::add_torrent_params p;
        if(magnet) p=lt::parse_magnet_uri(uri,ec);
        else p.ti=std::make_shared<lt::torrent_info>(uri,ec);
        if(ec) throw std::runtime_error(ec.message());
        p.save_path=fs::absolute(work).string();
        p.flags &= ~(lt::torrent_flags::paused|lt::torrent_flags::auto_managed);
        p.flags |= lt::torrent_flags::upload_mode; // only obtain metadata until checked
        auto h=ses.add_torrent(std::move(p),ec);
        if(ec) throw std::runtime_error(ec.message());
        auto deadline=std::chrono::steady_clock::now()+2min;
        while(!h.status().has_metadata){
            if(h.status().errc) throw std::runtime_error(h.status().errc.message());
            if(std::chrono::steady_clock::now()>deadline) throw std::runtime_error("torrent metadata timeout");
            std::this_thread::sleep_for(500ms);
        }
        auto ti=h.torrent_file();
        if(!ti || ti->num_files()!=1) throw std::runtime_error("only single-file PKG torrents supported in this prototype");
        auto i=lt::file_index_t{0};
        if(ti->files().file_size(i)!=size) throw std::runtime_error("torrent package size mismatch");
        // Force a controlled filename; do not use the torrent's original path.
        h.rename_file(i,"payload.pkg");
        downloaded=work/"payload.pkg";
        h.unset_flags(lt::torrent_flags::upload_mode);
        auto last=std::chrono::steady_clock::now();
        int64_t previous=-1;
        for(;;){
            auto s=h.status();
            if(s.errc) throw std::runtime_error(s.errc.message());
            if(s.is_seeding || s.is_finished) break;
            if(s.total_wanted_done>previous){previous=s.total_wanted_done;last=std::chrono::steady_clock::now();}
            if(std::chrono::steady_clock::now()-last>10min) throw std::runtime_error("torrent stalled");
            std::this_thread::sleep_for(1s);
        }
        h.pause();
    }
    if(!fs::is_regular_file(downloaded)||fs::is_symlink(downloaded)||fs::file_size(downloaded)!=static_cast<uint64_t>(size)) throw std::runtime_error("torrent output mismatch");
    fs::rename(downloaded,target);
}
