#include "custom.h"
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <random>
#include <set>
#include <string_view>
#define DR_WAV_NO_STDIO
#define DR_WAV_IMPLEMENTATION
#include "../third_party/decoders/dr_wav.h"
#define DR_MP3_NO_STDIO
#define DR_MP3_IMPLEMENTATION
#include "../third_party/decoders/dr_mp3.h"
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../third_party/decoders/stb_vorbis.c"

#include "import/import.h"
#include "host.h"

namespace custom {
using namespace std;
using PCM=vector<int16_t>;
map<string,Original> originals;
namespace {
fs::path root;
map<fs::path,fs::file_time_type> verified;
constexpr int limit=4*1024*1024;
constexpr const char* names[]={"drums.ogg","bass.ogg","guitar.ogg","vocals.ogg","backing.ogg","song.brickchart"};
bool regular(const fs::path& path) {
    error_code ec;
    return fs::is_regular_file(fs::symlink_status(path,ec));
}
bool folder(const fs::path& path) {
    error_code ec;
    return fs::is_directory(fs::symlink_status(path,ec));
}
Bytes bytes(const fs::path& path,size_t maxSize) {
    if (!regular(path)) return {};
    ifstream f(path,ios::binary|ios::ate);
    auto n=f.tellg();
    if (n<=0 || uint64_t(n)>maxSize) return {};
    Bytes b(n);
    f.seekg(0);
    if (!f.read((char*)b.data(),n)) return {};
    return b;
}
bool put(const fs::path& path,const void* ptr,size_t n) {
    if (!n) return false;
    auto temp=path;
    temp+=".tmp";
    error_code ec;
    fs::remove(temp,ec);
    if (ec) return false;
    ofstream f(temp,ios::binary);
    f.write((const char*)ptr,n);
    f.close();
    if (f) fs::rename(temp,path,ec);
    if (f && !ec) return true;
    fs::remove(temp,ec);
    return false;
}
template<class T> bool put(const fs::path& path,const T& data) {
    return put(path,data.data(),data.size());
}
bool readSong(const fs::path& path,Song& s,bool shared=false) {
    auto b=bytes(path,chart::maxText);
    return (shared?chart::read:chart::readDraft)(string(b.begin(),b.end()),s);
}
bool freeSlot(const Song& song) {
    if (root.empty() || !chart::valid(song)) return false;
    int n=0;
    for (auto& s:list()) {
        if (s.id==song.id || (!s.base.empty() && s.base==song.base)) return false;
        if (s.base.empty()) n++;
    }
    return !song.base.empty() || n<64;
}
bool resolve(const Song& patch,Song& song) {
    if (patch.base.empty()) { song=patch; return true; }
    auto it=originals.find(patch.base);
    return it!=originals.end() && chart::apply(it->second.song,patch,song);
}
string serialize(const Song& song) {
    if (song.base.empty()) return chart::writeDraft(song);
    Song patch;
    auto it=originals.find(song.base);
    return it!=originals.end() && chart::changes(it->second.song,song,patch)?chart::writeDraft(patch):"";
}
bool cache(const fs::path&,const Song&,const Audio&,bool);
bool playableOrDraft(const Song& s) {
    chart::Resources converted;
    return !chart::missing(s).empty() || chart::encode(s,converted);
}
bool publish(const Song& song,const Audio& paths,bool local,bool locked=false) {
    if (!freeSlot(song) || !playableOrDraft(song)) return false;
    auto text=serialize(song);
    if (text.empty()) return false;
    auto stage=root/("."+newId());
    error_code ec;
    if (!fs::create_directory(stage,ec)) return false;
    bool ok=put(stage/names[5],text) && (!locked || put(stage/"downloaded","1",1));
    Audio staged;
    for (int i=0;i<5 && ok;i++) if (!paths[i].empty()) {
        auto dst=stage/(local?to_string(i)+".audio":names[i]);
        staged[i]=dst;
        ok=fs::copy_file(paths[i],dst,ec);
    }
    if (ok && song.base.empty()) ok=cache(stage,song,staged,local);
    if (ok) fs::rename(stage,root/song.id,ec);
    if (ok && !ec) return true;
    for (auto& name:names) fs::remove(stage/name,ec);
    for (auto name:{"downloaded","cache"}) fs::remove(stage/name,ec);
    for (int i=0;i<5;i++) fs::remove(stage/(to_string(i)+".audio"),ec);
    fs::remove(stage,ec);
    return false;
}

template<class Read> bool convert(int hz,int ch,Read read,PCM& out) {
    if (hz<8000 || hz>192000 || (ch!=1 && ch!=2)) return false;
    int16_t samples[4096];
    int64_t total=0;
    for (;;) {
        int count=read(samples,2048);
        if (count<0 || count>2048 || (total+count)>600LL*hz) return false;
        if (!count) return !out.empty();
        while (int64_t(out.size())*hz/rate<total+count) {
            int i=int(int64_t(out.size())*hz/rate-total)*ch;
            out.push_back((int(samples[i])+samples[i+ch-1])/2);
        }
        total+=count;
    }
}
bool decode(const fs::path& path,bool ogg,PCM& out) {
    auto b=bytes(path,ogg?limit:256u*1024*1024);
    if (b.size()<16) return false;
    if (!memcmp(b.data(),"OggS",4)) {
        unique_ptr<stb_vorbis,decltype(&stb_vorbis_close)> v(
            stb_vorbis_open_memory(b.data(),int(b.size()),nullptr,nullptr),stb_vorbis_close);
        if (!v) return false;
        auto info=stb_vorbis_get_info(v.get());
        return convert(info.sample_rate,info.channels,[&](short* dst,int n) {
            return stb_vorbis_get_samples_short_interleaved(v.get(),info.channels,dst,n*info.channels);
        },out) && !stb_vorbis_get_error(v.get());
    }
    if (ogg) return false;
    drwav wav;
    if (drwav_init_memory(&wav,b.data(),b.size(),nullptr)) {
        bool ok=convert(wav.sampleRate,wav.channels,[&](short* dst,int n) {
            return drwav_read_pcm_frames_s16(&wav,n,dst);
        },out);
        drwav_uninit(&wav);
        return ok;
    }
    drmp3 mp3;
    if (!drmp3_init_memory(&mp3,b.data(),b.size(),nullptr)) return false;
    bool ok=convert(mp3.sampleRate,mp3.channels,[&](short* dst,int n) {
        return drmp3_read_pcm_frames_s16(&mp3,n,dst);
    },out);
    drmp3_uninit(&mp3);
    return ok;
}
bool inspect(Song& s,const Audio& paths,bool ogg) {
    int longest=0;
    for (auto& path:paths) if (!path.empty()) {
        PCM pcm;
        if (!decode(path,ogg,pcm)) return false;
        longest=max(longest,int((pcm.size()*1000+rate/2)/rate));
    }
    if (longest<1 || (s.length && abs(s.length-longest)>1000)) return false;
    if (!s.length) s.length=longest;
    return true;
}
Audio audio(const string& id,bool& local) {
    Audio result;
    local=false;
    for (int i=0;i<5;i++) {
        auto path=root/id/(to_string(i)+".audio");
        if (regular(path)) local=true;
        else path=root/id/names[i];
        if (regular(path)) result[i]=path;
    }
    return result;
}
}
void init(const fs::path& home) {
    verified.clear();
    root=home/"custom";
    error_code ec;
    fs::create_directories(root,ec);
    if (ec || !folder(root)) root.clear();
}
string newId() {
    random_device rd;
    string id;
    for (int i=0;i<16;i++) id+="0123456789abcdef"[rd()&15];
    return id;
}
bool downloaded(const string& id) {
    return !root.empty() && chart::hex(id,16) && regular(root/id/"downloaded");
}
uint32_t recordId(const string& s,const vector<uint32_t>& used) {
    if (root.empty() || !chart::hex(s,16) || !folder(root/s)) return 0;
    auto file=root/s/"record";
    auto read=[](const fs::path& path) {
        auto data=bytes(path,4);
        uint32_t value=0;
        if (data.size()==4) memcpy(&value,data.data(),4);
        return value;
    };
    uint32_t id=read(file);
    if (id && id!=UINT32_MAX && find(used.begin(),used.end(),id)==used.end()) return id;
    // A newly added earlier song must leave later songs' assignments alone.
    set<uint32_t> reserved(used.begin(),used.end());
    error_code ec;
    for (fs::directory_iterator i(root,ec),end;!ec && i!=end;i.increment(ec))
        if (chart::hex(i->path().filename().u8string(),16) && folder(i->path()))
            reserved.insert(read(i->path()/"record"));
    if (ec) return 0;
    uint64_t v=strtoull(s.c_str(),nullptr,16);
    id=uint32_t(v)^uint32_t(v>>32);
    while (!id || id==UINT32_MAX || reserved.count(id)) ++id;
    return put(file,&id,sizeof id)?id:0;
}
vector<Song> list() {
    vector<Song> result;
    if (root.empty()) return result;
    error_code ec;
    for (fs::directory_iterator i(root,ec),end;!ec && i!=end;i.increment(ec)) {
        auto path=i->path();
        auto id=path.filename().u8string();
        Song s;
        if (chart::hex(id,16) && folder(path) && readSong(path/names[5],s) && s.id==id)
            result.push_back(std::move(s));
    }
    sort(result.begin(),result.end(),[](auto& a,auto& b){return a.id<b.id;});
    return result;
}
bool load(const string& id,Song& s) {
    Song patch;
    return !root.empty() && chart::hex(id,16) && folder(root/id) &&
        readSong(root/id/names[5],patch) && patch.id==id && resolve(patch,s);
}
bool save(const Song& s) {
    if (root.empty() || !chart::valid(s)) return false;
    bool local;
    audio(s.id,local);
    if (local && s.license!="none") return false;
    auto dir=root/s.id;
    if (!folder(dir)) return !s.base.empty() && publish(s,{},false);
    Song prior;
    auto text=serialize(s);
    if (text.empty() || !playableOrDraft(s) || !load(s.id,prior) || prior.base!=s.base || prior.length!=s.length ||
        (downloaded(s.id) && (prior.license!=s.license || prior.source!=s.source))) return false;
    auto next=dir/"next",current=dir/names[5];
    if (!put(next,text)) return false;
    error_code ec;
    auto undo=dir/"undo",old=dir/"old-undo";
    bool hadUndo=regular(undo);
    if (hadUndo) fs::rename(undo,old,ec);
    if (!ec) {
        if (put(undo,bytes(current,chart::maxText))) {
            fs::rename(next,current,ec);
            if (!ec) {
                if (hadUndo) fs::remove(old,ec);
                return true;
            }
            if (!hadUndo) fs::remove(undo,ec);
        }
        if (hadUndo) fs::rename(old,undo,ec);
    }
    fs::remove(next,ec);
    return false;
}
bool undo(const string& id) {
    Song patch,s;
    return chart::hex(id,16) && !root.empty() && folder(root/id) && readSong(root/id/"undo",patch) &&
        patch.id==id && resolve(patch,s) && save(s);
}
bool erase(const string& id) {
    if (!chart::hex(id,16) || root.empty() || !folder(root/id)) return false;
    auto dir=root/(".deleted-"+newId());
    error_code ec;
    fs::rename(root/id,dir,ec);
    if (ec) return false;
    verified.erase(root/id/"cache");
    for (auto name:names) fs::remove(dir/name,ec);
    for (int i=0;i<5;i++) {
        fs::remove(dir/(to_string(i)+".audio"),ec);
        fs::remove(dir/(to_string(i)+".adx"),ec);
    }
    for (auto name:{"undo","old-undo","next","downloaded","cache","record"}) fs::remove(dir/name,ec);
    fs::remove(dir,ec);
    return !ec;
}
bool autosave(const Song& s) { return !root.empty() && put(root/"draft",serialize(s)); }
bool recover(Song& s) {
    Song patch;
    return !root.empty() && readSong(root/"draft",patch) && resolve(patch,s);
}
void discard() {
    error_code ec;
    if (!root.empty()) fs::remove(root/"draft",ec);
}
bool create(Song& s,const Audio& paths) {
    if (!s.base.empty() || !inspect(s,paths,false)) return false;
    if (s.id.empty()) s.id=newId();
    bool local=false;
    for (auto& path:paths) if (!path.empty()) {
        auto b=bytes(path,limit);
        if (b.size()<4 || memcmp(b.data(),"OggS",4)) local=true;
    }
    if (local && s.license!="none") return false;
    if (s.beats.empty()) for (int i=0;i<s.length;i+=500) s.beats.push_back({i,i%2000==0});
    return publish(s,paths,local);
}
bool duplicate(const Song& s,Song& copy) {
    if (!s.base.empty() || !chart::hex(s.id,16) || root.empty() || !folder(root/s.id)) return false;
    bool local;
    copy=s;
    copy.id=newId();
    auto paths=audio(s.id,local);
    Song prior;
    bool locked=downloaded(s.id);
    if (locked && (!load(s.id,prior) || prior.license!=s.license || prior.source!=s.source)) return false;
    return (!local || copy.license=="none") && publish(copy,paths,local,locked);
}
string shareError(const Song& s) {
    auto reason=chart::missing(s);
    if (!reason.empty()) return reason;
    if (!s.base.empty()) {
        auto it=originals.find(s.base);
        if (it==originals.end()) return "Install the original song first.";
        if (s.tracks==it->second.song.tracks) return "Change a note or phrase before sharing.";
    }
    if (s.license!="own" && s.source=="-") return "Enter a music source before sharing.";
    return {};
}
bool share(const string& id,const fs::path& dest) {
    Song s;
    error_code ec;
    if (!load(id,s) || !shareError(s).empty() || !folder(dest) || !fs::is_empty(dest,ec)) return false;
    if (s.license!="none") {
        bool local,any=false;
        auto paths=audio(id,local);
        if (local || !inspect(s,paths,true)) return false;
        for (int i=0;i<5;i++) if (!paths[i].empty()) {
            if (!fs::copy_file(paths[i],dest/names[i],ec)) return false;
            any=true;
        }
        if (!any) return false;
    }
    return put(dest/names[5],serialize(s));
}
bool install(const fs::path& dir,const fs::path& mix) {
    Song patch,s;
    if (!folder(dir) || !readSong(dir/names[5],patch,true) || !resolve(patch,s) || !chart::missing(s).empty()) return false;
    Audio paths;
    error_code ec;
    for (fs::directory_iterator i(dir,ec),end;!ec && i!=end;i.increment(ec)) {
        auto name=i->path().filename().u8string();
        int k=find(begin(names),std::end(names),name)-begin(names);
        if (k>5 || !regular(i->path())) return false;
        if (k<5) {
            if (s.license=="none") return false;
            paths[k]=i->path();
        }
    }
    if (ec) return false;
    if (!s.base.empty()) return publish(s,{},false,true);
    bool local=all_of(paths.begin(),paths.end(),[](auto& p){return p.empty();});
    if (local) {
        if (mix.empty() || s.license!="none") return false;
        paths[4]=mix;
    }
    return publish(s,paths,local,true);
}

namespace {
int16_t clip(int x) { return int16_t(clamp(x,-32768,32767)); }
int frames(const Song& s) {return int((int64_t(s.length)*rate+999)/1000);}
bool cache(const fs::path& dir,const Song& s,const Audio& paths,bool local) {
    int count=frames(s);
    Bytes data;
    auto append=[&](const Bytes& b){data.insert(data.end(),b.begin(),b.end());};
    PCM backing;
    if (!paths[4].empty() && !decode(paths[4],!local,backing)) return false;
    size_t longest=backing.size();
    backing.resize(count);
    vector<int> sum(min(16*rate,count));
    for (int i=0;i<4;i++) {
        PCM pcm;
        if (!paths[i].empty() && !decode(paths[i],!local,pcm)) return false;
        longest=max(longest,pcm.size());
        pcm.resize(count);
        // Distribute the backing across all channels so misses never silence the mix.
        for (int j=0;j<count;j++) {
            pcm[j]=clip((4*int(pcm[j])+backing[j])/5);
            if (j<int(sum.size())) sum[j]+=pcm[j];
        }
        if (i==1) {
            for (int j=0;j<count;j+=2) pcm[j/2]=(int(pcm[j])+pcm[min(j+1,count-1)])/2;
            pcm.resize((count+1)/2);
        }
        append(importer::adx(pcm,i==1?rate/2:rate,1));
    }
    if (!longest || abs(int((longest*1000+rate/2)/rate)-s.length)>1000) return false;
    PCM stereo;
    for (int i=0;i<int(sum.size()*32728/rate);i++) {
        auto value=clip(sum[int64_t(i)*rate/32728]);
        stereo.insert(stereo.end(),2,value);
    }
    append(importer::adx(stereo,32728,2));
    uint32_t crc=crc32(0,data.data(),data.size());
    data.resize(data.size()+4);
    memcpy(data.data()+data.size()-4,&crc,4);
    verified.erase(dir/"cache");
    return put(dir/"cache",data);
}
shared_ptr<const uint8_t> mapFile(const fs::path& path,size_t size) {
#ifdef _WIN32
    auto file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,
                          OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) return {};
    auto mapping=CreateFileMappingW(file,nullptr,PAGE_READONLY,0,0,nullptr);
    CloseHandle(file);
    if (!mapping) return {};
    auto view=MapViewOfFile(mapping,FILE_MAP_READ,0,0,size);
    CloseHandle(mapping);
    if (!view) return {};
    return {static_cast<const uint8_t*>(view),UnmapViewOfFile};
#else
    int fd=open(path.c_str(),O_RDONLY|O_NOFOLLOW);
    if (fd<0) return {};
    struct stat st{};
    void* view=fstat(fd,&st)==0 && st.st_size==off_t(size)?
        mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fd,0):MAP_FAILED;
    close(fd);
    if (view==MAP_FAILED) return {};
    return {static_cast<uint8_t*>(view),[size](uint8_t* p){munmap(p,size);}};
#endif
}
}
bool prepare(const Song& s) {
    if (!chart::valid(s) || !s.base.empty() || root.empty() || !folder(root/s.id)) return false;
    bool local;
    auto paths=audio(s.id,local);
    return cache(root/s.id,s,paths,local);
}
static bool intact(const fs::path& path,size_t total) {
    error_code ec;
    if (!regular(path) || fs::file_size(path,ec)!=total+4 || ec) return false;
    auto stamp=fs::last_write_time(path,ec);
    auto it=verified.find(path);
    if (!ec && it!=verified.end() && it->second==stamp) return true;
    // Stream the integrity check so validation doesn't fault every mapped page into RAM.
    ifstream in(path,ios::binary);
    uint8_t buf[65536];
    uint32_t crc=0,expected;
    for (size_t pos=0;pos<total;) {
        auto n=min(total-pos,sizeof buf);
        if (!in.read((char*)buf,n)) return false;
        crc=crc32(crc,buf,n);
        pos+=n;
    }
    if (!in.read((char*)&expected,4) || expected!=crc) return false;
    if (!ec) verified[path]=stamp;
    return true;
}
bool assets(const Song& s,Stems& out) {
    if (!chart::valid(s) || !s.base.empty() || root.empty() || !folder(root/s.id)) return false;
    auto path=root/s.id/"cache";
    int count=frames(s);
    size_t total=0;
    Stems result;
    for (int i=0;i<5;i++) {
        int samples=i==4?min(16*32728,int(int64_t(count)*32728/rate)):i==1?(count+1)/2:count;
        result[i].length=58+((samples+31)/32)*18*(i==4?2:1);
        total+=result[i].length;
    }
    if (!intact(path,total)) return false;
    auto view=mapFile(path,total+4);
    if (!view) return false;
    auto ptr=view.get();
    for (int i=0;i<5;i++) {
        if (ptr[0]!=128 || ptr[18]!=4 || ptr[7]!=(i==4?2:1)) return false;
        result[i].view=shared_ptr<const uint8_t>(view,ptr);
        ptr+=result[i].length;
    }
    out=std::move(result);
    return true;
}

