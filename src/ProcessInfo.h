#pragma once

#include "targetver.h"
#include <windows.h>
#include <string>

namespace atm {

// 完整性级别，取值与 SECURITY_MANDATORY_*_RID 一一对应。
// 数值来源：Microsoft Learn "Well-known SIDs" - RIDs used to specify mandatory integrity level
enum class IntegrityLevel {
    Unknown,
    Untrusted,      // 0x00000000
    Low,            // 0x00001000
    Medium,         // 0x00002000
    MediumPlus,     // 0x00002100 (MEDIUM_RID + 0x100)
    High,           // 0x00003000
    System,         // 0x00004000
    Protected       // 0x00005000
};

const wchar_t* IntegrityLevelName(IntegrityLevel level);

struct ProcessInfo {
    DWORD pid = 0;
    DWORD ppid = 0;
    std::wstring name;
    std::wstring path;
    std::wstring user;
    ULONGLONG workingSetBytes = 0;
    ULONGLONG privateBytes = 0;
    double cpuPercent = 0.0;
    DWORD sessionId = 0;
    IntegrityLevel integrity = IntegrityLevel::Unknown;
    bool elevated = false;
    int elevationType = 1; // TOKEN_ELEVATION_TYPE: Default=1, Full=2, Limited=3
    std::wstring tokenTag; // SYSTEM / TI / Elevated / Limited / User / N/A
};

} // namespace atm
