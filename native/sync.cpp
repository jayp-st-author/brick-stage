#include "sync.h"
#include "geometry.h"
#include "sound.h"
#include <cmath>
#include <memory>

namespace timing {
static GameData* live;
static std::unique_ptr<GameData> practice,loop;
static State song,roundState;
static Result summary;
static Delays target,manual;
static int windowMs;
struct Clock {
    int time=0;
    u32 frame=0;
    int event=0;
    int lag=-1;
    bool pending=false;
};
static Clock normal,trial;
static Clock& clock() {return practice?trial:normal;}
static State& current() {return practice?roundState:song;}
const State& state() {return current();}
GameData* preview() {return practice.get();}
Result lastSong() {return summary;}
Delays values() {return target;}
std::string key(const std::string& output,const char* setting) {
    return output.empty()?setting:output+"."+setting;
}

static int median(std::vector<int>& v) {
    if(v.empty())return 0;
    auto mid=v.begin()+v.size()/2;
    std::nth_element(v.begin(),mid,v.end());
    if(v.size()%2)return *mid;
    return (*mid+*std::max_element(v.begin(),mid))/2;
}

Result result() {
    const auto& s=state();
    Result r;
    std::vector<int> errors,lags;
    for(auto& p:s.samples)if(p.hit && p.latency>=0)lags.push_back(p.latency);
    int typical=median(lags);
    for(auto& p:s.samples)if(p.hit)errors.push_back(p.error-(p.latency<0?typical:0));
    if(errors.empty())return r;
    auto deviations=errors;
    int center=median(errors);
    for(int& x:deviations)x=std::abs(x-center);
    r.mad=median(deviations);
    int cutoff=std::max(12,4*r.mad);
    errors.erase(std::remove_if(errors.begin(),errors.end(),[&](int x){
        return std::abs(x-center)>cutoff;
    }),errors.end());
    r.count=int(errors.size());
    // Normalize queue jitter at each press, then restore the typical output
    // lag once. A constant hardware delay must remain in the proposed setting.
    r.median=median(errors)+typical;
    r.confidence=std::min(100,r.count*100/24)*std::clamp(200-5*r.mad,0,100)/100;
    r.suggested=practice?manual:target;
    int& value=s.mode==Listen?r.suggested.audio:r.suggested.control;
    if(s.mode==Watch || s.mode==Listen)value=0;
    int proposal=value+r.median;
    r.stable=r.count>=24 && r.mad<=24 && std::abs(proposal)<=200;
    if(r.stable)value=proposal;
    return r;
}

static Delays bounded(Delays d) {
    return {std::clamp(d.audio,-200,200),std::clamp(d.control,-200,200)};
}
static void slew(GameData& g,Delays d) {
    g.audioDelay+=std::clamp(d.audio-g.audioDelay,-1,1);
    g.controlDelay+=std::clamp(d.control-g.controlDelay,-1,1);
}
void apply(Delays d) {
    target=bounded(d);
    summary={};
    song.samples.clear();
}
void frame(GameData& game) {
    if(live!=&game || !game.frames) {
        live=&game;
        target={game.audioDelay,game.controlDelay};
        song={}; normal={}; summary={};
    }
    if(normal.frame && !(game.ports[0].read(0)&0x20000)) {
        summary=result();
        song={}; normal={};
    }
    if(normal.frame)slew(game,target);
    else {
        game.audioDelay=target.audio;
        game.controlDelay=target.control;
    }
}

void poll(int elapsedMs) {
    auto& t=clock();
    auto* g=practice?practice.get():live;
    if(!g || !t.frame || g->frames-t.frame>4 || elapsedMs<0 || elapsedMs>250)return;
    // A pad can be polled on either half of a 30 Hz highway update.
    t.event=t.time+int(std::lround((g->frames-t.frame)*16.715))-elapsedMs;
    t.lag=current().mode==Watch?-1:sound::latencyMs();
    t.pending=true;
}

static void rewindRound() {
    *practice=*loop; // loop holds pointers into this same, fixed GameData allocation
    practice->audioDelay=manual.audio;
    practice->controlDelay=manual.control;
    sound::rewindPreview(roundState.mode==Watch);
    trial={};
    roundState.loading=false;
    roundState.time=0;
    roundState.samples.clear();
}

void start(Mode mode,Delays settings) {
    roundState={};
    roundState.mode=mode;
    manual=bounded(settings);
    // Centre the Easy judgement window over the expected delay range.
    if(mode==Watch)manual={0,80};
    if(mode==Listen)manual.audio=80;
    if(loop) {rewindRound();return;}
    if(!live) {roundState.failed=roundState.done=true;return;}
    if(!practice) {
        sound::beginPreview();
        video::beginPreview();
    }
    practice=std::make_unique<GameData>();
    practice->init(live->image,nullptr);
    roundState.loading=true;
    trial={};
}

void adjust(Delays settings) {
    manual=bounded(settings);
    roundState.samples.clear();
}

void advance(int held) {
    if(!practice || roundState.done)return;
    auto& g=*practice;
    if(roundState.loading) {
        // Blank cartridge, Quickplay row 3, Easy. No dependency on the
        // player's save, unlocks, deletions or extra song library.
        for(int i=0;i<8 && !g.failed;i++) {
            g.keys=0;
            static constexpr int route[][2]={{1100,2048},{1350,8},{1470,1},{1700,1},
                {1850,128},{1875,128},{1900,128},{1925,1},{2025,128},{2065,1},{2335,8}};
            for(auto& k:route)if(g.frames-k[0]<4)g.keys=k[1];
            g.frame();
            if(trial.frame && trial.time>=-300) {
                loop=std::make_unique<GameData>(g);
                sound::checkpoint();
                rewindRound();
                return;
            }
            if(g.frames>3100) {roundState.failed=roundState.done=true;return;}
        }
    } else {
        g.keys=held&(32|64|1024|1);
        slew(g,manual);
        g.frame();
        if(roundState.time>=40000 || g.frames-loop->frames>2500 ||
           (roundState.time>=33000 && roundState.mode!=Manual && result().stable)) {
            if(roundState.mode==Manual)rewindRound();
            else roundState.done=true;
        }
    }
    if(g.failed)roundState.failed=roundState.done=true;
}

void stop() {
    if(!practice)return;
    practice.reset();
    loop.reset();
    sound::endPreview();
    video::endPreview();
    roundState={};
}
}

