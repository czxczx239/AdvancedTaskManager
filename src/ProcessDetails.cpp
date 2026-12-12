#include "ProcessDetails.h"

#include <windows.h>
#include <winternl.h>   // PROCESS_BASIC_INFORMATION（NtQueryInformationProcess 用）
#include <winver.h>
#include <sddl.h>
#include <shellapi.h>   // ExtractIconW
#include <tlhelp32.h>

#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "version.lib")

namespace atm {
namespace {

// NtQueryInformationProcess 是未文档化 API，官方建议运行时动态链接。
// 来源：Microsoft Learn - NtQueryInformationProcess (winternl.h) 的 Remarks。
typedef LONG(WINAPI* FnNtQueryInformationProcess)(
    HANDLE, ULONG, PVOID, ULONG, PULONG);

FnNtQueryInformationProcess QueryProcess() {
    static FnNtQueryInformationProcess fn = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll) {
            fn = reinterpret_cast<FnNtQueryInformationProcess>(
                GetProcAddress(ntdll, "NtQueryInformationProcess"));
        }
    }
    return fn;
}

std::wstring FormatFileTime(FILETIME ft) {
    FILETIME local{};
    if (!FileTimeToLocalFileTime(&ft, &local)) return L"<未知>";
    SYSTEMTIME st{};
    if (!FileTimeToSystemTime(&local, &st)) return L"<未知>";
    wchar_t buffer[80];
    std::swprintf(buffer, 80, L"%04d-%02d-%02d %02d:%02d:%02d",
                  st.wYear, st.wMonth, st.wDay,
                  st.wHour, st.wMinute, st.wSecond);
    return buffer;
}

std::wstring FormatDuration(ULONGLONG ticks100ns) {
    const ULONGLONG seconds = ticks100ns / 10000000ULL;
    const ULONGLONG minutes = seconds / 60;
    const ULONGLONG secs = seconds % 60;
    wchar_t buffer[64];
    std::swprintf(buffer, 64, L"%llu:%02llu", minutes, secs);
    return buffer;
}

// 从模块版本资源读取版本/描述/公司。
// 来源：Microsoft Learn - GetFileVersionInfoW / VerQueryValueW / VS_FIXEDFILEINFO。
void ReadVersionInfo(const std::wstring& path, ProcessDetails& details) {
    if (path.empty()) return;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
    if (size == 0) return;
    std::vector<BYTE> block(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, block.data())) return;

    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT fixedLen = 0;
    if (VerQueryValueW(block.data(), L"\\",
                       reinterpret_cast<void**>(&fixed), &fixedLen) &&
        fixedLen >= sizeof(VS_FIXEDFILEINFO)) {
        wchar_t buffer[64];
        std::swprintf(buffer, 64, L"%u.%u.%u.%u",
                      HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS),
                      HIWORD(fixed->dwFileVersionLS), LOWORD(fixed->dwFileVersionLS));
        details.fileVersion = buffer;
        std::swprintf(buffer, 64, L"%u.%u.%u.%u",
                      HIWORD(fixed->dwProductVersionMS), LOWORD(fixed->dwProductVersionMS),
                      HIWORD(fixed->dwProductVersionLS), LOWORD(fixed->dwProductVersionLS));
        details.productVersion = buffer;
    }

    // 翻译表：先拿 \VarFileInfo\Translation，再拼 \StringFileInfo\XXXXYYYY\字段。
    struct LANGCODEPAGE { WORD language; WORD codePage; };
    LANGCODEPAGE* translate = nullptr;
    UINT translateLen = 0;
    if (!VerQueryValueW(block.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&translate), &translateLen) ||
        translateLen == 0) {
        return;
    }
    wchar_t subBlock[128];
    wchar_t* value = nullptr;
    UINT valueLen = 0;
    const WORD lang = translate[0].language;
    const WORD codePage = translate[0].codePage;

    std::swprintf(subBlock, 128, L"\\StringFileInfo\\%04x%04x\\FileDescription", lang, codePage);
    if (VerQueryValueW(block.data(), subBlock, reinterpret_cast<void**>(&value), &valueLen) && valueLen > 0) {
        details.description = value;
    }
    std::swprintf(subBlock, 128, L"\\StringFileInfo\\%04x%04x\\CompanyName", lang, codePage);
    if (VerQueryValueW(block.data(), subBlock, reinterpret_cast<void**>(&value), &valueLen) && valueLen > 0) {
        details.company = value;
    }
}

