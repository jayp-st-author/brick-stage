#include "awards.h"
#include "runtime.h"
#include <deque>
#include <fstream>
#include <numeric>
#ifdef _WIN32
#include <windows.h>
#endif

namespace awards {
namespace fs=std::filesystem;
namespace {
constexpr unsigned count=SongLibrary::official;
struct State {
    u32 version=0x03445741,earned=0;
    u8 difficulties[count]{},stars[count]{};
    GameData::Exclusions excluded;
    u32 cartridge=0,seeded=0,previous=0;
    GameData::Exclusions prior;
    u32 crc=0;
} state;
static_assert(sizeof(State)==168+4*sizeof(GameData::ProgressWords));
GameData* pausedGame;
GameData::ProgressWords before;
bool tracking,between,settling;
struct Song { bool installed; unsigned era,genre; };
Song catalog[count];
bool editor;
fs::path file;
bool first;
std::vector<Award> rows;
std::deque<std::string> notices;

u32 checksum(const u8* bytes=reinterpret_cast<const u8*>(&state),unsigned size=offsetof(State,crc)) {
    u32 crc=~0u;
    for(unsigned i=0;i<size;++i) {
        crc^=bytes[i];
        for(int bit=0;bit<8;++bit)crc=(crc>>1)^(crc&1?0xedb88320u:0);
    }
    return ~crc;
}

bool save() {
    if(file.empty())return false;
    auto tmp=file;
    tmp+=".new";
    state.crc=checksum();
    std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(&state),sizeof state);
    out.close();
    if(!out)return false;
#ifdef _WIN32
    return MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
#else
    return std::rename(tmp.c_str(),file.c_str())==0;
#endif
}

bool dlc(unsigned i) {
    // Unplugged slots are alphabetical, including the six DLC tracks.
    switch(i-25) {
    case 3:case 12:case 16:case 24:case 35:case 36:return true;
    default:return false;
    }
}

void install(GameData& g) {
    std::fill_n(catalog,count,Song{});
    editor=false;
    if(!g.songs)return;
    auto& lib=*g.songs;
    const u32 glob=fetch<u32>(g.image+fetch<u32>(g.image+0x48));
    const u32 records=glob+lib.read(glob+4*2009);
    for(unsigned i=0;i<lib.count();++i) {
        unsigned slot=lib.songIndex(lib.songHash(i));
        if(slot>=count){editor=true;continue;}
        u32 row=records+(SongLibrary::originalSongs+i)*128;
        catalog[slot]={true,lib.read(row+84),lib.read(row+80)};
    }
}

void evaluate(const GameData::Result& result,unsigned boosts,bool mixed,bool own,bool announce) {
    const auto r=own?GameData::Result{}:result;
    unsigned installed[3]{},done[3]{},played=0,fives=0,all=0,best=0,eras=0,allEras=0,genres=0,allGenres=0;
    for(unsigned i=0;i<count;++i) {
        if(!catalog[i].installed)continue;
        unsigned source=i<25?0:dlc(i)?2:1;
        ++installed[source];
        ++all;
        allEras|=1u<<catalog[i].era;
        allGenres|=1u<<catalog[i].genre;
        if(!state.difficulties[i])continue;
        ++done[source];
        ++played;
        fives+=state.stars[i]>=5;
        best=std::max(best,unsigned(__builtin_popcount(state.difficulties[i]&30)));
        eras|=1u<<catalog[i].era;
        genres|=1u<<catalog[i].genre;
    }
    rows.clear();
    auto add=[&](unsigned id,const char* title,const char* desc,unsigned points,unsigned value,
                 unsigned goal=1,bool available=true,bool hidden=false) {
        u32 bit=1u<<id;
        if(available && value>=goal && !(state.earned&bit)) {
            state.earned|=bit;
            if(announce)notices.emplace_back(std::string("Unlocked: ")+title);
        }
        bool earned=state.earned&bit;
        bool secret=hidden && !earned;
        std::string progress;
        if(!earned && !available)progress="Source unavailable";
        else if(!earned && goal>1)progress=std::to_string(value)+"/"+std::to_string(goal);
        rows.push_back({id,secret?"Secret encore":title,secret?"Keep playing to reveal this award.":desc,
                        points,earned,earned||available,progress});
    };
    add(0,"First Brick","Finish an added song.",5,played,1,all);
    add(1,"Marquee Lights","Earn five stars on an added song.",10,fives,1,all);
    add(2,"Opening Act","Finish five different added songs.",10,played,5,all>=5);
    add(3,"Full House","Finish 15 different added songs.",15,played,15,all>=15);
    add(4,"Road Crew","Finish 30 different added songs.",20,played,30,all>=30);
    add(5,"Third Time Loud","Finish all Rock Band 3 songs.",25,done[0],25,installed[0]==25);
    add(6,"Disc Jockey","Finish all Unplugged disc songs.",30,done[1],41,installed[1]==41);
    add(7,"Bonus Tracks","Finish all six Unplugged DLC songs.",15,done[2],6,installed[2]==6);
    add(8,"Constellation","Five stars on ten different added songs.",25,fives,10,all>=10);
    add(9,"Star Ceiling","Five stars on every installed added song.",50,fives,all,all);
    const unsigned hits=std::accumulate(r.hits,r.hits+4,0u);
    bool clean=hits && !std::accumulate(r.misses,r.misses+4,0u);
    add(10,"Snap Fit","No misses on Easy.",10,clean && r.difficulty==1,1,all);
    add(11,"Tight Fit","No misses on Medium.",15,clean && r.difficulty==2,1,all);
    add(12,"Locked In","No misses on Hard.",25,clean && r.difficulty==3,1,all);
    add(13,"Flawless Build","No misses on Expert.",40,clean && r.difficulty==4,1,all);
    add(14,"Click Click","Reach a 25-note streak.",5,r.streak>=25,1,all);
    add(15,"Brick by Brick","Reach a 100-note streak.",15,r.streak>=100,1,all);
    add(16,"No Loose Ends","Reach a 250-note streak.",30,r.streak>=250,1,all);
    add(17,"Stairway","Finish the same song on Easy, Medium, Hard and Expert.",25,best,4,all);
    add(18,"Time Machine","Finish one song from each decade, 1960s to 2000s.",20,
        __builtin_popcount(eras),5,allEras==31);
    add(19,"Record Store","Finish one song in every installed genre.",20,
        __builtin_popcount(genres),__builtin_popcount(allGenres),all);
    add(20,"Odd Couple","Finish a Tour setlist mixing original and added songs.",15,mixed,1,all);
    add(21,"Power Switch","Use Overdrive and finish the song.",5,boosts>0,1,all);
    add(22,"Power Grid","Use Overdrive three times in one song.",15,boosts>=3,1,all);
    add(23,"Four Corners","Hit notes on all four instruments in one song.",10,
        *std::min_element(r.hits,r.hits+4)>0,1,all);
    add(24,"Crowd Surf","Score 50,000 in one song.",10,r.score>=50000,1,all);
    add(25,"Raise the Roof","Score 150,000 in one song.",20,r.score>=150000,1,all);
    add(26,"Spare Battery","Earn five stars without Overdrive.",20,r.stars>=5 && !boosts,1,all,true);
    add(27,"One Short","Finish with exactly one missed note.",5,
        hits && std::accumulate(r.misses,r.misses+4,0u)==1,1,all,true);
    add(28,"Made at Home","Finish a song from the editor.",10,own,1,editor);
    add(29,"Signed Copy","Five stars on a song from the editor.",20,own && result.stars>=5,1,editor);
}
}

