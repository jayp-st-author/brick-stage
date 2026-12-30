// Headless Tour through the original menus. Never modify a cartridge or supplied save.
#include "geometry.h"
#include <cassert>
#include <memory>
#include <fstream>
#include <string>
static GameData g;
static bool stars;
unsigned readPad(){return ~g.keys&4095;}
namespace sound {bool drain();}
namespace video {
void display(GameData& game) {
    if (!game.swap)return;
    geometry().vertices.clear();
    geometry().draws.clear();
}
}
static auto readFile(const char* path,unsigned size) {
    auto p=std::make_unique<u8[]>(size);
    std::ifstream f(path,std::ios::binary);
    assert(f.read((char*)p.get(),size) && f.get()==EOF);
    return p;
}
static void step(int frames,int key=0) {
    const int buttons[]={32,64,1024,1,256,512};
    for(int i=0;i<frames;++i) {
        if(key==-1)g.keys=stars?buttons[i%4]:(i%17==0?buttons[(i/17)%6]:0);
        else g.keys=i<4?key:0;
        g.frame();
        sound::drain();
        assert(!g.failed);
        if(g.dirty && GameData::validSave(g.save))g.dirty=false;
    }
}
int main(int argc,char** argv) {
    if(argc>3 && !strcmp(argv[argc-1],"--stars")) { stars=true;--argc; }
    assert(argc==3 || argc==4);
    auto rom=readFile(argv[1],1<<28);
    auto other=readFile(argv[2],1<<28);
    SongLibrary library;
    assert(library.open(rom.get(),other.get()));
    g.songs=&library;
    auto previous=argc==4?readFile(argv[3],GameData::expandedSaveBytes):nullptr;
    if(previous) {
        assert(GameData::validSave(previous.get()));
        assert(g.restoreSongProgress(previous.get(),GameData::expandedSaveBytes));
    }
    g.init(rom.get(),previous.get());
    step(1100);step(250,2048);step(180,8);step(25,128);step(200,1);
    if(!previous) {
        // Skip tutorial, confirm name, start Tour, buy the van and enter Train Station.
        step(200,1);step(190,2048);step(120,8);step(160,8);step(90,1);
        step(110,1);step(20,64);step(140,1);step(130,1);step(100,2);
        step(120,1);step(130,1);step(24,128);step(24,128);step(150,1);
        assert(g.tourLabel==49 && g.tourLength==2);
        step(21,128);step(21,128);step(23,128);step(56,1);
        for(int i=0;i<6;i++)step(20,128);
        step(26,128);step(22,64);step(60,1);step(130,8);step(170,1);
        step(230,1);step(540,8);step(11200,-1);step(2000);
        assert(sound::monoBlocks==430140);
        step(500,1);step(640,1);step(330);step(10600,-1);step(3400);
        assert(sound::monoBlocks==430140+library.blocks[20]);
        step(320,1);step(230,1);
        if(!stars) {
            assert(fetch<u32>(g.save+0x80)==(g.usa?1521u:1560u));
            assert(fetch<u32>(g.save+0x194)>>4==(g.usa?950u:1250u));
        }
        for(unsigned i=0;i<25;++i)
            if(i!=3) assert(!fetch<u32>(g.save+0x188+i*4));
    } else {
        // Continue Tour from the returned cartridge with the original .extra data.
        step(180,1);
        assert(!memcmp(g.save,previous.get(),sizeof g.save));
    }
    if(stars) {
        assert((g.save[0x13a]&15)==7 && fetch<u32>(g.save+0x84)==700);
        assert(fetch<u32>(g.save+0x80)==2765 && fetch<u32>(g.save+0x194)>>4==66950);
        assert(g.save[0x118]==(previous?1:0));
        INFO("Train Station 7/10, 700 fans, So What 66950, Street Team %u",g.save[0x118]);
    }
    INFO("studs %u, imported %u played %u, history %x %x, frames %u",fetch<u32>(g.save+0x80),
        g.songProgress[20].score,g.songProgress[20].played,g.history[0][0],g.history[0][1],g.frames);
    assert(g.songProgress[20].score==(stars?61800u:g.usa?1080u:4470u) && g.songProgress[20].played==1);
    assert(g.history[0][0]==0xad9cb1e8 && g.history[0][1]==0x4e18536e && !g.history[0][2]);
    assert(GameData::validSave(g.save));
    u8 buffer[GameData::expandedSaveBytes];
    assert(g.copySave(buffer)==sizeof buffer);
    if(previous)assert(!memcmp(buffer,previous.get(),sizeof buffer));
    else {
        // This is a transient JNI packet, never a .sav.
        std::ofstream out("tour.packet",std::ios::binary);
        assert(out.write((const char*)buffer,sizeof buffer));
    }
}
