#include "songs.h"
#include "runtime.h"
#include <numeric>
#include <zlib.h>

namespace {
constexpr u32 romSize=256*1024*1024;
constexpr u32 rb3Glob=0x174e00, rb3Cpk=0x19c5400;
constexpr u32 firstLabel=0x4000;
constexpr u32 align(u32 size,u32 boundary) { return (size+boundary-1)&~(boundary-1); }
u32 be16(const u8* p) { return (u32(p[0])<<8)|p[1]; }
u32 be32(const u8* p) { return (be16(p)<<16)|be16(p+2); }

bool validIndex(const u8* glob,u32 count,u32 length) {
    u32 end=count*4;
    if (fetch<u32>(glob)!=end) return false;
    for (u32 i=1;i<count;++i) {
        u32 next=fetch<u32>(glob+i*4);
        if (next<end || next>length) return false;
        end=next;
    }
    return end==length;
}

// DS relative vectors pack a signed 20-bit displacement around a 12-bit count.
int relative(const u8* data,int at) {
    return at+16*fetch<s16>(data+at)+(data[at+2]&15);
}

struct Font {
    const u8* data;
    unsigned width(const std::vector<u16>& label) const {
        const auto* widths=data+fetch<u32>(data+10);
        unsigned pixels=0;
        for (u16 ch : label) {
            if (!ch) break;
            pixels+=widths[ch>=32 && ch<=fetch<u16>(data+2)?ch-32:45];
        }
        return pixels;
    }
};

std::vector<u16> fitLabel(std::vector<u16> label,Font small,Font large,unsigned limit) {
    const auto fits=[&] { return small.width(label)<=197 && large.width(label)<=limit; };
    for (auto& ch : label) if ((ch && ch<32) || (ch>=0xe000 && ch<0xf000)) ch=' ';
    if (fits()) return label;
    label.pop_back();
    for (size_t i=1;i+1<label.size();++i) {
        if ((label[i]==' ' && ((label[i+1]=='(' && label.back()==')') ||
             (label[i+1]=='-' && i+2<label.size() && label[i+2]==' '))) ||
            (label[i]==':' && label[i+1]==' ')) {
            label.resize(i);
            if (fits()) { label.push_back(0); return label; }
            break;
        }
    }
    label.insert(label.end(),{'.','.','.',0});
    do {
        label.erase(label.end()-5);
        if (label.size()>4 && label[label.size()-5]>=0xd800 && label[label.size()-5]<=0xdbff)
            label.erase(label.end()-5);
    } while (label.size()>4 && (!fits() || label[label.size()-5]==' '));
    return label;
}

bool readLabel(const u8* data,u32 size,u32 count,u32 id,std::vector<u16>& result) {
    if (id>=count || size<4*(2*count+1)) return false;
    data+=4*count;
    size-=4*count;
    const u32 codes=fetch<u32>(data);
    if (codes<8 || codes>size-4*(count+1)) return false;
    const u32 start=fetch<u32>(data+codes+4*id), end=fetch<u32>(data+codes+4*(id+1));
    if (start>=end || end>size) return false;
    result.clear();
    u16 node=256, low=0;
    bool second=false;
    // The cartridge's text table stores a Huffman tree for UTF-16LE bytes.
    for (u32 i=start;i<end;++i) {
        for (unsigned bit=0;bit<8;++bit) {
            const u32 child=4+4*(node-256)+2*((data[i]>>bit)&1);
            if (child+2>codes) return false;
            node=fetch<u16>(data+child);
            if (node>=256) continue;
            if (second) {
                result.push_back(low | (node<<8));
                if (!result.back()) return result.size()>1;
                if (result.size()>=511) return false;
            } else low=node;
            second=!second;
            node=256;
        }
    }
    return false;
}
}

