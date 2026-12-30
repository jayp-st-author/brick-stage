#pragma once
#include "runtime.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

// The same files and checks as SaveFiles.java, so both can move between the ports.
struct SaveFiles {
    using Bytes=std::vector<u8>;
    static constexpr unsigned ds=GameData::cartridgeSaveBytes, side=GameData::expandedSaveBytes-ds;
    static constexpr unsigned firstScores=GameData::saveTagBytes, history=firstScores+GameData::rb3ScoreBytes;
    static constexpr unsigned oldSide=history+sizeof(GameData::Setlists);
    std::filesystem::path base, extra;

    SaveFiles(const std::filesystem::path& folder,const std::string& code)
        : base(folder/(code+".sav")), extra(folder/(code+".extra")) {}

    static u32 checksum(const u8* data,size_t size) {
        u32 crc=~0u;
        while (size--) {
            crc^=*data++;
            for (int bit=0;bit<8;++bit) crc=(crc>>1)^(crc&1?0xedb88320u:0);
        }
        return ~crc;
    }
    static bool validBase(const Bytes& data) { return data.size()==ds && GameData::validSave(data.data()); }
    static bool validExtra(const Bytes& data) {
        const bool old=data.size()==oldSide+4;
        if ((!old && data.size()!=side+4) || memcmp(data.data(),"BRICKRB",7) || data[7]!=(old?2:3) ||
            fetch<u32>(data.data()+data.size()-4)!=checksum(data.data(),data.size()-4)) return false;
        const auto scores=[&](unsigned at,unsigned end) {
            for (;at<end;at+=12)
                if ((fetch<u32>(&data[at])&~7u) || (fetch<u32>(&data[at+4])&0xf0000000u) || (fetch<u32>(&data[at+8])&~1u))
                    return false;
            return true;
        };
        return scores(firstScores,history) && (old || scores(oldSide,side));
    }
    static Bytes read(const std::filesystem::path& file) {
        std::ifstream in(file,std::ios::binary);
        if (!in) throw std::runtime_error("Could not read "+file.filename().string()+".");
        Bytes data(ds+side+1);
        in.read(reinterpret_cast<char*>(data.data()),data.size());
        data.resize(in.gcount());
        return data;
    }
    // A failed or interrupted write must leave the previous file usable.
    static void replace(const std::filesystem::path& file,const Bytes& data) {
        if (exists(file) && read(file)==data) return;
        auto pending=file;
        pending+=L".new";
        HANDLE out=CreateFileW(pending.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        DWORD count=0;
        const bool written=out!=INVALID_HANDLE_VALUE && WriteFile(out,data.data(),data.size(),&count,nullptr) &&
            count==data.size() && FlushFileBuffers(out);
        if (out!=INVALID_HANDLE_VALUE) CloseHandle(out);
        if (!written || !MoveFileExW(pending.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Could not write "+file.filename().string()+".");
    }
    static Bytes seal(Bytes data) {
        data.resize(side+4);
        store<u32>(&data[side],checksum(data.data(),side));
        return data;
    }

    // Empty on a new game. Otherwise the cartridge save, followed by the imported songs when there are any.
    Bytes load(bool songs) const {
        if (!exists(base)) return {};
        auto data=read(base);
        if (!validBase(data)) throw std::runtime_error("Invalid save file "+base.string()+".");
        if (!songs || !exists(extra)) return data;
        auto more=read(extra);
        if (!validExtra(more)) throw std::runtime_error("Invalid save file "+extra.string()+".");
        more.resize(more.size()-4);
        more.resize(side);
        more[7]=3;
        data.insert(data.end(),more.begin(),more.end());
        return data;
    }
    void persist(const Bytes& data) const {
        if (data.size()>ds) replace(extra,seal(Bytes(data.begin()+ds,data.end())));
        replace(base,Bytes(data.begin(),data.begin()+ds));
    }
};
