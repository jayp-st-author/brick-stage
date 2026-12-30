// menu ROM [capture prefix] [DS language] [wide|43] [tour | folder scratch | RB3 pack folder encrypted scratch]
#include "songs.folder.h"
#ifdef BRICK_RENDER
#include "gl.h"
#endif
#include <thread>
#include "geometry.h"
#include "host.h"
#include "input.h"
#include <cassert>
#include <fstream>
#include <map>

static GameData game;
static std::map<std::string,int> numbers;
static std::map<std::string,std::string> strings;
static bool wide;
static std::string prefix;
namespace host {
void chooseSong(bool,SongChoice) {assert(false);}
void pollSong() {}
std::filesystem::path staging() {return {};}
void shareSong(const std::filesystem::path&) {assert(false);}
bool download(const std::string&,size_t,std::vector<u8>&) {return false;}
int get(const char* k,int fallback) {return numbers.count(k)?numbers[k]:fallback;}
void set(const char* k,int v) {numbers[k]=v;}
std::string get(const char* k,const char* fallback) {return strings.count(k)?strings[k]:fallback;}
void set(const char* k,const std::string& v) {strings[k]=v;}
void restart() {assert(false);}
void exitApp() {assert(false);}
void pickFolder() {assert(false);}
void pickFile(const char*) {assert(false);}
void exportFile(const char*) {assert(false);}
void importFile(const char*) {assert(false);}
void join(const std::string&,const std::string&) {assert(false);}
}
namespace sound {bool drain();}
namespace video {

static const Picture* images[2];
Size target(int panel) {return !wide?Size{}:panel==LowerMenu?Size{256,224}:Size{342,192};}
#ifndef BRICK_RENDER
void Picture::copy(const Picture& from) {*this=from;}
void scene(GameData&,unsigned* pixels,Size size) {
    std::fill_n(pixels,size.count(),0u);
    geometry().vertices.clear();geometry().draws.clear();
}
#endif
void present(const Picture& a,const Picture& b,int) {images[0]=&a;images[1]=&b;}
}
static void capture(std::string name) {
    if(prefix.empty())return;
    for(int i=0;i<2;i++) {
        auto& p=*video::images[i];
        std::ofstream out(prefix+name+(i?"-bottom":"-top")+".raw",std::ios::binary);
        out.write((const char*)&p.size,sizeof p.size);
        out.write((const char*)p.pixels,p.size.count()*4);
        assert(out);
    }
}
static void step(int count,int key=0,int pen=-1) {
    for(int i=0;i<count;i++) {
        input(i<3?key:0,i<3?pen:-1,0);
        game.touch=readPen();
        if(!menuFrame(game) || timing::preview())sound::drain();
        assert(!game.failed);
    }
}
static void press(int key) {step(6,key);}
static void tap(int y,int x=128) {step(6,0,x+y*256);}
int main(int argc,char** argv) {
    if(argc<2)return 2;
    if(argc>=3)prefix=argv[2];
    wide=argc>4 && strcmp(argv[4],"43");
#ifdef BRICK_RENDER
    video::stageWindow=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,8,8,nullptr,nullptr,GetModuleHandle(nullptr),nullptr);
    assert(video::stageWindow && video::init());
    std::atexit([]{video::shutdown();DestroyWindow(video::stageWindow);});