bool SongLibrary::open(const u8* lego,const u8* rockBand3,const u8* pack,size_t packSize,bool covers) {
    regions.clear();
    active.clear();
    songHashes.fill(0);
    blocks.fill(0);
    for (auto& label : labels) label.clear();
    for (auto& label : fullLabels) label.clear();
    current=0;
    auto file=[](const u8* glob,u32 id) {
        const u32 start=fetch<u32>(glob+4*id), end=fetch<u32>(glob+4*(id+1));
        return Entry{glob+start,end-start};
    };
    constexpr unsigned packHeader=12, packRow=20+128*2+assetsPerSong*8;
    const unsigned rb3Count=rockBand3?addedSongs:0;
    unsigned packCount=0;
    if (pack) {
        if (packSize<packHeader || packSize>0x50000000 || memcmp(pack,"BRKSONG1",8)) return false;
        packCount=fetch<u32>(pack+8);
        if (!packCount || packCount>unpluggedSongs || packSize<packHeader+packCount*packRow) return false;
    }
    const unsigned shipped=rb3Count+packCount;
    auto installed=custom::list();
    custom::originals.clear();
    own.clear();
    edited.clear();
    for (auto& s:installed) if (s.base.empty() && own.size()<64) {
        Own item;
        if (!chart::encode(s,item.parts) || !custom::assets(s,item.stems)) continue;
        item.song=std::move(s);
        own.push_back(std::move(item));
    }
    const unsigned countAdded=shipped+own.size();
    if (!countAdded) return !rockBand3 && !pack && !installed.empty();
    const auto* sourceGlob=rockBand3?rockBand3+rb3Glob:nullptr;
    const u32 legoFat=fetch<u32>(lego+0x48);
    if (legoFat>romSize-sizeof fat) return false;
    const u32 legoGlob=fetch<u32>(lego+legoFat);
    if (legoGlob<legoFat+sizeof fat || legoGlob>romSize-240125148) return false;
    const auto* targetGlob=lego+legoGlob;
    if (!validIndex(targetGlob,originalFiles+1,240125148)) return false;
    auto targetRecords=file(targetGlob,2009);
    auto targetHeaders=file(targetGlob,2008);
    auto legoText=file(targetGlob,1405);
    const Font small{file(targetGlob,2234).data},large{file(targetGlob,2233).data};
    // The 250px difficulty card reserves up to 62px for Title and 82px for
    // Artist across languages. Tour's smaller font has a 197px setlist box.
    constexpr unsigned limits[]={188,168};
    if (targetRecords.size<originalSongs*128 || targetHeaders.size<23*8) return false;

    // The two CRI ITOC tables use 16-bit and 32-bit sizes respectively.
    std::array<Entry,207> streams{};
    Entry sourceRecords{}, text{};
    if (sourceGlob) {
        if (!validIndex(sourceGlob,4164,25495000)) return false;
        sourceRecords=file(sourceGlob,714);
        text=file(sourceGlob,431);
        const auto* cpk=rockBand3+rb3Cpk;
        if (sourceRecords.size<54520+addedSongs*152 || memcmp(cpk,"CPK ",4) || memcmp(cpk+2048,"ITOC",4))
            return false;
        for (unsigned width : {2,4}) {
            const auto* table=cpk+2048+16+(width==2?128:672);
            const unsigned count=width==2?75:132;
            if (memcmp(table,"@UTF",4) || be32(table+28)!=count) return false;
            for (unsigned i=0;i<count;++i) {
                const auto* row=table+47+i*(2+width*2);
                u32 id=be16(row), size=width==2?be16(row+2):be32(row+2);
                if (id>=streams.size() || !size || streams[id].size) return false;
                streams[id].size=size;
            }
        }
        u32 at=rb3Cpk+4192;
        for (auto& stream : streams) {
            if (!stream.size || at>romSize || stream.size>romSize-at || align(stream.size,32)>romSize-at)
                return false;
            stream.data=rockBand3+at;
            at+=align(stream.size,32);
        }
    }

    constexpr unsigned songSize=128, artistTable=20, artistSize=12;
    std::vector<Entry> files(countAdded*assetsPerSong);
    headers.assign(targetHeaders.data,targetHeaders.data+targetHeaders.size);
    records.assign(targetRecords.data,targetRecords.data+targetRecords.size);
    const auto offset=[&](unsigned table) { return fetch<u32>(headers.data()+8*table+4); };
    const auto count=[&](unsigned table) { return fetch<u16>(headers.data()+8*table+2); };
    const auto grow=[&](unsigned table,u16 extra,unsigned stride) {
        u32 bytes=extra*stride;
        records.insert(records.begin()+offset(table+1),bytes,0);
        store<u16>(headers.data()+8*table+2,count(table)+extra);
        for (unsigned i=table+1;i<headers.size()/8;++i)
            store<u32>(headers.data()+8*i+4,offset(i)+bytes);
    };
    const auto fillKeys=[&](unsigned table,unsigned stride) {
        std::vector<std::array<u32,2>> keys(count(table));
        for (u32 i=0;i<keys.size();++i)
            keys[i]={fetch<u32>(records.data()+offset(table)+i*stride),i};
        std::sort(keys.begin(),keys.end());
        for (unsigned i=1;i<keys.size();++i) if (keys[i][0]==keys[i-1][0]) return false;
        memcpy(records.data()+offset(table+1),keys.data(),keys.size()*sizeof keys[0]);
        return true;
    };
    grow(0,countAdded,songSize);
    grow(1,countAdded,8);

    struct Artist { u32 id, name; std::vector<u16> sortName; };
    std::vector<Artist> artists;
    const unsigned originalArtists=count(artistTable);
    const auto fold=[](std::vector<u16> text) {
        for (auto& ch : text) if (ch>='A' && ch<='Z') ch+='a'-'A';
        return text;
    };
    for (unsigned i=0;i<originalArtists;++i) {
        const auto* artist=records.data()+offset(artistTable)+i*artistSize;
        Artist group{fetch<u32>(artist),fetch<u32>(artist+4),{}};
        if (!readLabel(legoText.data,legoText.size,3098,group.name,group.sortName)) return false;
        group.sortName=fold(std::move(group.sortName));
        artists.push_back(std::move(group));
    }
    u32 packEnd=packHeader+packCount*packRow;
    std::vector<u32> used;
    for (unsigned i=0;i<originalSongs;i++) used.push_back(fetch<u32>(targetRecords.data+i*songSize));
    for (unsigned song=0;song<countAdded;++song) {
        Own* item=song>=shipped?&own[song-shipped]:nullptr;
        const bool rb3=song<rb3Count;
        const auto* source=item?nullptr:rb3?sourceRecords.data+54520+song*152:pack+packHeader+(song-rb3Count)*packRow;
        const auto* target=targetRecords.data+(song%addedSongs)*songSize;
        auto* record=records.data()+(originalSongs+song)*songSize;
        memcpy(record,target,songSize);
        if (!item && !rb3 && fetch<u32>(source+4)>=unpluggedSongs) return false;
        const unsigned index=item?official+song-shipped:rb3?song:addedSongs+fetch<u32>(source+4);
        const u32 id=item?custom::recordId(item->song.id,used):fetch<u32>(source);
        if(id==~0u || std::find(used.begin(),used.end(),id)!=used.end())return false;
        used.push_back(id);
        char key[9];
        snprintf(key,sizeof key,"%08x",id);
        if (index>=songHashes.size() || !id || songHashes[index]) return false;
        active.push_back(index);
        songHashes[index]=id;
        store<u32>(record,id);
        memset(record+8,0xff,16); // Imported songs have no Tour gigs.
        for (unsigned i=0;i<3;++i) {
            constexpr unsigned labelFields[]={4,24,28};
            u16 cover=725+i;
            if (covers && !item) {
                // RB3 stores tiles, sprite and palette separately, with non-contiguous IDs.
                const unsigned id=rb3?fetch<u16>(source+134+2*i):cover;
                if (rb3 && id>=4163) return false;
                Entry art=file(rb3?sourceGlob:targetGlob,id);
                if (i==2) {
                    // Color zero is transparent. Carry the catalog slot with the actual sprite.
                    auto& palette=palettes[index];
                    if (art.size!=palette.size()) return false;
                    memcpy(palette.data(),art.data,art.size);
                    store<u16>(palette.data(),0xb000+index);
                    art.data=palette.data();
                }
                cover=originalFiles+files.size();
                files.push_back(art);
            }
            store<u16>(record+120+2*i,cover);
            auto slot=song*3+i;
            if (!rb3 && i==2) continue;
            auto& full=fullLabels[slot];
            if (item) {
                auto label=chart::utf16(i?item->song.artist:item->song.title);
                full.assign(label.begin(),label.end());
                full.push_back(0);
            } else if (rb3) {
                if (!readLabel(text.data,text.size,4531,fetch<u32>(source+24+4*i),full)) return false;
            } else {
                const auto* label=source+20+(i==1?128:0);
                for (unsigned at=0;at<128;at+=2) {
                    const u16 ch=fetch<u16>(label+at);
                    full.push_back(ch);
                    if (!ch) break;
                }
                if (full.size()<2 || full.back()) return false;
            }
            labels[slot]=i==2?full:fitLabel(full,small,large,limits[i]);
            store<u32>(record+labelFields[i],firstLabel+slot);
        }
        u32 genre=item?item->song.genre:rb3?fetch<u32>(source+32)-57:fetch<u32>(source+12);
        u32 era=item?std::clamp((item->song.year-1960)/10,0,4):fetch<u32>(source+(rb3?88:16));
        u32 tier=item?item->song.tier:fetch<u32>(source+(rb3?80:8));
        if (genre>11 || era>4 || tier>4) return false;
        if (!rb3) {
            if (genre>10) return false;
            store<u32>(record+28,genre==9?316:genre==10?315:306+genre);
        }
        store<u32>(record+76,tier);
        store<u32>(record+80,genre==11?9:genre); // LEGO groups progressive rock under Rock.
        store<u32>(record+32,321-era); // Localized decade labels run from the '60s to the '00s.
        store<u32>(record+84,era);
        if (rb3) store<u32>(record+88,fetch<u32>(source+92));
        else {
            const u16 initial=labels[song*3][0]|32;
            store<u32>(record+88,initial>='a' && initial<='z'?initial-'a'+1:0);
        }
        unsigned slot=song*assetsPerSong;
        for (unsigned i=0;i<12;++i) {
            const unsigned assetField=96+2*i;
            if (i==6) {
                store<u16>(record+assetField,originalFiles+slot-1);
                continue;
            }
            Entry entry;
            if (item) {
                auto asset=[](auto& b){return Entry{b.data(),u32(b.size())};};
                entry=i<5?asset(item->stems[i]):asset(item->parts[i==5?0:i-6]);
            } else if (!rb3) {
                const auto* ref=source+20+128*2+(slot-song*assetsPerSong)*8;
                const u32 at=fetch<u32>(ref), length=fetch<u32>(ref+4);
                if (at!=packEnd || length<12 || at>packSize || length>packSize-at) return false;
                entry={pack+at,length};
                packEnd=align(at+length,4);
            } else if (i<5) {
                u32 stream=fetch<u32>(source+4+4*i);
                if (stream>=streams.size()) return false;
                entry=streams[stream];
            } else {
                u32 chart=fetch<u16>(source+120+2*(i-5));
                if (chart>=4163) return false;
                entry=file(sourceGlob,chart);
            }
            if (i<5) {
                if (entry.size<40 || be16(entry.data)!=0x8000 || entry.data[7]!=(i==4?2:1) ||
                    entry.data[18]!=4 || entry.data[19]!=0) return false;
                if (i<4) blocks[index]+=(be32(entry.data+12)+31)/32;
            } else {
                auto original=file(targetGlob,fetch<u16>(target+assetField));
                if (entry.size<12 || original.size<4 || fetch<u32>(entry.data)!=fetch<u32>(original.data))
                    return false;
            }
            store<u16>(record+assetField,originalFiles+slot);
            files[slot++]=entry;
        }

        // Single-player reads the starting lane at beat file +16. RB3 omits
        // LEGO's multiplayer vector, so both the start and beats sit four bytes earlier.
        auto* parts=files.data()+song*assetsPerSong+5;
        auto& beat=parts[4];
        chart::Resources raw;
        for (int i=0;i<6;i++) {
            if (parts[i].size>chart::maxText) return false;
            if (!item) raw[i].assign(parts[i].data,parts[i].data+parts[i].size);
        }
        // Counts are 12 bits. Allow room for the multiplayer table and five note streams.
        const auto validResource=[](Entry e,u32 limit) {
            return e.size>=24 && e.size<=limit && fetch<u32>(e.data+4)==e.size-12 &&
                   fetch<u32>(e.data+e.size-4)==fetch<u32>(e.data);
        };
        const int beatOffset=rb3?16:20;
        if (!validResource(beat,64*1024) || relative(beat.data,8)!=beatOffset) return false;
        const unsigned countBeats=fetch<u16>(beat.data+10)>>4;
        if (countBeats<2 || beatOffset+8*countBeats>beat.size-4) return false;
        auto& timing=beats[index];
        timing.assign(beat.data,beat.data+beat.size);
        if (rb3) {
            if (timing[12]>=4) return false;
            timing.insert(timing.begin()+12,4,0);
            timing[10]+=4;
            store<u32>(timing.data()+4,timing.size()-12);
        }
        beat={timing.data(),u32(timing.size())};
        unsigned candidates=15;
        for (unsigned rank=0;rank<4;++rank) {
            auto& part=parts[rank];
            if (!validResource(part,256*1024) || (fetch<u16>(part.data+10+4*rank)>>4)!=1) return false;
            const int table=relative(part.data,8+4*rank);
            if (table<24 || unsigned(table)+64>part.size-4) return false;
            unsigned begin[4],notes[4];
            u32 starts[4];
            for (unsigned track=0;track<4;++track) {
                const int at=table+16*track;
                const int pos=relative(part.data,at+12);
                const unsigned count=fetch<u16>(part.data+at+14)>>4;
                // Custom charts can leave an instrument silent.
                if ((!count && !item) || pos<24 || pos+12*count>unsigned(table)) return false;
                begin[track]=pos;
                notes[track]=count;
                // Charts are drums, bass, guitar, vocals. The highway swaps each pair.
                starts[track^1]=count?fetch<u32>(part.data+pos):~0u;
            }
            const u32 earliest=*std::min_element(starts,starts+4);
            for (unsigned lane=0;lane<4;++lane)
                if (starts[lane]!=earliest) candidates&=~(1u<<lane);
            if (!rb3) continue;
            auto& chart=charts[4*song+rank];
            chart.assign(part.data,part.data+part.size);
            part.data=chart.data();
            for (unsigned track=0;track<4;++track) {
                const int at=table+16*track;
                // RB3's measure marker is LEGO's already-captured flag. LEGO
                // also expects scoring units (one per gem plus sustained beats).
                unsigned units=0,beatIndex=0;
                for (unsigned n=0;n<notes[track];++n) {
                    auto* note=chart.data()+begin[track]+12*n;
                    note[9]&=~1u;
                    // RB3 packs a second chord duration here. LEGO reads one 32-bit hold.
                    const u32 start=fetch<u32>(note),hold=fetch<u16>(note+4);
                    store<u32>(note+4,hold);
                    const u64 end=u64(start)+hold;
                    while (beatIndex<countBeats && fetch<u32>(beat.data+20+8*beatIndex)<=start) ++beatIndex;
                    unsigned last=beatIndex;
                    while (last<countBeats && fetch<u32>(beat.data+20+8*last)<=end) ++last;
                    if (1+last-beatIndex>255) return false;
                    note[11]=1+last-beatIndex;
                    units+=note[11];
                }
                store<u32>(chart.data()+at,notes[track]);
                store<u32>(chart.data()+at+4,units);
            }
        }
        // One lane serves all difficulties. Keep RB3's choice whenever it qualifies.
        if (!candidates) return false;
        if (item) {
            if (timing[16]>=4 || !(candidates&(1u<<timing[16]))) return false;
            continue;
        }
        if (!rb3 || !(candidates&(1u<<timing[16]))) timing[16]=__builtin_ctz(candidates);
        custom::Original original;
        auto& s=original.song;
        if (!chart::decode(raw,s)) continue;
        s.base=key;
        s.length=0;
        s.start=timing[16]^1;
        s.year=1960+10*era;
        s.genre=genre==11?9:genre;
        s.tier=tier;
        auto label=[&](int i) {
            auto& name=fullLabels[3*song+i];
            return chart::utf8(std::u16string(name.begin(),name.end()-1));
        };
        s.title=label(0);
        s.artist=label(1);
        for (int i=0;i<4;i++) {
            auto stream=files[song*assetsPerSong+i];
            original.audio[i]={stream.data,stream.size};
            auto hz=be32(stream.data+8);
            if (hz) s.length=std::max(s.length,int(1000ull*be32(stream.data+12)/hz));
        }
        for (auto& v:s.tracks) for (auto e:v)
            s.length=std::max(s.length,e.lanes?e.ms+e.duration:e.duration);
        for (auto& patch:installed) if (patch.base==key) {
            chart::Song changed;
            auto& edit=edited[index];
            auto& output=edit.parts;
            if (!chart::apply(s,patch,changed) || !chart::encode(changed,output)) {
                edited.erase(index);
                continue;
            }
            for (int i=0;i<4;i++) {
                bool modified=false;
                for (int p=0;p<4;p++) modified|=s.tracks[4*p+i]!=changed.tracks[4*p+i];
                if (modified) parts[i]={output[i].data(),u32(output[i].size())};
            }
            edit.id=patch.id;
            custom::Score score{};
            custom::score(edit.id,score,false);
            edit.score={score[0],score[1],score[2]};
            timing[16]=changed.start^1;
            for (int i=0;i<2;i++) {
                auto text=chart::utf16(i?patch.artist:patch.title);
                auto& full=fullLabels[3*song+i];
                full.assign(text.begin(),text.end());
                full.push_back(0);
                labels[3*song+i]=fitLabel(full,small,large,limits[i]);
            }
            const u16 initial=labels[3*song][0]|32;
            store<u32>(record+88,initial>='a' && initial<='z'?initial-'a'+1:0);
            store<u32>(record+28,patch.genre==9?316:patch.genre==10?315:306+patch.genre);
            store<u32>(record+76,patch.tier);
            store<u32>(record+80,patch.genre);
            int decade=std::clamp((patch.year-1960)/10,0,4);
            store<u32>(record+32,321-decade);
            store<u32>(record+84,decade);
            break;
        }
        custom::originals.emplace(key,std::move(original));
    }
    if (pack && packEnd!=packSize) return false;
    for (unsigned song=0;song<countAdded;song++) {
        auto* record=records.data()+(originalSongs+song)*songSize;
        auto artistName=fold(fullLabels[song*3+1]);
        auto artist=std::find_if(artists.begin(),artists.end(),[&](const Artist& group) {
            return group.sortName==artistName;
        });
        store<u32>(record+92,artist-artists.begin());
        if (artist==artists.end()) {
            u32 id=firstLabel+song*3+1;
            artists.push_back({id,id,std::move(artistName)});
        }
    }
    grow(artistTable,artists.size()-originalArtists,artistSize);
    grow(artistTable+1,artists.size()-originalArtists,8);
    std::vector<unsigned> artistOrder(artists.size());
    std::iota(artistOrder.begin(),artistOrder.end(),0);
    std::stable_sort(artistOrder.begin(),artistOrder.end(),[&](unsigned a,unsigned b) {
        return artists[a].sortName<artists[b].sortName;
    });
    for (unsigned rank=0;rank<artistOrder.size();++rank) {
        const unsigned index=artistOrder[rank];
        auto* dest=records.data()+offset(artistTable)+index*artistSize;
        store<u32>(dest,artists[index].id);
        store<u32>(dest+4,artists[index].name);
        store<u32>(dest+8,rank);
    }
    if (!fillKeys(0,songSize) || !fillKeys(artistTable,artistSize)) return false;

    auto add=[&](u32 start,Entry entry) {
        if (entry.size) regions.push_back({start,entry});
    };
    add(0,{lego,legoFat});
    add(legoFat,{reinterpret_cast<const u8*>(fat.data()),sizeof fat});
    add(legoFat+sizeof fat,{lego+legoFat+sizeof fat,legoGlob-legoFat-u32(sizeof fat)});
    offsets.resize(originalFiles+files.size()+1);
    const u32 offsetBytes=offsets.size()*sizeof offsets[0];
    add(legoGlob,{reinterpret_cast<const u8*>(offsets.data()),offsetBytes});
    u32 at=legoGlob+offsetBytes;
    for (u32 i=0;i<offsets.size()-1;++i) {
        offsets[i]=at-legoGlob;
        Entry entry;
        switch (i) {
        case 2008: entry={headers.data(),u32(headers.size())}; break;
        case 2009: entry={records.data(),u32(records.size())}; break;
        default: entry=i<originalFiles?file(targetGlob,i):files[i-originalFiles]; break;
        }
        add(at,entry);
        at+=align(entry.size,4);
    }
    offsets.back()=at-legoGlob;
    fat[0]=legoGlob;
    fat[1]=at;
    for (unsigned i=2;i<fat.size();i+=2) {
        const u32 start=fetch<u32>(lego+legoFat+i*4), end=fetch<u32>(lego+legoFat+(i+1)*4);
        at=align(at,512);
        fat[i]=at;
        add(at,{lego+start,end-start});
        at+=end-start;
        fat[i+1]=at;
    }
    return true;
}