// 读取目标进程 PEB 里的 UNICODE_STRING（Length 单位是字节，Buffer 是目标进程地址）。
// 仅读进程内存，不写入。x64/x86 偏移来自 System Informer (phnt) 结构定义。
std::wstring ReadRemoteUnicodeString(HANDLE process,
                                     ULONG_PTR stringAddress,
                                     bool isWow64) {
    if (!process || !stringAddress) return L"";

    USHORT length = 0;
    ULONG_PTR bufferAddress = 0;
    SIZE_T bytesRead = 0;

    if (!isWow64) {
        // x64: UNICODE_STRING = { USHORT Length; USHORT Max; wchar_t* Buffer }，Buffer@+8
        struct RemoteUnicodeString64 { USHORT Length; USHORT MaximumLength; ULONG_PTR Buffer; } us{};
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(stringAddress),
                               &us, sizeof(us), &bytesRead)) return L"";
        length = us.Length;
        bufferAddress = us.Buffer;
    } else {
        // x86: UNICODE_STRING 的三个字段都是 4 字节，Buffer@+4
        struct RemoteUnicodeString32 { USHORT Length; USHORT MaximumLength; ULONG Buffer; } us{};
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(stringAddress),
                               &us, sizeof(us), &bytesRead)) return L"";
        length = us.Length;
        bufferAddress = us.Buffer;
    }

    if (length == 0 || length > 32768 || !bufferAddress) return L"";
    std::vector<wchar_t> buffer(length / sizeof(wchar_t) + 1, 0);
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(bufferAddress),
                           buffer.data(), length, &bytesRead)) return L"";
    buffer[length / sizeof(wchar_t)] = 0;
    return std::wstring(buffer.data());
}

// 读命令行和当前目录。返回是否成功拿到命令行。
void ReadProcessParameters(HANDLE process, ProcessDetails& details,
                           bool& isWow64, void*& environmentAddress) {
    isWow64 = false;
    environmentAddress = nullptr;
    FnNtQueryInformationProcess query = QueryProcess();
    if (!query) return;

    // 先判断是不是 WOW64（32 位进程跑在 64 位系统上）。
    BOOL wow = FALSE;
    if (IsWow64Process(process, &wow)) isWow64 = (wow != FALSE);

    void* processParameters = nullptr;
    if (!isWow64) {
        // x64 PEB.ProcessParameters @ +0x20
        PROCESS_BASIC_INFORMATION pbi{};
        ULONG returned = 0;
        const LONG status = query(process, 0 /*ProcessBasicInformation*/,
                                  &pbi, sizeof(pbi), &returned);
        if (status < 0 || !pbi.PebBaseAddress) return;
        SIZE_T read = 0;
        ULONG_PTR params = 0;
        if (!ReadProcessMemory(process,
                               reinterpret_cast<const BYTE*>(pbi.PebBaseAddress) + 0x20,
                               &params, sizeof(params), &read)) return;
        processParameters = reinterpret_cast<void*>(params);

        if (processParameters) {
            const BYTE* base = reinterpret_cast<const BYTE*>(processParameters);
            // x64: CommandLine@+0x70, CurrentDirectory.DosPath@+0x38, Environment@+0x80
            details.commandLine = ReadRemoteUnicodeString(process,
                reinterpret_cast<ULONG_PTR>(base + 0x70), false);
            details.currentDirectory = ReadRemoteUnicodeString(process,
                reinterpret_cast<ULONG_PTR>(base + 0x38), false);
            ULONG_PTR env = 0;
            if (ReadProcessMemory(process, base + 0x80, &env, sizeof(env), &read) && env) {
                environmentAddress = reinterpret_cast<void*>(env);
            }
        }
    } else {
        // WOW64：NtQueryInformationProcess(ProcessWow64Information=26) 拿 32 位 PEB 基址。
        ULONG_PTR peb32 = 0;
        ULONG returned = 0;
        const LONG status = query(process, 26 /*ProcessWow64Information*/,
                                  &peb32, sizeof(peb32), &returned);
        if (status < 0 || !peb32) return;
        SIZE_T read = 0;
        ULONG params32 = 0;
        // x86 PEB.ProcessParameters @ +0x10
        if (!ReadProcessMemory(process,
                               reinterpret_cast<const BYTE*>(peb32) + 0x10,
                               &params32, sizeof(params32), &read)) return;
        processParameters = reinterpret_cast<void*>(static_cast<ULONG_PTR>(params32));

        if (processParameters) {
            const BYTE* base = reinterpret_cast<const BYTE*>(processParameters);
            // x86: CommandLine@+0x40, CurrentDirectory.DosPath@+0x24, Environment@+0x48
            details.commandLine = ReadRemoteUnicodeString(process,
                reinterpret_cast<ULONG_PTR>(base + 0x40), true);
            details.currentDirectory = ReadRemoteUnicodeString(process,
                reinterpret_cast<ULONG_PTR>(base + 0x24), true);
            ULONG env32 = 0;
            if (ReadProcessMemory(process, base + 0x48, &env32, sizeof(env32), &read) && env32) {
                environmentAddress = reinterpret_cast<void*>(static_cast<ULONG_PTR>(env32));
            }
        }
    }

    details.bitness = isWow64 ? L"32 位 (WOW64)" : L"64 位";
}

