#pragma once

namespace atari2600 {

enum SystemType {
    ATARI_SYSTEM_NONE = 0,
    ATARI_SYSTEM_2600
};

struct AtariConsole {
    const char *filename     = nullptr;
    const char *nextfilename = nullptr;
    SystemType  nexttype     = ATARI_SYSTEM_NONE;
};

extern AtariConsole atari_console;
extern "C" void atari2600_main();
}