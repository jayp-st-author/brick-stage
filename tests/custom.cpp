#define _WIN32_WINNT 0x0A00
// Arguments: LEGO cartridge, empty scratch directory, three 65-second tones (WAV, MP3, Ogg).
#include "geometry.h"
#include <fstream>
#include <cassert>
static GameData g;
static unsigned active,notes;
unsigned readPad() { return ~g.keys&4095; }
#ifndef EDITOR_TEST
// As in starts.cpp, compile runtime.cpp with -DsongTime=gameTime.
static u32 player,clockAt;
extern u32 gameTime(Task&,u32,bool);
u32 songTime(Task& c,u32 clock,bool judge) {
    if (judge && !player) {player=c.r[10]-(c.g->usa?4:0);clockAt=clock;}
    return gameTime(c,clock,judge);
}
namespace video {
void display(GameData& game) {
    if (!game.swap) return;
    auto& list=geometry();
    if (game.ports[0].read(0x64)>>31) ++active;
    list.vertices.clear();
    list.draws.clear();
}
}
#endif
namespace sound { bool drain(); }
static std::unique_ptr<u8[]> readRom(const char* path) {
    std::ifstream f(path,std::ios::binary);
    auto rom=std::make_unique<u8[]>(268435456);
    assert(f.read((char*)rom.get(),268435456));
    return rom;
}
#include "custom.h"
#include "host.h"
using namespace custom;
static Bytes contents(fs::path p) {
    std::ifstream f(p,std::ios::binary|std::ios::ate);
    assert(f);
    Bytes b(f.tellg());
    f.seekg(0);
    assert(f.read((char*)b.data(),b.size()));
    return b;
}
#ifndef EDITOR_TEST
int main(int argc,char** argv) {
    assert(argc==6 || argc==7 || argc==8);
    int difficulty=argc==7?atoi(argv[6]):0;
    auto rom=readRom(argv[1]);
    fs::path home=argv[2];
    assert(rom && fs::is_empty(home));
    init(home);
    if (argc==8) {
        auto rb=readRom(argv[6]);
        auto pack=contents(argv[7]);
        SongLibrary both;
        assert(both.open(rom.get(),rb.get(),pack.data(),pack.size(),true));
        INFO("Official charts available %u",unsigned(originals.size()));
        assert(originals.size()==72);
        assert(!originals.count("ea3ba3a0"));
        g.songs=&both;
        auto roomKey=SongLibrary::roomKey(g);
        std::string editId;
        auto hash=both.songHash(0);
        for (auto& entry:originals) {
            auto s=entry.second.song;
            s.id=newId();
            s.title="Edited";
            auto slot=both.songIndex(strtoul(s.base.c_str(),nullptr,16));
            assert(s.source==(slot<SongLibrary::addedSongs?"Rock Band 3":"Rock Band Unplugged"));
            assert(save(s));
            if (strtoul(s.base.c_str(),nullptr,16)==hash) {
                editId=s.id;
                auto dest=home/"changes";
                fs::create_directory(dest);
                assert(!share(s.id,dest) && shareError(s).find("phrase")!=std::string::npos);
            }
            Song check;
            assert(load(s.id,check) && check.tracks==s.tracks && check.source==s.source);
        }
        assert(both.open(rom.get(),rb.get(),pack.data(),pack.size(),true));
        for (int i=0;i<72;i++) assert(both.fullText(i*3)[0]=='E');
        assert(!editId.empty() && SongLibrary::roomKey(g)!=roomKey);
        g.songProgress[0]={2,1234,1};
        auto query=[&](u32 pc) {
            Task t{};
            t.g=&g;t.pc=pc;t.r[1]=hash;t.r[2]=7654;t.r[3]=4;
            assert(both.progress(t));
            return t.r[0];
        };
        assert(query(0x0205fa50)==0 && query(0x0205f988)==1 && query(0x0205fa50)==7654);
        Score result{};
        assert(score(editId,result,false) && result[1]==7654 && g.songProgress[0].score==1234);
        assert(both.open(rom.get(),rb.get(),pack.data(),pack.size(),true));
        assert(query(0x0205fa50)==7654 && g.songProgress[0].score==1234);
        for (auto& patch:list()) assert(erase(patch.id));
        assert(both.open(rom.get(),rb.get(),pack.data(),pack.size(),true) && query(0x0205fa50)==1234);
        assert(SongLibrary::roomKey(g)==roomKey);
        g.songs=nullptr;
        originals.clear();
    }
    Song s;
    s.id="0123456789abcdef";
    s.title="ZZZ Tone";
    s.artist="Tests";
    s.tier=4;
    Audio audio;
    audio[0]=argv[3]; audio[1]=argv[4]; audio[4]=argv[5];
    assert(create(s,audio));
    assert(abs(s.length-65000)<100);
    SongLibrary library;
    assert(library.open(rom.get(),nullptr,nullptr,0,true) && !library.count());
    for (int d=0;d<4;d++) {
        auto& track=s.tracks[d];
        for (int i=8;i<126;i++) track.push_back({500*i,1,0});
        track.insert(track.begin()+1,{4000,0,5000});
    }
    auto folder=home/"export";
    fs::create_directory(folder);
    assert(save(s) && !share(s.id,folder) && fs::is_empty(folder));
    assert(shareError(s).find("source")!=std::string::npos);
    s.source="Tone";
    assert(save(s));
    Song copy=s;
    copy.id="0000000088888888"; // Same XOR as s, sorted before it.
    assert(create(copy,audio));
    Score value{3,4200,1},other{4,6300,1},restored{};
    assert(score(s.id,value,true) && score(copy.id,other,true));
    auto path=home/"custom";
    assert(library.open(rom.get(),nullptr,nullptr,0,true) && library.count()==2);
    library.restoreCustom(g);
    auto stable=library.songHash(1);
    assert(library.songHash(0)==0x88888888 && stable==0x88888889);
    assert(g.songProgress[72].score==6300 && g.songProgress[73].score==4200);
    // A custom-only Tour rewrites .extra. Preserve scores for currently absent sources.
    auto tour=std::make_unique<GameData>();
    tour->songs=&library;
    auto customKey=SongLibrary::roomKey(*tour);
    tour->deletedSongs={stable};
    assert(SongLibrary::roomKey(*tour)!=customKey);
    tour->deletedSongs.clear();
    tour->songProgress[0]={2,1234,1};
    tour->songProgressSaved=true;
    u8 packet[GameData::expandedSaveBytes];
    assert(tour->copySave(packet)==sizeof packet);
    tour->songProgress={};
    tour->songProgressSaved=false;
    assert(tour->restoreSongProgress(packet,sizeof packet));
    library.restoreCustom(*tour);
    tour->tourLabel=49;
    tour->tourLength=1;
    auto data=tour->ram+(tour->dataAddress(0x2295a40)&0x3fffff);
    store<u32>(data,1);
    store<u32>(data+0x78,1);
    store<u32>(data+20,stable);
    tour->rememberSetlist();
    assert(tour->copySave(packet)==sizeof packet && tour->history[0][0]!=stable && tour->importedGig);
    assert(tour->restoreSongProgress(packet,sizeof packet) && tour->songProgress[0].score==1234);
    auto keep=contents(path/(s.id+".score"));
    auto chart=contents(path/s.id/"song.brickchart");
    auto previous=contents(path/s.id/"undo");
    fs::create_directory(path/s.id/"next");
    assert(!save(s) && contents(path/s.id/"undo")==previous && contents(path/s.id/"song.brickchart")==chart);
    fs::remove(path/s.id/"next");
    fs::create_directory(path/s.id/"undo.tmp");
    std::ofstream(path/s.id/"undo.tmp"/"block").put(0);
    assert(!save(s) && contents(path/s.id/"undo")==previous && contents(path/s.id/"song.brickchart")==chart);
    fs::remove(path/s.id/"undo.tmp"/"block");
    fs::remove(path/s.id/"undo.tmp");
    assert(erase(copy.id));
    assert(library.open(rom.get(),nullptr,nullptr,0,true) && library.count()==1 && library.songHash(0)==stable);
    assert(SongLibrary::roomKey(*tour)!=customKey);
    library.restoreCustom(g);
    assert(g.songProgress[72].score==4200);
    assert(contents(path/(s.id+".score"))==keep && contents(path/s.id/"song.brickchart")==chart);
    assert(score(s.id,restored,false) && value==restored);
    assert(recordId(s.id,{})==stable);
    auto scorePath=path/(copy.id+".score");
    std::ofstream(scorePath,std::ios::binary|std::ios::app).put(0);
    assert(!score(copy.id,restored,false));
    assert(share(s.id,folder) && !fs::exists(folder/"backing.ogg"));
    auto hash=host::digest(chart);
    std::string json=R"({"version":1,"songs":[{},{"slug":"tone","id":")"+s.id+
        R"(","base":null,"title":"ZZZ Tone","artist":"Tests","charter":"-","year":2026,"genre":0,"tier":4,"start":"drums","length":)"+
        std::to_string(s.length)+R"(,"license":"none","source":"Tone","files":[{"name":"song.brickchart","size":)"+
        std::to_string(chart.size())+R"(,"sha256":")"+hash+R"("}]}]})";
    std::vector<Item> items;
    assert(catalogue({json.begin(),json.end()},items) && items.size()==1);
    auto fetch=[&](auto url,size_t n,Bytes& b) { b=chart;return url=="songs/tone/song.brickchart" && n==b.size(); };
    fs::create_directory(home/"get");
    auto bad=items[0];
    bad.files[0].sha256.assign(64,'0');
    assert(!download(bad,fetch,home/"get") && download(items[0],fetch,home/"get"));
    json+="!";
    assert(!catalogue({json.begin(),json.end()},items));
    // The supplied WAV is exactly 65 seconds long.
    init(home/"boundary");
    auto boundary=s;
    boundary.length=66001;
    std::ofstream(folder/"song.brickchart",std::ios::binary)<<chart::write(boundary);
    assert(!install(folder,argv[3]));
    boundary.length=66000;
    std::ofstream(folder/"song.brickchart",std::ios::binary)<<chart::write(boundary);
    assert(install(folder,argv[3]));
    std::ofstream(folder/"song.brickchart",std::ios::binary)<<chart::write(s);
    auto second=home/"second";
    init(second);
    assert(!install(folder) && install(folder,argv[3]));
    Song imported;
    assert(load(s.id,imported) && imported.tracks==s.tracks);
    assert(downloaded(s.id));
    assert(duplicate(imported,copy) && downloaded(copy.id) && erase(copy.id));
    imported.source="Replaced";
    assert(!save(imported) && !duplicate(imported,copy));
    imported=s;
    imported.license="own";
    assert(!save(imported));
    auto cachePath=second/"custom"/s.id/"cache";
    auto bytes=contents(cachePath);
    std::fstream(cachePath,std::ios::binary|std::ios::in|std::ios::out).seekp(200).put(bytes[200]^1);
    assert(library.open(rom.get(),nullptr,nullptr,0,true) && !library.count());
    assert(contents(cachePath)[200]!=bytes[200]);
    fs::remove(cachePath);
    assert(library.open(rom.get(),nullptr,nullptr,0,true) && !library.count() && !fs::exists(cachePath));
    assert(prepare(s) && contents(cachePath)==bytes);
    init(home);
    assert(library.open(rom.get(),nullptr,nullptr,0,true) && library.count()==1);
    g.songs=&library;
    g.init(rom.get(),nullptr);
    library.restoreCustom(g);
    assert(g.songProgress[72].score==4200);
    auto step=[](int n,int button=0) {
        for (int i=0;i<n && !g.failed;i++) {
            g.keys=i<4?button:0;
            g.frame();
            if (sound::drain()) ++notes;
        }
    };
    step(1100);step(250,2048);step(120,8);step(230,1);step(150,1);
    for (int i=0;i<32;i++) step(25,128);
    step(100,1);
    for (int d=0;d<difficulty;d++) step(40,128);
    step(270,1);step(4,8);
    for (int i=0;i<500 && !player;i++) step(1);
    assert(player);
    auto id=g.main.get(g.dataAddress(0x2295414),4);
    INFO("Selected %08x expected %08x",id,library.songHash(0));
    assert(id==library.songHash(0));
    assert(g.main.get(g.dataAddress(0x2295418),4)==unsigned(difficulty));
    bool empty=false,phrase=false;
    auto word=[](u32 a){return g.main.get(a,4);};
    int hit=0;
    for (int i=0;i<6000 && !g.failed && (active<500 || (g.ports[0].read(0)&0x20000));i++) {
        auto lane=word(player+0x238);
        int now=int(word(clockAt));
        if (lane<4 && active<3700) {
            auto list=word(word(player+0x4c)+8+4*lane);
            empty|=lane!=1 && !(g.main.get(list+2,2)>>4);
            phrase|=word(player+0x1b0)>0;
            if (hit<3 && now+8>=4000+500*hit) {
                assert(lane==1);
                auto pos=list+16*g.main.get(list,-2)+(g.main.get(list+2,2)&15)+12*hit++;
                int keys[]={32,64,1024,1},press=0;
                for (int k=0;k<4;k++) if (g.main.get(pos+10,1)&(1<<k)) press|=keys[k];
                step(4,press);
                continue;
            }
        }
        step(1,now>6000 && !(i%45)?256:0);
    }
    INFO("rank %d empty %d phrase %d",difficulty,empty,phrase);
    assert(empty && phrase);
    step(600);
    INFO("frames %d active %d sound %d blocks %u/%u failed %d",g.frames,active,notes,
        sound::monoBlocks,library.blocks[72],g.failed);
    assert(!g.failed && active>3000 && notes>3000 && !(g.ports[0].read(0)&0x20000));
    assert(sound::monoBlocks==library.blocks[72] && sound::monoBlocks>100000);
}
#endif
