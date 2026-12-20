#include "torrent.hpp"
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/settings_pack.hpp>
#include <fstream>
#include <iostream>
#include <chrono>
#include <thread>
#include <stdexcept>
using namespace std::chrono_literals;
namespace lt=libtorrent;
namespace fs=std::filesystem;
static void check(bool ok){if(!ok)throw std::runtime_error("torrent fixture failure");}
int main()try{
    auto root=fs::temp_directory_path()/("dementre-loopback-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(root));
    struct Cleanup{fs::path p;~Cleanup(){std::error_code ec;fs::remove_all(p,ec);}} cleanup{root};
    const auto metainfo=root/"fixture.torrent",target=root/"fixture.part";
    std::string bytes="own fixture";
    for(unsigned i=0;i<512*1024;++i)bytes.push_back(char((i*73+11)%253));
    {std::ofstream f(root/"fixture.bin",std::ios::binary);f.write(bytes.data(),bytes.size());}
    lt::file_storage files;
    files.add_file("fixture.bin",bytes.size());
    lt::create_torrent create(files,16384,lt::create_torrent::v1_only);
    lt::set_piece_hashes(create,root.string());
    {auto info=create.generate_buf();std::ofstream f(metainfo,std::ios::binary);f.write(info.data(),info.size());}
    lt::settings_pack settings;
    settings.set_str(lt::settings_pack::listen_interfaces,"127.0.0.1:0");
    settings.set_str(lt::settings_pack::outgoing_interfaces,"127.0.0.1");
    for(auto option:{lt::settings_pack::enable_dht,lt::settings_pack::enable_lsd,
                    lt::settings_pack::enable_upnp,lt::settings_pack::enable_natpmp})
        settings.set_bool(option,false);
    lt::session seed(settings);
    lt::add_torrent_params p;
    p.ti=std::make_shared<lt::torrent_info>(metainfo.string());
    p.save_path=root.string();
    p.flags &= ~(lt::torrent_flags::paused|lt::torrent_flags::auto_managed);
    auto h=seed.add_torrent(std::move(p));
    for(unsigned n=0;n<200&&(!h.status().is_seeding||!seed.listen_port());++n)std::this_thread::sleep_for(50ms);
    check(h.status().is_seeding&&seed.listen_port());
    auto port=seed.listen_port();
    dementre::Transfer t;
    t.pause=true;
    check(dementre::torrent_download(metainfo.string(),false,target,bytes.size(),t,port)==dementre::DownloadResult::Paused);
    check(!fs::exists(target));t.reset();
    for(bool magnet:{false,true}){
        auto uri=magnet?lt::make_magnet_uri(h):metainfo.string();
        check(dementre::torrent_download(uri,magnet,target,bytes.size(),t,port)==dementre::DownloadResult::Complete);
        std::ifstream input(target,std::ios::binary);
        std::string got((std::istreambuf_iterator<char>(input)),{});
        check(got==bytes&&t.bytes==bytes.size());
        fs::remove(target);t.reset();
    }
    t.cancel=true;
    check(dementre::torrent_download(metainfo.string(),false,target,bytes.size(),t,port)==dementre::DownloadResult::Cancelled);
    check(!fs::exists(target));
    std::cout<<"PASS: isolated libtorrent seed, pause, torrent, magnet, exact bytes and cancel\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
