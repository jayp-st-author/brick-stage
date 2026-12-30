// Link as for delay.cpp, including sync.cpp. sync ROM [display_ms audio_ms]
#include "geometry.h"
#include "sync.h"
#include "sound.h"
#include <cassert>
#include <memory>
#include <random>

static GameData game;
static u32 player,clockAt;
extern u32 gameTime(Task&,u32,bool);
u32 songTime(Task& c,u32 clock,bool judge) {
    if(judge) {
        player=c.r[10]-(c.g->usa?4:0);
        clockAt=clock;
    }
    return gameTime(c,clock,judge);
}
unsigned readPad() {return ~timing::preview()->keys&4095;}
namespace sound {bool drain();}
namespace video {
void display(GameData& g) {
    if(g.swap) {
        geometry().vertices.clear();
        geometry().draws.clear();
    }
}
}

static timing::Result play(timing::Mode mode,int delay,int control) {
    timing::start(mode,{0,control});
    auto& g=*timing::preview();
    auto word=[&](u32 a){return g.main.get(a,4);};
    std::mt19937 random(2026);
    std::normal_distribution<double> jitter(0,15);
    int due=0,keys=0,held=0,hold=0,track=-1,pressed=0,wrong=0;
    u32 next=0;
    static constexpr int lanes[]={32,64,1024,1};
    int previous=0;
    unsigned frame=0;
    for(int i=0;i<3300 && !timing::state().done;i++) {
        if(!timing::state().loading && player && int(word(player+0x238))>=0 && word(player+0x238)<4) {
            int raw=s32(word(clockAt));
            if(raw!=previous) {previous=raw;frame=g.frames-1;}
            int now=raw+int(std::lround((g.frames-frame)*16.715));
            if(track!=int(word(player+0x238))) {
                track=word(player+0x238);
                next=word(player+0x60+4*track);
            }
            const u32 list=word(word(player+0x4c)+8+4*track), size=g.main.get(list+2,2);
            const u32 notes=list+((size&15)|(g.main.get(list,-2)<<4));
            while(!due && next<size>>4) {
                const u32 note=notes+12*next++, flags=g.main.get(note+8,2), mask=g.main.get(note+10,1)&15;
                if((flags&0x301) || !mask || mask==15)continue;
                due=int(word(note))+delay+int(std::lround(jitter(random)));
                keys=0;
                for(int l=0;l<4;l++)if(mask>>l&1)keys|=lanes[l];
                if(random()%10==0) {
                    int correct=keys;
                    do keys=lanes[random()%4];while(keys&correct);
                    ++wrong;
                }
            }
            if(due && now>=due) {
                timing::poll(now-due);
                held=keys;
                hold=3;
                due=0;
                ++pressed;
            }
        }
        timing::advance(hold?held:0);
        if(hold)--hold;
        sound::drain();
    }
    auto r=timing::result();
    printf("%s injected %d, suggested %d %d, MAD %d, kept %d/%d, wrong %d, samples %zu, time %d\n",
        mode==timing::Watch?"Watch":"Listen",delay,r.suggested.control,r.suggested.audio,r.mad,r.count,pressed,
        wrong,timing::state().samples.size(),timing::state().time);
    fflush(stdout);
    assert(timing::state().done && !timing::state().failed && r.stable && wrong>0);
    return r;
}

int main(int argc,char** argv) {
    if(argc!=2 && argc!=4)return 2;
    auto rom=std::make_unique<u8[]>(268435456);
    FILE* f=fopen(argv[1],"rb");
    if(!f || fread(rom.get(),1,268435456,f)!=268435456)return 2;
    fclose(f);
    game.init(rom.get(),nullptr);
    game.songProgress[0].score=1234;
    auto scores=game.songProgress;
    u8 save[sizeof game.save];
    memcpy(save,game.save,sizeof save);
    timing::frame(game);
    // Pause mid-translation, with a queued matrix push and an unpresented draw.
    video::reset();
    video::geometry().draws.push_back({42});
    video::command(game,0x400,0x111c);
    video::command(game,0x400,4096);
    auto check=[&](int d,int a) {
        auto watch=play(timing::Watch,d,0);
        auto listen=play(timing::Listen,d+a,watch.suggested.control);
        assert(std::abs(watch.suggested.control-d)<=6 && std::abs(listen.suggested.audio-a)<=6);
        assert(!memcmp(save,game.save,sizeof save) && !memcmp(scores.data(),game.songProgress.data(),sizeof scores));
        assert(!game.dirty && !game.songProgressSaved && !game.audioDelay && !game.controlDelay);
    };
    if(argc==4)check(atoi(argv[2]),atoi(argv[3]));
    else if(game.usa)for(int d:{0,40,90,140})for(int a:{0,60,150})check(d,a);
    else {check(0,0);check(140,150);}
    timing::stop();
    assert(video::geometry().draws.size()==1 && video::geometry().draws[0].attr==42);
    video::command(game,0x400,8192);
    video::command(game,0x400,0);
    video::command(game,0x400,0x15);
    video::command(game,0x448,1);
    video::matrix(game);
    assert(game.ports[0].read(0x670)==4096 && game.ports[0].read(0x674)==8192);
    assert(!sound::monoBlocks && !sound::stereoBlocks);
}
