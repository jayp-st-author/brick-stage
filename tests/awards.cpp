// Build as for delay.cpp with chart.cpp and awards.cpp. retro.h stands in for custom.cpp.
// awards ROM RB3 EMPTY_DIRECTORY [3 for original, 8 for imported, editor for synthetic results]
#include "awards.h"
#include "geometry.h"
#include "retro.h"
#include <cassert>
#include <fstream>
#include <memory>
#include <numeric>

static GameData g;
unsigned readPad() {return ~g.keys&4095;}
namespace video {
void display(GameData& game) {
    if(!game.swap)return;
    geometry().vertices.clear();
    geometry().draws.clear();
}
}
namespace sound {bool drain();}
static u32 player,clockAt;
extern u32 gameTime(Task&,u32,bool);
u32 songTime(Task& c,u32 clock,bool judge) {
    if(judge) {
        player=c.r[10]-(c.g->usa?4:0);
        clockAt=clock;
    }
    return gameTime(c,clock,judge);
}

static auto readRom(const char* path) {
    auto bytes=std::make_unique<u8[]>(1<<28);
    std::ifstream f(path,std::ios::binary);
    assert(f.read(reinterpret_cast<char*>(bytes.get()),1<<28) && f.get()==EOF);
    return bytes;
}

int main(int argc,char** argv) {
    assert(argc==5);
    auto rom=readRom(argv[1]),rb3=readRom(argv[2]);
    SongLibrary library;
    assert(library.open(rom.get(),rb3.get(),nullptr,0,true));
    g.songs=&library;
    g.init(rom.get(),nullptr);
    namespace fs=std::filesystem;
    fs::path dir=argv[3];
    assert(fs::create_directory(dir) || fs::is_empty(dir));
    auto path=dir/(g.usa?"BLRE.awards":"BLRP.awards");
    awards::load(path);
    auto earned=[](unsigned i){return awards::list().at(i).unlocked;};
    // Editor fixture adds one custom song after RB3 and marks slot zero edited.
    if(!strcmp(argv[4],"editor")) {
        char key[9];
        snprintf(key,sizeof key,"%08x",library.songHash(0));
        auto& original=custom::originals.at(key).song;
        auto changed=original;
        changed.id="123456789abcdef0";
        changed.title="Edited chart";
        assert(!changed.tracks[0].empty());
        changed.tracks[0].pop_back();
        chart::Song patch;
        assert(chart::changes(original,changed,patch));
        custom::installed.push_back(patch);
        custom::addSong();
        assert(library.open(rom.get(),rb3.get(),nullptr,0,true));
        assert(library.count()==26 && library.isEdited(0) && !library.isEdited(1));
        auto own=library.songHash(25),edited=library.songHash(0);
        assert(library.songIndex(own)==72);
        g.songProgress[0]={1,160000,1};
        g.songProgressSaved=true;
        awards::frame(g);
        assert(earned(0) && !earned(24) && !earned(25));
        awards::load(dir/"live.awards");
        g.songProgress[0]={};
        awards::frame(g);
        g.result={own,0,4,160000,5,{10,10,10,10},{},0,300};
        g.boosts=3;
        awards::frame(g);
        assert(earned(28) && earned(29));
        const auto tour=g.dataAddress(0x2295a40);
        g.tourLabel=49;
        g.tourLength=2;
        g.main.put(tour,2,4);
        g.main.put(tour+0x78,2,4);
        g.main.put(tour+20,0xea3ba3a0,4);
        g.main.put(tour+24,own,4);
        g.rememberSetlist();
        assert(g.importedGig && !g.mixedFinished);
        awards::frame(g);
        for(unsigned i=0;i<28;++i)assert(!earned(i));
        g.boosts=0;
        g.result={edited,0,1,160000,5};
        awards::frame(g);
        assert(earned(0) && !earned(1) && !earned(24) && !earned(25) && !earned(26));
        return 0;
    }
    auto tick=[](int key) {
        g.keys=key;
        g.frame();
        sound::drain();
        assert(!g.failed);
    };
    auto step=[&](int n,int key=0) {
        for(int i=0;i<n;++i) {
            tick(i<4?key:0);
            awards::frame(g);
        }
    };
    int item=atoi(argv[4]);
    assert(item==3 || item==8);
    step(1100);step(250,2048);step(120,8);step(230,1);step(150,1);
    for(int i=0;i<item;++i)step(25,128);
    step(100,1);step(40,128);step(270,1);step(500,8);
    auto word=[](u32 at){return g.main.get(at,4);};
    u32 track=~0u,next=0;
    int until[4]{};
    for(int i=0;i<19000 && !g.result.id;++i) {
        int buttons=0;
        if(player && word(player+0x238)<4) {
            if(track!=word(player+0x238)) {
                track=word(player+0x238);
                next=word(player+0x60+4*track);
            }
            u32 list=word(word(player+0x4c)+8+4*track);
            u32 size=g.main.get(list+2,2),notes=list+((size&15)|(g.main.get(list,-2)<<4));
            int now=word(clockAt);
            while(next<(size>>4)) {
                u32 note=notes+12*next;
                int due=word(note),length=word(note+4);
                unsigned lanes=g.main.get(note+10,1);
                for(int j=0;j<4;++j)if((lanes>>j&1) && now>=due-34)until[j]=0;
                if(now+8<due)break;
                ++next;
                if((g.main.get(note+8,2)&0x301) || lanes==15)continue;
                for(int j=0;j<4;++j)if(lanes>>j&1)until[j]=std::max(now+40,due+length+8);
            }
            constexpr int keys[]={32,64,1024,1};
            for(int j=0;j<4;++j)if(now<until[j])buttons|=keys[j];
        }
        tick(buttons);
        if(!g.result.id)awards::frame(g);
    }
    auto r=g.result;
    unsigned hits=std::accumulate(r.hits,r.hits+4,0u),misses=std::accumulate(r.misses,r.misses+4,0u);
    printf("%08x score %u stars %u hits %u misses %u streak %u boosts %u\n",
        r.id,r.score,r.stars,hits,misses,r.streak,g.boosts);
    assert(hits && r.score && r.difficulty==1 && r.id==word(g.dataAddress(0x2295414)));
    awards::frame(g);
    step(600);
    if(item==3) {
        for(auto& a:awards::list())assert(!a.unlocked);
        assert(!awards::takeNotice());
        return 0;
    }
    assert(earned(0) && earned(1)==(r.stars>=5) && earned(10)==!misses && earned(14)==(r.streak>=25));
    assert(!misses && earned(15) && earned(21) && !earned(22));
    assert(!awards::list()[6].available && awards::list()[5].progress=="1/25");
    assert(awards::takeNotice());
    while(awards::takeNotice()){}
    g.result=r;
    awards::frame(g);
    assert(!awards::takeNotice());
    u8 snapshot[1576],copy[1576];
    assert(g.copySave(snapshot)==1576);
    // SaveTest.java consumes the same transient JNI packet as tests/tour.cpp.
    assert(std::ofstream(dir/"awards.packet",std::ios::binary).write((char*)snapshot,sizeof snapshot));
    auto fresh=std::make_unique<GameData>();
    fresh->songs=&library;
    fresh->init(rom.get(),nullptr);
    awards::load(path);
    awards::frame(*fresh);
    assert(earned(0) && earned(10)==!misses && !awards::takeNotice());
    std::ofstream(path,std::ios::binary|std::ios::trunc)<<"bad";
    fresh->songs=nullptr;
    awards::load(path);
    awards::frame(*fresh);
    assert(fs::file_size(path.string()+".bad")==3 && !earned(0) && awards::takeNotice());
    fresh->songs=&library;
    assert(fresh->restoreSongProgress(snapshot,sizeof snapshot));
    awards::load(path);
    awards::frame(*fresh);
    assert(earned(0) && !earned(1) && !earned(10));
    assert(awards::list()[17].progress=="1/4" && !awards::takeNotice());
    // A mixed gig writes cartridge currency. Only the service view discounts it.
    auto fans=fresh->dataAddress(0x2295594);
    auto music=fresh->dataAddress(0x2174d68),tour=fresh->dataAddress(0x2295a40);
    auto totals=[&](u32 value) {
        fresh->main.put(fans,value,4);
        fresh->main.put(fans+4,value+500,4);
        fresh->main.put(fans+0x338,value+500,4);
        fresh->main.put(fans+0x33c,value,4);
        auto save=fresh->save;
        memcpy(save,snapshot,512);
        store(save+0x84,value);
        store(save+0x80,value+500);
        u32 sum=0;
        for(unsigned i=20;i<512;i+=4)sum+=fetch<u32>(save+i);
        store(save+16,~sum);
        assert(GameData::validSave(save));
    };
    auto start=[&] {
        fresh->tourLabel=49;
        fresh->tourLength=2;
        fresh->main.put(tour-4,2,4);
        fresh->main.put(tour,0,4);
        fresh->main.put(music,0x22b0000,4);
        awards::frame(*fresh);
    };
    auto finish=[&] {
        fresh->importedGig=fresh->mixedFinished=fresh->dirty=true;
        fresh->tourLabel=0;
        awards::frame(*fresh);
        totals(700);
        awards::frame(*fresh);
        fresh->dirty=false;
    };
    auto reload=[&](u32 value) {
        totals(value);
        awards::load(path);
        awards::frame(*fresh);
        assert(awards::paused()==fresh->retroPaused);
    };
    reload(50);
    reload(100);
    assert(!awards::paused() && !awards::takeNotice());
    start();
    fresh->main.put(tour,1,4);
    fresh->main.put(music,0,4);
    awards::frame(*fresh);
    awards::frame(*fresh);
    assert(!fresh->tourLabel);
    fresh->main.put(fans+0x440,50000,4);
    start();
    finish();
    assert(fresh->excluded.original(0x440/4,50000)==50000);
    // A kill after awards replacement can leave the pre-gig save on disk.
    auto interrupted=dir/"interrupted.awards";
    fs::copy_file(path,interrupted);
    totals(100);
    awards::load(interrupted);
    awards::frame(*fresh);
    assert(!awards::paused() && fresh->excluded.original(0,100)==100);
    reload(700);
    assert(earned(20) && !fresh->retroPaused && fresh->main.get(fans,4)==700 && fresh->excluded.original(0,800)==200);
    totals(800);
    fresh->dirty=true;
    awards::frame(*fresh);
    fresh->dirty=false;
    awards::frame(*fresh);
    reload(700);
    assert(!awards::paused() && fresh->excluded.original(0,800)==200);
    totals(100);
    start();
    finish();
    assert(fresh->excluded.original(0,800)==200);
    reload(250);
    assert(awards::paused() && fresh->excluded.original(0,250)==250);
    assert(awards::takeNotice()=="RetroAchievements paused. See Options > Port settings > RetroAchievements.");
    reload(250); // Back without an answer keeps the pause.
    assert(awards::paused());
    awards::resume(true);
    assert(!awards::paused() && !fresh->retroPaused);
    assert(fresh->excluded.original(0,250)==0 && fresh->excluded.original(1,750)==150);
    reload(250);
    assert(!awards::paused() && !awards::takeNotice());
    for(unsigned i:{0u,0x33cu/4})assert(fresh->excluded.original(i,251)==1);
    for(unsigned i:{1u,0x338u/4})assert(fresh->excluded.original(i,751)==151);
    reload(300);
    assert(awards::paused());
    awards::resume(false);
    assert(!awards::paused() && !fresh->retroPaused && fresh->excluded.original(0,300)==300);
    reload(300);
    assert(!awards::paused() && fresh->excluded.original(1,800)==800);
    reload(400);
    assert(!awards::paused() && !awards::takeNotice());
    assert(g.copySave(copy)==sizeof copy && !memcmp(snapshot,copy,sizeof copy));
}
