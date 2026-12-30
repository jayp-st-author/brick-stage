#define _WIN32_WINNT 0x0A00
#include <cassert>
#include <windows.h>
#include <bcrypt.h>
#include "custom.h"
namespace host {
std::string digest(const chart::Bytes& b) {
    uint8_t hash[32];
    assert(!BCryptHash(reinterpret_cast<BCRYPT_ALG_HANDLE>(0x41),nullptr,0,
        const_cast<uint8_t*>(b.data()),b.size(),hash,sizeof hash));
    std::string s;
    for (auto c:hash) for (int shift:{4,0}) s+="0123456789abcdef"[(c>>shift)&15];
    return s;
}
}