u32 SongLibrary::read(u32 address) {
    address&=~3u;
    const auto contains=[&](const Region& r) { return address>=r.start && address-r.start<r.entry.size; };
    if (!contains(regions[current])) {
        auto found=std::upper_bound(regions.begin(),regions.end(),address,
            [](u32 offset,const Region& region) { return offset<region.start; });
        current=(found-regions.begin())-1;
    }
    const auto& region=regions[current];
    if (!contains(region)) return 0;
    const u32 offset=address-region.start;
    u32 value=0;
    memcpy(&value,region.entry.data+offset,std::min(4u,region.entry.size-offset));
    return value;
}

bool SongLibrary::label(Task& c) const {
    const u32 slot=c.r[0]-firstLabel;
    if (slot>=3*active.size()) return false;
    const auto& text=labels[slot];
    const unsigned bytes=2*text.size();
    c.r[0]=2;
    if (bytes<c.r[2]) {
        for (unsigned i=0;i<text.size();++i) c.put(c.r[1]+2*i,text[i],2);
        c.put(c.r[1]+bytes,0,1);
        c.r[0]=0;
    }
    c.branch(c.r[14]);
    return true;
}

std::string SongLibrary::genre(const u8* lego,unsigned index) {
    const auto* base=lego+fetch<u32>(lego+fetch<u32>(lego+0x48));
    u32 start=fetch<u32>(base+4*1405);
    std::vector<u16> label;
    if(!readLabel(base+start,fetch<u32>(base+4*1406)-start,3098,index==9?316:index==10?315:306+index,label))return "?";
    return chart::utf8(std::u16string(label.begin(),label.end()-1));
}

