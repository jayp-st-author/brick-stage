#include "songs.folder.h"
#include "runtime.h"
#include <algorithm>
#include <cstring>
#include <thread>
#include <fstream>
#include <zlib.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace folder {
using namespace std;
bool File::read(u64 at,void* out,size_t n) {
    if(!bytes || at>length || n>length-at)return false;
    memcpy(out,data()+at,n);
    return true;
}
#ifdef __ANDROID__
File mapFd(int fd,const string& name) {
    struct stat s;
    if(fstat(fd,&s) || s.st_size<=0 || s.st_size>0x80000000LL)return {};
    size_t n=s.st_size;
    // ponytail: removing or shrinking a mapped source during play can cause SIGBUS. Copy locally if live changes must work.
    auto p=mmap(nullptr,n,PROT_READ,MAP_PRIVATE,fd,0);
    if(p==MAP_FAILED)return {};
    File file;
    file.name=name;
    file.bytes={static_cast<const uint8_t*>(p),[n](auto v){munmap((void*)v,n);}};
    file.length=n;
    file.modified=s.st_mtime;
    return file;
}
#endif
File mapFile(const fs::path& path) {
#ifdef _WIN32
    auto h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if(h==INVALID_HANDLE_VALUE)return {};
    FILETIME modified{};
    GetFileTime(h,nullptr,nullptr,&modified);
    LARGE_INTEGER n{};
    auto view=GetFileSizeEx(h,&n) && n.QuadPart>0 && n.QuadPart<=0x80000000LL?
        CreateFileMappingW(h,nullptr,PAGE_READONLY,0,0,nullptr):nullptr;
    CloseHandle(h);
    if(!view)return {};
    auto p=MapViewOfFile(view,FILE_MAP_READ,0,0,0);
    CloseHandle(view);
    if(!p)return {};
    File file;
    file.name=path.generic_u8string();
    file.bytes={static_cast<const uint8_t*>(p),[](auto v){UnmapViewOfFile(v);}};
    file.length=n.QuadPart;
    file.modified=(u64(modified.dwHighDateTime)<<32)|modified.dwLowDateTime;
#else
    int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC);
    if(fd<0)return {};
    File file=mapFd(fd,path.generic_u8string());
    close(fd);
#endif
    return file;
}

static string extension(const string& name) {
    auto ext=fs::u8path(name).extension().u8string();
    for(auto& c:ext)if(c>='A' && c<='Z')c+=32;
    return ext;
}
void Scan::add(File file,Origin origin) {
    if(!file)return;
    auto ext=extension(file.name);
    if(ext==".rgb") {if(file.size()==47*8192)icons[file.name]=file;return;}
    if(ext==".at3" || ext==".str" || ext==".rbu" || ext==".atm" || ext==".edat") {
        if(exports.size()<4096)exports.emplace(file.name,file);
        return;
    }
    bool zip=file.size()>=4 && !memcmp(file.data(),"PK\3\4",4);
    char region=0;
    auto kind=identify(file,file.name,&region);
    switch(kind) {
    case Kind::LegoRockBand: {
        if(only && only!=region)break;
        if(origin==Saved)preferred=region;
        int rank=origin+(region==preferred);
        if(rank>priority) {
            if(lego)fallback.emplace(priority,lego);
            lego=file;
            priority=rank;
        } else fallback.emplace(rank,file);
        break;
    }
    case Kind::RockBand3:
        if(zip) {if(!archive)archive=file;}
        else if(!rb3)rb3=file;
        break;
    case Kind::Pack:
        if(!pack && !zip)pack=file;
        break;
    case Kind::Unplugged: case Kind::Starter: case Kind::UnpluggedDlc: case Kind::Export:
        if(kind==Kind::Export)readable=true;
        sources|=kind==Kind::UnpluggedDlc?8:kind==Kind::Export?12:4;
        discs.push_back(file);
        break;
    default:
        if(zip || ext==".zip")error="Unsupported or damaged ZIP. Check your song files.";
        else if(ext==".bricksongs")error="The song pack is damaged.";
    }
}
void Scan::scan(const fs::path& root,bool deep) {
    error_code ec;
    for(fs::recursive_directory_iterator it(root,fs::directory_options::skip_permission_denied,ec),end;
        !ec && it!=end;it.increment(ec)) {
        if(it->is_symlink(ec)) {it.disable_recursion_pending();continue;}
        if(it->is_directory(ec)) {
            if(deep?it.depth()>=3:it.depth() || it->path().filename()!="Games to import songs from")
                it.disable_recursion_pending();
            continue;
        }
        if(!it->is_regular_file(ec))continue;
        auto ext=extension(it->path().u8string());
        if((it.depth()<=1 && (ext==".zip" || ext==".nds" || ext==".iso" || ext==".bricksongs" || ext==".rgb")) ||
           (deep && (ext==".at3" || ext==".str" || ext==".rbu" || ext==".atm" || ext==".edat")))
            add(mapFile(it->path()),deep?Folder:Automatic);
    }
    if(ec && deep)error="Cannot read this folder. Choose it again.";
}
struct Export:Source {
    map<string,File> filesByName;
    u64 size() const override {return 0;}
    bool read(u64,void*,size_t) override {return false;}
    vector<string> files() const override {
        vector<string> names;
        for(auto& entry:filesByName)names.push_back(entry.first);
        return names;
    }
    unique_ptr<Source> open(const string& name) override {
        return make_unique<File>(filesByName.at(name));
    }
};

