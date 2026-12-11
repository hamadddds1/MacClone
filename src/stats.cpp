#include "stats.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <mutex>

namespace stats {
namespace {
std::mutex g_m;
Sample g_last;
bool g_have = false;
uint64_t g_idle = 0, g_kernel = 0, g_user = 0, g_in = 0, g_out = 0;
double g_at = 0;

uint64_t U(const FILETIME& f) { return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }

bool NetTotals(uint64_t& in, uint64_t& out) {
    in = out = 0;
    MIB_IF_TABLE2* t = nullptr;
    if (GetIfTable2(&t) != NO_ERROR || !t) return false;
    for (ULONG i = 0; i < t->NumEntries; ++i) {
        const MIB_IF_ROW2& r = t->Table[i];
        // Real adapters that are up; loopback and the virtual filter layers would count twice.
        if (!r.InterfaceAndOperStatusFlags.HardwareInterface || r.InterfaceAndOperStatusFlags.FilterInterface) continue;
        if (r.Type == IF_TYPE_SOFTWARE_LOOPBACK || r.OperStatus != IfOperStatusUp) continue;
        in += r.InOctets;
        out += r.OutOctets;
    }
    FreeMibTable(t);
    return true;
}
} // namespace

float CpuFrom(uint64_t idle0, uint64_t kernel0, uint64_t user0, uint64_t idle1, uint64_t kernel1, uint64_t user1) {
    // Kernel time includes idle time.
    const uint64_t idle = idle1 - idle0, total = (kernel1 - kernel0) + (user1 - user0);
    if (total == 0 || idle1 < idle0 || kernel1 < kernel0 || user1 < user0) return 0;
    return std::clamp(1.0f - static_cast<float>(idle) / static_cast<float>(total), 0.0f, 1.0f);
}

Sample Poll() {
    FILETIME fi, fk, fu;
    GetSystemTimes(&fi, &fk, &fu);
    const uint64_t idle = U(fi), kernel = U(fk), user = U(fu);
    MEMORYSTATUSEX ms = {sizeof(ms)};
    GlobalMemoryStatusEx(&ms);
    uint64_t in = 0, out = 0;
    const bool net = NetTotals(in, out);
    const double now = mc::Now();

    std::lock_guard<std::mutex> lock(g_m);
    Sample s;
    s.ramTotal = ms.ullTotalPhys;
    s.ramUsed = ms.ullTotalPhys - ms.ullAvailPhys;
    s.ram = ms.ullTotalPhys ? static_cast<float>(s.ramUsed) / static_cast<float>(ms.ullTotalPhys) : 0;
    if (g_have) {
        s.cpu = CpuFrom(g_idle, g_kernel, g_user, idle, kernel, user);
        const double dt = now - g_at;
        if (net && dt > 0.2 && in >= g_in && out >= g_out) {
            s.down = (in - g_in) / dt;
            s.up = (out - g_out) / dt;
        }
        s.valid = true;
    }
    g_idle = idle, g_kernel = kernel, g_user = user, g_in = in, g_out = out, g_at = now;
    g_have = true;
    g_last = s;
    return s;
}

Sample Last() {
    std::lock_guard<std::mutex> lock(g_m);
    return g_last;
}

std::vector<std::pair<std::wstring, uint64_t>> TopMemory(size_t count) {
    // Added up by program name, so Chrome's many processes count as one.
    std::vector<std::pair<std::wstring, uint64_t>> all;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return all;
    PROCESSENTRY32W pe = {sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!p) continue;
        PROCESS_MEMORY_COUNTERS_EX pmc = {};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(p, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
            std::wstring name = pe.szExeFile;
            if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) name.resize(name.size() - 4);
            auto it = std::find_if(all.begin(), all.end(), [&](const auto& a) { return _wcsicmp(a.first.c_str(), name.c_str()) == 0; });
            if (it == all.end()) all.emplace_back(name, pmc.PrivateUsage);
            else it->second += pmc.PrivateUsage;
        }
        CloseHandle(p);
    }
    CloseHandle(snap);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (all.size() > count) all.resize(count);
    return all;
}

static std::wstring OneDecimal(double v, const wchar_t* unit) {
    wchar_t b[32];
    if (v < 10) swprintf(b, 32, L"%.1f %ls", v, unit);
    else swprintf(b, 32, L"%.0f %ls", v, unit);
    return b;
}

std::wstring Rate(double v) {
    if (v < 1024) return L"0 KB/s";
    if (v < 1024.0 * 1024) return OneDecimal(v / 1024, L"KB/s");
    return OneDecimal(v / (1024.0 * 1024), L"MB/s");
}

std::wstring Size(uint64_t b) {
    if (b < 1024ull * 1024 * 1024) return OneDecimal(b / (1024.0 * 1024), L"MB");
    return OneDecimal(b / (1024.0 * 1024 * 1024), L"GB");
}

} // namespace stats