std::u16string SongLibrary::catalog(const u8* lego,const SongLibrary* added) {
    std::u16string text;
    const auto line=[&](u32 id,int source,const std::vector<u16>& title,const std::vector<u16>& artist) {
        char head[16];
        snprintf(head,sizeof head,"%08x\t%d\t",id,source);
        for (const char* p=head;*p;++p) text+=char16_t(*p);
        const auto append=[&](const std::vector<u16>& label) {
            for (u16 ch : label) if (ch) text+=ch<32?u' ':char16_t(ch); // Labels end in a zero.
        };
        append(title);
        text+=u'\t';
        append(artist);
        text+=u'\n';
    };
    const auto* glob=lego+fetch<u32>(lego+fetch<u32>(lego+0x48));
    const auto file=[&](u32 id) { return glob+fetch<u32>(glob+4*id); };
    const u32 length=fetch<u32>(glob+4*1406)-fetch<u32>(glob+4*1405);
    for (unsigned i=0;i<25;++i) { // The other eight records are tutorials.
        const auto* record=file(2009)+128*i;
        std::vector<u16> title,artist;
        if (readLabel(file(1405),length,3098,fetch<u32>(record+4),title) &&
            readLabel(file(1405),length,3098,fetch<u32>(record+24),artist))
            line(fetch<u32>(record),0,title,artist);
    }
    for (unsigned i=0;added && i<added->count();++i)
        line(added->songHash(i),added->active[i]<addedSongs?1:2,added->fullText(3*i),added->fullText(3*i+1));
    return text;
}