static thread job;
static Progress progress;
static atomic<int> pending,completed;
static mutex guard;
static string message,errors[4];
void cancel() {progress.cancel=true;}
void stop() {cancel();if(job.joinable())job.join();}
bool busy() {return pending!=0;}
int converted() {return completed;}
string status(int source,bool loaded) {
    if(pending.load()&(1<<source)) {
        int total=progress.total;
        return "Converting "+to_string(total?min(100,100*progress.done/total):0)+"%";
    }
    if(converted()&(1<<source))return "Restart to play";
    if(loaded)return {};
    if(source==4)return "None";
    return source>=2 && source<=3 && detail(source).find("encrypted")!=string::npos?"Needs readable files":"Missing";
}
string detail(int source) {
    lock_guard<mutex> lock(guard);
    return source>0 && source<=3?errors[source]:"";
}
string notice() {
    lock_guard<mutex> lock(guard);
    string result;
    result.swap(message);
    return result;
}
bool Scan::open(SongLibrary& songs) {
    if(songs.open(lego.data(),rb3.data(),pack.data(),pack.size(),true))return true;
    if(!pack)return false;
    // A bad optional pack must not lock the player out of the cartridge.
    pack=art={};
    songs=SongLibrary{};
    custom::originals.clear();
    {
        lock_guard<mutex> lock(guard);
        message="Could not load the song pack. Check the file in your song folder.";
    }
    return (!rb3 && custom::list().empty()) || songs.open(lego.data(),rb3.data(),nullptr,0,true);
}
bool upgrade(const GameData& game,int mask,bool oldSettings,bool seen) {
    if(seen || !(mask&4))return false;
    if(oldSettings)return true;
    for(unsigned i=SongLibrary::addedSongs;i<SongLibrary::official;i++) {
        auto& p=game.songProgress[i];
        if(p.rating || p.score || p.played)return true;
    }
    return false;
}
string missing(int mask) {
    string result;
    for(int i=1;i<=3;i++)if(mask&(1<<i)) {
        if(!result.empty())result+=", ";
        result+=i==1?"Rock Band 3":i==2?"Unplugged":"Unplugged DLC";
    }
    return result.empty()?result:"Missing "+result+". Options > Port settings > Songs";
}
static bool space(const fs::path& dir,uintmax_t needed,string& why,const fs::path& game={}) {
    error_code ec;
    fs::create_directories(dir,ec);
    if(ec) {why="Cannot create the song folder.";return false;}
    for(auto path:{dir/"rb3.nds",dir/"songs.bricksongs",dir/"songs.rgb",game}) {
        if(path.empty())continue;
        path+=".importing";
        if(fs::is_regular_file(fs::symlink_status(path,ec)))fs::remove(path,ec);
    }
    auto available=fs::space(dir,ec).available;
    if(!ec && available>=needed+300000000)return true;
    why="Not enough space. Keep "+to_string((needed+999999)/1000000+300)+" MB free for songs.";
    return false;
}
// Older releases accepted a ZIP as the required cartridge. Load it on the startup worker.
static bool unpack(File& lego,const fs::path& dir,string& error) {
    if(!lego || memcmp(lego.data(),"PK\3\4",4))return bool(lego);
    auto path=dir/("lego-"+to_string(crc32(0,lego.data(),lego.size()))+".nds");
    auto cached=mapFile(path);
    if(!cached || identify(cached,"")!=Kind::LegoRockBand) {
        Progress loading;
        if(!space(dir,268435456,error,path) || !extractCartridge(lego,path,loading,error))return false;
        cached=mapFile(path);
    }
    if(!cached) {error="Could not read the extracted cartridge.";return false;}
    cached.name=lego.name;
    lego=std::move(cached);
    return true;
}
bool Scan::unpackGame(const fs::path& dir,const function<bool(const File&)>& valid) {
    while(lego) {
        if(unpack(lego,dir,error)) {
            if(!valid || valid(lego)) {
                fallback.clear();
                return true;
            }
            error="Choose an unmodified USA or European LEGO Rock Band DS cartridge.";
        }
        if(fallback.empty())break;
        auto next=prev(fallback.end());
        lego=next->second;
        fallback.erase(next);
    }
    return false;
}
static uLong fingerprint(const File& file,uLong key=0) {
    auto id=file.name+"\n"+to_string(file.size())+" "+to_string(file.modified);
    key=crc32(key,(const Bytef*)id.data(),id.size());
    // Document providers may report a zero timestamp and the same relative name.
    auto n=min<size_t>(4096,file.size());
    return crc32(crc32(key,file.data(),n),file.data()+file.size()-n,n);
}
void Scan::prepare(const fs::path& dir,bool selected) {
    if(busy())return;
    if(job.joinable())job.join();
    if(!selected)completed=0;
    const auto cart=dir/"rb3.nds",out=dir/"songs.bricksongs",rgb=dir/"songs.rgb";
    auto rbStamp=dir/"rb3.txt";
    auto rbKey=archive?fingerprint(archive):0;
    int mask=0;
    if(!rb3 || rb3.name==cart.generic_u8string()) {
        auto cached=mapFile(cart);
        if(cached && identify(cached,"")==Kind::RockBand3)rb3=cached;
        uLong known;
        if(archive && (!rb3 || !(ifstream(rbStamp)>>known) || known!=rbKey))mask=2;
    }
    auto cached=mapFile(out);
    if(cached && identify(cached,"")==Kind::Pack && (!pack || cached.data()[8]>pack.data()[8])) {
        pack=cached;
        art=mapFile(rgb);
    } else if(pack) {
        auto path=fs::u8path(pack.name).replace_extension(".rgb").generic_u8string();
        if(icons.count(path))art=icons.at(path);
    }
    if(art.size()!=47*8192)art={};
    int count=pack?pack.data()[8]:0;
    if(count<47 || pack.name==out.generic_u8string())mask|=sources|(exports.empty()?0:12);

    // A partial export or encrypted disc can take minutes to scan. Picking it again forces a retry.
    auto stamp=dir/"sources.txt";
    uLong key=0;
    sort(discs.begin(),discs.end(),[](const File& a,const File& b){return a.name<b.name;});
    for(auto& file:discs)key=fingerprint(file,key);
    for(auto& file:exports)key=fingerprint(file.second,key);
    string previous;
    if((!selected || count==47) && (mask&12)) {
        ifstream last(stamp);
        uLong known;
        u64 size;
        if(last>>known>>size && known==key && size==cached.size()) {
            last.ignore();
            getline(last,previous);
            mask&=~12;
        }
    }
    {
        lock_guard<mutex> lock(guard);
        for(auto& e:errors)e.clear();
        if(sources&4 || !exports.empty())errors[2]=previous;
        if(sources&8 || !exports.empty())errors[3]=previous;
        message=error;
        if(selected && !mask && message.empty())message=rb3 || pack?"Songs found. Restart to play them.":"No added songs found.";
    }
    if(!mask)return;
    auto needed=(!exports.empty() || readable)?0x50000000:47*8192;
    progress.cancel=false;
    progress.done=progress.total=0;
    pending=mask;
    job=thread([=,zip=archive,inputs=std::move(discs),tree=std::move(exports)]() mutable {
        string why;
        int added=0;
        try {
            if(mask&2) {
                if(space(dir,268435456,why) && extractCartridge(zip,cart,progress,why)) {
                    ofstream(rbStamp)<<rbKey<<"\n";
                    added+=25;
                    completed|=2;
                }
                if(mask&12)pending.fetch_and(~2);
                lock_guard<mutex> lock(guard);
                errors[1]=why;
            }
            if((mask&12) && !progress.cancel) {
                why.clear();
                Export source;
                source.filesByName=std::move(tree);
                vector<Source*> refs;
                for(auto& file:inputs)refs.push_back(&file);
                if(!source.filesByName.empty() && identify(source,"")!=Kind::Unknown)refs.push_back(&source);
                if(refs.empty())why="No readable Unplugged songs were found.";
                else if(space(dir,needed,why)) {
                    bool ok=convert(refs,out,rgb,progress,why);
                    for(auto& r:progress.results) {
                        if(r.imported) {
                            ++added;
                            completed|=SongLibrary::dlc(SongLibrary::addedSongs+r.slot)?8:4;
                        }
                        else if(r.message.find("encrypted")!=string::npos)why=r.message;
                    }
                    if(!progress.cancel && (ok || why.find("encrypted")!=string::npos))
                        ofstream(stamp)<<key<<" "<<mapFile(out).size()<<"\n"<<why<<"\n";
                }
                lock_guard<mutex> lock(guard);
                if(mask&4)errors[2]=why;
                if(mask&8)errors[3]=why;
            }
        } catch(const exception&) {why="Cannot import these files.";}
        lock_guard<mutex> lock(guard);
        message=added?(added==1?"1 song added. Restart to play it.":to_string(added)+" songs added. Restart to play them."):why;
        pending=0;
    });
}
}
