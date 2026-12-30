#include "editor.h"
#include "menu.h"
#include "custom.h"
#include "host.h"
#include <chrono>
#include <future>
#include <cmath>
#include <deque>
#include <cstdio>

namespace menu {
namespace {
using namespace std;
using namespace chart;
using video::Picture;
namespace fs=std::filesystem;
constexpr int grids[]={1,2,3,4,6};
constexpr const char* gridNames[]={"1/4","1/8","1/8T","1/16","1/16T"};
constexpr const char* ranks[]={"Easy","Medium","Hard","Expert"};
constexpr unsigned ink[]={0xff39bd62,0xffeb4058,0xffffbf27,0xff428ff1};
constexpr int laneKeys[]={32,16,2048,1};
Song song;
int part=0,rank=3,grid=3,cursor=0,phrase=-1,speed=100;
int anchor=-1,heldLane=0,pen=-1,penTime,penLane,penCursor;
bool drag=false,onNote=false,playing=false,test=false;
int64_t playAt=0;
int origin=0,hits=0,lastHit=-1;
vector<int16_t> mix;
vector<Event> copied;
int copiedMs;
deque<Song> past,future;
custom::Audio audio;
vector<int> ticks;
int picked=-1,pickedTrack=-1;
int barCount=1,bpm=120,offset=0;
int64_t tap=0;
auto& track() {return song.tracks[4*part+rank];}

void rebuild() {
    ticks.clear();
    ticks.push_back(0);
    for (size_t i=0;i<song.beats.size();i++) {
        int a=song.beats[i].ms;
        int b=i+1<song.beats.size()?song.beats[i+1].ms:a+(i?a-song.beats[i-1].ms:500);
        int n=grids[grid];
        for (int j=0;j<n;j++) {
            int t=a+((b-a)*j+n/2)/n;
            if (t>ticks.back() && t<song.length) ticks.push_back(t);
        }
    }
    if (ticks.back()<song.length) ticks.push_back(song.length);
}
int nearest(int ms) {
    auto it=lower_bound(ticks.begin(),ticks.end(),ms);
    if (it==ticks.end()) return ticks.back();
    return it!=ticks.begin() && ms-it[-1]<*it-ms?it[-1]:*it;
}
void reset(Song s) {
    song=std::move(s);
    part=song.start;
    rank=3;
    cursor=0;
    phrase=anchor=pen=picked=-1;
    playing=test=false;
    past.clear();
    future.clear();
    copied.clear();
    mix.clear();
    offset=song.beats.empty()?0:song.beats.front().ms;
    bpm=song.beats.size()>1?clamp(60000/(song.beats[1].ms-offset),20,360):120;
    rebuild();
}
bool checkpoint() {
    if (custom::autosave(song)) return true;
    notice("Cannot save draft. Check chart limits and space.");
    return false;
}
void edit(Action change) {
    Song old=song;
    change();
    chooseStart(song);
    if (!checkpoint()) { song=std::move(old);return; }
    past.push_back(std::move(old));
    if (past.size()>100) past.pop_front();
    future.clear();
}
void history(deque<Song>& from,deque<Song>& to) {
    if (from.empty()) {notice("No more steps.");return;}
    swap(from.back(),song);
    if (!checkpoint()) {swap(from.back(),song);return;}
    to.push_back(std::move(from.back()));
    from.pop_back();
    phrase=-1;
    rebuild();
}
auto gem(int ms) {
    return find_if(track().begin(),track().end(),[=](auto e){return e.lanes && e.ms==ms;});
}
void toggle(int ms,int mask) {
    edit([=] {
        auto& v=track();
        auto it=gem(ms);
        if (it==v.end()) v.push_back({ms,mask,0});
        else if (!(it->lanes^=mask)) v.erase(it);
        sort(v.begin(),v.end());
    });
}
void sustain(int ms,int end) {
    auto it=gem(ms);
    int length=max(0,end-ms);
    if (it!=track().end() && it->duration!=length) edit([=]{it->duration=length;});
}
void overdrive() {
    auto& v=track();
    if (phrase<0) {
        auto it=find_if(v.begin(),v.end(),[](auto e){return !e.lanes && e.ms<=cursor && e.duration>=cursor;});
        if (it!=v.end()) edit([&]{v.erase(it);});
        else phrase=cursor;
    } else {
        if (cursor!=phrase) edit([&] {
            v.push_back({min(cursor,phrase),0,max(cursor,phrase)});
            sort(v.begin(),v.end());
        });
        phrase=-1;
    }
}
void tempo(bool extra) {
    int start=extra?cursor:offset;
    if (start>=song.length) {notice("Choose an earlier beat.");return;}
    edit([=] {
        auto& v=song.beats;
        if (extra) v.erase(lower_bound(v.begin(),v.end(),start,[](Beat b,int t){return b.ms<t;}),v.end());
        else v.clear();
        for (int i=0;;i++) {
            int ms=start+(i*60000+bpm/2)/bpm;
            if (ms>=song.length) break;
            v.push_back({ms,i%4==0});
        }
    });
    rebuild();
}
void bars(bool paste) {
    auto& v=track();
    if (!paste) {
        int n=barCount,end=song.length;
        for (auto b:song.beats) if (b.ms>cursor && b.bar && !--n) {end=b.ms;break;}
        copiedMs=end-cursor;
        copied.clear();
        for (auto e:v) if (e.ms>=cursor && e.ms<end) {
            e.ms-=cursor;
            if (!e.lanes) e.duration-=cursor;
            copied.push_back(e);
        }
        notice(to_string(copied.size())+" events copied.");
    } else if (!copied.empty()) edit([&] {
        v.erase(remove_if(v.begin(),v.end(),[](auto e){return e.ms>=cursor && e.ms<cursor+copiedMs;}),v.end());
        for (auto e:copied) {
            e.ms+=cursor;
            if (!e.lanes) e.duration+=cursor;
            v.push_back(e);
        }
        sort(v.begin(),v.end());
    });
}
void easier() {
    edit([] {
        for (int p=0;p<16;p+=4) for (int d=0;d<3;d++) {
            auto& v=song.tracks[p+d];
            v.clear();
            int last=-10000;
            for (auto e:song.tracks[p+3]) {
                if (e.lanes) {
                    if (e.ms-last<500-150*d) continue;
                    last=e.ms;
                    if (d<2) e.lanes&=-e.lanes;
                }
                v.push_back(e);
            }
        }
    });
}
void tools() {
    Page p{"NOTE TOOLS","Left / right to change."};
    p.rows={
        {"Return","Back to the highway.",back},
        {"Difficulty","",{},[]{return ranks[rank];},[](int d){rank=(rank+4+d)%4;phrase=-1;}},
        {"Grid","T means triplets.",{},[]{return gridNames[grid];},[](int d){grid=(grid+5+d)%5;rebuild();}},
        {"Speed","",{},[]{return to_string(speed)+"%";},[](int d){speed=50+((speed-50)/25+3+d)%3*25;}},
        {"Undo","Undo the last edit.",[]{history(past,future);},[]{return to_string(past.size());}},
        {"Redo","Restore an undone edit.",[]{history(future,past);},[]{return to_string(future.size());}},
        {"Bars","Number of bars to copy.",{},[]{return to_string(barCount);},[](int d){barCount=clamp(barCount+d,1,16);}},
        {"Copy bars","From the cursor to the next bar lines.",[]{bars(false);}},
        {"Paste bars","Replace notes from the cursor.",[]{bars(true);}},
        {"Move note","Pick up this note. Scrub, then choose Drop note.",[]{}},
        {"Make easier parts","Use Expert to replace Easy, Medium and Hard.",[]{confirm("Replace easier parts?",easier);}}
    };
    if (pickedTrack!=4*part+rank || gem(picked)==track().end()) picked=-1;
    auto& moveRow=p.rows[9];
    if (picked>=0) moveRow.label="Drop note";
    moveRow.select=[] {
        if (picked<0) {
            if (gem(cursor)==track().end()) {notice("Choose a note first.");return;}
            picked=cursor; pickedTrack=4*part+rank;
        } else {
            if (cursor!=picked && gem(cursor)!=track().end()) {notice("There is a note here.");return;}
            edit([]{gem(picked)->ms=cursor;sort(track().begin(),track().end());});
            picked=-1;
        }
        back();
    };
    if (song.base.empty()) {
        p.rows.push_back({"BPM","Type 20 to 360 beats per minute.",[]{
            keyboard("BPM",to_string(bpm),3,true,[](string v){bpm=clamp(atoi(v.c_str()),20,360);});
        },[]{return to_string(bpm);}});
        p.rows.push_back({"Tap tempo","Tap A on consecutive beats.",[]{
            auto now=chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now().time_since_epoch()).count();
            if (now-tap>=166 && now-tap<=3000) bpm=clamp(int(60000/(now-tap)),20,360);
            tap=now;
        },[]{return to_string(bpm);}});
        p.rows.push_back({"First beat","Milliseconds from the start of the mix.",[]{
            keyboard("FIRST BEAT",to_string(offset),6,true,[](string v){offset=clamp(atoi(v.c_str()),0,song.length-1);});
        },[]{return to_string(offset);}});
        p.rows.push_back({"Set tempo","Use BPM and first beat for the whole song.",[]{tempo(false);}});
        p.rows.push_back({"Tempo from here","Start a new bar at the cursor with this BPM.",[]{tempo(true);}});
    }
    push(std::move(p));
}

int spacing() {
    auto i=upper_bound(ticks.begin(),ticks.end(),cursor);
    if (i==ticks.end()) --i;
    return max(1,*i-i[-1]);
}
int yPos(int time) {return 130-(time-cursor)*17/spacing();}
int timeAt(int y) {return nearest(cursor+(130-y)*spacing()/17);}
int mask(int keys) {
    int m=0;
    for (int i=0;i<4;i++) if (laneKeys[i]&keys) m|=1<<i;
    return m;
}
void draw(Picture& top,Picture& bottom) {
    auto rect=[](Picture& p,int x,int y,int w,int h,unsigned c) {
        for (int j=max(0,y);j<min(p.size.h,y+h);j++)
            fill_n(p.pixels+j*p.size.w+x,w,c);
    };
    int x=(top.size.w-256)/2;
    rect(top,x+13,30,230,137,0xff101939);
    char label[64];
    int bar=0,notes=0,phrases=0;
    for (auto b:song.beats) if (b.bar && b.ms<=cursor) ++bar;
    for (auto e:track()) if (e.lanes) ++notes;else ++phrases;
    snprintf(label,sizeof label,"%d:%02d.%03d  BAR %d  %s",cursor/60000,cursor/1000%60,cursor%1000,bar,ranks[rank]);
    text(top,x+17,30,224,label);
    for (int p=0;p<4;p++) {
        int y=47+14*p;
        rect(top,x+17,y,58,13,p==part?0xff315489:0xff142348);
        text(top,x+19,y-1,55,names[p]);
        int bins[163]={};
        for (auto e:song.tracks[4*p+rank]) if (e.lanes) ++bins[e.ms*162/song.length];
        rect(top,x+76,y,163,13,0xff111d37);
        for (int i=0;i<163;i++) {
            int h=min(11,bins[i]*2);
            rect(top,x+76+i,y+12-h,1,h,ink[p]);
        }
        rect(top,x+76+162*cursor/song.length,y,1,6,0xffffffff);
    }
    text(top,x+17,103,226,test?"HITS  "+to_string(hits):to_string(notes)+" notes   OD "+to_string(phrases));
    text(top,x+17,118,226,test?"Lanes   Left  Right  Y  A":"Hold lane and Up to hold");
    text(top,x+17,133,226,test?"Start  Return":"Up/Down  L/R part  X OD");
    text(top,x+17,148,226,test?"Hit at the gold line":"Start Play  Select Tools");
    int dy=(bottom.size.h-192)/2;
    rect(bottom,34,30+dy,188,138,0xff0d1634);
    for (int i=0;i<4;i++) rect(bottom,38+45*i,30+dy,44,138,0xff233054);
    for (auto ms:ticks) {
        int y=yPos(ms);
        if (y>=30 && y<167) rect(bottom,37,y+dy,181,1,0xff334771);
    }
    for (auto b:song.beats) {
        int y=yPos(b.ms);
        if (y>=30 && y<167) rect(bottom,37,y+dy,181,b.bar?2:1,b.bar?0xff95aecc:0xff627aaa);
    }
    rect(bottom,32,129+dy,192,3,0xffffdf60);
    for (auto e:track()) {
        int y=yPos(e.ms),end=yPos(e.lanes?e.ms+e.duration:e.duration);
        if (y<30 || end>165) continue;
        if (!e.lanes) {
            for (int x:{34,219}) rect(bottom,x,max(30,end)+dy,3,min(y,166)-max(30,end)+1,0xffffdf60);
            continue;
        }
        for (int i=0;i<4;i++) if (e.lanes&(1<<i)) {
            int x=42+45*i;
            rect(bottom,x+14,max(end,30)+dy,8,min(166,y)-max(end,30),ink[i]);
            if (y>163 || y<34) continue;
            rect(bottom,x-1,y-4+dy,38,10,0xff09122d);
            rect(bottom,x,y-3+dy,36,7,ink[i]);
            rect(bottom,x+1,y-3+dy,34,1,0xfff4faff);
            for (int k=0;k<3;k++) rect(bottom,x+4+11*k,y-1+dy,6,2,0x66ffffff|ink[i]);
        }
    }
    const char* keys[]={"Left","Right","Y","A"};
    for (int i=0;i<4;i++) {
        int x=38+45*i;
        rect(bottom,x,149+dy,44,17,0xff101939);
        rect(bottom,x,146+dy,44,3,ink[i]);
        text(bottom,x+(44-width(keys[i]))/2,150+dy,44,keys[i]);
    }
    snprintf(label,sizeof label,"%d:%02d   %s%s",cursor/60000,cursor/1000%60,gridNames[grid],phrase>=0?"  OD":"");
    text(bottom,81,175+dy*2,169,label);
}
void startPlay(bool testing) {
    if (mix.empty() && !custom::preview(song,mix)) {mix.clear();notice("Cannot play this audio.");return;}
    origin=cursor;
    playAt=0;
    hits=0;
    lastHit=-1;
    playing=true;
    test=testing;
}
void stopPlay() {
    playing=false;
    if (test) {cursor=origin;test=false;back();}
}
void play(int keys,int touch) {
    int lanes=mask(keys);
    if (touch>=0 && (touch&255)>=38 && (touch&255)<218) lanes|=1<<(((touch&255)-38)/45);
    if (test && lanes) for (auto e:track())
        if (e.lanes && e.ms>lastHit && abs(cursor-e.ms)<90 && (lanes&e.lanes)==e.lanes) {
            ++hits;lastHit=e.ms;break;
        }
    int16_t block[800];
    auto sample=[](int64_t frame){return int64_t(origin)*custom::rate/1000+frame*custom::rate*speed/4800000;};
    for (int i=0;i<800;i++) {
        auto j=sample(playAt+i);
        block[i]=size_t(j)<mix.size()?mix[j]:0;
    }
    for (auto e:track()) if (e.lanes && e.ms>=cursor && e.ms<=cursor+24) {
        int at=int(int64_t(e.ms-origin)*4800/speed-playAt);
        for (int i=max(0,at);i<min(800,at+120);i++) block[i]=block[i]/2+((i-at)%40<20?6000:-6000);
    }
    playAt+=host::samples(block,800);
    cursor=min(song.length,origin+int(playAt*speed/4800));
    if (cursor>=song.length) stopPlay();
}
void input(int keys,int tap) {
    if ((keys&2) || (tap>=0 && (tap>>8)>=169 && (tap&255)<80)) {
        if (test) stopPlay();else {playing=false;back();}
        return;
    }
    if (keys&8) {
        if (playing) stopPlay();else startPlay(false);
        return;
    }
    if (playing) {play(keys,tap);return;}
    if (keys&4) {anchor=pen=-1;tools();return;}
    if (keys&768) {part=(part+(keys&256?1:3))%4;phrase=anchor=-1;}
    if (keys&1024) overdrive();
    int lanes=mask(keys);
    if (!(mask(menu::held())&heldLane)) anchor=-1;
    if (lanes && anchor<0) {
        toggle(cursor,lanes);
        anchor=cursor;heldLane=lanes;
    }
    if (keys&192) {
        if (keys&64) {
            auto next=upper_bound(ticks.begin(),ticks.end(),cursor);
            if (next!=ticks.end()) cursor=*next;
        } else {
            auto prev=lower_bound(ticks.begin(),ticks.end(),cursor);
            if (prev!=ticks.begin()) cursor=*--prev;
        }
        if (anchor>=0) {
            auto it=gem(anchor);
            if (it==track().end() || !(it->lanes&heldLane)) toggle(anchor,heldLane);
            sustain(anchor,cursor);
        }
    }
    int touch=menu::touch(),x=touch&255,y=touch>>8;
    if (tap>=0 && x>=38 && x<218 && y>=146 && y<167) {
        toggle(cursor,1<<((x-38)/45));return;
    }
    if (pen<0 && tap>=0 && x>=38 && x<218 && y>=30 && y<146) {
        pen=y; penLane=1<<((x-38)/45);penCursor=cursor;penTime=timeAt(y);
        auto it=gem(penTime);
        onNote=it!=track().end() && (it->lanes&penLane);
        drag=false;
    } else if (pen>=0 && touch<0) {
        if (!drag) {cursor=penTime;toggle(cursor,penLane);}
        pen=-1;
    } else if (pen>=0 && abs(y-pen)>4) {
        drag=true;
        if (onNote) sustain(penTime,timeAt(y));
        else cursor=nearest(penCursor+(y-pen)*spacing()/17);
    }
}
void notes(bool testing) {
    pen=anchor=-1;
    if (testing) {
        startPlay(true);
        if (!playing) return;
    }
    push({testing?"TEST PLAY":"EDIT NOTES","",{},draw,input});
}

void actions();
void details() {
    Page p{"EDIT DETAILS","Left or right to change."};
    auto label=[&](string name,string& field,int limit) {
        p.rows.push_back({name,"A to type.",[name,&field,limit]{
            keyboard(name,field,limit,false,[&field](string s){edit([&]{field=s;});});
        },[&field]{return field;}});
    };
    label("Title",song.title,63);
    label("Artist",song.artist,63);
    p.rows.push_back({"Year","1900 to 2099",[]{
        keyboard("YEAR",to_string(song.year),4,true,[](string v){edit([&]{song.year=atoi(v.c_str());});});
    },[]{return to_string(song.year);}});
    p.rows.push_back({"Genre","",{},[]{return genre(song.genre);},[](int d){
        edit([=]{song.genre=(song.genre+11+d)%11;});
    }});
    p.rows.push_back({"Tier","",{},[]{return to_string(song.tier+1);},[](int d){
        edit([=]{song.tier=(song.tier+5+d)%5;});
    }});
    p.rows.push_back({"Start","Picked from the first note on each difficulty.",{},[]{return names[song.start];}});
    if (custom::downloaded(song.id)) {
        p.rows.push_back({"License","Set by the uploader.",{},[]{return song.license;}});
        p.rows.push_back({"Source",song.source,{},[]{return song.source;}});
    } else {
        if (song.base.empty()) p.rows.push_back({"License","Share only music you own or can license. WAV and MP3 use none.",{},
            []{return song.license;},[](int d){
                int i=find(begin(licenses),end(licenses),song.license)-begin(licenses);
                edit([=]{song.license=licenses[(i+d+5)%5];});
            }});
        label("Source",song.source,240);
    }
    push(std::move(p));
}
void install(const fs::path& path) {
    if (custom::install(path)) {notice("Installed. Reopen editor or restart to play.");return;}
    confirm("Chart only? Pick matching audio.",[path] {
        host::chooseSong(false,[path](auto mix){
            notice(custom::install(path,mix)?"Installed. Restart to play.":"Check files, length or duplicate ID.");
        });
    });
}
std::future<Action> transfer;
void fetch(function<Action()> task) {
    if(transfer.valid()) {notice("Please wait for cancellation.");return;}
    host::cancelled=false;
    transfer=async(launch::async,std::move(task));
    push({"DOWNLOADING","B to cancel.",{{"Cancel","B to cancel.",back}}});
}
void cataloguePage(vector<custom::Item> items) {
    Page p{"GET SONGS","A to download."};
    for(auto& item:items)p.rows.push_back({item.details.title,item.details.artist+" / "+item.details.charter,[item] {
        auto path=host::staging();
        if(path.empty()) {notice("Cannot make space for the song.");return;}
        fetch([item,path]() -> Action {
            if(!custom::download(item,host::download,path) || host::cancelled) {
                error_code ec;
                for(auto& f:item.files)fs::remove(path/f.name,ec);
                fs::remove(path,ec);
                return {};
            }
            return [path]{install(path);};
        });
    }});
    if(p.rows.empty())p.rows.push_back({"Back","No songs available.",back});
    push(std::move(p));
}
void actions() {
    Page p{"SONG EDITOR",song.title};
    p.rows={
        {"Edit details","Title, artist and song settings.",details},
        {"Edit notes","Tap to toggle. Drag notes to hold or space to scroll. X starts or ends overdrive.",[]{notes(false);}},
        {"Test play","Play from the cursor. Start to return.",[]{notes(true);}},
        {"Save","Restart to refresh Quickplay.",[]{
            if (!custom::save(song)) {notice("Could not save song.");return;}
            custom::discard();
            auto reason=missing(song);
            notice(reason.empty()?"Saved. Restart to refresh Quickplay.":"Draft saved. "+reason);
        }},
        {"Undo last save","Restore the previous file.",[]{
            confirm("Replace current changes?",[]{
                Song s;
                if (custom::undo(song.id) && custom::load(song.id,s)) {reset(std::move(s));custom::discard();}
                else notice("No earlier save.");
            });
        }},
        {"Export for sharing","Save first. Only licensed Ogg audio is included.",[]{
            Song saved;
            if (!custom::load(song.id,saved)) {notice("Save the song first.");return;}
            auto error=custom::shareError(saved);
            if (!error.empty()) {notice(error);return;}
            auto dir=host::staging();
            if (custom::share(song.id,dir)) host::shareSong(dir);
            else notice("Save first. WAV and MP3 require license none.");
        }}
    };
    custom::Stems stems;
    if (song.base.empty() && !custom::assets(song,stems))
        p.rows.push_back({"Prepare audio","Rebuild the game audio from the saved files.",[]{
            if (!custom::prepare(song)) {notice("Check audio files and disk space.");return;}
            back();back();editorPage();actions();
            notice("Ready. Restart to refresh Quickplay.");
        }});
    if (song.base.empty()) p.rows.push_back({"Duplicate","Make a separate copy with a new ID.",[]{
        Song copy;
        if (custom::duplicate(song,copy)) {
            reset(std::move(copy));back();back();editorPage();actions();
            notice("Editing the new copy.");
        }
        else notice("Could not duplicate song.");
    }});
    p.rows.push_back({song.base.empty()?"Delete":"Back to original","Scores stay on this device.",[]{
        confirm(song.base.empty()?"Delete this song?":"Remove all changes?",[]{
            Song saved;
            if ((song.base.empty() || custom::load(song.id,saved)) && !custom::erase(song.id)) {
                notice("Could not remove the song.");return;
            }
            custom::discard();back();back();editorPage();
        });
    }});
    p.rows.push_back({"Back","Unsaved edits stay in the recovery slot.",back});
    push(std::move(p));
}
void newSong() {
    audio={};
    Page p{"NEW SONG","Choose WAV, MP3 or Ogg audio."};
    for (int i:{4,0,1,2,3}) p.rows.push_back({i==4?"Mix / backing":names[i],
        i==4?"Use one mix, or select separate parts.":"Select an instrument file.",[i]{
            host::chooseSong(false,[i](auto file){audio[i]=file;});
        },[i]{return audio[i].empty()?"-":"Ready";}});
    p.rows.push_back({"Create","Starts at 120 BPM. Select opens tempo tools in Edit notes.",[]{
        Song s;
        s.title="New song";s.artist="Unknown";
        if (!custom::create(s,audio)) {notice("Check audio, free space or song limit.");return;}
        reset(std::move(s));back();back();editorPage();actions();
    }});
    push(std::move(p));
}
void openSong(Song s) {
    Song draft;
    if (custom::recover(draft)) {
        if (draft.id==s.id) {reset(std::move(draft));actions();return;}
        confirm("Replace the other draft?",[s]{custom::discard();reset(s);actions();});
    } else {reset(std::move(s));actions();}
}
}
void stopDownload() {
    if(!transfer.valid())return;
    host::cancelDownload();
    transfer={};
}
void pollDownload() {
    if(!transfer.valid() || transfer.wait_for(chrono::seconds(0))!=future_status::ready)return;
    Action done;
    try {done=transfer.get();} catch(const exception&) {}
    if(host::cancelled)return;
    back();
    if(done)done();
    else notice("Download failed. Check connection and files.");
}
void getSongs() {
    if(!host::site[0]) {
        push({"GET SONGS","",{{"Back","The community song library is not open yet.",back}}});
        return;
    }
    fetch([]() -> Action {
        Bytes data;
        vector<custom::Item> items;
        if(!host::download("catalog.json",4194304,data) || !custom::catalogue(data,items))return {};
        return [items=std::move(items)]() mutable {cataloguePage(std::move(items));};
    });
}
void editorPage() {
    Page p{"SONG EDITOR","Select a song to edit."};
    Song draft;
    if (custom::recover(draft)) p.rows.push_back({"Recover draft",draft.title,[]{
        Song current;
        if (custom::recover(current)) {reset(std::move(current));actions();}
        else notice("The draft has already been saved.");
    }});
    p.rows.push_back({"New song from audio","Choose files for a mix or individual parts.",[]{
        Song draft;
        if (custom::recover(draft)) confirm("Replace the other draft?",[]{custom::discard();newSong();});
        else newSong();
    }});
    p.rows.push_back({"Add downloaded song","Choose a folder with song.brickchart.",[]{host::chooseSong(true,install);}});
    p.rows.push_back({"Get songs","Browse the project song list.",getSongs});
    auto installed=custom::list();
    for (auto& s:installed) if (s.base.empty()) {
        custom::Stems stems;
        auto reason=missing(s);
        if (!custom::assets(s,stems)) reason="Needs preparing. Choose Prepare audio.";
        else if (!reason.empty()) reason="Draft. "+reason;
        p.rows.push_back({s.title,reason.empty()?s.artist:reason,[id=s.id] {
            Song current;
            if (custom::load(id,current)) openSong(std::move(current));else notice("Reopen the editor.");
        }});
    }
    for (auto& entry:custom::originals) {
        auto it=find_if(installed.begin(),installed.end(),[&](const Song& s){return s.base==entry.first;});
        auto& s=it==installed.end()?entry.second.song:*it;
        p.rows.push_back({s.title,s.artist+" / Original stays intact.",[key=entry.first] {
            auto s=custom::originals.at(key).song;
            for (auto& patch:custom::list()) if (patch.base==key) {
                if (!custom::load(patch.id,s)) {notice("Cannot apply saved changes.");return;}
                openSong(std::move(s));return;
            }
            s.id=custom::newId();
            openSong(std::move(s));
        }});
    }
    push(std::move(p));
}
}
