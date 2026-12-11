// Menu bar system stats: how busy the processor is, how full the memory is, and how fast the
// network moves. Read only when asked (every 2 seconds while the menu bar shows them), from cheap
// Windows calls that need no admin rights.
#pragma once
#include "common.h"

#include <string>
#include <vector>

namespace stats {

struct Sample {
    float cpu = 0;                 // 0..1 of all cores
    float ram = 0;                 // 0..1 in use
    uint64_t ramUsed = 0, ramTotal = 0;
    double down = 0, up = 0;       // bytes a second, all connected adapters
    bool valid = false;            // false until two reads have been made
};

// Reads now and works out the rates since the last read.
Sample Poll();
Sample Last();

// The apps using the most memory right now (name, bytes), largest first.
std::vector<std::pair<std::wstring, uint64_t>> TopMemory(size_t count);

// "12 KB/s", "3.4 MB/s"; "1.2 GB" for sizes.
std::wstring Rate(double bytesPerSecond);
std::wstring Size(uint64_t bytes);
// Pure helper for the self-test: CPU use from two GetSystemTimes reads.
float CpuFrom(uint64_t idle0, uint64_t kernel0, uint64_t user0, uint64_t idle1, uint64_t kernel1, uint64_t user1);

} // namespace stats
