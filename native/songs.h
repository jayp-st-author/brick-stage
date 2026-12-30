#pragma once
#include "game.h"
#include "custom.h"
#include <array>
#include <cstddef>
#include <string>
#include <vector>

class SongLibrary {
public:
    static constexpr unsigned originalSongs=33, addedSongs=25, unpluggedSongs=47;
    static constexpr unsigned official=addedSongs+unpluggedSongs, maxAddedSongs=official+64;
    static bool dlc(unsigned slot) {
        switch(slot-addedSongs) {
        case 3:case 12:case 16:case 24:case 35:case 36:return true;
        default:return false;
        }
    }
    static std::string genre(const u8* lego,unsigned index);
    static constexpr unsigned originalFiles=5225, assetsPerSong=11;
    // Cartridge revisions and the installed asset pack are verified by the caller.
    bool open(const u8* lego, const u8* rockBand3, const u8* pack=nullptr, size_t packSize=0, bool covers=false);
    u32 read(u32 address);
    bool label(Task& c) const;
    bool progress(Task& c) const;
    static u32 roomKey(const GameData& game);
    unsigned songIndex(u32 hash) const;
    u32 songHash(unsigned index) const { return songHashes.at(active.at(index)); }
    unsigned count() const { return active.size(); }
    unsigned offsetCount() const { return offsets.size(); }
    const std::vector<u16>& text(unsigned slot) const { return labels.at(slot); }
    const std::vector<u16>& fullText(unsigned slot) const { return fullLabels.at(slot); }
    // One line per song: ID, source, title and artist, separated by tabs.
    static std::u16string catalog(const u8* lego, const SongLibrary* added);
    struct Progress { u32 rating, score, played; };
    std::array<u32,maxAddedSongs> blocks{};

    const Progress& result(const GameData&,unsigned index) const;
    bool isEdited(unsigned slot) const { return edited.count(slot)!=0; }
    void restoreCustom(GameData&) const;

private:
    struct Own {
        custom::Stems stems;
        chart::Resources parts;
        chart::Song song;
    };
    std::vector<Own> own;
    struct Edit {
        std::string id;
        chart::Resources parts;
        mutable Progress score{};
    };
    std::map<unsigned,Edit> edited;
    struct Entry { const u8* data; u32 size; };
    struct Region { u32 start; Entry entry; };
    std::array<u32,10> fat{};
    std::vector<u32> offsets;
    std::vector<u8> headers, records;
    std::array<std::array<u8,512>,maxAddedSongs> palettes;
    std::array<std::vector<u16>,maxAddedSongs*3> labels,fullLabels;
    std::array<std::vector<u8>,maxAddedSongs> beats;
    std::array<std::vector<u8>,addedSongs*4> charts;
    std::array<u32,maxAddedSongs> songHashes{};
    std::vector<unsigned> active;
    std::vector<Region> regions;
    std::size_t current=0;
};