// 读环境块：一块连续的 "KEY=VAL\0KEY=VAL\0\0" 宽字符串。
void ReadEnvironment(HANDLE process, void* address, ProcessDetails& details) {
    if (!address) return;
    constexpr SIZE_T kMaxEnvBytes = 64 * 1024;
    std::vector<wchar_t> raw(kMaxEnvBytes / sizeof(wchar_t), 0);
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(process, address, raw.data(), kMaxEnvBytes, &bytesRead) || bytesRead == 0) {
        return;
    }
    const SIZE_T count = bytesRead / sizeof(wchar_t);
    std::wstring current;
    for (SIZE_T i = 0; i < count; ++i) {
        if (raw[i] == 0) {
            if (current.empty()) break; // 双 NUL 结束
            details.environment.push_back(current);
            current.clear();
            if (details.environment.size() >= 200) break; // 防止异常块导致无限增长
        } else {
            current.push_back(raw[i]);
        }
    }
}

// 枚举线程 ID。来源：CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD) + Thread32First/Next。
void ReadThreads(DWORD pid, ProcessDetails& details) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.dwSize >= FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(DWORD) &&
                entry.th32OwnerProcessID == pid) {
                details.threadIds.push_back(entry.th32ThreadID);
            }
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

// 读取令牌用户 SID 字符串。
void ReadUserSid(HANDLE process, ProcessDetails& details) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return;
    DWORD length = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &length);
    if (length > 0) {
        std::vector<BYTE> buffer(length);
        if (GetTokenInformation(token, TokenUser, buffer.data(), length, &length)) {
            TOKEN_USER* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
            wchar_t* sidString = nullptr;
            if (ConvertSidToStringSidW(user->User.Sid, &sidString)) {
                details.userSid = sidString;
                LocalFree(sidString);
            }
        }
    }
    CloseHandle(token);
}

// 读取缓解策略（DEP/ASLR/CFG）。
// 来源：Microsoft Learn - GetProcessMitigationPolicy。
void ReadMitigations(HANDLE process, ProcessDetails& details) {
    PROCESS_MITIGATION_DEP_POLICY dep{};
    if (GetProcessMitigationPolicy(process, ProcessDEPPolicy, &dep, sizeof(dep))) {
        if (dep.Enable && dep.Permanent) details.dep = L"已启用 (永久)";
        else if (dep.Enable) details.dep = L"已启用";
        else details.dep = L"已禁用";
    } else {
        details.dep = L"<不可用>";
    }

    PROCESS_MITIGATION_ASLR_POLICY aslr{};
    if (GetProcessMitigationPolicy(process, ProcessASLRPolicy, &aslr, sizeof(aslr))) {
        std::wstring text;
        if (aslr.EnableBottomUpRandomization) text += L"自下而上 ";
        if (aslr.EnableForceRelocateImages) text += L"强制重定位 ";
        if (aslr.EnableHighEntropy) text += L"高熵 ";
        details.aslr = text.empty() ? L"已禁用" : text;
    } else {
        details.aslr = L"<不可用>";
    }

    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY cfg{};
    if (GetProcessMitigationPolicy(process, ProcessControlFlowGuardPolicy,
                                   &cfg, sizeof(cfg))) {
        details.cfg = cfg.EnableControlFlowGuard ? L"已启用" : L"已禁用";
    } else {
        details.cfg = L"<不可用>";
    }
}

} // namespace

