#pragma once
#include <cstdint>
#include <string>

namespace sound {
bool open();
void close();
bool pace();
void report();
int latencyMs(); // mixed PCM to presentation, -1 when unavailable
int deviceId(); // Android maps this to its output type
std::string endpoint();
bool outputChanged();
void beginPreview();
void checkpoint();
void rewindPreview(bool mute);
void endPreview();
extern unsigned monoBlocks, stereoBlocks;
}
