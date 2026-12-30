#pragma once
#include "chart.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>

namespace custom {
namespace fs=std::filesystem;
using chart::Song;
using chart::Bytes;
using Audio=std::array<fs::path,5>;
struct Stem {
    std::shared_ptr<const uint8_t> view;
    size_t length=0;
    const uint8_t* data() const {return view.get();}
    size_t size() const {return length;}
};
using Stems=std::array<Stem,5>;
using Score=std::array<uint32_t,3>;
struct File { std::string name,sha256; int size; };
struct Item { chart::Details details; std::string slug; std::vector<File> files; };
using Fetch=std::function<bool(const std::string&,size_t,Bytes&)>;
bool catalogue(const Bytes&,std::vector<Item>&);
bool download(const Item&,const Fetch&,const fs::path& emptyFolder);
bool install(const fs::path&,const fs::path& localMix={});
bool share(const std::string& id,const fs::path& emptyFolder);
void init(const fs::path& home);
std::vector<Song> list();
std::string newId();
bool load(const std::string& id,Song&);
bool save(const Song&);
bool undo(const std::string& id);
bool erase(const std::string& id);
bool autosave(const Song&);
bool recover(Song&);
void discard();
bool create(Song&,const Audio&);
bool duplicate(const Song&,Song&);
bool downloaded(const std::string& id);
bool prepare(const Song&);
std::string shareError(const Song&);
bool assets(const Song&,Stems&);
bool score(const std::string& id,Score& value,bool update);
uint32_t recordId(const std::string&,const std::vector<uint32_t>& used);
struct Original {
    Song song;
    struct Stream { const uint8_t* data; size_t size; };
    std::array<Stream,4> audio;
};
extern std::map<std::string,Original> originals;
bool preview(const Song&,std::vector<int16_t>& mono);
constexpr int rate=24546;
}
