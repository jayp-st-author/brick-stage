#include "import/import.h"
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#endif

namespace fs=std::filesystem;
using namespace importer;

struct File: Source {
    fs::path path;
    std::ifstream stream;
    u64 length=0, position=0;
    explicit File(fs::path p):path(p) {
        if (fs::is_directory(p)) return;
        length=fs::file_size(p);
        stream.open(p,std::ios::binary);
    }
    u64 size() const override { return length; }
    bool read(u64 at,void* out,size_t bytes) override {
        if (at>length || bytes>length-at) return false;
        if (at!=position) stream.seekg(at);
        position=at+bytes;
        return bool(stream.read((char*)out,bytes));
    }
    std::vector<std::string> files() const override {
        std::vector<std::string> names;
        for (auto& entry:fs::recursive_directory_iterator(path)) {
            if (names.size()>=4096) throw std::runtime_error("Too many files.");
            if (!entry.is_symlink() && entry.is_regular_file())
                names.push_back(entry.path().lexically_relative(path).generic_u8string());
        }
        return names;
    }
    std::unique_ptr<Source> open(const std::string& name) override {
        return std::make_unique<File>(path/fs::u8path(name));
    }
};

#ifdef _WIN32
int wmain(int argc,wchar_t** argv) try {
#else
int main(int argc,char** argv) try {
#endif
    if (argc<3) {
        std::cerr<<"import OUTPUT.bricksongs|OUTPUT.nds|--identify INPUT...\n";
        return 2;
    }
    auto start=std::chrono::steady_clock::now();
    fs::path out=argv[1];
    Progress p;
    std::string error;
    if (out=="--cancel" && argc==4) {
        struct Cancel: File {
            Progress& progress;
            Cancel(fs::path path,Progress& p):File(path),progress(p) {}
            std::unique_ptr<Source> open(const std::string& name) override {
                if (progress.done>0) {
                    Progress other;
                    std::string message;
                    bool ok=convert({}, {}, {}, other,message);
                    assert(!ok && message=="Another import is already running.");
                    progress.cancel=true;
                }
                return File::open(name);
            }
        } source(argv[3],p);
        fs::path pack=argv[2];
        auto alias=pack.parent_path()/"."/pack.filename();
        bool ok=convert({&source},pack,alias,p,error);
        assert(!ok && error.find("separate files")!=std::string::npos);
        ok=convert({&source},pack,{},p,error);
        assert(!ok && error=="Import cancelled." && p.done>0 && p.results.empty());
        return 0;
    }
    std::vector<std::unique_ptr<File>> files;
    std::vector<Source*> inputs;
    for (int i=2;i<argc;i++) {
        files.push_back(std::make_unique<File>(argv[i]));
        inputs.push_back(files.back().get());
        if (out=="--identify") std::cout<<int(identify(*inputs.back(),files.back()->path.u8string()))<<'\n';
    }
    if (out=="--identify") return 0;
    bool ok=out.extension()==".nds"?extractCartridge(*inputs.front(),out,p,error):
        convert(inputs,out,out.parent_path()/"unplugged.rgb",p,error);
    for (auto& result:p.results) {
        assert(ok || !result.imported);
        if (!result.imported) std::cout<<result.message<<'\n';
    }
    if (!ok) std::cerr<<error<<'\n';
    std::cout<<p.done<<"/"<<p.total<<" processed in "
             <<std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()<<" seconds";
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS stats{};
    if (GetProcessMemoryInfo(GetCurrentProcess(),&stats,sizeof stats))
        std::cout<<", peak "<<stats.PeakWorkingSetSize<<" bytes";
#endif
    if (fs::exists(out)) std::cout<<", output "<<fs::file_size(out)<<" bytes";
    std::cout<<std::endl;
    return ok?0:1;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 2;
}
