#include "targetver.h"

#include "ProcessManager.h"

#include <windows.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <psapi.h>

#include <algorithm>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "psapi.lib")

namespace atm {
namespace {

// FILETIME 是两个 32 位值组成的 100 纳秒计数。
// 来源：Microsoft Learn - GetProcessTimes ( Remarks )
ULONGLONG FileTimeToU64(const FILETIME& ft) {
    return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) |
           static_cast<ULONGLONG>(ft.dwLowDateTime);
}

// GetTokenInformation 的标准两阶段调用：第一次以 NULL/0 获取所需字节数。
// 来源：Microsoft Learn - GetTokenInformation ( ReturnLength 参数说明 )
bool QueryTokenInfo(HANDLE token, TOKEN_INFORMATION_CLASS cls, std::vector<BYTE>& buffer) {
    DWORD needed = 0;
    GetTokenInformation(token, cls, nullptr, 0, &needed);
    if (needed == 0) return false;
    buffer.assign(needed, 0);
    if (!GetTokenInformation(token, cls, buffer.data(), needed, &needed)) return false;
    return true;
}

std::wstring SidToSidString(PSID sid);

// SID -> DOMAIN\Name；解析失败时退回原始 SID 字符串。
// 来源：Microsoft Learn - LookupAccountSidW ( cchName 为 TCHAR 计数，含结尾 null )
std::wstring SidToAccount(PSID sid) {
    if (!sid || !IsValidSid(sid)) return L"<unknown>";

    DWORD nameLen = 0;
    DWORD domainLen = 0;
    SID_NAME_USE use{};
    LookupAccountSidW(nullptr, sid, nullptr, &nameLen, nullptr, &domainLen, &use);
    if (nameLen == 0) return SidToSidString(sid);

    std::wstring name(nameLen, L'\0');
    std::wstring domain(domainLen, L'\0');
    if (!LookupAccountSidW(nullptr, sid, &name[0], &nameLen,
                           &domain[0], &domainLen, &use)) {
        return SidToSidString(sid);
    }

    const auto nameEnd = name.find(L'\0');
    const auto domainEnd = domain.find(L'\0');
    if (nameEnd != std::wstring::npos) name.resize(nameEnd);
    if (domainEnd != std::wstring::npos) domain.resize(domainEnd);
    if (domain.empty()) return name;
    return domain + L"\\" + name;
}

// 辅助：把 SID 转成 S-1-5-18 这类字符串。
std::wstring SidToSidString(PSID sid) {
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(sid, &text)) {
        std::wstring result(text);
        LocalFree(text);
        return result;
    }
    return L"<unknown>";
}

// 从完整性 SID 的最后一个子权限读出 RID，映射到级别。
// RID 数值来源：Microsoft Learn "Well-known SIDs"
IntegrityLevel IntegrityFromSid(PSID sid) {
    if (!sid || !IsValidSid(sid)) return IntegrityLevel::Unknown;
    UCHAR* count = GetSidSubAuthorityCount(sid);
    if (!count || *count == 0) return IntegrityLevel::Unknown;
    const DWORD rid = *GetSidSubAuthority(sid, *count - 1);
    switch (rid) {
        case 0x00000000: return IntegrityLevel::Untrusted;
        case 0x00001000: return IntegrityLevel::Low;
        case 0x00002000: return IntegrityLevel::Medium;
        case 0x00002100: return IntegrityLevel::MediumPlus;
        case 0x00003000: return IntegrityLevel::High;
        case 0x00004000: return IntegrityLevel::System;
        case 0x00005000: return IntegrityLevel::Protected;
        default:         return IntegrityLevel::Unknown;
    }
}

bool SidEqualsString(PSID sid, const wchar_t* textSid) {
    if (!sid || !IsValidSid(sid)) return false;
    PSID target = nullptr;
    if (!ConvertStringSidToSidW(textSid, &target)) return false;
    const bool same = EqualSid(sid, target) != FALSE;
    LocalFree(target);
    return same;
}

} // namespace

const wchar_t* IntegrityLevelName(IntegrityLevel level) {
    switch (level) {
        case IntegrityLevel::Untrusted:  return L"Untrusted";
        case IntegrityLevel::Low:        return L"Low";
        case IntegrityLevel::Medium:     return L"Medium";
        case IntegrityLevel::MediumPlus: return L"Medium+";
        case IntegrityLevel::High:       return L"High";
        case IntegrityLevel::System:     return L"System";
        case IntegrityLevel::Protected:  return L"Protected";
        default:                         return L"N/A";
    }
}

ProcessManager::ProcessManager() {
    EnableDebugPrivilege();
}

bool ProcessManager::EnableDebugPrivilege() {
    // 官方步骤：OpenProcessToken -> LookupPrivilegeValue -> AdjustTokenPrivileges
    // 来源：Microsoft Learn "Enabling and Disabling Privileges in C++"
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        return false;
    }

    bool ok = false;
    LUID luid{};
    if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        if (AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr)) {
            // AdjustTokenPrivileges 即使没授予全部特权也可能返回 TRUE。
            ok = (GetLastError() != ERROR_NOT_ALL_ASSIGNED);
        }
    }
    CloseHandle(token);
    debugPrivilege_ = ok;
    return ok;
}

