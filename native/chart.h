#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <tuple>
#include <vector>

namespace chart {
using Bytes=std::vector<uint8_t>;
using Resources=std::array<Bytes,6>; // Four difficulties, timing and stage
inline constexpr const char* names[]={"drums","bass","guitar","vocals"};
inline constexpr const char* licenses[]={"none","own","CC0-1.0","CC-BY-4.0","CC-BY-SA-4.0"};
constexpr unsigned maxText=2*1024*1024;
struct Beat { int ms; bool bar; };
struct Event {
    int ms,lanes,duration; // Zero lanes denotes a phrase, duration then holds the inclusive end time.
    bool remove=false; // Removal: ms..duration are inclusive original indices, lanes is 1 for notes.
    int group() const { return remove?int(!lanes):2; }
    auto key() const { return std::make_tuple(group(),ms,!lanes,lanes,duration); }
    bool operator<(const Event& b) const { return key()<b.key(); }
    bool operator==(const Event& b) const { return key()==b.key(); }
};
struct Details {
    std::string id,base,title,artist,charter="-",license="none",source="-";
    int year=2026,genre=0,tier=0,start=0,length=0;
};
struct Song : Details {
    std::vector<Beat> beats;
    std::array<std::vector<Event>,16> tracks; // instrument * 4 + difficulty
};
bool hex(const std::string&,size_t);
bool valid(const Details&);
std::u16string utf16(const std::string&);
std::string utf8(const std::u16string&);
bool read(const std::string&,Song&);
std::string write(const Song&);
bool readDraft(const std::string&,Song&);
std::string writeDraft(const Song&);
std::string missing(const Song&);
void chooseStart(Song&);
bool changes(const Song& original,const Song& edited,Song& patch);
bool apply(const Song& original,const Song& patch,Song& edited);
bool decode(const Resources&,Song&); // preserves caller-supplied details
bool encode(const Song&,Resources&);
}
