// Plays a Quickplay song like someone whose taps land late by a fixed amount, and prints what the game scored.
//   delay ROM ITEM DIFFICULTY AUDIO_MS CONTROL_MS LATE_MS
// Pauses once. With LATE_MS equal to the two settings the run must match one without any delay. See run.ps1.
// Build runtime.cpp with -DsongTime=gameTime so the test can see the judging player.
#include "geometry.h"
#include "songs.h"
#include "sync.h"
#include <chrono>
#include <cstdlib>
#include <memory>

static GameData g;
static unsigned active;
unsigned readPad() {return ~g.keys&4095;}
namespace video {
void display(GameData& game) {
    if(!game.swap)return;
    auto& list=geometry();
    if(game.ports[0].read(0x64)>>31)++active;
    list.vertices.clear();
    list.draws.clear();
}
}
namespace sound { bool drain(); }

extern u32 gameTime(Task&,u32,bool);
static u32 player,clockAt;
u32 songTime(Task& c,u32 clock,bool judge) {
    if(judge) {
        player=c.r[10]-(c.g->usa?4:0); // The US fields sit one word earlier.
        clockAt=clock;
    }
    return gameTime(c,clock,judge);
}

int main(int argc,char** argv) {
    if(argc!=7 && argc!=8)return 2;
    auto start=std::chrono::steady_clock::now();
    auto rom=std::make_unique<u8[]>(268435456);
    FILE* f=fopen(argv[1],"rb");
    if(!f || fread(rom.get(),1,268435456,f)!=268435456)return 2;
    fclose(f);
    const int item=atoi(argv[2]),difficulty=atoi(argv[3]),late=atoi(argv[6]);
    g.init(rom.get(),nullptr);
    g.audioDelay=atoi(argv[4]);
    g.controlDelay=atoi(argv[5]);
    auto step=[](int frames,int key=0) {
        for(int i=0;i<frames && !g.failed;i++) {
            g.keys=i<4?key:0;
            timing::frame(g);
            g.frame();
            sound::drain();
        }
    };
    // Same menu route as quickplay.cpp.
    step(1100);step(250,2048);step(120,8);step(230,1);step(150,1);
    for(int i=0;i<item;i++)step(25,128);
    step(100,1);
    for(int i=0;i<difficulty;i++)step(40,128);
    step(270,1);step(500,8);

    static constexpr int lanes[]={32,64,1024,1}; // Left, Up, X, A
    auto word=[](u32 a) {return g.main.get(a,4);};
    int until[4]={},score=0,hits=0,misses=0;
    bool held[4]={};
    u32 track=~0u,next=0;
    for(int i=0;i<19000 && !g.failed && (active<500 || (g.ports[0].read(0)&0x20000));i++) {
        g.keys=0;
        if(player && word(player+0x238)<4) {
            const int now=word(clockAt);
            if(track!=word(player+0x238)) {
                track=word(player+0x238);
                next=word(player+0x60+4*track);
            }
            // 12-byte notes: time, length, flags, lanes. The header packs their offset and count.
            const u32 list=word(word(player+0x4c)+8+4*track), size=g.main.get(list+2,2);
            const u32 notes=list+((size&15)|(g.main.get(list,-2)<<4));
            for(int l=0;l<4;l++)if(now>=until[l])held[l]=false;
            for(;next<size>>4;++next) {
                const u32 note=notes+12*next, flags=g.main.get(note+8,2), keys=g.main.get(note+10,1);
                const int due=word(note)+late, length=word(note+4);
                // Lift a lane one frame before it repeats, then press on the frame nearest the note.
                for(int l=0;l<4;l++)if((keys>>l&1) && now>=due-34)held[l]=false;
                if(now+8<due)break;
                if((flags&0x301) || !(keys&15) || keys==15)continue; // Already played, captured or freestyle.
                for(int l=0;l<4;l++)if(keys>>l&1) {
                    held[l]=true;
                    until[l]=std::max(now+40,length>0?due+length+8:0);
                }
            }
            for(int l=0;l<4;l++)if(held[l])g.keys|=lanes[l];
            const int points=word(player+0x23c);
            if(active>50 && points>=score && points<10000000) {
                score=points;
                hits=misses=0;
                for(int l=0;l<4;l++) {
                    hits+=word(player+0x150+4*l);
                    misses+=word(player+0x160+4*l);
                }
            }
        }
        // Pause for a second in the middle of the song. Start opens the menu on Resume.
        if(i>=4000 && i<4070)g.keys=i<4004?8:i>=4066?1:0;
        timing::frame(g);
        g.frame();
        sound::drain();
    }
    printf("%d %d %d\n",hits,misses,score);
    if(argc==8) {
        step(600);
        auto result=timing::lastSong();
        INFO("blocks %u %u helper %d hits median %d MAD %d, %.2f us/frame",
            sound::monoBlocks,sound::stereoBlocks,result.count,result.median,result.mad,
            std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()/g.frames);
        FILE* out=fopen(argv[7],"wb");
        if(!out || fwrite(g.save,1,sizeof g.save,out)!=sizeof g.save || fclose(out))return 2;
        if(!result.stable)return 1;
    }
    return g.failed || active<3000;
}