bool preview(const Song& s,PCM& mono) {
    Stems stems;
    auto original=originals.find(s.base);
    if (s.base.empty()?!assets(s,stems):original==originals.end()) return false;
    mono.assign(int64_t(s.length)*rate/1000,0);
    for (int i=0;i<4;i++) {
        Original::Stream stream=s.base.empty()?Original::Stream{stems[i].data(),stems[i].size()}:original->second.audio[i];
        auto b=stream.data;
        if (stream.size<40 || b[7]!=1) return false;
        int hz=b[10]*256+b[11],at=b[2]*256+b[3]+4;
        if (!hz || at<20) return false;
        double a=sqrt(2.)-cos(1000*3.141592653589793/hz),z=sqrt(2.)-1;
        double pole=(a-sqrt(a*a-z*z))/z;
        int c1=lround(8192*pole),c2=lround(-4096*pole*pole);
        int prev=0,older=0;
        size_t n=0,j=0;
        for (;at+18<=int(stream.size) && j<mono.size();at+=18) {
            int scale=b[at]*256+b[at+1];
            if (scale>=32768) break;
            for (int k=0;k<32;k++) {
                int code=(b[at+2+k/2]>>(k%2?0:4))&15;
                int value=clip(((c1*prev+c2*older)>>12)+scale*(code>=8?code-16:code));
                older=prev;
                prev=value;
                ++n;
                while (j<mono.size() && j*hz<n*rate) {
                    mono[j]=clip(int(mono[j])+value);
                    j++;
                }
            }
        }
    }
    return true;
}

