#pragma once
// Stable game-thread API. UTF-8 strings, save kinds "sav" and "extra".
#include <string>
#include <vector>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <atomic>

namespace host {
#ifndef SITE_URL
#define SITE_URL "https://jayp-st-author.github.io/brick-stage/"
#endif
inline constexpr char site[]=SITE_URL;
inline std::atomic<bool> cancelled;
#if defined(__ANDROID__) || defined(BRICK_WINDOWS) || defined(BRICK_DOWNLOAD_TEST)
void cancelDownload();
#else
inline void cancelDownload() {cancelled=true;}
#endif
inline bool validPath(const std::string& relative) {
    return site[0] && !relative.empty() && relative.front()!='/' && relative.find("..")==std::string::npos &&
        relative.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-./")==std::string::npos;
}
using SongChoice=std::function<void(std::filesystem::path)>;
void chooseSong(bool folder,SongChoice done);
void pollSong();
std::filesystem::path staging();
void shareSong(const std::filesystem::path&);
std::string digest(const std::vector<uint8_t>&);
bool download(const std::string& relative,size_t limit,std::vector<uint8_t>&);
int samples(const int16_t*,int frames);
int get(const char* key,int fallback);
void set(const char* key,int value);
std::string get(const char* key,const char* fallback);
void set(const char* key,const std::string& value);
void restart();
void exitApp();
void pickFolder();
void pickFile(const char* kind);
void exportFile(const char* kind);
void importFile(const char* kind);
void join(const std::string& address,const std::string& code);
}
