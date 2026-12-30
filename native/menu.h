#pragma once
// Stable page API through awardsPage(). Call on the game thread, except notice.
// UTF-8 text. DS pressed bits (A=1, B=2), touch=x|(y<<8) on tap, -1 otherwise.
#include "video.h"
#include <functional>
#include <string>
#include <vector>

namespace menu {
using Action=std::function<void()>;
struct Row {
    std::string label,help;
    Action select;
    std::function<std::string()> value;
    std::function<void(int)> adjust; // -1 or +1, including hold repeats
};
struct Page {
    std::string title,help;
    std::vector<Row> rows;
    std::function<void(video::Picture&,video::Picture&)> draw;
    std::function<void(int,int)> input; // custom page handles Back too
    std::function<void(char16_t)> type;
};
void push(Page page);
void back();
void confirm(const std::string& question,Action yes);
void keyboard(const std::string& title,std::string initial,int limit,bool digits,
              std::function<void(std::string)> done);
void notice(const std::string& text);
int width(const std::string& text);
void text(video::Picture& image,int x,int y,int limit,const std::string& label);
void syncPage();
void retroPage();
void awardsPage();
std::string genre(int index);
int held();
int touch();

extern int option,forwardTouch,forwardKeys;
extern void (*compose)(const video::Picture&,const video::Picture&,int);
void previewPanels(bool start);
void background(GameData& skin,video::Picture& image);
void init(GameData& game);
void pause();
bool typing();
void type(char16_t ch);
void joinRoom();
bool active();
bool frame(int held,int touch); // true skips the cartridge frame
void present(const video::Picture& top,const video::Picture& bottom,int changed);
}
