#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct GameData;
struct Award {
    unsigned id;
    std::string title,description;
    unsigned points;
    bool unlocked,available;
    std::string progress;
};
namespace awards {
const std::vector<Award>& list();
void load(const std::filesystem::path& path);
void frame(GameData&);
bool paused();
void resume(bool keepDeductions);
std::optional<std::string> takeNotice();
}

namespace menu {struct Page;}
namespace retro {
void populate(menu::Page&);
void credentials(std::function<void(const std::string&,const std::string&)>);
#ifdef BRICK_WINDOWS
void start(const GameData&,const std::filesystem::path& token);
void step(bool frame);
void stop();
#endif
}