void load(const fs::path& path) {
    file=path;
    state={};
    pausedGame=nullptr;
    rows.clear();
    notices.clear();
    tracking=between=settling=false;
    first=true;
    std::error_code error;
    if(!fs::exists(file,error) && !error)return;
    std::ifstream in(file,std::ios::binary);
    if(in) {
        in.read(reinterpret_cast<char*>(&state),sizeof state);
        if(in && in.peek()==EOF && !in.bad() && state.version==State{}.version && state.crc==checksum())return;
        // Older files ended with the checksum just before the new fields.
        constexpr unsigned v1=offsetof(State,cartridge),v2=offsetof(State,previous);
        auto bytes=reinterpret_cast<const u8*>(&state);
        if(!in.bad() && ((in.gcount()==v1+4 && state.version==0x01445741 && state.cartridge==checksum(bytes,v1)) ||
                         (in.gcount()==v2+4 && state.version==0x02445741 && state.previous==checksum(bytes,v2)))) {
            if(state.version==0x01445741)state.cartridge=0;
            state.version=State{}.version;
            state.previous=state.cartridge;
            return;
        }
        state={};
        if(!in.bad()) {
            in.close();
            auto bad=file;
            bad+=".bad";
            for(int n=1;fs::exists(bad,error) && !error;++n) {
                bad=file;
                bad+=".bad."+std::to_string(n);
            }
            if(!error)fs::rename(file,bad,error);
            if(!error) {
                notices.emplace_back("Damaged awards file kept as "+bad.filename().string());
                return;
            }
        }
    }
    file.clear();
    notices.emplace_back("Could not read awards. Progress is temporary.");
}

bool paused() {return pausedGame!=nullptr;}

void resume(bool keepDeductions) {
    if(!pausedGame)return;
    auto& g=*pausedGame;
    if(!keepDeductions)state.excluded={};
    else {
        // Clamp the debt once, so the very next legitimate fan or stud counts.
        for(unsigned i:{0u,1u,0x338u/4,0x33cu/4}) {
            u32 total=fetch<u32>(g.save+((i==0 || i==0x33c/4)?0x84:0x80));
            state.excluded.before[i]=state.excluded.original(i,total);
            state.excluded.after[i]=total;
        }
    }
    state.prior={};
    state.previous=state.cartridge=checksum(g.save,sizeof g.save);
    g.excluded=state.excluded;
    g.retroPaused=false;
    pausedGame=nullptr;
    if(!save()) {
        state.crc=0;
        notices.emplace_back("Could not save awards.");
    }
}

