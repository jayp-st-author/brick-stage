#include "internal.h"
#include <cctype>
#include <map>

namespace importer {
namespace {
constexpr auto bad="The note chart is damaged or incomplete.";

struct Resource {
    Bytes bytes;
    explicit Resource(size_t size):bytes(size) {}
    int pos() const { return int(bytes.size()); }
    void word(u32 v) {
        for (int i=0;i<4;i++) bytes.push_back(uint8_t(v>>(8*i)));
    }
    void link(int start,int count,int at=-1) {
        if (at<0) { at=pos(); word(0); }
        int delta=start-at;
        check(delta>=-524288 && delta<524288 && count<4096,bad);
        u32 v=uint16_t(delta>>4) | (u32(delta&15)<<16) | (u32(count)<<20);
        memcpy(bytes.data()+at,&v,4);
    }
    Bytes finish(u32 tag) {
        while (pos()%4) bytes.push_back(0);
        u32 length=pos()-8;
        memcpy(bytes.data(),&tag,4);
        memcpy(bytes.data()+4,&length,4);
        word(tag);
        return std::move(bytes);
    }
};

std::string normalized(std::string s) {
    std::string result;
    for (unsigned char c:s) {
        if (c==0xb6) c='o';
        if (c==0xbc) c='u';
        if (c<128 && std::isalnum(c)) result+=char(std::tolower(c));
    }
    return result;
}
}

Chart::Chart(const Song& song,const Bytes& b,bool rbu) {
    double last=0;
    auto readNotes=[&](auto& rows,size_t pos,u32 count,size_t limit) {
        check(count && count<4096 && pos<=limit && count*20<=limit-pos,bad);
        for (u32 i=0;i<count;i++) {
            auto n=get<Note>(b,pos+i*20);
            check(n.ms>=0 && n.ms<800000 && n.tick<1400000 && (n.lane&15) &&
                  (rows.empty() || (n.ms>=rows.back().ms && n.tick>=rows.back().tick)),bad);
            rows.push_back(n);
            last=std::max(last,double(n.ms)+(n.mode&2?0:n.length));
        }
    };
    if (rbu) {
        auto label=[&](int at) {
            std::string s((const char*)b.data()+at,48);
            return normalized(s.substr(0,s.find('\0')));
        };
        size_t pos=244;
        check(b.size()>=pos && get(b,0)==2 && label(4)==normalized(song.title) &&
              label(52)==normalized(song.artist),"The chart does not match this song.");
        auto word=[&]() { u32 v=get(b,pos); pos+=4; return v; };
        auto table=[&](int stride,size_t limit) {
            u32 count=word();
            check(pos<=limit && count<=(limit-pos)/stride,bad);
            pos+=count*stride;
            return count;
        };
        struct Tempo { float ms; u32 tick,usec; };
        std::vector<Tempo> tempos;
        u32 count=word();
        for (u32 i=0;i<count;i++,pos+=12) {
            auto t=get<Tempo>(b,pos);
            check(t.ms>=0 && t.ms<800000 && t.usec && t.usec<=4000000 &&
                  (i?t.tick>tempos.back().tick:!t.tick),bad);
            tempos.push_back(t);
        }
        check(!tempos.empty(),bad);
        count=word();
        check(count>=2 && count<4096,bad);
        for (u32 i=0;i<count;i++) {
            u32 tick=word(), down=word();
            const auto& t=*std::prev(std::upper_bound(tempos.begin(),tempos.end(),tick,
                [](u32 v,Tempo tempo){return v<tempo.tick;}));
            double time=t.ms+double(tick-t.tick)*t.usec/480000;
            check(time<800000 && down<=1,bad);
            int ms=lrint(time);
            check(beats.empty() || ms>beats.back(),bad);
            beats.push_back(ms);
            if (down) bars.push_back(ms);
        }
        check(!bars.empty(),bad);
        table(16,b.size());
        for (auto& rank:notes) {
            u32 size=word();
            check(size<=b.size()-pos,bad);
            size_t limit=pos+size;
            for (auto& rows:rank) {
                u32 n=table(20,limit);
                readNotes(rows,pos-n*20,n,limit);
            }
            for (int stride:{16,20}) for (int i=0;i<4;i++) table(stride,limit);
            check(pos==limit,bad);
        }
        check(pos==b.size(),bad);
    } else {
        // Only the active difficulty in each snapshot has authored overdrive flags.
        for (int rank=0;rank<4;rank++) {
            int dir=0x1f80+64*rank;
            size_t start=get(b,dir), size=get(b,dir+4), limit=get(b,dir+8);
            check(start>=0x4800 && start+size==limit && limit<=b.size(),bad);
            auto field=[&](size_t at) { check(at+4<=size,bad); return get(b,start+at); };
            auto pointer=[&](size_t at) {
                size_t offset=field(at)-0x096e9a80u;
                check(offset<size,bad);
                return offset;
            };
            for (int t=0;t<4;t++) {
                size_t holder=pointer(pointer(pointer(0x2a0+4*t))+8);
                u32 count=field(holder+16);
                check(count<=field(holder+12),bad);
                readNotes(notes[rank][t],start+pointer(holder+8),count,limit);
            }
        }
    }
    end=lrint((last+400)*rate/1000);
}

int Chart::write(Assets& assets,int samples) {
    int ms=lrint(samples*1000./rate), expert=0;
    for (auto& part:notes[3]) expert+=int(part.size());
    if (beats.empty()) {
        std::map<int,double> timing{{0,0}};
        for (auto& part:notes[3]) for (auto& n:part) timing[n.tick]=n.ms;
        for (int tick=0;tick<=timing.rbegin()->first;tick+=480) {
            auto b=timing.lower_bound(tick);
            double t=b->second;
            if (b->first!=tick) {
                auto a=std::prev(b);
                t=a->second+(b->second-a->second)/(b->first-a->first)*(tick-a->first);
            }
            beats.push_back(lrint(t));
        }
        check(beats.size()>=2 && std::is_sorted(beats.begin(),beats.end()),bad);
        int spacing=std::max(160,beats.back()-beats[beats.size()-2]);
        while (beats.back()<ms+750) beats.push_back(beats.back()+spacing);
        for (size_t i=0;i<beats.size();i+=4) bars.push_back(beats[i]);
    } else if (beats.back()<ms+750) beats.push_back(ms+750);

    Resource beat(20);
    beat.link(20,int(beats.size()),8);
    beat.link(20+8*int(beats.size()),1,12);
    for (int time:beats) {
        beat.word(time);
        beat.word(std::binary_search(bars.begin(),bars.end(),time));
    }
    // Eleven multiplayer masks, each pointing to empty per-player windows.
    Resource leaves(0);
    int base=beat.pos()+66;
    for (int mask=3;mask<16;mask++) if (mask&(mask-1)) {
        int start=leaves.pos();
        for (int bit:{1,2,4,8}) if (mask&bit) {
            leaves.word(0);
            leaves.bytes.insert(leaves.bytes.end(),{uint8_t(bit),0});
        }
        beat.link(base+start,(leaves.pos()-start)/6);
        beat.bytes.insert(beat.bytes.end(),{uint8_t(mask),0});
    }
    beat.bytes.insert(beat.bytes.end(),leaves.bytes.begin(),leaves.bytes.end());
    assets[9]=beat.finish(0x23b27427);

    Resource events(16);
    events.link(16,5,8);
    for (int value:{0,0,7,ms-400,0,0,ms-400,0,3,ms-180,0,2,ms-24,0,1}) events.word(value);
    assets[10]=events.finish(0x728aedbd);

    for (int rank=0;rank<4;rank++) {
        Resource r(24);
        struct Record { int start,count,score,measures; } records[5]={};
        for (int track=0;track<5;track++) {
            auto& rows=notes[rank][track==4?2:track];
            auto& rec=records[track];
            rec.start=r.pos();
            rec.count=int(rows.size());
            auto previous=bars.end();
            for (int i=0;i<rec.count;i++) {
                auto n=rows[i];
                int time=lrint(n.ms), length=n.length;
                if (!track || (n.mode&2) || length<120) length=0;
                else if (i+1<rec.count) length=std::min(length,int(double(rows[i+1].ms)-n.ms));
                int score=1+int(std::upper_bound(beats.begin(),beats.end(),time+length)-
                                std::upper_bound(beats.begin(),beats.end(),time));
                check(score<=255,bad);
                auto bar=std::upper_bound(bars.begin(),bars.end(),time);
                if (!i || bar!=previous) rec.measures++;
                previous=bar;
                rec.score+=score;
                int style=n.flags&0x04000000?132:n.flags&0x02000000?128:0;
                if (style==128 && (i+1==rec.count || !(rows[i+1].flags&0x02000000))) style=132;
                r.word(time);
                r.word(length);
                r.word(style|((n.lane&15)<<16)|(u32(score)<<24));
            }
        }
        int anchor=r.pos();
        for (int t:{4,0,1,2,3}) {
            auto rec=records[t];
            r.word(rec.count); r.word(rec.score); r.word(rec.measures);
            r.link(rec.start,rec.count);
        }
        r.link(anchor,1);
        r.link(anchor+16,1,8+4*rank);
        assets[5+rank]=r.finish(0xdc06f989);
    }
    double density=expert*250./ms;
    return (density>=1.9)+(density>=2.6)+(density>=3.35)+(density>=4.15);
}
}
