# Link the consuming target with z.
set(IMPORT_SOURCES
    native/import/import.cpp native/import/chart.cpp native/import/audio.cpp native/import/icon.cpp
    third_party/at3/atrac.cpp third_party/at3/atrac3.cpp third_party/at3/atrac3plus.cpp
    third_party/at3/atrac3plusdec.cpp third_party/at3/atrac3plusdsp.cpp
    third_party/at3/compat.cpp third_party/at3/fft.cpp third_party/at3/get_bits.cpp
    third_party/at3/mem.cpp)
