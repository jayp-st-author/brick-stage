// Same headless host as custom.cpp, with the cartridge menu painter and a scripted picker.
#define EDITOR_TEST
#include "custom.cpp"
#include "editor.h"
#include "menu.h"
#include "host.h"
#include <string>
static fs::path scratch,tone;
static bool wide;
static std::string shot;
namespace video {
void Picture::copy(const Picture& from) {*this=from;}
Size target(int panel) {
    if (!wide) return {};
    return panel==LowerMenu?Size{256,224}:Size{342,192};
}
void scene(GameData&,unsigned*,Size) {}
void present(const Picture& a,const Picture& b,int) {
    if (shot.empty()) return;
    for (auto image:{&a,&b}) {
        auto name=shot+(wide?"-wide":"-43")+(image==&a?"-top":"-bottom");
        std::ofstream out(scratch/(name+".raw"),std::ios::binary);
        out.write((const char*)&image->size,sizeof(Size));
        out.write((const char*)image->pixels,image->size.count()*4);
        assert(out);
    }
    shot.clear();
}
}
namespace host {
int get(const char* key,int fallback) {return !strcmp(key,"missingShown")?1:fallback;}
void set(const char*,int) {}
std::string get(const char*,const char* fallback) {return fallback;}
void set(const char*,const std::string&) {}
void restart() {}
void exitApp() {}
void pickFolder() {}
void pickFile(const char*) {}
void exportFile(const char*) {}
void importFile(const char*) {}
void join(const std::string&,const std::string&) {}
void chooseSong(bool,SongChoice done) {done(tone);}
void pollSong() {}
fs::path staging() {return scratch;}
void shareSong(const fs::path&) {}
bool download(const std::string& path,size_t,Bytes& b) {
    if (path!="catalog.json") return false;
    std::string text=R"({"version":1,"songs":[]})";
    b.assign(text.begin(),text.end());
    return true;
}
}
static void frame(int key=0,int pen=-1) {menu::frame(key,pen);sound::drain();}
static void key(int k,int n=1) {for (int i=0;i<n;i++) {frame(k);frame();}}
static void snap(std::string name) {
    for (bool shape:{false,true}) {wide=shape;shot=name;frame();assert(shot.empty());}
}
static void tool(int i) {key(4);key(128,i);key(1);}
static Song draft() {Song s;assert(recover(s));return s;}
int main(int argc,char** argv) {
    assert(argc==4);
    scratch=argv[2];
    tone=argv[3];
    assert(fs::is_empty(scratch));
    auto rom=readRom(argv[1]);
    init(scratch);
    g.init(rom.get(),nullptr);
    menu::init(g);
    menu::editorPage();
    snap("list");
    key(128,2);key(1);snap("catalogue");key(2);
    key(64,2);key(1);key(1);snap("new");
    key(128,5);key(1);snap("actions");
    key(1);snap("details");key(1);snap("keyboard");key(2);
    key(128,3);key(32);key(128);key(32);
    assert(draft().genre==10 && draft().tier==4);
    snap("tier");key(2);
    key(128);key(1);
    key(64,4);
    frame(32);frame(32|64);frame(32);frame(32|64);frame();
    assert(draft().tracks[3][0].duration==250);
    key(128,2);tool(9);key(64);tool(9);
    assert(draft().tracks[3][0].ms==625);
    key(1024);key(64,4);key(1);key(1024);
    auto v=draft().tracks[3];
    assert(v.size()==3 && !v[1].lanes && v[1].duration==1125);
    frame(0,103+256*96);frame();
    assert(draft().tracks[3].size()==4);
    frame(0,103+256*130);frame(0,103+256*96);frame();
    assert(draft().tracks[3].back().duration==250);
    frame(0,103+256*130);frame();
    assert(draft().tracks[3]==v);
    key(4);snap("tools");key(128,4);key(1);
    assert(draft().tracks[3].size()==4);
    key(128);key(1);assert(draft().tracks[3]==v);
    key(128,8);snap("tempo");key(2);
    key(128,6);snap("highway");
    key(8);frame();key(8);key(128);
    key(2);key(128);key(1);snap("test");key(8);
    key(64);key(1);key(16);
    auto atCursor=draft();
    assert(atCursor.tracks[3].front().ms==625 && atCursor.tracks[3].front().lanes==3);
    tool(4);key(2);key(2);key(128);
    key(128);key(1);
    Song saved;
    auto songs=list();
    assert(songs.size()==1 && load(songs[0].id,saved) && saved.tracks[3]==v && !recover(saved));
    chart::Resources parts;
    assert(!chart::missing(saved).empty() && !encode(saved,parts));
    snap("draft");
    for (int i=0;i<301;i++) frame();
    key(128,4);key(1);snap("confirm");key(2);
    key(2);menu::back();menu::editorPage();
    key(128,3);key(1);key(128);key(1);
    key(1);
    assert(draft().tracks[3].size()==v.size()+1);
    menu::back();menu::back();menu::back();menu::editorPage();
    snap("recover");
}