ProcessDetails CollectProcessDetails(const ProcessInfo& base,
                                     const std::vector<ProcessInfo>& all) {
    ProcessDetails details;
    details.pid = base.pid;
    details.ppid = base.ppid;
    details.name = base.name;
    details.path = base.path;
    details.cpuPercent = base.cpuPercent;
    details.workingSet = base.workingSetBytes;
    details.privateBytes = base.privateBytes;
    details.sessionId = base.sessionId;
    details.integrity = IntegrityLevelName(base.integrity);
    details.tokenTag = base.tokenTag;
    details.user = base.user;

    switch (base.elevationType) {
        case 1: details.elevationType = L"默认 (Default)"; break;
        case 2: details.elevationType = L"完全 (Full / 已提升)"; break;
        case 3: details.elevationType = L"受限 (Limited)"; break;
        default: details.elevationType = L"<未知>"; break;
    }

    for (const ProcessInfo& candidate : all) {
        if (candidate.pid == base.ppid) {
            details.parentName = candidate.name;
            break;
        }
    }
    if (details.parentName.empty()) {
        details.parentName = base.ppid == 0 ? L"<无>" : L"<已退出 / 不可见>";
    }

    HANDLE process = OpenProcess(
        PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, base.pid);
    if (!process) {
        // 退化：尽量用 LIMITED_INFORMATION 再试一次（启动时间/句柄数仍可读）。
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, base.pid);
    }
    if (!process) {
        details.commandLine = L"<权限不足，无法读取>";
        details.startTime = L"<权限不足>";
        details.bitness = L"<未知>";
        details.dep = L"<权限不足>";
        details.aslr = L"<权限不足>";
        details.cfg = L"<权限不足>";
        return details;
    }

    FILETIME creation{}, exit{}, kernel{}, user{};
    if (GetProcessTimes(process, &creation, &exit, &kernel, &user)) {
        details.startTime = FormatFileTime(creation);
        details.kernelTime100ns =
            (static_cast<ULONGLONG>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime;
        details.userTime100ns =
            (static_cast<ULONGLONG>(user.dwHighDateTime) << 32) | user.dwLowDateTime;
    }

    DWORD handleCount = 0;
    if (GetProcessHandleCount(process, &handleCount)) {
        details.handleCount = handleCount;
    }

    void* environmentAddress = nullptr;
    bool isWow64 = false;
    ReadProcessParameters(process, details, isWow64, environmentAddress);
    ReadEnvironment(process, environmentAddress, details);
    ReadThreads(base.pid, details);
    details.threadCount = static_cast<DWORD>(details.threadIds.size());
    ReadUserSid(process, details);
    ReadMitigations(process, details);
    ReadVersionInfo(details.path, details);

    if (details.commandLine.empty()) {
        details.commandLine = details.path.empty() ? L"<不可用>" : details.path;
    }
    if (details.currentDirectory.empty()) details.currentDirectory = L"<不可用>";
    if (details.description.empty()) details.description = base.name;
    if (details.fileVersion.empty()) details.fileVersion = L"<无版本信息>";

    CloseHandle(process);
    return details;
}

HICON LoadProcessIcon(const std::wstring& path, HINSTANCE instance) {
    if (path.empty()) return nullptr;
    HICON icon = ExtractIconW(instance, path.c_str(), 0);
    // ExtractIcon 返回 1 表示文件里没有图标（不是有效 HICON）。
    if (reinterpret_cast<INT_PTR>(icon) == 1) return nullptr;
    return icon;
}

} // namespace atm