void frame(GameData& g) {
    if(first) {
        u32 crc=checksum(g.save,sizeof g.save);
        // Both hosts persist the cartridge after this frame writes the awards.
        if(state.previous==crc && state.cartridge!=crc) {
            state.excluded=state.prior;
            state.cartridge=crc;
            state.prior={};
        }
        if(state.excluded.before==state.excluded.after)state.cartridge=crc;
        g.retroPaused=state.cartridge!=crc;
        g.excluded=g.retroPaused?GameData::Exclusions{}:state.excluded;
        if(g.retroPaused) {
            pausedGame=&g;
            notices.emplace_back("RetroAchievements paused. See Options > Port settings > RetroAchievements.");
        }
    }
    const auto* progress=g.ram+(g.dataAddress(0x2295594)&0x3fffff);
    if(g.tourLabel) {
        const auto* tour=g.ram+(g.dataAddress(0x2295a40)&0x3fffff);
        bool playing=fetch<u32>(g.ram+(g.dataAddress(0x2174d68)&0x3fffff));
        bool stage=playing || fetch<u32>(g.ram+(g.dataAddress(0x2174d90)&0x3fffff));
        // There is one empty frame between gameplay and the results scene.
        if(tracking && ((!stage && between) || fetch<u32>(tour-4)!=g.tourLength)) {
            tracking=false;
            g.tourLabel=0;
        } else if(playing && !fetch<u32>(tour)) {
            memcpy(before.data(),progress,sizeof before);
            tracking=true;
        }
        between=!stage;
    }
    // The cartridge credits currency on the frame after it records the setlist.
    bool settled=g.importedGig || settling;
    settling=settled && tracking && g.dirty && (g.importedGig || !GameData::validSave(g.save));
    g.importedGig=false;
    if(settled && tracking && !settling && !g.retroPaused) {
        for(unsigned i=0;i<before.size();++i) {
            u32 value=fetch<u32>(progress+4*i);
            if(value==before[i] || (value==g.excluded.after[i] && before[i]==g.excluded.before[i]))continue;
            g.excluded.before[i]=g.excluded.original(i,before[i]);
            g.excluded.after[i]=value;
        }
    }
    if(!g.tourLabel && !settling)tracking=false;
    bool bind=!g.retroPaused && (settled || g.dirty) && GameData::validSave(g.save);
    if(bind) {
        u32 crc=checksum(g.save,sizeof g.save);
        if(state.cartridge!=crc) {
            state.previous=state.cartridge;
            state.prior=state.excluded;
            state.cartridge=crc;
        }
        state.excluded=g.excluded;
        bind=state.excluded.before!=state.excluded.after;
    }
    auto result=g.result;
    g.result={};
    bool mixed=g.mixedFinished;
    g.mixedFinished=false;
    if(!first && !result.id && !settled && !mixed && !bind)return;
    unsigned highScore=0;
    if(first) {
        install(g);
        // Both hosts check .extra only when an official pack is enabled.
        // The saved rating is the difficulty of the best score, not its star count.
        if(!state.seeded && g.songs)for(unsigned i=0;i<count;++i) {
            if(catalog[i].installed)state.seeded=1;
            auto& s=g.songProgress[i];
            if(s.played || s.score)state.difficulties[i]|=s.score && s.rating<=4?1u<<s.rating:32;
            if(catalog[i].installed && !g.songs->isEdited(i))highScore=std::max(highScore,s.score);
        }
    }
    unsigned slot=g.songs?g.songs->songIndex(result.id):count;
    bool own=g.songs && slot>=count && slot<SongLibrary::maxAddedSongs;
    if(slot<count && result.difficulty<=4 && result.stars<=6) {
        if(g.songs->isEdited(slot))result.score=result.stars=0;
        state.difficulties[slot]|=1u<<result.difficulty;
        state.stars[slot]=std::max(state.stars[slot],u8(result.stars));
    } else if(!own) {
        if(!first && !settled && !mixed && !bind)return;
        result={};
    }
    if(!result.id)result.score=highScore;
    evaluate(result,result.id && !own?g.boosts:0,mixed,own,!first);
    if(state.crc!=checksum() && !file.empty() && !save()) {
        notices.emplace_back("Could not save awards.");
        state.crc=0;
    }
    first=false;
}

const std::vector<Award>& list() { return rows; }
std::optional<std::string> takeNotice() {
    if(notices.empty())return {};
    auto text=std::move(notices.front());
    notices.pop_front();
    return text;
}
}