// Quickplay skips tutorials while it builds its list. A deleted song takes the same exit.
u32 listedSong(Task& c) {
    const u32 id=c.get(c.r[2],4);
    return c.g->deleted(id)?c.r[6]:id;
}

bool songLabel(Task& c) {
    return c.g->songs && c.g->songs->label(c);
}

u32 SongLibrary::roomKey(const GameData& game) {
    // Ignore region-specific ROM data and artwork. Hash the actual playable streams in order.
    u32 key=0x07000000;
    auto add=[&](const void* p,size_t n) {if(n)key=crc32(key,static_cast<const u8*>(p),n);};
    if(auto lib=game.songs) {
        for(unsigned i=0;i<lib->count();i++) {
            u32 slot=lib->active[i],id=lib->songHash(i);
            add(&id,sizeof id);
            add(&slot,sizeof slot);
            if(slot>=official) {
                const auto& customId=lib->own[slot-official].song.id;
                add(customId.data(),customId.size());
            }
            add(lib->records.data()+(originalSongs+i)*128+76,16);
            for(int j=0;j<2;j++) {
                auto& label=lib->fullText(3*i+j);
                add(label.data(),label.size()*2);
            }
        }
        auto first=lib->fat[0]+lib->offsets[originalFiles];
        auto end=lib->fat[0]+lib->offsets[originalFiles+lib->count()*assetsPerSong];
        for(auto& r:lib->regions)if(r.start>=first && r.start<end) {
            add(&r.entry.size,sizeof r.entry.size);
            add(r.entry.data,r.entry.size);
        }
    }
    auto hidden=game.deletedSongs;
    std::sort(hidden.begin(),hidden.end());
    add(hidden.data(),hidden.size()*sizeof(u32));
    return key;
}

