// Folder containing EU .nds, RB3 .zip and a pack, empty scratch, old BLRE save pair, US cartridge [, readable export].
#include "songs.folder.h"
#include "saves.h"
#include "geometry.h"
#include <cassert>
#include <thread>

namespace fs=std::filesystem;
unsigned readPad() {return 4095;}
namespace video {void display(GameData&) {}}
static GameData game;
static void finish() {
    while(folder::busy())std::this_thread::sleep_for(std::chrono::milliseconds(10));
    folder::stop();
}

int main(int argc,char** argv) {
    assert(argc==5 || argc==6);
    fs::path scratch=argv[2];
    assert(fs::is_empty(scratch));
    folder::Scan scan;
    scan.scan(argv[1]);
    assert(scan.lego && scan.pack && scan.archive && !scan.rb3);
    assert(scan.unpackGame(scratch) && fs::is_empty(scratch));
    auto rom=folder::mapFile(argv[4]);
    assert(rom && rom.data()[15]=='E' && scan.lego.data()[15]=='P');
    for(char only:{'E','P','\0'}) {
        folder::Scan both;
        both.only=only;
        both.add(scan.lego);
        both.add(rom);
        assert(both.lego.data()[15]==(only?only:'E'));
    }
    folder::Scan chosen;
    chosen.add(scan.lego,folder::Scan::Saved);
    chosen.add(rom);
    assert(chosen.lego.data()==rom.data());
    auto invalid=chosen;
    assert(invalid.unpackGame(scratch,[](auto& f){return f.data()[15]!='E';}));
    assert(invalid.lego.data()==scan.lego.data());
    chosen.add(scan.lego);
    assert(chosen.lego.data()==scan.lego.data());

    assert(!folder::upgrade(game,14,false,false));
    assert(folder::upgrade(game,14,true,false));
    assert(!folder::upgrade(game,2,true,false) && !folder::upgrade(game,14,true,true));
    game.songProgress[SongLibrary::addedSongs].score=1;
    assert(folder::upgrade(game,4,false,false));
    game.songProgress={};
    scan.prepare(scratch/"cancel",false);
    folder::stop();
    assert(!fs::exists(scratch/"cancel") || fs::is_empty(scratch/"cancel"));
    auto cache=scratch/"cache";
    fs::create_directory(cache);
    for(auto file:{"rb3.nds.importing","songs.bricksongs.importing","songs.rgb.importing"})
        std::ofstream(cache/file)<<"interrupted";
    scan.prepare(cache,false);
    finish();
    for(auto& file:fs::directory_iterator(cache))assert(file.path().extension()!=".importing");
    assert(folder::notice()=="25 songs added. Restart to play them.");
    assert(folder::status(1)=="Restart to play");
    assert(folder::status(4)=="None");
    scan.prepare(scratch/"cache",false);
    assert(scan.rb3 && !folder::busy());
    assert(folder::status(1,true).empty());
    auto before=SaveFiles::read(cache/"rb3.txt");
    auto changed=scan;
    changed.archive.length--;
    changed.prepare(cache,true);
    finish();
    assert(!folder::detail(1).empty() && SaveFiles::read(cache/"rb3.txt")==before);
    changed.archive=scan.archive;
    ++changed.archive.modified;
    changed.prepare(cache,false);
    finish();
    assert(folder::notice()=="25 songs added. Restart to play them." && SaveFiles::read(cache/"rb3.txt")!=before);
    folder::Scan offline;
    offline.prepare(cache,false);
    assert(offline.rb3 && !folder::busy());
    if(argc==6) {
        fs::copy_file(fs::u8path(scan.pack.name),cache/"songs.bricksongs");
        folder::Scan full;
        full.scan(argv[5]);
        full.prepare(cache,false);
        assert(full.pack && full.pack.data()[8]==47);
        finish();
        assert(folder::notice().find("songs added")!=std::string::npos);
        assert(folder::status(2,true)=="Restart to play" || folder::status(3,true)=="Restart to play");
        folder::Scan again;
        again.scan(argv[5]);
        again.prepare(cache,false);
        assert(again.pack && !folder::busy());
        ++again.exports.begin()->second.modified;
        again.prepare(cache,false);
        finish();
        assert(folder::notice().find("songs added")!=std::string::npos);
    }
    SongLibrary library;
    assert(library.open(scan.lego.data(),scan.rb3.data(),scan.pack.data(),scan.pack.size(),true));
    auto bad=std::vector<u8>(scan.pack.data(),scan.pack.data()+scan.pack.size());
    store<u32>(bad.data()+12,0xea3ba3a0);
    SongLibrary forged;
    assert(!forged.open(scan.lego.data(),nullptr,bad.data(),bad.size()));
    folder::Scan fallback;
    fallback.lego=scan.lego;
    fallback.rb3=scan.rb3;
    fallback.pack=scan.pack;
    fallback.pack.length--;
    assert(fallback.open(forged) && forged.count()==25 && !fallback.pack);
    assert(folder::notice().find("song pack")!=std::string::npos);
    auto text=SongLibrary::catalog(scan.lego.data(),&library);
    assert(std::count(text.begin(),text.end(),'\n')==97);
    fs::create_directory(scratch/"Games to import songs from");
    std::ofstream(scratch/"Games to import songs from"/"bad.zip",std::ios::binary)<<"PK\3\4damaged";
    folder::Scan automatic;
    automatic.scan(scratch,false);
    assert(automatic.error.find("damaged")!=std::string::npos);
    folder::Scan absent;
    absent.add(scan.lego);
    absent.add(scan.pack);
    absent.prepare(scratch/"empty",false);
    assert(!absent.rb3 && folder::missing(2).find("Rock Band 3")!=std::string::npos);
    std::ofstream(scratch/"bad.zip",std::ios::binary)<<"PK\3\4damaged";
    absent.add(folder::mapFile(scratch/"bad.zip"));
    absent.prepare(scratch/"empty",false);
    assert(folder::notice().find("damaged")!=std::string::npos);
    folder::Scan broken;
    broken.lego=folder::mapFile(scratch/"bad.zip");
    assert(!broken.unpackGame(scratch/"broken") && !broken.error.empty() && fs::is_empty(scratch/"broken"));

    SaveFiles old(argv[3],"BLRE"),copy(scratch,"BLRE");
    auto data=old.load(true);
    assert(rom && data.size()==game.expandedSaveBytes && game.restoreSongProgress(data.data(),data.size()));
    game.init(rom.data(),data.data());
    assert(game.copySave(data.data())==data.size());
    copy.persist(data);
    assert(SaveFiles::read(copy.base)==SaveFiles::read(old.base));
    assert(SaveFiles::read(copy.extra)==SaveFiles::read(old.extra));
    puts("97 songs, missing RB3, damaged ZIP, cancel and byte-identical BLRE save pair passed");
}