#endif
    std::vector<u8> rom(268435456);
    if(!std::ifstream(argv[1],std::ios::binary).read((char*)rom.data(),rom.size()))return 2;
    game.init(rom.data(),nullptr);
    menu::init(game);
    timing::frame(game);
    menu::syncOutput("speaker");
    awards::load({});
    step(90);assert(!numbers.count("missingSources"));
    step(1010);step(700,2048);capture("title");
    assert(!numbers.count("upgrade070") && !numbers.count("missingSources"));
    if(argc==7) {
        numbers["missingSources"]=2;
        folder::Scan scan;
        scan.scan(argv[5]);
        scan.prepare(argv[6],false);
        while(folder::busy())std::this_thread::sleep_for(std::chrono::milliseconds(10));
        folder::stop();
        step(120,8);capture("success");
        assert(!numbers["missingSources"] && !numbers.count("upgrade070"));
        step(300);capture("remaining");
        assert(numbers["missingSources"]==12);
        menu::pause();step(3);press(128);press(1);
        for(int i=0;i<3;i++)press(128);
        press(1);capture("restart");
        return 0;
    }
    step(120,8);
    capture("main");
    assert(numbers["missingSources"]==14);capture("notice");step(365);
    if(!prefix.empty()) {
        numbers["upgrade070"]=0;
        numbers["legacySongs"]=1;
        menu::init(game);
        step(3);
        assert(numbers["upgrade070"]==1);
        capture("upgrade");
        menu::init(game);
        step(3);
        capture("after-upgrade");
    }
    if(argc==6) {
        step(35,128);step(200,1);step(200,1);step(190,2048);step(120,8);step(160,8);
        step(90,1);step(110,1);capture("tour");
        return 0;
    }
    step(35,64);step(35,64);step(110,1);
    assert(video::optionsOpen);
    if(argc>=4 && atoi(argv[3])==2) {
        tap(111);step(100);
        step(35,128);step(35,128);step(140,1);
        assert(video::optionsOpen);
    }
    if(!prefix.empty()) {
        menu::compose=nullptr;
        step(2);capture("stock");
        menu::compose=menu::present;
    }
    tap(57);step(90);
    assert(!video::optionsOpen);
    capture("audio");
    step(100,2);
    assert(video::optionsOpen);
    for(int i=0;i<4 && menu::option!=3;i++)press(64);
    capture("options");
    assert(menu::option==3);
    press(1);capture("port");
    assert(menu::active());
    auto frame=game.frames;
    press(1);capture("display");
    press(128);press(128);press(128);press(16);
    press(2);press(2);
    assert(!menu::active() && numbers["fps"]==120);
    assert(game.frames>frame);
    tap(138);tap(42);tap(139,210);tap(181,30);tap(181,30);
    assert(!menu::active() && numbers["fps"]==0);
    press(4);
    assert(menu::active());
    frame=game.frames;
    press(128);press(1);capture("controls");press(2);
    press(128);press(1);capture("sync");
    press(1);
    for(int i=0;i<500 && timing::state().loading;i++)step(1);
    assert(timing::preview() && !timing::state().failed && !timing::state().loading);
    step(80);capture("calibration");
    press(2);assert(!timing::preview());
    press(2);
    press(128);press(1);capture("songs");
    for(int i=0;i<6;i++)press(128);
    press(1);press(1);capture("hide");
    assert(game.deleted(0xea3ba3a0) && strings["deletedSongs"].find("ea3ba3a0")!=std::string::npos);
    press(256);press(512);
    for(int i=1;i<=20;i++) {press(128);press(1);}
    assert(game.deletedSongs.size()==20);
    step(300);
    press(64);
    for(int i=0;i<19;i++) {press(1);press(64);}
    assert(game.deletedSongs.size()==1 && game.deleted(0xea3ba3a0));
    press(2);press(2);
    press(128);press(1);capture("save");press(1);capture("confirm");press(2);press(2);
    press(128);press(1);capture("multiplayer");
    press(128);press(1);capture("letters");press(2);
    press(128);press(1);capture("digits");press(2);press(2);
    for(auto page:{"retro","awards","editor","get","about"}) {press(128);press(1);capture(page);press(2);}
    retro::credentials([](auto&,auto&){assert(false);});step(1);capture("signin");press(2);
    std::string entry;
    menu::keyboard("TITLE","",12,false,[&](auto s){entry=s;});
    for(auto c:std::u16string(u"Été Test"))menu::type(c);
    press(8);assert(entry=="Été Test");
    menu::keyboard("TITLE","",12,false,[&](auto s){entry=s;});
    tap(122,222);tap(143,40);tap(122,138);tap(143,87);press(8);
    assert(entry=="àÑ ");
    auto glob=rom.data()+fetch<u32>(rom.data()+fetch<u32>(rom.data()+0x48));
    auto font=glob+fetch<u32>(glob+4*2233);
    auto widths=font+fetch<u32>(font+10);
    assert(menu::width("àÑ")==widths[128]+widths[112]);
    assert(game.frames==frame);
    menu::Page list{"LIST"};
    for(int i=0;i<110;i++)list.rows.push_back({"Été "+std::to_string(i),"",[i]{numbers["row"]=i;}});
    menu::push(std::move(list));
    for(int i=0;i<15;i++)press(256);
    press(1);assert(numbers["row"]==105);
    capture("scroll");
    press(2);
    press(2);
    strings["room"]="192.168.100.120  /  12345678";
    menu::joinRoom();step(1);capture("room");
    game.band.mode=Band::Host;
    assert(!menu::frame(0,-1));
    press(2);
    menu::pause();step(3);press(128);press(1);
    press(128);press(128);press(1);press(1);
    assert(!timing::preview());
    press(2);
    game.band.mode=Band::Off;
    step(300);
    press(2);
    menu::pause();step(3);capture("paused");press(1);
    step(100,2);
    assert(!menu::active() && !video::optionsOpen);
    step(35,128);step(35,128);
    step(230,1);capture("quickplay");step(150,1);capture("picker");
    for(int i=0;i<3;i++)step(25,128);
    step(100,1);step(270,1);
    auto id=game.main.get(game.dataAddress(0x2295414),4);
    INFO("First Quickplay song %08x",id);
    assert(id==0xa524b29d);
    step(500,8);
    assert(game.ports[0].read(0)&0x20000);
    frame=game.frames;
    auto top=video::images[0],bottom=video::images[1];
    auto pixels=[](auto p){return std::vector<u32>(p->pixels,p->pixels+p->size.count());};
    auto a=pixels(top),b=pixels(bottom);
    menu::pause();step(3);press(128);press(1);
    press(128);press(128);press(1);press(128);press(1);
    for(int i=0;i<500 && timing::state().loading;i++)step(1);
    assert(timing::preview() && !timing::state().loading && !timing::state().failed);
    step(80);capture("manual");
    for(int i=0;i<3;i++)press(2);
    assert(!timing::preview() && game.frames==frame && pixels(top)==a && pixels(bottom)==b);
    press(64);press(1);step(10);
    assert(!menu::active() && game.frames>frame && video::images[0]==top && video::images[1]==bottom);
    capture("resumed");
    if(argc!=10)return 0;
    auto rb=folder::mapFile(argv[5]),pack=folder::mapFile(argv[6]);
    SongLibrary full;
    assert(full.open(rom.data(),rb.data(),pack.data(),pack.size(),true) && full.count()==72);
    auto openSongs=[]{
        menu::init(game);
        menu::pause();step(3);press(128);press(1);
        for(int i=0;i<3;i++)press(128);
        press(1);
    };
    openSongs();
    folder::Scan scan;
    scan.scan(argv[7]);
    scan.prepare(argv[9],true);
    press(128);assert(folder::busy());capture("converting");
    for(int i=0;i<4;i++)press(128);
    capture("cancel");
    press(1);
    for(int i=0;i<4;i++)press(64);
    folder::stop();
    folder::Scan locked;
    locked.add(folder::mapFile(argv[8]));
    locked.prepare(argv[9],false);
    while(folder::busy())std::this_thread::sleep_for(std::chrono::milliseconds(10));
    folder::stop();folder::notice();
    press(128);press(128);
    assert(folder::status(3)=="Needs readable files");capture("encrypted");
    folder::Scan retry;
    retry.add(folder::mapFile(argv[8]));
    retry.prepare(argv[9],false);
    assert(!folder::busy() && folder::status(3)=="Needs readable files" && folder::status(2)=="Missing");
    game.songs=&full;
    awards::load({});awards::frame(game);
    strings.clear();
    openSongs();capture("ready");
    press(128);press(1);capture("off");assert(game.deletedSongs.size()==25);
    press(1);press(128);press(128);press(1);assert(game.deletedSongs.size()==6);
    for(unsigned i=25;i<72;i++)assert(game.deleted(full.songHash(i))==SongLibrary::dlc(full.songIndex(full.songHash(i))));
    press(1);press(2);
    press(128);press(128);press(128);press(128);press(1);capture("allawards");
    game.songs=nullptr;
}
