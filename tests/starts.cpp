// Link like quickplay.cpp, with runtime.cpp built using -DsongTime=gameTime.
// starts LEGO.nds RB3.nds PACK [first added index [count]]
#include "geometry.h"
#include "retro.h"
#include <cassert>
#include <cstdlib>
#include <fstream>
#include <memory>

static GameData g;
unsigned readPad() { return ~g.keys&4095; }
namespace video { void display(GameData&) { geometry().vertices.clear(); geometry().draws.clear(); } }
namespace sound { bool drain(); }
extern u32 gameTime(Task&,u32,bool);
static u32 player,clockAt;
u32 songTime(Task& c,u32 clock,bool judge) {
    if (judge) {
        player=c.r[10]-(c.g->usa?4:0);
        clockAt=clock;
    }
    return gameTime(c,clock,judge);
}

static auto readFile(const char* path) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    assert(f && f.tellg()>0);
    std::vector<u8> bytes(f.tellg());
    f.seekg(0);
    assert(f.read((char*)bytes.data(),bytes.size()));
    return bytes;
}
static u32 word(u32 a) { return g.main.get(a,4); }
static void step(int frames,int key=0) {
    for (int i=0;i<frames;++i) {
        g.keys=i<4?key:0;
        g.frame();
        sound::drain();
        assert(!g.failed);
    }
}
static u32 list(unsigned lane) { return word(word(player+0x4c)+8+4*lane); }
static u32 notes(unsigned lane) {
    const auto a=list(lane);
    return a+16*g.main.get(a,-2)+(g.main.get(a+2,2)&15);
}

static void phrase() {
    constexpr int keys[]={32,64,1024,1};
    // Leave ordinary notes alone so automatic capture doesn't skip the first phrase.
    const auto lane=word(player+0x238), start=notes(lane);
    const auto count=g.main.get(list(lane)+2,2)>>4;
    unsigned hits=0;
    assert(word(player+0x1b0)==0);
    for (unsigned i=0;i<count;++i) {
        const auto note=start+12*i;
        const auto flags=g.main.get(note+8,2);
        if (!(flags&128)) continue;
        while (int(word(clockAt))+8<int(word(note))) {
            assert(g.frames<20000);
            step(1);
        }
        assert(word(player+0x238)==lane);
        int press=0;
        for (int k=0;k<4;++k) if (g.main.get(note+10,1)&(1<<k)) press|=keys[k];
        step(4,press);
        ++hits;
        assert(word(player+0x150+4*lane)==hits);
        const auto meter=word(player+0x1b0);
        if (flags&4) {
            printf("phrase %u hits, meter 0 -> %u\n",hits,meter);
            assert(meter==1024);
            return;
        }
        assert(!meter);
    }
    assert(false);
}

static void checkCharts(SongLibrary& library,u32 glob,u32 records) {
    auto read=[&](u32 at) { return library.read(at); };
    auto target=[&](u32 at) {
        const u32 link=read(at);
        return at+16*s16(link)+((link>>16)&15);
    };
    for (unsigned song=0;song<72;++song) {
        const u32 row=records+128*(33+song);
        auto asset=[&](unsigned field) {
            const u16 id=read(row+field)>>(field%4*8);
            return glob+read(glob+4*id);
        };
        const u32 beat=asset(116),lane=read(beat+16)&255;
        assert(lane<4);
        std::vector<u32> beats;
        const u32 beatCount=read(beat+8)>>20,positions=target(beat+8);
        for (unsigned i=0;i<beatCount;++i) beats.push_back(read(positions+8*i));
        for (unsigned rank=0;rank<4;++rank) {
            const u32 link=asset(108+2*rank)+8+4*rank,table=target(link);
            assert((read(link)>>20)==1);
            u32 times[4];
            for (unsigned track=0;track<4;++track) {
                const u32 at=table+16*track,first=target(at+12);
                times[track^1]=read(first);
                if (song>=25) continue;
                const unsigned count=read(at+12)>>20;
                assert(count && count==read(at));
                unsigned total=0;
                for (unsigned n=0;n<count;++n) {
                    const u32 note=first+12*n,ms=read(note),hold=read(note+4);
                    assert(hold<=65535);
                    const auto units=std::upper_bound(beats.begin(),beats.end(),ms+hold)
                                    -std::upper_bound(beats.begin(),beats.end(),ms)+1;
                    assert(units==(read(note+8)>>24));
                    if (!song && rank==2 && track==2 && !n) assert(hold==407 && units==1);
                    total+=units;
                }
                assert(read(at+4)==total);
            }
            assert(times[lane]==*std::min_element(times,times+4));
        }
    }
    puts("288 starts and RB3 hold units checked");
}