std::vector<ProcessInfo> ProcessManager::Snapshot() {
    std::vector<ProcessInfo> result;

    // 来源：Microsoft Learn "Taking a Snapshot and Viewing Processes"
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;

    const ULONGLONG now = GetTickCount64();

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more;
         more = Process32NextW(snapshot, &entry)) {

        ProcessInfo info;
        info.pid = entry.th32ProcessID;
        info.ppid = entry.th32ParentProcessID;
        info.name = entry.szExeFile;

        // 使用最小权限打开：Idle / CSRSS / 受保护进程会失败，属预期行为。
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, info.pid);
        if (process) {
            // 完整路径。lpdwSize 输入为「字符数」，输出为不含 null 的字符数。
            // 来源：Microsoft Learn - QueryFullProcessImageNameW
            std::vector<wchar_t> pathBuffer(32768, L'\0');
            DWORD chars = static_cast<DWORD>(pathBuffer.size());
            if (QueryFullProcessImageNameW(process, 0, pathBuffer.data(), &chars) && chars > 0) {
                info.path.assign(pathBuffer.data(), chars);
            }

            // 工作集 / 提交内存。cb 参数是结构字节数。
            // 来源：Microsoft Learn - GetProcessMemoryInfo
            PROCESS_MEMORY_COUNTERS counters{};
            if (GetProcessMemoryInfo(process, &counters, sizeof(counters))) {
                info.workingSetBytes = counters.WorkingSetSize;
                info.privateBytes = counters.PagefileUsage;
            }

            // CPU 时间：kernel + user，100ns 单位。
            // 来源：Microsoft Learn - GetProcessTimes
            FILETIME create{}, exit{}, kernel{}, user{};
            if (GetProcessTimes(process, &create, &exit, &kernel, &user)) {
                const ULONGLONG ticks = FileTimeToU64(kernel) + FileTimeToU64(user);
                auto it = lastCpu_.find(info.pid);
                if (it != lastCpu_.end()) {
                    const ULONGLONG deltaMs = now - it->second.timeMs;
                    // PID 复用会导致时间倒退，此时跳过计算。
                    if (deltaMs > 0 && ticks >= it->second.ticks) {
                        // 1 ms = 10000 * 100ns。以单核为 100%，多线程可超过 100%。
                        const double deltaTicks =
                            static_cast<double>(ticks - it->second.ticks);
                        info.cpuPercent =
                            100.0 * deltaTicks / (static_cast<double>(deltaMs) * 10000.0);
                    }
                }
                lastCpu_[info.pid] = CpuSample{ticks, now};
            }

            DWORD session = 0;
            if (ProcessIdToSessionId(info.pid, &session)) info.sessionId = session;

            // 令牌信息：用户、完整性级别、提升状态、会话 ID。
            // OpenProcessToken 的进程句柄需 PROCESS_QUERY_LIMITED_INFORMATION；
            // 查看其他账户进程需 SeDebugPrivilege。
            // 来源：Microsoft Learn - OpenProcessToken / GetTokenInformation
            HANDLE token = nullptr;
            if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
                std::vector<BYTE> buffer;

                if (QueryTokenInfo(token, TokenUser, buffer)) {
                    auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
                    if (user && user->User.Sid) {
                        info.user = SidToAccount(user->User.Sid);
                        if (SidEqualsString(user->User.Sid, L"S-1-5-18")) {
                            info.tokenTag = L"SYSTEM";
                        } else if (SidEqualsString(
                                       user->User.Sid,
                                       L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464")) {
                            info.tokenTag = L"TI";
                        }
                    }
                }

                if (QueryTokenInfo(token, TokenIntegrityLevel, buffer)) {
                    auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
                    if (label && label->Label.Sid) {
                        info.integrity = IntegrityFromSid(label->Label.Sid);
                    }
                }

                DWORD returned = 0;
                TOKEN_ELEVATION elevation{};
                if (GetTokenInformation(token, TokenElevation, &elevation,
                                        sizeof(elevation), &returned)) {
                    info.elevated = elevation.TokenIsElevated != 0;
                }

                TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
                if (GetTokenInformation(token, TokenElevationType, &type,
                                        sizeof(type), &returned)) {
                    info.elevationType = static_cast<int>(type);
                }

                DWORD tokenSession = 0;
                if (GetTokenInformation(token, TokenSessionId, &tokenSession,
                                        sizeof(tokenSession), &returned)) {
                    info.sessionId = tokenSession;
                }

                if (info.tokenTag.empty()) {
                    if (info.elevationType == TokenElevationTypeLimited) {
                        info.tokenTag = L"Limited";
                    } else if (info.elevated) {
                        info.tokenTag = L"Elevated";
                    } else {
                        info.tokenTag = L"User";
                    }
                }
                CloseHandle(token);
            }
            CloseHandle(process);
        }

        if (info.user.empty()) info.user = L"<access denied>";
        if (info.tokenTag.empty()) info.tokenTag = L"N/A";
        result.push_back(std::move(info));
    }
    CloseHandle(snapshot);

    // 清掉已退出进程的 CPU 基准，避免缓存无限增长。
    std::vector<DWORD> stale;
    for (const auto& entry : lastCpu_) {
        const bool stillAlive = std::any_of(
            result.begin(), result.end(),
            [&entry](const ProcessInfo& info) { return info.pid == entry.first; });
        if (!stillAlive) stale.push_back(entry.first);
    }
    for (DWORD pid : stale) lastCpu_.erase(pid);

    return result;
}

} // namespace atm
