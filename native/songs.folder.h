#pragma once
#include "import/import.h"
#include <map>
#include <functional>

class SongLibrary;
struct GameData;
namespace folder {
namespace fs=std::filesystem;
using namespace importer;
struct File:Source {
    std::shared_ptr<const uint8_t> bytes;
    size_t length=0;
    u64 modified=0;
    std::string name;
    u64 size() const override {return length;}
    bool read(u64,void*,size_t) override;
    const uint8_t* data() const {return bytes.get();}
    explicit operator bool() const {return data()!=nullptr;}
};
struct Scan {
    File lego,rb3,pack,art,archive;
    char only=0,preferred='E';
    int priority=0;
    std::map<int,File> fallback;
    bool readable=false;
    int sources=0;
    std::vector<File> discs;
    std::map<std::string,File> exports,icons;
    std::string error;
    enum Origin { Automatic=1, Saved=3, Folder=5 };
    void add(File file,Origin origin=Folder);
    bool unpackGame(const fs::path& storage,const std::function<bool(const File&)>& valid={});
    void scan(const fs::path& root,bool exports=true);
    void prepare(const fs::path& storage,bool selected);
    bool open(SongLibrary& songs);
};
File mapFile(const fs::path&);
#ifdef __ANDROID__
File mapFd(int fd,const std::string& name);
#endif
void cancel();
void stop();
bool busy();
int converted();
std::string status(int source,bool loaded=false);
std::string detail(int source);
std::string notice();
std::string missing(int mask);
bool upgrade(const GameData&,int mask,bool oldSettings,bool seen);
}
