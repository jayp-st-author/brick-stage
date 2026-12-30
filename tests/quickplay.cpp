// Headless single-song test. The same generated pages, runtime, transforms and
// mixer run here. Leave actual rasterization and speaker timing to Android.
#include "geometry.h"
#include "songs.h"
#include "songs.folder.h"
#include <cstdlib>
#include <fstream>
#include <memory>
#include <cassert>

static GameData g;
static unsigned scenes,notes,active;
unsigned readPad() {return ~g.keys&4095;}
namespace video {
void display(GameData& game) {
    if(!game.swap)return;
    auto& list=geometry();
    if(!list.vertices.empty())++scenes;
    if(game.ports[0].read(0x64)>>31)++active;
    list.vertices.clear();
    list.draws.clear();
}
}
namespace sound { bool drain(); }

static bool checkSongSave(const GameData& game) {
    auto reopened=std::make_unique<GameData>();
    u8 saved[GameData::expandedSaveBytes], copied[GameData::expandedSaveBytes];
    const auto length=game.copySave(saved);
    if (length!=sizeof saved || !reopened->restoreSongProgress(saved,length)) return false;
    memcpy(reopened->save,saved,sizeof reopened->save);
    if (reopened->copySave(copied)!=length || memcmp(copied,saved,length)) return false;

    u8 legacy[GameData::cartridgeSaveBytes];
    memcpy(legacy,saved,sizeof legacy);
    constexpr u32 oldScore=(1450u<<4)|(3u<<1)|1u;
    const u32 oldPacked=fetch<u32>(legacy+0x190);
    store<u32>(legacy+0x10,fetch<u32>(legacy+0x10)+oldPacked-oldScore);
    store<u32>(legacy+0x190,oldScore);
    if (!reopened->restoreLegacySongProgress(legacy)) return false;
    const auto migrated=reopened->songProgress[2];
    return migrated.score==1450 && migrated.rating==3 && migrated.played==1 &&
           !memcmp(reopened->save,saved,sizeof legacy);
}

int main(int argc,char** argv) {
    if(argc<4 || argc>6)return 2;
    // songs.py reads the European reference tables for both regions.
    auto us=std::getenv("BRICK_TEST_USA");
    auto rom=folder::mapFile(us?us:argv[1]);
    if(rom.size()!=268435456)return 2;
    SongLibrary library;
    folder::File expansion,pack;
    if(argc>=5 && strcmp(argv[4],"-")) {
        expansion=folder::mapFile(argv[4]);
        if(expansion.size()!=268435456)return 2;
    }
    if(argc==6) {
        pack=folder::mapFile(argv[5]);
        if(!pack || pack.size()>0x50000000)return 2;
    }
    if (expansion || pack) {
        if (!library.open(rom.data(),expansion.data(),pack.data(),pack.size(),true)) {
            INFO("Could not open the combined library");
            return 2;
        }
        g.songs=&library;
    }
    int item=atoi(argv[2]),difficulty=atoi(argv[3]);
    assert(item>0 && item<int(32+library.count()) && difficulty>=0 && difficulty<=4);
    g.init(rom.data(),nullptr);
    extern u32 songTime(Task&,u32,bool);
    const auto clock=0x02000020u;
    const u32 now=g.main.get(clock,4);
    g.audioDelay=75;
    g.controlDelay=-20;
    assert(songTime(g.main,clock,false)==now-75 && songTime(g.main,clock,true)==now-55);
    g.audioDelay=g.controlDelay=0;
    auto step=[](int frames,int key=0) {
        for(int i=0;i<frames && !g.failed;i++) {
            g.keys=i<4?key:0;
            g.frame();
            if(sound::drain() && sound::monoBlocks>1000)++notes;
        }
    };
    step(1100);
    step(250,2048); // Y skips the intro
    step(120,8);
    step(230,1);
    step(150,1);    // Decline the tutorial on a blank save
    for(int i=0;i<item;i++)step(25,128);
    step(100,1);
    for(int i=0;i<difficulty;i++)step(40,128);
    step(270,1);
    step(500,8);
    // The blank-save Quickplay settings object in this revision stores a
    // zero-based difficulty immediately after the gig identifier.
    unsigned selected=g.main.get(g.dataAddress(0x2295418),4);
    const u32 hash=g.main.get(g.dataAddress(0x2295414),4);
    if (selected!=unsigned(difficulty)) {
        INFO("item %d requested %d selected %u",item,difficulty,selected);
        return 1;
    }
    for(int i=0;i<(g.songs?29000:19000) && !g.failed && (active<500 || (g.ports[0].read(0)&0x20000));i++) {
        int keys[]={32,64,1024,1,256,512};
        step(1,i%23==0?keys[(i/23)%6]:0);
        if(i==1200 && active<200)break;
    }
    step(600);
    INFO("item %d difficulty %d song %08x frames %d scenes %d active %d audible %d blocks %u panels %x %x failed %d",
        item,selected,hash,g.frames,scenes,active,notes,sound::monoBlocks,g.ports[0].read(0),g.ports[0].read(4096),g.failed);
    if (g.songs) {
        const unsigned song=library.songIndex(hash);
        if (song<library.blocks.size() && sound::monoBlocks!=library.blocks[song]) return 1;
        // This Quickplay run registers hits and exercises writing and reopening a shared save.
        if (song==20 && difficulty==0 && (!g.songProgress[song].score || !checkSongSave(g))) return 1;
        if (song>=SongLibrary::addedSongs && song<library.blocks.size() &&
            g.songProgressSaved && !checkSongSave(g)) return 1;
    }
    return g.failed || active<3000 || notes<3000 || scenes<3000 || sound::monoBlocks<100000 ||
           (g.ports[0].read(0)&0x20000);
}

