#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace importer {
using u64 = std::uint64_t;
struct Source {
    virtual ~Source() = default;
    virtual u64 size() const = 0;
    virtual bool read(u64 at, void* out, size_t bytes) = 0;
    // Directory pickers can expose the relative names and open individual children.
    virtual std::vector<std::string> files() const { return {}; }
    virtual std::unique_ptr<Source> open(const std::string&) { return {}; }
};
enum class Kind { Unknown, LegoRockBand, RockBand3, Unplugged, Starter, UnpluggedDlc, Pack, Export };
Kind identify(Source&, const std::string& name,char* region=nullptr);
std::vector<uint8_t> adx(const std::vector<int16_t>& pcm,int hz,int channels);

struct Result {
    std::string song;
    bool imported;
    std::string message;
    int slot;
};
struct Progress {
    std::atomic<int> done{0}, total{0};
    std::atomic<bool> cancel{false};
    std::string current;
    std::vector<Result> results;
    std::mutex mutex; // Lock when reading current or results during conversion.
};
bool convert(std::vector<Source*> inputs, const std::filesystem::path& pack,
             const std::filesystem::path& art, Progress&, std::string& error);
bool extractCartridge(Source&, const std::filesystem::path& nds, Progress&, std::string& error);
}