unsigned SongLibrary::songIndex(u32 hash) const {
    return hash?std::find(songHashes.begin(),songHashes.end(),hash)-songHashes.begin():songHashes.size();
}

void SongLibrary::restoreCustom(GameData& g) const {
    for (unsigned i=0;i<own.size();i++) {
        custom::Score value{};
        custom::score(own[i].song.id,value,false);
        g.songProgress[official+i]={value[0],value[1],value[2]};
    }
}

bool SongLibrary::progress(Task& c) const {
    const unsigned index=songIndex(c.r[1]);
    if (index>=songHashes.size()) return false;
    auto it=edited.find(index);
    auto& result=it==edited.end()?c.g->songProgress[index]:it->second.score;
    bool changed=false;
    switch (c.pc+(c.g->usa?0x3c:0)) {
    case 0x0205f988: // Set the score and rating, optionally only on a personal best.
        changed=!c.get(c.r[13],1) || s32(c.r[2])>s32(result.score);
        if (changed) {
            result.rating=c.r[3];
            result.score=c.r[2];
        }
        c.r[0]=changed;
        break;
    case 0x0205fa50: c.r[0]=result.score; break;
    case 0x0205fac8: c.r[0]=result.rating; break;
    case 0x0205fb40:
        changed=result.played!=u8(c.r[2]);
        result.played=u8(c.r[2]);
        break;
    case 0x0205fbbc: c.r[0]=result.played; break;
    default: return false;
    }
    if (changed && (it!=edited.end() || index>=official)) {
        custom::Score value{result.rating,result.score,result.played};
        if (!custom::score(it!=edited.end()?it->second.id:own[index-official].song.id,value,true)) INFO("Custom score write failed");
    } else if (changed) {
        c.g->songProgressSaved=true;
        c.g->dirty=true;
    }
    c.branch(c.r[14]);
    return true;
}

