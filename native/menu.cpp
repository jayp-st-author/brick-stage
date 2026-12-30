#include "menu.h"
#include "editor.h"
#include "songs.folder.h"
#include "host.h"
#include "runtime.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <sstream>
#include <set>

namespace menu {
using video::Picture;
using std::string;
using std::to_string;
static GameData* game;
struct Song {string id,title,artist;int source;};
static std::vector<Song> songs;
static std::set<string> hidden;
static constexpr const char* sources[]={"LEGO Rock Band","Rock Band 3","Unplugged","Unplugged DLC","Custom"};
static constexpr const char* keys[]={"lego","rb3","pack","dlc","custom"};
static int counts[5];
static bool enabled[5]={true,true,true,true,true};

static const u8* glob;
static const u8* file(int id) {return glob+fetch<u32>(glob+4*id);}
static Picture base,tall,upper,lower;
static std::atomic<bool> pauseRequested;
static std::mutex noticeLock;
static string message;
static int duration;
static bool reachedMenu,checkMissing;
static int convertedSources;
static int lastKeys,heldFrames,lastTouch=-1,forwardFrames;
string genre(int index) {return SongLibrary::genre(game->image,index);}
int held() {return lastKeys;}
int touch() {return lastTouch;}
int forwardKeys,forwardTouch=-1;
struct View : Page {int cursor=0,first=0;};
static std::vector<View> pages;
static constexpr int normal=1915,yellow=5063,titleColor=1933;
static constexpr int visible=7;
static constexpr int rowStep(int n) {return n<=3?35:n==4?27:n==5?24:n==6?21:17;}
static int rowY(int n,int i) {return (n>=visible?90:92)+(2*i-std::min(n,visible)+1)*rowStep(n)/2;}

// Use the cartridge's compiled 2lz routine in isolated scratch RAM, before play starts.
static void artwork() {
    auto skin=std::make_unique<GameData>();
    auto& g=*skin;
    auto unpack=[&](const u8* src,int bytes,int dest) {
        memcpy(g.ram,src,bytes);
        Task c{};
        c.g=&g;
        c.pc=0x1ff8000;
        c.r[0]=0x2000000;
        c.r[1]=0x2010000;
        c.r[13]=0x2030000;
        c.left=2000000;
        while(c.pc && c.left>0 && !g.failed)nextBlock(c);
        if(c.pc || g.failed || c.r[1]<0x2010000 || c.r[1]>0x2018000) return;
        memcpy(g.vram+dest,g.ram+65536,c.r[1]-0x2010000);
    };
    // WallpaperBG02_blu_4, the two corner flourishes, Titlebar_Blue and Banner_w_Blue.
    const u8* wall=file(4333);
    memcpy(g.palette+1026,wall+6,510);
    memcpy(g.vram,wall+520,1536);
    unpack(wall+2060,file(4334)-wall-2060,16384);
    g.ports[0].set(4096,0xc0211850);
    g.ports[0].set16(4096+14,7);
    for(int i=0;i<8;i++) {
        g.pages[128+i]=g.vram+i*16384;
        g.pages[384+i]=g.vram+0x20000+i*16384;
    }
    auto obj=g.objects+1024;
    for(int i=0;i<128;i++)store<u16>(obj+8*i,512);
    int tile=0;
    auto sprite=[&](int id,int slot,int x,int y,bool flip=false) {
        const auto* data=file(id+1);
        memcpy(g.palette+1536+32*slot,file(id+2),32);
        unpack(file(id)+4,data-file(id)-4,0x50000);
        auto pixels=g.vram+0x50000;
        for(int i=0;i<data[18];i++,obj+=8) {
            u32 part=fetch<u32>(data+28+i*4);
            int shape=part>>28;
            constexpr int widths[]={8,16,32,64,16,32,32,64,8,8,16,32};
            constexpr int heights[]={8,16,32,64,8,8,16,32,16,32,32,64};
            int dx=x+(part&511);
            store<u16>(obj,((y+int(part>>14&255))&255)|((shape/4)<<14));
            store<u16>(obj+2,((flip?255-dx-widths[shape]:dx)&511)|((flip!=(slot==0))?4096:0)|((shape%4)<<14));
            store<u16>(obj+4,tile|2048|(slot<<12));
            int bytes=widths[shape]*heights[shape]/2;
            memcpy(g.vram+0x20000+128*tile,pixels,bytes);
            pixels+=bytes;
            tile+=(bytes+127)/128;
        }
    };
    for(bool flip:{false,true}) {
        sprite(1897,0,-41,-32,flip);
        sprite(1903,1,-51,-31,flip);
    }
    sprite(4097,2,0,0);
    sprite(945,3,0,0);
    background(g,base);
    tall.size={256,224};
    background(g,tall);
}

// ITC Avant Garde stores columns of 4-bit pixels and a separate advance table.
static constexpr char32_t accents[]=U"ÀÁÂÃÄÅÆÇÈÉÊËÌÍÎÏÑÒÓÔÕÖØŒŠÙÚÛÜÝŸŽàáâãäåæçèéêëìíîïñòóôõöøœšùúûüýÿžß";
static int glyph(const char*& s) {
    unsigned c=(unsigned char)*s++;
    if(c>=192) {
        int n=c<224?1:c<240?2:3;
        c&=127>>(n+1);
        while(n-- && (*s&192)==128)c=c*64+(*s++&63);
    }
    if(c>=32 && c<127)return c-32;
    if(c>=0xf000 && c<=0xf001)return 181+c-0xf000;
    for(int i=0;accents[i];i++)if(c==accents[i])return 96+i;
    if(c==0x2019)return '\''-32;
    if(c==0xb7)return '.'-32;
    return '?'-32;
}
static int measure(const string& label,int font) {
    auto f=file(font);
    int w=0;
    for(auto s=label.c_str();*s;)w+=f[fetch<u32>(f+10)+glyph(s)];
    return w;
}
int width(const string& label) {return measure(label,2233);}
static void print(Picture& image,int x,int y,int limit,string label,int color=normal,int font=2233,bool center=false) {
    const auto* f=file(font);
    int w=measure(label,font);
    if(w>limit) {
        int used=measure("...",font);
        auto s=label.c_str();
        while(*s) {
            auto start=s;
            used+=f[fetch<u32>(f+10)+glyph(s)];
            if(used>limit) {label.resize(start-label.c_str());label+="...";break;}
        }
        w=measure(label,font);
    }
    int end=std::min(image.size.w,x+limit);
    if(center)x+=std::max(0,limit-w)/2;
    for(auto s=label.c_str();*s && x<end;) {
        bool dot=s[0]==char(0xc2) && s[1]==char(0xb7),plus=*s=='+';
        int i=glyph(s),h=f[4],advance=f[fetch<u32>(f+10)+i];
        auto data=f+fetch<u32>(f+14)+fetch<u16>(f+16+2*i);
        int row=dot?y-h/4:y;
        for(int j=0;j<advance && x<end;j++,x++)for(int k=0;k<h;k++) {
            if(x<0 || row+k<0 || row+k>=image.size.h)continue;
            int pos=j*h+k;
            int ink=(data[pos/2]>>(pos%2*4))&15;
            // The cartridge draws + as a division sign. Join its two dots into a bar.
            if(plus && k && k+1<h && (data[(pos-1)/2]>>((pos-1)%2*4)&15) && (data[(pos+1)/2]>>((pos+1)%2*4)&15))ink=15;
            if(!ink)continue;
            unsigned v=fetch<u16>(file(color)+ink*2);
            u32 rgb=((v&31)<<19)|((v&992)<<6)|((v>>7)&248);
            image.pixels[(row+k)*image.size.w+x]=0xff000000|rgb|((rgb>>5)&0x070707);
        }
    }
}
void text(Picture& image,int x,int y,int limit,const string& label) {
    print(image,x,y,limit,label,normal,width(label)>limit?2234:2233);
}
static void centered(Picture& image,int y,const string& label,int color=normal,int font=2233) {
    print(image,25,y,image.size.w-50,label,color,font,true);
}
static void lines(Picture& image,int y,string label,int maxLines) {
    for(int i=1;i<=maxLines && !label.empty();i++) {
        size_t split=label.size();
        while(i<maxLines && measure(label.substr(0,split),2234)>image.size.w-52) {
            split=label.rfind(' ',split-1);
            if(split==string::npos || !split)break;
        }
        centered(image,y,label.substr(0,split),normal,2234);
        if(split>=label.size())break;
        label.erase(0,split+1);
        y+=15;
    }
}
void notice(const string& label) {
    std::lock_guard<std::mutex> lock(noticeLock);
    message=label;
    duration=300;
}
static std::atomic<bool> editing;
static std::mutex keyLock;
static std::u16string typed;
bool typing() {return editing;}
void type(char16_t ch) {
    std::lock_guard<std::mutex> lock(keyLock);
    if(editing && typed.size()<256)typed+=ch;
}
void push(Page page) {
    editing=bool(page.type);
    pages.push_back({std::move(page)});
}
void back() {
    if(pages.empty())return;
    if(pages.back().title=="DOWNLOADING")host::cancelDownload();
    pages.pop_back();
    editing=!pages.empty() && bool(pages.back().type);
}
bool active() {return !pages.empty();}
void pause() {pauseRequested=true;}
void confirm(const string& question,Action yes) {
    push({"CONFIRM",question,{{"No","",back},{"Yes","",[yes]{back();yes();}}}});
}

static string uppercase(const string& label) {
    std::u16string result;
    for(auto c:chart::utf16(label)) {
        if(c==u'ß') {result+=u"SS";continue;}
        if(c>='a' && c<='z')c-=32;
        else if(c>=128) {
            auto found=std::find(accents+32,accents+64,c);
            if(found!=accents+64)c=found[-32];
        }
        result+=c;
    }
    return chart::utf8(result);
}
static void paint() {
    auto& p=pages.back();
    upper.highway=false;
    upper.rows={};
    upper.size=video::target(video::UpperMenu);
    lower.size=video::target(video::LowerMenu);
    int dx=(upper.size.w-256)/2,dy=(lower.size.h-192)/2;
    for(int y=0;y<192;y++) {
        auto row=base.pixels+y*256;
        auto dest=upper.pixels+y*upper.size.w;
        std::copy_n(row,128,dest);
        for(int x=0;x<2*dx;x++)dest[128+x]=row[127-std::min(x,2*dx-1-x)];
        std::copy_n(row+128,128,dest+128+2*dx);
    }
    lower.rows={(unsigned char)dy,28,169};
    for(int y=0;y<lower.size.h;y++) {
        auto row=dy?tall.pixels+256*(y<96+dy?y:y+32-2*dy):base.pixels+256*y;
        std::copy_n(row,256,lower.pixels+256*y);
    }
    centered(upper,9,p.title,titleColor);
    centered(lower,9,p.title,titleColor);
    print(lower,2,179+2*dy,10,u8"\uf001",normal,1164);
    print(lower,16,177+2*dy,64,"BACK",normal,2234);
    int n=p.rows.size();
    if(n) {
        auto& row=p.rows[p.cursor];
        bool importing=p.title=="SONGS" && folder::busy();
        bool cancel=importing && p.cursor==5;
        centered(upper,56,cancel?"Cancel import":row.label,yellow);
        auto help=row.help.empty()?p.help:row.help;
        if(cancel)help="Stop conversion. Your original files are kept.";
        if(p.title=="SONGS") {
            auto detail=folder::detail(p.cursor);
            if(!detail.empty())help=detail;
            centered(upper,152,to_string(songs.size()-game->deletedSongs.size())+" songs on",normal,2234);
        }
        lines(upper,86,help,5);
        if(n>visible) {
            centered(lower,177+2*dy,to_string(p.cursor+1)+" / "+to_string(n),normal,2234);
            print(lower,177,177+2*dy,79,"L/R PAGE",normal,2234);
        } else {
            print(lower,186,179+2*dy,10,u8"\uf000",normal,1164);
            print(lower,200,177+2*dy,56,"SELECT",normal,2234);
        }
        int font=2233;
        for(auto& r:p.rows) {
            string label=uppercase(r.label);
            if(r.value)label+="  "+r.value();
            if(measure(label,font)>(n>=visible?168:198)) {font=2234;break;}
        }
        for(int i=p.first;i<std::min(n,p.first+visible);i++) {
            auto& r=p.rows[i];
            int y=rowY(n,i-p.first)+dy,ink=i==p.cursor?yellow:normal;
            string label=importing && i==5?"Cancel import":r.label;
            label=uppercase(label);
            if(!r.value)centered(lower,y,label,ink,font);
            else {
                auto value=r.value();
                if(p.title=="SONGS" && i<5 && measure(label+"  "+value,font)>198)
                    label=i==3?"DLC":uppercase(sources[i]);
                int w=std::min(130,measure(value,font));
                int inset=y-dy>=141?15:0;
                print(lower,26+inset,y,198-2*inset-w,label,ink,font);
                print(lower,230-inset-w,y,w,value,ink,font);
            }
        }
    } else lines(upper,80,p.help,5);
    if(p.draw)p.draw(upper,lower);
}
static constexpr char upgradeMessage[]="This version no longer includes the Unplugged songs. Add them in Options > Port settings > Songs. Your scores are safe.";
static void banner(Picture& image) {
    int rows=message==upgradeMessage && image.size.w<342?4:3;
    int y=192-10-15*rows;
    std::fill(image.pixels+image.size.w*y,image.pixels+image.size.w*192,0xff101939u);
    lines(image,y+5,message,rows);
}
void present(const Picture& top,const Picture& bottom,int changed) {
    static bool redraw=false;
    if(active()) {
        redraw=true;
        paint();
        std::lock_guard<std::mutex> lock(noticeLock);
        if(duration>0 && (pages.back().title=="SONGS" || message.find("Missing ")!=0)) {banner(upper);--duration;}
        video::present(upper,lower);
        return;
    }
    if(redraw) {changed=3;redraw=false;}
    const Picture *a=&top,*b=&bottom;
    if(video::optionsOpen) {
        lower=bottom;
        centered(lower,131+bottom.rows.pad,"PORT SETTINGS",option==3?yellow:normal);
        b=&lower;
    } else option=-1;
    std::lock_guard<std::mutex> lock(noticeLock);
    if(duration>0 && reachedMenu) {
        upper=top;
        banner(upper);
        --duration;
        changed|=1;
        a=&upper;
    }
    video::present(*a,*b,changed);
}

void keyboard(const string& title,string initial,int limit,bool digits,std::function<void(string)> done) {
    struct Edit {std::u16string value;int pos=0;bool shift=false;};
    auto edit=std::make_shared<Edit>(Edit{chart::utf16(initial)});
    std::u16string keys=digits?u"123456789<0!":u"1234567890qwertyuiopasdfghjkl.zxcvbnm'-/áéíóúñüçèà^ <!";
    int cols=digits?3:10,cell=digits?66:21;
    Page p{title,"X deletes. Start accepts."};
    p.type=[=](char16_t ch) {
        if(ch==8) {
            if(!edit->value.empty())edit->value.pop_back();
        } else if(int(edit->value.size())<limit && ((ch>='0' && ch<='9') ||
            (!digits && ((ch>=32 && ch<=126) || (ch>=192 && ch<=255)))))edit->value+=ch;
    };
    auto key=[=](int i) {
        auto label=chart::utf8(std::u16string(1,keys[i]));
        return edit->shift?uppercase(label):label;
    };
    p.draw=[=](Picture& top,Picture& bottom) {
        auto value=edit->value;
        while(value.size()>1 && measure(chart::utf8(value)+"_",2233)>200)value.erase(0,1);
        centered(top,54,chart::utf8(value)+"_",yellow);
        for(int i=0;i<int(keys.size());i++) {
            bool last=i>=50;
            int w=last?53:cell,x=last?22+(i-50)*w:(digits?29:23)+i%cols*w;
            int y=digits?47+29*(i/cols):34+21*(i/cols);
            auto c=keys[i];
            print(bottom,x,y+bottom.rows.pad,w,c=='!'?"OK":c==' '?"SPACE":c=='^'?"SHIFT":c=='<'?"DEL":key(i),
                edit->pos==i?yellow:normal,last?2234:2233,true);
        }
    };
    p.input=[=,type=p.type](int pressed,int touch) {
        int x=touch&255,y=touch>>8,n=keys.size();
        if((pressed&2) || (y>=169 && x<90)) {back();return;}
        int& pos=edit->pos;
        if(pressed&48)pos=(pos+n+(pressed&32?-1:1))%n;
        if(pressed&192) {
            int row=pos/cols,col=pos%cols;
            int next=(row+(pressed&64?-1:1)+(digits?4:6))%(digits?4:6);
            if(!digits && row==5)col=col*10/4;
            if(next==5)col=col*4/10;
            pos=next*cols+col;
        }
        int row=digits?(y-40)/29:(y-30)/21;
        int left=digits?29:row==5?22:23;
        int w=row==5?53:cell;
        if(y>=(digits?40:30) && y<156 && x>=left && x<left+w*(row==5?4:cols)) {
            pos=row*cols+(x-left)/w;
            pressed|=1;
        }
        auto c=keys[pos];
        if((pressed&8) || ((pressed&1) && c=='!')) {back();done(chart::utf8(edit->value));}
        else if((pressed&1024) || ((pressed&1) && c=='<'))type(8);
        else if((pressed&1) && c=='^')edit->shift=!edit->shift;
        else if(pressed&1)type(chart::utf16(key(pos))[0]);
    };
    push(std::move(p));
}

static string onOff(bool on) {return on?"ON":"OFF";}
static Row toggle(string label,string help,const char* key,int bit,int fallback) {
    auto get=[=]{return host::get(key,fallback);};
    return {label,help,[=]{host::set(key,get()^bit);},[=]{return onOff(get()&bit);}};
}
static void displayPage() {
    push({"DISPLAY","",{
        toggle("Fullscreen menus","Fill both screens in menus.","layout",1,7),
        toggle("Wide stage","Use a widescreen stage camera.","layout",2,7),
        toggle("Full highway","Stretch the lower note highway.","layout",4,7),
        {"FPS limit","Left or right changes the display limit.",{},[]{
            int fps=host::get("fps",60);
            return fps?to_string(fps):"OFF";
        },[](int d) {
            constexpr int rates[]={0,30,60,120};
            int i=std::find(rates,rates+4,host::get("fps",60))-rates;
            host::set("fps",rates[(i+4+d)%4]);
        }}
    }});
}
static void controlsPage() {
    Page p{"CONTROLS","",{toggle("Swap A/B and X/Y","Swap both pairs of controller buttons.","swapFace",1,0)}};
#ifndef __ANDROID__
    for(auto line:{"Arrows   D-pad","X / Z   A / B","S / A   X / Y","Q / W   L / R","Enter   Start",
                   "Shift   Select","Mouse   Stylus","Esc   Pause","F10   Two windows","F11   Fullscreen"})
        p.rows.push_back({line,"Windows keyboard and mouse"});
#endif
    push(std::move(p));
}
static bool updateSongs() {
    std::vector<u32> ids;
    for(auto& song:songs)if(!enabled[song.source] || hidden.count(song.id))
        ids.push_back(strtoul(song.id.c_str(),nullptr,16));
    if(ids.size()+5>songs.size()) {
        notice("Keep at least five songs.");
        return false;
    }
    game->deletedSongs=std::move(ids);
    return true;
}
static void saveHidden() {
    string list;
    for(auto& id:hidden)list+=id+" ";
    host::set("deletedSongs",list);
}
static void hideSongs() {
    Page p{"HIDE SONGS",""};
    for(auto& song:songs) {
        auto id=song.id;
        p.rows.push_back({song.title,song.artist+" / "+sources[song.source],[id]{
            if(game->band.mode) {notice("Leave the room before changing songs.");return;}
            if(!hidden.erase(id))hidden.insert(id);
            if(!updateSongs())hidden.erase(id);
            else saveHidden();
        },[id]{return hidden.count(id)?"HIDDEN":"SHOWN";}});
    }
    push(std::move(p));
}
static void editSongs() {
    if(game->band.mode)notice("Leave the room before editing.");
    else editorPage();
}
static void songsPage() {
    INFO("Songs: %u available, %u enabled",unsigned(songs.size()),unsigned(songs.size()-game->deletedSongs.size()));
    Page p{"SONGS",""};
    static const char* help[]={"Choose your LEGO Rock Band DS cartridge folder.",
        "Add Rock Band 3 DS (USA) as an .nds or .zip.",
        "Add a song pack or your readable Unplugged export.",
        "Add your readable DLC export or a song pack.",
        "Choose Edit songs to create or import a chart."};
    for(int i=0;i<5;i++) {
        string label=sources[i];
        if(counts[i])label+=" ("+to_string(counts[i])+")";
        p.rows.push_back({label,help[i],[i]{
            if(game->band.mode) {notice("Leave the room before changing songs.");return;}
            if(!counts[i]) {notice(help[i]);return;}
            enabled[i]=!enabled[i];
            if(!updateSongs())enabled[i]=!enabled[i];
            else {
                if(i==2)host::set(keys[3],int(enabled[3]));
                host::set(keys[i],int(enabled[i]));
            }
        },[i]{
            auto status=folder::status(i,counts[i]);
            return status.empty()?onOff(enabled[i]):status;
        }});
    }
    p.rows.push_back({"Add songs","Choose a folder. Restart to play new songs.",[]{
        if(folder::busy())folder::cancel();
        else host::pickFolder();
    }});
    p.rows.push_back({"Hide songs","Hide songs in Quickplay and setlists. Scores are kept.",hideSongs});
    p.rows.push_back({"Bring all back","Show all hidden songs.",[]{
        if(game->band.mode) {notice("Leave the room before changing songs.");return;}
        hidden.clear();updateSongs();saveHidden();notice("Hidden songs restored.");
    }});
    p.rows.push_back({"Edit songs","Create and edit songs.",editSongs});
    p.rows.push_back({"Get songs","Browse community songs.",getSongs});
    p.rows.push_back({"Restart","Load the selected sources.",[]{confirm("Restart now?",host::restart);}});
    push(std::move(p));
}
static void savePage() {
    Page p{"SAVE FILES",game->usa?"USA":"Europe"};
    for(bool load:{false,true})for(auto kind:{"sav","extra"}) {
        string action=string(load?"Import .":"Export .")+kind;
        p.rows.push_back({action,load?"Replace this file and restart. Export first to keep a backup.":"Save a copy of this file.",[=]{
            confirm(load?"Replace ."+string(kind)+" and restart?":action+"?",[=]{
                if(load)host::importFile(kind);else host::exportFile(kind);
            });
        }});
    }
    push(std::move(p));
}
static string address,code;
void joinRoom() {
    auto room=host::get("room","");
    auto split=room.find("  /  ");
    if(split!=string::npos) {
        push({"MULTIPLAYER","Use the same local network and song library.",{
            {"Address","",{},[room,split]{return room.substr(0,split);}},
            {"Room code","",{},[room,split]{return room.substr(split+5);}},
            {"Back","",back}
        }});
        return;
    }
    push({"MULTIPLAYER","",{
        {"Room","Choose Multiplayer in the game to host or find a room.",{},[]{return game->band.mode?"Local":"Offline";}},
        {"Address","Enter the host's local IPv4 address.",[]{
            keyboard("ADDRESS",address,15,false,[](string s){address=s;});
        },[]{return address;}},
        {"Room code","Enter the eight digits shown by the host.",[]{
            keyboard("ROOM CODE",code,8,true,[](string s){code=s;});
        },[]{return code;}},
        {"Join","Use Join Game first, then enter the host's details.",[]{
            if(game->band.mode!=Band::Scan) {notice("Choose Multiplayer > Join Game first.");return;}
            if(code.size()!=8 || address.empty()) {notice("Enter the address and eight-digit code.");return;}
            pages.clear();host::join(address,code);
        }}
    }});
}
static void portSettings() {
    push({"PORT SETTINGS","",{
        {"Display","Screen size and frame rate.",displayPage},
        {"Controls","Button layout.",controlsPage},
        {"Sync","Audio and control delay.",[]{
            if(game->band.mode)notice("Leave the room before calibration.");
            else syncPage();
        }},
        {"Songs","Add or hide songs.",songsPage},
        {"Save files","Import and export scores.",savePage},
        {"Multiplayer","Room address and code.",joinRoom},
        {"RetroAchievements","Online achievements.",retroPage},
        {"Achievements","View achievements.",awardsPage},
        {"Edit songs","Create and edit songs.",editSongs},
        {"Get songs","Browse community songs.",getSongs},
        {"About","Brick Stage version.",[]{push({"ABOUT","",{
            {"Brick Stage 0.7.0","Not affiliated with the LEGO Group, Harmonix or Warner Bros."},
            {"RetroAchievements","Achievement support by rcheevos."},
            {"PPSSPP at3","ATRAC decoding by PPSSPP at3 (LGPL)."},
            {"stb / dr_libs","Audio decoding by stb_vorbis and dr_libs."}
        }});}}
    }});
}
void init(GameData& g) {
    game=&g;
    glob=g.image+fetch<u32>(g.image+fetch<u32>(g.image+0x48));
    artwork();
    compose=present;
    editing=false;
    pages.clear();hidden.clear();songs.clear();address.clear();code.clear();
    lastKeys=heldFrames=duration=forwardFrames=forwardKeys=0;
    forwardTouch=-1;
    option=lastTouch=-1;
    video::optionsOpen=false;
    reachedMenu=false;
    checkMissing=true;
    convertedSources=0;
    pauseRequested=false;
    game->audioDelay=std::clamp(host::get("audioMs",0),-200,200);
    game->controlDelay=std::clamp(host::get("controlMs",0),-200,200);
    std::istringstream ids(host::get("deletedSongs",""));
    for(string id;ids>>id;)hidden.insert(id);
    std::fill_n(counts,5,0);
    string list;
    for(unsigned c:SongLibrary::catalog(g.image,g.songs)) {
        if(c<128)list+=char(c);
        else {
            if(c>=2048) {list+=char(224|(c>>12));list+=char(128|((c>>6)&63));}
            else list+=char(192|(c>>6));
            list+=char(128|(c&63));
        }
    }
    std::istringstream rows(list);
    Song song;
    string source;
    while(std::getline(rows,song.id,'\t') && std::getline(rows,source,'\t') &&
          std::getline(rows,song.title,'\t') && std::getline(rows,song.artist)) {
        song.source=source[0]-'0';
        if(song.source==2) {
            auto slot=g.songs->songIndex(strtoul(song.id.c_str(),nullptr,16));
            song.source=slot>=SongLibrary::official?4:SongLibrary::dlc(slot)?3:2;
        }
        counts[song.source]++;
        songs.push_back(song);
    }
    for(int i=0;i<5;i++)enabled[i]=host::get(keys[i],i==3?enabled[2]:1);
    if(!updateSongs()) {
        hidden.clear();std::fill_n(enabled,5,true);updateSongs();
        notice("Too few songs left. Showing all songs for now.");
    }
}

static bool mainMenu() {
    auto& port=game->ports[0];
    if(port.read(0)!=0xc0211f58 || port.read(4096)!=0xc0211e50 || port.read(4096+0x6c))return false;
    // Press Start shares the display mode, but only the main menu has all six label rows.
    int rows=0;
    for(int i=0;i<128;++i) {
        auto obj=game->objects+1024+i*8;
        int a=fetch<u16>(obj),y=(a&255)-33;
        if((a&768)!=512 && (fetch<u16>(obj+4)&3072)==3072 && y>=0 && y<=105 && y%21==0)
            rows|=1<<(y/21);
    }
    return rows==63;
}
static void notifications() {
    if(!reachedMenu) {
        if(!mainMenu())return;
        reachedMenu=true;
        INFO("Main menu");
    }
    std::lock_guard<std::mutex> lock(noticeLock);
    int converted=folder::converted();
    if(convertedSources!=converted) {
        if(message.find("Missing ")==0 || message==upgradeMessage)duration=0;
        int stored=host::get("missingSources",0);
        if(stored&converted)host::set("missingSources",stored&~converted);
        convertedSources=converted;
    }
    if(duration || folder::busy())return;
    message=folder::notice();
    if(!message.empty()) {
        duration=300;
        return;
    }
    if(checkMissing && !active() && mainMenu()) {
        checkMissing=false;
        int mask=0;
        for(int i=1;i<=3;i++)if(!counts[i] && !(converted&(1<<i)))mask|=1<<i;
        bool seen=host::get("upgrade070",0);
        bool upgrade=folder::upgrade(*game,mask,host::get("legacySongs",0),seen);
        if(!seen)host::set("upgrade070",1);
        if(upgrade || host::get("missingSources",0)!=mask) {
            host::set("missingSources",mask);
            if(mask) {
                message=upgrade?upgradeMessage:folder::missing(mask);
                duration=upgrade?600:360;
            }
        }
    }
}

static void navigate(int pressed,int touch) {
    int x=touch&255,y=touch>>8;
    auto& p=pages.back();
    if(p.type) {
        std::lock_guard<std::mutex> lock(keyLock);
        for(auto ch:typed)p.type(ch);
        typed.clear();
    }
    if(auto input=p.input) {input(pressed,touch);return;}
    if((pressed&2) || (y>=169 && x<90)) {back();return;}
    int n=p.rows.size();
    if(!n)return;
    if(pressed&192)p.cursor=(p.cursor+n+((pressed&64)?-1:1))%n;
    if(y>=169 && n>visible && x>150)pressed|=x<205?512:256;
    if(pressed&768)p.cursor=std::clamp(p.cursor+((pressed&512)?-visible:visible),0,n-1);
    p.first=std::clamp(p.first,p.cursor-visible+1,p.cursor);
    if(x>=16 && x<240)for(int i=0;i<std::min(n,visible);i++)
        if(abs(y-rowY(n,i)-7)<=rowStep(n)/2) {
            p.cursor=p.first+i;
            pressed|=1;
            break;
        }
    auto& r=p.rows[p.cursor];
    if((pressed&49) && r.adjust) {
        auto adjust=r.adjust;
        adjust((pressed&32) || (touch>=0 && x<128)?-1:1);
    } else if((pressed&1) || (r.value && (pressed&48))) {
        if(auto select=r.select)select();
    }
}
bool frame(int held,int touch) {
    host::pollSong();
    pollDownload();
    notifications();
    int pressed=held&~lastKeys,tap=lastTouch<0?touch:-1;
    if(lastKeys!=held)heldFrames=0;
    else if(++heldFrames>=24 && heldFrames%4==0)pressed|=held&1008;
    lastKeys=held;lastTouch=touch;
    if(forwardFrames>0 && video::optionsOpen) {
        --forwardFrames;
        return false;
    }
    forwardFrames=forwardKeys=0;
    forwardTouch=-1;
    if(pauseRequested.exchange(false)) {
        if(active())back();
        else push({"PAUSED","",{
            {"Resume","Return to the game.",back},{"Port settings","Adjust Brick Stage.",portSettings},
            {"Exit","Close Brick Stage.",[]{confirm("Exit Brick Stage?",host::exitApp);}}
        }});
    } else if(active())navigate(pressed,tap);
    else if(video::optionsOpen) {
        if(option<0)option=0;
        if(pressed&192)option=(option+((pressed&64)?3:1))%4;
        int y=tap>>8;
        if(y>=44 && y<152 && (tap&255)>=16 && (tap&255)<240) {
            option=(y-44)/27;pressed|=1;
        }
        if((pressed&4) || ((pressed&1) && option==3))portSettings();
        else if((pressed&2) || (y>=169 && (tap&255)<90))forwardKeys=2;
        else if(pressed&1)forwardTouch=128+256*(64+option*36);
        // The cartridge samples menus on alternate frames.
        if(forwardKeys || forwardTouch>=0)forwardFrames=2;
    }
    if(!active() || game->band.mode)return false;
    menu::present(upper,lower,3);
    return true;
}
}