bool score(const string& id,Score& value,bool update) {
    if (root.empty() || !chart::hex(id,16)) return false;
    auto path=root/(id+".score");
    Bytes data(id.begin(),id.end());
    if (!update) {
        auto b=bytes(path,60);
        if (b.size()!=60 || !equal(data.begin(),data.end(),b.begin())) return false;
        data.assign(b.begin(),b.begin()+28);
        auto hash=host::digest(data);
        if (hash.size()!=64) return false;
        for (int i=0;i<32;i++) if (b[i+28]!=strtoul(hash.substr(i*2,2).c_str(),nullptr,16)) return false;
        memcpy(value.data(),data.data()+16,12);
        return true;
    }
    data.resize(28);
    memcpy(data.data()+16,value.data(),12);
    auto hash=host::digest(data);
    if (hash.size()!=64) return false;
    for (int i=0;i<32;i++) data.push_back(strtoul(hash.substr(i*2,2).c_str(),nullptr,16));
    return put(path,data);
}

namespace {
// Unknown fields still have to be well-formed JSON.
struct Json {
    char kind=0;
    string value;
    map<string,Json> fields;
    vector<Json> items;
    const Json& operator[](const string& key) const {
        static const Json missing;
        auto it=fields.find(key);
        return it==fields.end()?missing:it->second;
    }
    string text() const {return kind=='"'?value:"";}
    int number() const {
        if (kind!='n' || value.size()>9 || value.find_first_not_of("0123456789")!=string::npos) return -1;
        return atoi(value.c_str());
    }
};
struct Reader {
    string_view s;
    int nodes=0;
    char peek() {
        while (!s.empty() && strchr(" \r\n\t",s.front()) && s.front()) s.remove_prefix(1);
        return s.empty()?0:s.front();
    }
    bool eat(char c) {
        if (peek()!=c) return false;
        s.remove_prefix(1);
        return true;
    }
    bool quoted(string& text) {
        if (!eat('"')) return false;
        while (!s.empty()) {
            unsigned char c=s.front();
            s.remove_prefix(1);
            if (c=='"') return true;
            if (c<32) return false;
            if (c!='\\') { text+=char(c); continue; }
            if (s.empty()) return false;
            c=s.front(); s.remove_prefix(1);
            if (c=='u') {
                u16string units;
                do {
                    if (s.size()<4 || s.substr(0,4).find_first_not_of("0123456789abcdefABCDEF")!=s.npos) return false;
                    units+=char16_t(strtoul(string(s.substr(0,4)).c_str(),nullptr,16));
                    s.remove_prefix(4);
                    if (units.size()==2 || (units.front()&0xfc00)!=0xd800) break;
                    if (s.substr(0,2)!="\\u") return false;
                    s.remove_prefix(2);
                } while (true);
                auto str=chart::utf8(units);
                if (str.empty()) return false;
                text+=str;
            } else {
                auto i=string_view("\"\\/bfnrt").find(char(c));
                if (i==s.npos) return false;
                text+="\"\\/\b\f\n\r\t"[i];
            }
        }
        return false;
    }
    bool digits() {
        auto n=s.find_first_not_of("0123456789");
        if (!n) return false;
        s.remove_prefix(min(n,s.size()));
        return true;
    }
    bool parse(Json& v,int depth=0) {
        if (++nodes>300000 || depth>40) return false;
        v.kind=peek();
        if (v.kind=='"') return quoted(v.value);
        if (eat('{')) {
            if (eat('}')) return true;
            do {
                string key;
                if (!quoted(key) || !eat(':') || v.fields.count(key) || !parse(v.fields[key],depth+1)) return false;
            } while (eat(','));
            return eat('}');
        }
        if (eat('[')) {
            if (eat(']')) return true;
            do {
                if (!depth) return false;
                if (!parse(v.items.emplace_back(),depth+1)) return false;
            } while (eat(','));
            return eat(']');
        }
        for (string_view token:{"true","false","null"}) if (s.substr(0,token.size())==token) {
            s.remove_prefix(token.size());
            if (token=="null") v.kind='0';
            return true;
        }
        auto before=s;
        auto literal=[&](char c) {
            if (s.empty() || s.front()!=c) return false;
            s.remove_prefix(1);
            return true;
        };
        literal('-');
        if (!literal('0') && !digits()) return false;
        if (literal('.') && !digits()) return false;
        if (literal('e') || literal('E')) {
            if (!literal('+')) literal('-');
            if (!digits()) return false;
        }
        v.kind='n';
        v.value=before.substr(0,before.size()-s.size());
        return true;
    }
};
bool allowed(const Item& item) {
    auto& slug=item.slug;
    if (!chart::valid(item.details) || (item.details.source=="-" && item.details.license!="own") ||
        slug.empty() || slug.size()>60 || slug.front()=='-' ||
        slug.back()=='-' || slug.find("--")!=string::npos ||
        slug.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-")!=string::npos) return false;
    set<string> seen;
    for (auto& f:item.files) {
        bool chart=f.name==names[5];
        if (find(begin(names),std::end(names),f.name)==std::end(names) || !seen.insert(f.name).second ||
            f.size<=0 || f.size>int(chart?chart::maxText:limit) || !chart::hex(f.sha256,64) ||
            (!chart && item.details.license=="none")) return false;
    }
    return seen.count(names[5]);
}
}
bool catalogue(const Bytes& data,vector<Item>& out) {
    if (data.empty() || data.size()>limit) return false;
    string raw(data.begin(),data.end());
    for (char& c:raw) if (c=='\t' || c=='\n' || c=='\r') c=' ';
    if (chart::utf16(raw).empty()) return false;
    Reader reader{string_view((const char*)data.data(),data.size())};
    Json root;
    if (!reader.parse(root) || reader.peek() || !reader.s.empty() || root["version"].number()!=1 ||
        root["songs"].kind!='[' || root["songs"].items.size()>5000) return false;
    vector<Item> result;
    for (auto& j:root["songs"].items) {
        Item item;
        item.slug=j["slug"].text();
        auto& d=item.details;
        d.id=j["id"].text();
        d.base=j["base"].text();
        if (j["base"].kind!='0' && !chart::hex(d.base,8)) continue;
        d.title=j["title"].text();
        d.artist=j["artist"].text();
        d.charter=j["charter"].text();
        d.year=j["year"].number();
        d.genre=j["genre"].number();
        d.tier=j["tier"].number();
        d.length=j["length"].number();
        d.start=find(begin(chart::names),end(chart::names),j["start"].text())-begin(chart::names);
        d.license=j["license"].text();
        d.source=j["source"].text();
        for (auto& f:j["files"].items)
            item.files.push_back({f["name"].text(),f["sha256"].text(),f["size"].number()});
        if (!allowed(item)) continue;
        if (!result.empty() && result.back().slug>=item.slug) return false;
        result.push_back(std::move(item));
    }
    out=std::move(result);
    return true;
}
bool download(const Item& item,const Fetch& fetch,const fs::path& dest) {
    error_code ec;
    if (!allowed(item) || !folder(dest) || !fs::is_empty(dest,ec)) return false;
    for (auto& f:item.files) {
        Bytes b;
        if (!fetch("songs/"+item.slug+"/"+f.name,f.size,b) || b.size()!=size_t(f.size) ||
            host::digest(b)!=f.sha256 || !put(dest/f.name,b)) return false;
    }
    Song song,expected;
    if (!readSong(dest/names[5],song,true)) return false;
    expected=song;
    static_cast<chart::Details&>(expected)=item.details;
    return chart::write(expected)==chart::write(song);
}
}