bool songProgress(Task& c) {
    return c.g->songs && c.g->songs->progress(c);
}

// The Tour picker reads a packed count and a venue-specific array of song IDs.
// Keep its original entries and let the game's own vector grow for the extra rows.
static bool selectable(Task& c) {
    if(!c.g->songs)return false;
    const u32 label=c.get(c.r[9]+16,4);
    return label>=49 && label<=109 && (label-49)%4==0;
}

// Only official songs have stable IDs that can be saved in Tour history.
static u32 tourSong(const GameData& g,unsigned index,unsigned* count=nullptr) {
    unsigned n=0;
    for (unsigned i=0;i<g.songs->count();++i) {
        const u32 id=g.songs->songHash(i);
        if (g.songs->songIndex(id)>=SongLibrary::official || g.deleted(id)) continue;
        if (!count && n==index) return id;
        ++n;
    }
    if (count) *count=n;
    return 0;
}

u32 tourChoices(Task& c) {
    const u32 packed=c.get(c.r[9]+10,2);
    if(!selectable(c))return packed;
    if(!c.r[7]) {
        const unsigned length=c.get(c.r[9],4);
        c.g->tourLabel=length>=1 && length<=3?c.get(c.r[9]+16,4):0;
        c.g->tourLength=length;
    }
    unsigned count;
    tourSong(*c.g,0,&count);
    return packed+(count<<4);
}

u32 tourChoice(Task& c) {
    if(selectable(c)) {
        const unsigned index=c.r[7]-(c.get(c.r[9]+10,2)>>4);
        if(const u32 id=tourSong(*c.g,index))return id;
    }
    return c.get(c.r[8]+c.r[1],4);
}

const SongLibrary::Progress& SongLibrary::result(const GameData& g,unsigned index) const {
    auto it=edited.find(index);
    return it==edited.end()?g.songProgress[index]:it->second.score;
}

u32 quickplayTotal(Task& c) {
    u32 total=c.r[2];
    if (auto* library=c.g->songs)
        for (unsigned i=0;i<library->count();++i)
            total+=library->result(*c.g,library->songIndex(library->songHash(i))).score;
    return total;
}

u32 globOffsetCount(Task& c) {
    return c.g->songs ? c.g->songs->offsetCount() : c.get(c.g->usa?0x02007cc8:0x02007d04,4);
}