// At this site r6 is the judge clock and r4 still points at the music object.
void syncSweep(Task& c) {
    using namespace timing;
    auto& t=timing::clock();
    int raw=s32(c.r[6])+c.g->audioDelay+c.g->controlDelay;
    if(!practice && t.frame && raw<t.time-1000) {
        summary=result();
        song={};
    }
    current().time=t.time=raw;
    t.frame=c.g->frames;
}

void syncWindow(Task& c) {timing::windowMs=int(c.r[5]);}

void syncPress(Task& c,u32 gem) {
    using namespace timing;
    auto& s=current();
    auto& t=timing::clock();
    int now=s32(c.get(c.r[13]+16,4));
    int lag=-1;
    if(t.pending) {
        t.pending=false;
        int at=t.event-c.g->audioDelay-c.g->controlDelay;
        if(std::abs(now-at)<=250) {now=at;lag=t.lag;}
    }
    const int track=c.get(c.r[13],4),keys=c.r[9]&15;
    if(!keys || track<0 || track>3 || windowMs<=0 || windowMs>500)return;
    // The matcher keeps its chart header at sp+124. On an unmatched
    // press only attribute a miss if there is a single plausible target.
    u32 list=c.get(c.r[13]+124,4), packed=c.get(list+2,2);
    int size=packed>>4;
    u32 notes=list+((packed&15)|(c.get(list,-2)<<4));
    int index=gem?int((gem-notes)/12):int(c.get(c.r[10]-(c.g->usa?4:0)+0x60+4*track,4));
    int best=windowMs+1,second=best,error=0;
    for(int i=std::max(0,index-2);i<size;i++) {
        u32 note=notes+12*i;
        int delta=now-s32(c.get(note,4));
        if(delta < -windowMs)break;
        int lanes=c.get(note+10,1)&15;
        if(!lanes || lanes==15 || (gem && lanes!=int(c.r[6])))continue;
        int distance=std::abs(delta);
        if(distance<best) {
            second=best;
            best=distance;
            error=delta;
        } else second=std::min(second,distance);
    }
    if(best>windowMs || (second<=windowMs && second-best<20))return;
    if(gem && error!=now-s32(c.get(gem,4)))return;
    // The guided round's provisional window is not a measured delay.
    if(s.mode==Watch)error+=manual.control;
    if(s.mode==Listen)error+=manual.audio;
    if(lag<0 && s.mode!=Watch)lag=sound::latencyMs();
    if(lag<0 || lag>500)lag=-1;
    s.samples.push_back({error-std::max(0,lag),track,keys,gem!=0,lag});
}
