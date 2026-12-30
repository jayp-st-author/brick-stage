#pragma once
#include "game.h"
#include "songs.h"
#include <algorithm>
#include <cstring>
#ifdef __ANDROID__
#include <android/log.h>
#define INFO(...) __android_log_print(ANDROID_LOG_INFO,"BrickStage",__VA_ARGS__)
#else
#include <cstdio>
#define INFO(...) do{fprintf(stderr,__VA_ARGS__);fprintf(stderr,"\n");}while(0)
#endif

template<class T> inline T fetch(const u8* ptr) { T v; memcpy(&v,ptr,sizeof v); return v; }
template<class T> inline void store(u8* ptr,T v) { memcpy(ptr,&v,sizeof v); }
struct Port {
    u8 data[0x2000];
    u32 read(int a) const {return fetch<u32>(data+a);}
    u16 half(int a) const {return fetch<u16>(data+a);}
    void set(int a,u32 x){store(data+a,x);}
    void set16(int a,u16 x){store(data+a,x);}
    void signal(int id){set(0x214,read(0x214)|(1u<<id));}
    u32 fifo[16],cursor,used,last;
    u32 timer[4],ticks[4];
    u32 sector,remaining;
    u32 wait;
};
// Shared with Band.java, on the game thread. BLRP exchanges four 84-byte rows.
struct Band {
    enum { Off, Host, Scan, Join, Prompt };
    u8 mode,seat,mask,error,rows[4][84],tick;
};
static_assert(sizeof(Band)==341);
struct GameData {
    static constexpr unsigned cartridgeSaveBytes=512;
    static constexpr unsigned saveTagBytes=8;
    using Setlists=std::array<std::array<u32,3>,16>;
    static constexpr unsigned rb3ScoreBytes=SongLibrary::addedSongs*sizeof(SongLibrary::Progress);
    static constexpr unsigned unpluggedScoreBytes=SongLibrary::unpluggedSongs*sizeof(SongLibrary::Progress);
    static constexpr unsigned expandedSaveBytes=cartridgeSaveBytes+saveTagBytes+rb3ScoreBytes+
        sizeof(Setlists)+unpluggedScoreBytes;
    static_assert(expandedSaveBytes==1576); // JNI snapshot only. Storage splits it at 512.
    Band band;
    bool wireless();
    Task main,aux;
    Port ports[2];
    const u8* image;
    bool usa=false;
    // US ARM9 has shorter functions before these hook sites and a smaller data section.
    u32 dataAddress(u32 eu) const { return usa ? eu-0x1e0 : eu; }
    u32 audioAddress(u32 eu) const { return usa ? eu-0x1ec : eu; }
    SongLibrary* songs=nullptr;
    std::vector<u32> deletedSongs; // Song IDs left out of Quickplay and the Tour picker. Scores stay.
    bool deleted(u32 id) const { return std::find(deletedSongs.begin(),deletedSongs.end(),id)!=deletedSongs.end(); }
    int audioDelay=0, controlDelay=0;
    const u8* unpluggedArt=nullptr;
    std::array<SongLibrary::Progress,SongLibrary::maxAddedSongs> songProgress{};
    bool songProgressSaved=false;
    Setlists history{};
    unsigned tourLabel=0, tourLength=0;
    struct Result {
        u32 id,gig,difficulty,score,stars,hits[4],misses[4],phrases,streak;
    } result{};
    unsigned boosts=0;
    u32 totalAddress=0,displayTotal=0,originalTotal=0;
    bool mixedFinished=false,importedGig=false,retroPaused=false;
    void rememberSetlist();
    static bool validSave(const u8* bytes) {
        if (memcmp(bytes,"LEGOROCKBAND_00",16)) return false;
        u32 checksum=0;
        for (unsigned at=16;at<cartridgeSaveBytes;at+=4) checksum+=fetch<u32>(bytes+at);
        return checksum==0xffffffffu;
    }
    u8 ram[4194304],local[16384],fast[32768],work[65536],shared[32768];
    u8 palette[2048],objects[2048],vram[0xa4000],save[cartridgeSaveBytes];
    u8 *pages[1024],*textures[32],*colors[8];
    bool failed,dirty,swap;
    int line,touch;
    u32 keys,frames,writes,requests;
    u64 ticks;
    u32 spiCount,spiAddress,spiCommand,penData;
    u32 backupCmd,backupPos,backupIndex,backupStatus;
    void init(const u8* rom,const u8* previous);
    bool restoreSongProgress(const u8* bytes,unsigned length);
    bool restoreLegacySongProgress(const u8* bytes);
    unsigned copySave(u8* bytes) const;
    void mapVideo();
    void frame();
    void run(Task& c,int units);
    void transfer(Task& c,int when);
    void scan(bool sub);
    void wr(Task& c,u32 addr,u32 value,int size);
    u32 rd(Task& c,u32 addr);
    u8 *ptr(bool sub,u32 a);
    void fifoStatus();
    // Decoded progress and its packed save mirror inside the settings object.
    using ProgressWords=std::array<u32,(0x630-0x184)/4>;
    struct Exclusions {
        ProgressWords before{},after{};
        u32 original(unsigned i,u32 value) const {
            if(before[i]==after[i])return value;
            // Fans and studs are additive. Later legitimate earnings must still count.
            if(i<2 || i==0x338/4 || i==0x33c/4)
                return after[i]>before[i]?value-std::min(value,after[i]-before[i]):value;
            return value==after[i]?before[i]:value;
        }
    } excluded;
};
namespace video {
void command(GameData&,int,u32);
void matrix(GameData&);
void display(GameData&);
}
namespace sound {
void reset();
void mix(GameData&);
void write(GameData&,int,int);
extern unsigned monoBlocks,stereoBlocks;
}

