#include "sync.h"
#include "menu.h"
#include "host.h"
#include <memory>

namespace menu {
using timing::Delays;
using video::Picture;
using std::string;
using std::to_string;

static string route;
void syncOutput(const string& output) {
    route=output;
    auto load=[](const char* name) {
        return host::get(timing::key(route,name).c_str(),host::get(name,0));
    };
    timing::apply({load("audioMs"),load("controlMs")});
}
static void save(Delays d) {
    timing::apply(d);
    host::set(timing::key(route,"audioMs").c_str(),d.audio);
    host::set(timing::key(route,"controlMs").c_str(),d.control);
    notice("Sync saved");
}
static void offer(const string& question,Delays d) {
    confirm(question,[d,output=route]{
        if(output==route)save(d);
        else notice("Audio output changed. Try again.");
    });
}
static string ms(int n) {return to_string(n)+" ms";}
static string offset(int n) {
    return n?ms(std::abs(n))+(n>0?" late":" early"):"On time";
}
static string settings(Delays d) {
    return "Audio "+ms(d.audio)+" / Buttons "+ms(d.control);
}

static Picture highway;
static void capture(const Picture&,const Picture& bottom,int changed) {
    if((changed&2) && bottom.highway)highway.copy(bottom);
}

struct Session {
    Delays d=timing::values();
    bool audio=true;
    int held=0,remaining=0;
    string output=route;
    ~Session() {timing::stop();previewPanels(false);}

    void input(int pressed,int touch) {
        int y=touch>>8,x=touch&255;
        if((pressed&2) || (y>=169 && x<85) || route!=output) {back();return;}
        auto& s=timing::state();
        if(s.done) {
            auto result=timing::result();
            if(!result.stable || s.failed) {
                back();
                notice(s.failed?"Could not load the song":"No clear timing. Try again.");
            } else if(s.mode==timing::Watch) {
                d=result.suggested;
                timing::start(timing::Listen,d);
            } else {
                back();
                offer(settings(result.suggested)+"  Apply?",result.suggested);
            }
            return;
        }
        if(s.mode==timing::Manual) {
            if((pressed&8) || (y>=169 && x>170)) {save(d);back();return;}
            if(pressed&4)audio=!audio;
            int step=(pressed&256?1:0)-(pressed&512?1:0);
            if(y>=34 && y<88) {audio=y<61;step=x<128?-1:1;}
            if(step) {
                int& v=audio?d.audio:d.control;
                v=std::clamp(v+step,-200,200);
                timing::adjust(d);
            }
        }
        if(pressed&(32|64|1024|1)) {held=pressed;remaining=3;}
        // Route only the disposable game's rendering here, outside menu::paint.
        auto previous=compose;
        compose=capture;
        timing::advance(remaining?held:0);
        compose=previous;
        if(remaining)--remaining;
    }

    void draw(Picture& top,Picture& bottom) {
        auto& s=timing::state();
        auto line=[&](int y,const string& label) {
            text(top,26+(top.size.w-256)/2,y,204,label);
        };
        if(s.loading) {line(72,"Loading Easy...");return;}
        const bool listen=s.mode==timing::Listen;
        if(s.mode==timing::Manual) {
            line(33,string(audio?"> ":"  ")+"Audio  "+ms(d.audio));
            line(52,string(audio?"  ":"> ")+"Buttons  "+ms(d.control));
            line(71,"Select swaps. L/R adjust.");
        } else {
            line(38,listen?"2/2   Listen":"1/2   Watch");
            line(61,listen?"Follow the music.":"Play by eye. Sound off.");
        }
        auto r=timing::result();
        int last=s.samples.empty()?0:s.samples.back().error;
        if(!s.samples.empty())last+=std::max(0,s.samples.back().latency);
        line(91,s.samples.empty()?"Play the notes":"Last   "+offset(last));
        line(111,"Median   "+offset(r.median));
        line(132,to_string(r.count)+" hits   "+to_string(r.confidence)+"%");
        int w=top.size.w,mid=w/2;
        for(int y=155;y<161;y++) {
            auto row=top.pixels+w*y;
            std::fill(row+mid-100,row+mid+101,0xff182344u);
            row[mid]=0xffffffffu;
            int x=mid+std::clamp(last,-98,98);
            std::fill(row+x-2,row+x+3,0xffffce39u);
        }
        if(highway.highway)bottom.copy(highway);
        int h=bottom.size.h;
        // Keep the approaching lanes visible, cover the last stretch and strike line.
        int from=listen?h*3/5:h-22;
        if(s.mode==timing::Manual) {
            std::fill(bottom.pixels+34*256,bottom.pixels+88*256,0xff101939u);
            text(bottom,12,39,232,"-   Audio "+ms(d.audio)+"   +");
            text(bottom,12,65,232,"-   Buttons "+ms(d.control)+"   +");
        }
        std::fill(bottom.pixels+from*256,bottom.pixels+h*256,0xff101939u);
        text(bottom,8,h-19,90,"B  Back");
        if(s.mode==timing::Manual)text(bottom,147,h-19,105,"Start  Save");
    }
};

static void run(timing::Mode mode,bool audio=true) {
    auto session=std::make_shared<Session>();
    session->audio=audio;
    highway.highway=false;
    previewPanels(true);
    timing::start(mode,session->d);
    Page p{"SYNC",""};
    p.input=[session](int keys,int touch){session->input(keys,touch);};
    p.draw=[session](Picture& a,Picture& b){session->draw(a,b);};
    push(std::move(p));
}

void syncPage() {
    Page p{"SYNC",""};
    p.rows.push_back({"Sync with the game","Watch first. Then listen. Play both rounds on Easy.",[]{
        run(timing::Watch);
    }});
    for(bool audio:{true,false}) {
        p.rows.push_back({audio?"Audio delay":"Button delay","Play a loop. Adjust with L and R.",
            [audio]{run(timing::Manual,audio);},[audio]{
                auto v=timing::values();
                return ms(audio?v.audio:v.control);
            }});
    }
    auto last=timing::lastSong();
    string help=last.count?offset(last.median)+" over "+to_string(last.count)+" notes. ":"";
    help+=last.stable?settings(last.suggested):"Play a song with 24 steady hits.";
    p.rows.push_back({"From your last song",help,[last,output=route]{
        if(last.stable && output==route)offer(settings(last.suggested)+"  Use it?",last.suggested);
        else notice("No clear timing yet.");
    }});
    p.rows.push_back({"Reset","Set both delays to zero.",[]{offer("Reset both delays?",{});}});
    push(std::move(p));
}
}
