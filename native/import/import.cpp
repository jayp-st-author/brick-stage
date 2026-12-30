#include "internal.h"
#include <deque>
#include <fstream>
#include <future>
#include <map>
#include <optional>
#include <thread>
#include <zlib.h>

namespace importer {
namespace {
namespace fs=std::filesystem;
constexpr Song catalog[]={
#include "catalog.inc"
};
constexpr int count=std::size(catalog);
constexpr size_t rowSize=364, maxPack=0x50000000;
constexpr auto damaged="The archive is damaged or incomplete.";
constexpr auto zip64="ZIP64 archives are not supported.";

std::string upper(std::string s) {
    for (char& c:s) {
        if (c>='a' && c<='z') c+='A'-'a';
        if (c=='\\') c='/';
    }
    return s;
}
Bytes read(Source& src,u64 offset,size_t n) {
    check(offset<=src.size() && n<=src.size()-offset);
    Bytes b(n);
    check(!n || src.read(offset,b.data(),n));
    return b;
}
struct Member {
    Source* src=nullptr;
    std::string name;
    u64 size=0, offset=0, packed=0;
    u32 crc=0;
    bool zip=false, deflated=false, child=false;
};

void checkExtra(Source& src,u64 at,uint16_t length) {
    if (!length) return;
    auto extra=read(src,at,length);
    for (size_t i=0;i<length;) {
        check(get<uint16_t>(extra,i)!=1,zip64);
        i+=4+get<uint16_t>(extra,i+2);
        check(i<=length,damaged);
    }
}

std::vector<Member> members(Source& src) {
    std::vector<Member> files;
    if (!src.size()) {
        for (auto& name:src.files()) {
            check(files.size()<4096 && name.size()<=1024);
            Member file{&src,name};
            file.child=true;
            files.push_back(file);
        }
        check(!files.empty(),"The input is empty.");
        return files;
    }
    if (get(read(src,0,4),0)!=0x04034b50) return {{&src,"",src.size(),0,src.size()}};
    auto tail=read(src,src.size()-std::min<u64>(65557,src.size()),std::min<u64>(65557,src.size()));
    int e=int(tail.size())-22;
    while (e>=0 && (get(tail,e)!=0x06054b50 || e+22+get<uint16_t>(tail,e+20)!=int(tail.size()))) --e;
    check(e>=0 && !get(tail,e+4),damaged);
    int entries=get<uint16_t>(tail,e+10);
    u64 at=get(tail,e+16), end=at+get(tail,e+12), central=at;
    check(entries!=0xffff && at!=0xffffffff && end-at!=0xffffffff &&
          !(e>=20 && get(tail,e-20)==0x07064b50),zip64);
    check(entries && entries<=4096 && entries==get<uint16_t>(tail,e+8) &&
          end==src.size()-tail.size()+e && end-at<=8*1024*1024,damaged);
    for (int i=0;i<entries;i++) {
        auto h=read(src,at,46);
        auto flags=get<uint16_t>(h,8), method=get<uint16_t>(h,10), length=get<uint16_t>(h,28);
        check(get(h,0)==0x02014b50 && !(flags&~0x80e) && (method==0 || method==8) &&
              length && length<=1024 && !get<uint16_t>(h,34),damaged);
        auto name=read(src,at+46,length);
        checkExtra(src,at+46+length,get<uint16_t>(h,30));
        at+=46+length+get<uint16_t>(h,30)+get<uint16_t>(h,32);
        check(at<=end,damaged);
        u64 local=get(h,42);
        check(local!=0xffffffff && get(h,20)!=0xffffffff && get(h,24)!=0xffffffff,zip64);
        auto l=read(src,local,30);
        check(get(l,18)!=0xffffffff && get(l,22)!=0xffffffff,zip64);
        check(get(l,0)==0x04034b50 && get(l,4)==get(h,6) && get(l,8)==get(h,10) &&
              get<uint16_t>(l,12)==get<uint16_t>(h,14) && get<uint16_t>(l,26)==length &&
              read(src,local+30,length)==name,damaged);
        checkExtra(src,local+30+length,get<uint16_t>(l,28));
        Member m{&src,std::string(name.begin(),name.end()),get(h,24),local+30+length+get<uint16_t>(l,28),
                 get(h,20),get(h,16),true,method==8};
        check(m.offset+m.packed<=central && (method || m.size==m.packed),damaged);
        if (!(flags&8)) check(get(l,14)==m.crc && get(l,18)==m.packed && get(l,22)==m.size,damaged);
        if (name.back()!='/') files.push_back(m);
    }
    check(at==end && !files.empty(),damaged);
    return files;
}

// Forward-only deflate reader. Even a disc needs only one compressed input buffer.
struct Stream {
    Member file;
    std::unique_ptr<Source> child;
    Progress* progress;
    z_stream z{};
    Bytes buffer;
    u64 pos=0,used=0;
    u32 crc=0;
    bool ended=false;
    Stream(Member m,Progress* p):file(m),progress(p) {
        if (m.child) {
            child=m.src->open(m.name);
            check(bool(child),"A song file could not be opened.");
            file.src=child.get();
            file.size=file.packed=child->size();
        }
        if (file.deflated) {
            buffer.resize(p && file.packed>4000000?4194304:65536);
            check(inflateInit2(&z,-15)==Z_OK,damaged);
        }
    }
    ~Stream() { if (file.deflated) inflateEnd(&z); }
    size_t inflateSome(uint8_t* dst,unsigned n) {
        if (!z.avail_in && used<file.packed) {
            z.avail_in=unsigned(std::min<u64>(file.packed-used,buffer.size()));
            check(file.src->read(file.offset+used,buffer.data(),z.avail_in),damaged);
            used+=z.avail_in;
            z.next_in=buffer.data();
        }
        z.next_out=dst;
        z.avail_out=n;
        int result=inflate(&z,Z_NO_FLUSH);
        ended=result==Z_STREAM_END;
        check(ended || result==Z_OK,damaged);
        return n-z.avail_out;
    }
    void take(uint8_t* dst,size_t n) {
        check(n<=file.size-pos,damaged);
        while (n) {
            if (progress) running(*progress);
            unsigned step=unsigned(std::min<size_t>(n,65536));
            if (file.deflated) {
                check(!ended,damaged);
                step=unsigned(inflateSome(dst,step));
            } else check(file.src->read(file.offset+pos,dst,step),damaged);
            if (file.zip) crc=crc32(crc,dst,step);
            n-=step; pos+=step; dst+=step;
        }
        if (file.zip && pos==file.size) {
            uint8_t extra;
            while (file.deflated && !ended) check(!inflateSome(&extra,1),damaged);
            check((!file.deflated || used-z.avail_in==file.packed) && crc==file.crc,damaged);
        }
    }
    Bytes next(size_t n) {
        Bytes b(n);
        take(b.data(),n);
        return b;
    }
    void skipTo(u64 offset) {
        check(offset>=pos && offset<=file.size,damaged);
        if (!file.zip) { pos=offset; return; }
        Bytes scratch(65536);
        while (pos!=offset) take(scratch.data(),std::min<u64>(scratch.size(),offset-pos));
    }
};

Kind header(const Member& m,char* region=nullptr) {
    if (m.child || m.size<12) return Kind::Unknown;
    Stream stream(m,nullptr);
    auto h=stream.next(std::min<u64>(m.size,512));
    if (!memcmp(h.data(),"BRKSONG1",8) && get(h,8)>0 && get(h,8)<=count &&
        m.size>=12+get(h,8)*rowSize && m.size<=maxPack) return Kind::Pack;
    if (m.size==268435456) {
        u32 crc=65535;
        for (int i=0;i<350;i++) {
            crc^=h[i];
            for (int bit=0;bit<8;bit++) crc=(crc>>1)^((crc&1)?0xa001:0);
        }
        if (crc!=get<uint16_t>(h,350)) return Kind::Unknown;
        if (get(h,12)==0x45523542) return Kind::RockBand3;
        if (!memcmp(h.data()+12,"BLRE",4) || !memcmp(h.data()+12,"BLRP",4)) {
            if(region)*region=h[15];
            return Kind::LegoRockBand;
        }
    }
    if (m.size==1342275584 || m.size==745406464) {
        stream.skipTo(32768);
        auto pvd=stream.next(2048);
        if (!memcmp(pvd.data(),"\1CD001\1",7) && get(pvd,80)==m.size/2048 &&
            get<uint16_t>(pvd,128)==2048) return m.size==1342275584?Kind::Unplugged:Kind::Starter;
    }
    return Kind::Unknown;
}

struct Input {
    Member chart, rbu, edat, audio[6], atm;
    int slot=-1;
    bool complete() const {
        if (!chart.src && !rbu.src) return false;
        for (auto& file:audio) if (!file.src) return false;
        return true;
    }
};
using Inputs=std::array<Input,count>;
using Copies=std::map<std::string,Input>;

int slotFor(const std::string& name) {
    for (int i=0;i<count;i++) if (name==catalog[i].name) return i;
    return -1;
}
Input* classify(const Member& file,Copies& copies) {
    auto path=upper(file.name);
    auto slash=path.rfind('/');
    if (!slash || slash==std::string::npos) return nullptr;
    auto dir=path.substr(0,slash);
    auto name=dir.substr(dir.rfind('/')+1);
    int slot=slotFor(name);
    if (slot<0) return nullptr;
    auto& in=copies[file.name.substr(0,slash)];
    auto base=path.substr(slash+1);
    static const char* stems[]={"DRUMS.AT3","BASS_GUITAR.AT3","LEAD_GUITAR.AT3","VOCALS.AT3","FILL.AT3"};
    Member* target=nullptr;
    if (base=="BEATMATCH.STR") target=&in.chart;
    if (base=="CHART.RBU") target=&in.rbu;
    if (base=="BEATMATCH.STR.EDAT") target=&in.edat;
    if (base==name+".ATM") target=&in.atm;
    if (base==name+"_PREVIEW.AT3") target=&in.audio[5];
    for (int i=0;i<5;i++) if (base==stems[i]) target=&in.audio[i];
    if (!target) return nullptr;
    check(!target->src,"A song folder contains a duplicate file.");
    *target=file;
    in.slot=slot;
    return &in;
}

fs::path temporary(fs::path path) { return path+=".importing"; }

struct Output {
    fs::path path,tmp;
    std::ofstream file;
    Output(fs::path dest):path(dest),tmp(temporary(dest)) {
        auto status=fs::symlink_status(tmp);
        if (fs::exists(status))
            check(fs::is_regular_file(status) && fs::remove(tmp),"The unfinished import could not be replaced.");
        file.open(tmp,std::ios::binary);
        check(bool(file),"The output file could not be created.");
    }
    ~Output() {
        if (file.is_open()) file.close();
        if (!tmp.empty()) { std::error_code ec; fs::remove(tmp,ec); }
    }
    void write(const Bytes& b) {
        check(bool(file.write((const char*)b.data(),b.size())),"There is not enough space to write the import.");
    }
    void finish() {
        file.flush();
        file.close();
        check(bool(file),"The output could not be saved.");
    }
    void publish() {
        fs::rename(tmp,path);
        tmp.clear();
    }
};

void put(Bytes& b,size_t at,u32 value) {
    check(at+4<=b.size());
    memcpy(b.data()+at,&value,4);
}

u32 songId(int slot) {
    auto key=std::string("brickstage:unplugged:")+catalog[slot].name;
    return crc32(0,(const Bytef*)key.data(),key.size());
}

Bytes rowFor(int slot,int tier) {
    auto& song=catalog[slot];
    Bytes row(rowSize);
    put(row,0,songId(slot)); put(row,4,slot); put(row,8,tier);
    put(row,12,song.genre); put(row,16,song.year/10-196);
    auto label=[&](size_t offset,const char* s) {
        while (*s) {
            unsigned char c=*s++;
            if (c==0xc3) c=uint8_t(*s++)+64;
            row.at(offset)=c;
            offset+=2;
        }
    };
    label(20,song.title);
    label(148,song.artist);
    return row;
}

struct Existing {
    std::ifstream stream;
    std::array<Bytes,count> rows;
    Bytes fetch(size_t at,size_t length) {
        Bytes result(length);
        stream.seekg(at);
        check(bool(stream.read((char*)result.data(),length)),"The existing pack is incomplete.");
        return result;
    }
    explicit Existing(const fs::path& path) {
        if (!fs::exists(path)) return;
        stream.open(path,std::ios::binary|std::ios::ate);
        u64 size=stream.tellg();
        constexpr auto bad="The existing song pack is damaged.";
        check(size>=12 && size<=maxPack,bad);
        auto h=fetch(0,12);
        u32 n=get(h,8);
        check(!memcmp(h.data(),"BRKSONG1",8) && n && n<=count,bad);
        size_t at=12+n*rowSize;
        for (u32 i=0;i<n;i++) {
            auto row=fetch(12+i*rowSize,rowSize);
            u32 slot=get(row,4);
            check(slot<count && rows[slot].empty() && get(row,0)==songId(slot) && get(row,8)<=4,bad);
            for (int j=276;j<364;j+=8) {
                u32 length=get(row,j+4);
                check(get(row,j)==at && length>=12 && length<=24000000 && at+length<=size,bad);
                at+=(length+3)&~3u;
            }
            rows[slot]=std::move(row);
        }
        check(at==size,bad);
    }
};

struct Track { Bytes row; Assets assets; };
Bytes load(const Member& m,Progress& p,size_t max) {
    Stream reader(m,&p);
    check(reader.file.size && reader.file.size<=max,"A song file has an invalid length.");
    return reader.next(reader.file.size);
}

void result(Progress& p,int i,bool included,const std::string& reason={}) {
    std::lock_guard<std::mutex> guard(p.mutex);
    std::string title=catalog[i].title;
    p.results.push_back({catalog[i].name,included,reason.empty()?reason:title+": "+reason,i});
    ++p.done;
}

void makePack(Inputs& inputs,const fs::path& path,Progress& p,std::optional<Output>& staged) {
    Existing old(path);
    int n=0, charts=0, audio=0, incomplete=0;
    bool changed=false;
    for (int i=0;i<count;i++) {
        auto& in=inputs[i];
        if (in.slot>=0) {
            p.total++;
            if (in.complete()) {
                changed=true;
                ++n;
                continue;
            } else if (!old.rows[i].empty()) {
                result(p,i,false,"already in your song pack.");
            } else if (!in.chart.src && !in.rbu.src && in.edat.src) {
                ++charts;
                result(p,i,false,"its note chart is encrypted. Add a readable chart.rbu to include it.");
            } else if (!in.audio[0].src && in.atm.src) {
                ++audio;
                result(p,i,false,"its audio is encrypted, so you need a readable export of your own copy.");
            } else {
                ++incomplete;
                result(p,i,false,"some song files are missing.");
            }
        }
        if (!old.rows[i].empty()) ++n;
    }
    check(p.total>0,"No Unplugged songs were found.");
    if (!changed) {
        if (charts || audio || incomplete)
            throw std::runtime_error("No songs imported ("+std::to_string(charts)+" with encrypted charts, "+
                std::to_string(audio)+" with encrypted audio, "+std::to_string(incomplete)+" with missing files).");
        return;
    }
    auto& pack=staged.emplace(path);
    Bytes header(12+n*rowSize);
    memcpy(header.data(),"BRKSONG1",8);
    put(header,8,n);
    pack.write(header);
    size_t at=header.size(), index=12;
    auto append=[&](int slot,Track track,bool existing) {
        for (int j=0;j<11;j++) {
            running(p);
            int offset=276+8*j;
            auto& asset=track.assets[j];
            if (existing) asset=old.fetch(get(track.row,offset),get(track.row,offset+4));
            put(track.row,offset,u32(at));
            put(track.row,offset+4,u32(asset.size()));
            asset.resize((asset.size()+3)&~size_t(3));
            at+=asset.size();
            check(at<=maxPack,"The song pack is too large.");
            pack.write(asset);
            Bytes().swap(asset);
        }
        memcpy(header.data()+index,track.row.data(),rowSize);
        index+=rowSize;
        if (!existing) result(p,slot,true);
    };

    // Keep at most two decoded songs resident and serialize reads from caller-owned Sources.
    unsigned limit=std::thread::hardware_concurrency()>2?2:1;
    std::deque<std::pair<int,std::future<Track>>> pending;
    auto flush=[&] {
        auto& entry=pending.front();
        append(entry.first,entry.second.get(),false);
        pending.pop_front();
    };
    for (int i=0;i<count;i++) {
        running(p);
        auto& in=inputs[i];
        if (!in.complete()) {
            if (!old.rows[i].empty()) {
                while (!pending.empty()) flush();
                append(i,{std::move(old.rows[i]),{}},true);
            }
            continue;
        }
        if (pending.size()>=limit) flush();
        {
            std::lock_guard<std::mutex> guard(p.mutex);
            p.current=catalog[i].title;
        }
        bool rbu=!in.chart.src;
        Chart chart(catalog[i],load(rbu?in.rbu:in.chart,p,10000000),rbu);
        std::array<Bytes,6> audio;
        for (int j=0;j<6;j++) audio[j]=load(in.audio[j],p,3600000);
        pending.emplace_back(i,std::async(std::launch::async,[i,&p,chart=std::move(chart),audio=std::move(audio)]() mutable {
            Track track;
            int samples=encode(audio,chart.end,track.assets,p);
            track.row=rowFor(i,chart.write(track.assets,samples));
            return track;
        }));
    }
    while (!pending.empty()) flush();
    check(index==header.size());
    pack.file.seekp(0);
    pack.write(header);
    old.stream.close();
    running(p);
    pack.finish();
}

using Extent=std::pair<u64,u32>;
using Directory=std::map<std::string,Extent>;
Directory folder(const Bytes& data,Extent extent,u64 size) {
    Directory result;
    u64 at=extent.first,end=at+extent.second;
    check(end<=size && end<=data.size(),"A disc directory is outside the supported area.");
    while (at<end) {
        int n=data[at];
        if (!n) { at=(at+2048)&~u64(2047); continue; }
        check(n>=34 && at+n<=end && data[at+32]<=n-33);
        std::string name((const char*)data.data()+at+33,data[at+32]);
        u64 offset=u64(get(data,at+2))*2048;
        u32 length=get(data,at+10);
        check(offset+length<=size,"A disc file is outside the image.");
        result.emplace(name,Extent{offset,length});
        at+=n;
    }
    return result;
}

Bytes disc(Member file,Inputs& inputs,Progress& p) {
    Stream stream(file,&p);
    auto data=stream.next(256*1024);
    auto dir=[&](auto extent) { return folder(data,extent,file.size); };
    auto root=dir(Extent{u64(get(data,32926))*2048,get(data,32934)});
    auto game=dir(root.at("PSP_GAME"));
    auto usr=dir(game.at("USRDIR"));
    auto music=dir(usr.at("MUSIC"));
    bool full=file.size==1342275584;
    std::map<u64,std::pair<int,u32>> charts;
    for (auto& item:music) {
        int slot=slotFor(item.first);
        if (slot<0) continue;
        auto song=dir(item.second);
        check(song.count(item.first+".ATM") && song.count(item.first+"_PREVIEW.AT3"));
        auto chart=song.at("BEATMATCH.STR");
        check(chart.second<=10000000);
        charts.emplace(chart.first,std::make_pair(slot,chart.second));
    }
    check(charts.size()==(full?41:5),"The disc does not contain the expected Unplugged songs.");

    for (auto& [offset,entry]:charts) {
        auto [slot,length]=entry;
        auto& in=inputs[slot];
        stream.skipTo(offset);
        auto bytes=stream.next(length);
        Chart parsed(catalog[slot],bytes,false);
        if (!in.complete()) {
            in={};
            in.slot=slot;
            in.atm=file;
        }
    }
    Bytes art;
    if (full) {
        constexpr int logos[]={40,25,39,18,48,10,26,9,8,49,11,16,5,46,23,7,
            20,47,13,31,4,44,2,15,43,12,37,21,22,34,28,14,42,38,24,17,19,29,35,3,45,32,1,27,0,6,30};
        stream.skipTo(1315930112);
        auto png=stream.next(50*32768);
        for (int id:logos) {
            auto begin=png.begin()+id*32768;
            auto rgb=icon(Bytes(begin,begin+32768));
            art.insert(art.end(),rgb.begin(),rgb.end());
        }
    }
    stream.skipTo(file.size);
    return art;
}

std::atomic_flag busy=ATOMIC_FLAG_INIT;
template<class F> bool attempt(Progress& p,std::string& error,F run) {
    if (busy.test_and_set()) {
        error="Another import is already running.";
        return false;
    }
    struct Release { ~Release() { busy.clear(); } } release;
    error.clear();
    p.done=0; p.total=0;
    {
        std::lock_guard<std::mutex> guard(p.mutex);
        p.current.clear();
        p.results.clear();
    }
    try {
        running(p);
        run();
        return true;
    } catch (const fs::filesystem_error&) {
        error="The import files could not be opened or saved.";
    } catch (const std::runtime_error& e) {
        error=e.what();
    } catch (...) {
        error="The import could not be completed with these files.";
    }
    std::lock_guard<std::mutex> guard(p.mutex);
    p.results.erase(std::remove_if(p.results.begin(),p.results.end(),
        [](const Result& r){ return r.imported; }),p.results.end());
    return false;
}
}

Kind identify(Source& src,const std::string&,char* region) {
    try {
        Copies copies;
        Kind found=Kind::Unknown;
        for (auto& file:members(src)) {
            if (auto in=classify(file,copies)) {
                if (in->audio[0].src) return Kind::Export;
                found=Kind::UnpluggedDlc;
            } else if (auto kind=header(file,region);kind!=Kind::Unknown) return kind;
        }
        return found;
    } catch (...) { return Kind::Unknown; }
}

bool convert(std::vector<Source*> sources,const fs::path& pack,const fs::path& art,Progress& p,std::string& error) {
    return attempt(p,error,[&] {
        Inputs inputs{};
        Member full,starter;
        check(!sources.empty() && !pack.empty(),"Choose an Unplugged source and an output file.");
        if (!art.empty()) {
            auto a=fs::weakly_canonical(fs::absolute(art)), b=fs::weakly_canonical(fs::absolute(pack));
            check(a!=b && a!=temporary(b) && b!=temporary(a) &&
                  !(fs::exists(a) && fs::exists(b) && fs::equivalent(a,b)),
                  "Choose separate files for the pack and artwork.");
        }
        for (auto source:sources) {
            check(source!=nullptr);
            Copies copies;
            bool found=false;
            for (auto& file:members(*source)) {
                running(p);
                if (classify(file,copies)) { found=true; continue; }
                if (file.size!=1342275584 && file.size!=745406464) continue;
                auto kind=header(file);
                if (kind==Kind::Unplugged) { full=file; found=true; }
                if (kind==Kind::Starter) { starter=file; found=true; }
            }
            check(found,"This file does not contain Unplugged songs.");
            for (auto& [dir,copy]:copies) {
                if (copy.slot<0) continue;
                auto& chosen=inputs[copy.slot];
                bool fullGame=upper(dir+"/").find("FULL-GAME/")!=std::string::npos;
                if (chosen.slot<0 || (copy.complete() && (!chosen.complete() || fullGame)))
                    chosen=std::move(copy);
            }
        }
        Bytes icons;
        if (full.src || starter.src) icons=disc(full.src?full:starter,inputs,p);
        std::optional<Output> songs, artwork;
        makePack(inputs,pack,p,songs);
        if (!art.empty() && !icons.empty()) {
            auto& out=artwork.emplace(art);
            out.write(icons);
            out.finish();
        }
        running(p);
        if (artwork) artwork->publish();
        if (songs) songs->publish();
    });
}

bool extractCartridge(Source& source,const fs::path& path,Progress& p,std::string& error) {
    return attempt(p,error,[&] {
        for (auto& file:members(source)) {
            auto kind=header(file);
            if (kind!=Kind::LegoRockBand && kind!=Kind::RockBand3) continue;
            Output out(path);
            Stream stream(file,&p);
            p.total=int(file.size/65536);
            while (stream.pos<file.size) {
                out.write(stream.next(65536));
                ++p.done;
            }
            running(p);
            out.finish();
            out.publish();
            return;
        }
        throw std::runtime_error("No supported DS cartridge was found.");
    });
}
}