int main(int argc,char** argv) {
    assert(argc>=4 && argc<=6);
    const auto rom=readFile(argv[1]),rb=readFile(argv[2]);
    auto pack=readFile(argv[3]);
    assert(rom.size()==1<<28 && rb.size()==rom.size());
    SongLibrary library;
    custom::addSong();
    assert(library.open(rom.data(),rb.data()) && library.count()==26);
    g.songs=&library;
    Task picker{};
    picker.g=&g;
    picker.r[9]=0x02001000;
    picker.put(picker.r[9]+16,49,4);
    extern u32 tourChoices(Task&);
    assert(tourChoices(picker)==25*16); // Custom songs appear only in Quickplay.
    custom::installed.clear();
    assert(library.open(rom.data(),nullptr,pack.data(),pack.size()));
    assert(library.open(rom.data(),rb.data()));
    assert(library.text(3*25).empty() && library.fullText(3*25).empty());
    auto* beat=pack.data()+fetch<u32>(pack.data()+12+276+8*9);
    auto link=fetch<u16>(beat+10);
    store<u16>(beat+10,(link&15)|16);
    assert(!library.open(rom.data(),nullptr,pack.data(),pack.size()));
    store<u16>(beat+10,link);
    for (unsigned slot : {5,9}) {
        auto* resource=pack.data()+fetch<u32>(pack.data()+12+276+8*slot);
        const u32 size=fetch<u32>(resource+4);
        store<u32>(resource+4,1u<<30);
        assert(!library.open(rom.data(),nullptr,pack.data(),pack.size()));
        store<u32>(resource+4,size);
    }
    assert(library.open(rom.data(),rb.data(),pack.data(),pack.size(),true));
    g.songs=&library;
    const auto catalog=SongLibrary::catalog(rom.data(),g.songs);
    assert(std::count(catalog.begin(),catalog.end(),u'\n')==97);
    const u32 glob=fetch<u32>(rom.data()+fetch<u32>(rom.data()+0x48));
    const auto file=[&](unsigned id) { return rom.data()+glob+fetch<u32>(rom.data()+glob+4*id); };
    const u32 records=glob+library.read(glob+2009*4);
    checkCharts(library,glob,records);
    unsigned shortened=0;
    for (unsigned i=0;i<72;++i) for (unsigned j=0;j<2;++j) {
        const auto& label=library.text(3*i+j);
        const auto& full=library.fullText(3*i+j);
        assert(catalog.find(std::u16string(full.begin(),full.end()-1))!=catalog.npos);
        const auto width=[&](unsigned id) {
            const auto font=file(id),widths=font+fetch<u32>(font+10);
            unsigned n=0;
            for (u16 c : label) if (c) n+=widths[c>=32 && c<=fetch<u16>(font+2)?c-32:45];
            return n;
        };
        assert(width(2234)<=197 && width(2233)<=(j?168:188));
        shortened+=label!=full;
    }
    printf("97 songs, 144 labels fit (%u shortened)\n",shortened);
    const unsigned first=argc>4?atoi(argv[4]):0, count=argc>5?atoi(argv[5]):72-first;
    assert(first+count<=72 && count);
    g.init(rom.data(),nullptr);
    step(1100);step(250,2048);step(120,8);step(230,1);step(150,1);
    auto menu=std::make_unique<GameData>();
    unsigned tested=0;
    step(25,128);step(25,128);
    for (unsigned tier=0;tier<5;++tier) {
        step(25,128);
        for (unsigned row=0;row<105;++row) {
            if (row>=25 && row<33) continue;
            const u32 record=records+128*row;
            if (library.read(record+76)!=tier) continue;
            const unsigned index=row-33;
            const bool compare=(first==0 && row==0) || (index==26 && index-first<count);
            auto play=[&](unsigned difficulty) {
                *menu=g;
                step(100,1);
                for (unsigned i=0;i<difficulty;++i) step(40,128);
                player=0;
                step(270,1);step(4,8);
                for (int i=0;i<500 && !player;++i) step(1);
                const auto id=word(g.dataAddress(0x2295414));
                assert(player && id==library.read(record) && word(g.dataAddress(0x2295418))==difficulty);
                const auto current=word(player+0x238);
                u32 times[4];
                for (int lane=0;lane<4;++lane) times[lane]=word(notes(lane));
                printf("%08x difficulty %u active %u times %u %u %u %u\n",id,difficulty,current,times[0],times[1],times[2],times[3]);
                fflush(stdout);
                assert(current<4 && times[current]==*std::min_element(times,times+4));
                if (compare) phrase();
                g=*menu;
                sound::reset();
            };
            if (compare || (row>=33 && index-first<count)) {
                // Portions for Foxes and Walkin' on the Sun open differently on Easy.
                if (index==5 || index==20) play(1);
                if (index==20) play(2);
                play(4);
                if (row>=33) ++tested;
                if (tested==count) return 0;
            }
            step(25,128);
        }
    }
    return 1;
}
