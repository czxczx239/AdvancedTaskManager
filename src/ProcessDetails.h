#pragma once

#include "ProcessInfo.h"

#include <windows.h>
#include <string>
#include <vector>

namespace atm {

// 属性对话框用的「详细信息」。这些信息采集成本较高（命令行要读远程 PEB、
// 版本要解析文件资源、缓解策略要查内核），所以只在打开属性时采集一次，
// 不放进每秒刷新的进程列表里。
struct ProcessDetails {
    DWORD pid = 0;
    DWORD ppid = 0;
    std::wstring name;
    std::wstring parentName;

    // 常规 / 映像
    std::wstring path;
    std::wstring commandLine;
    std::wstring currentDirectory;
    std::wstring description;     // 文件说明
    std::wstring company;         // 公司
    std::wstring fileVersion;     // 文件版本
    std::wstring productVersion;  // 产品版本
    std::wstring startTime;       // 启动时间（本地时间，格式化）
    std::wstring bitness;         // 64 位 / 32 位

    // 统计
    double cpuPercent = 0.0;
    ULONGLONG workingSet = 0;
    ULONGLONG privateBytes = 0;
    DWORD handleCount = 0;
    DWORD threadCount = 0;
    ULONGLONG kernelTime100ns = 0;
    ULONGLONG userTime100ns = 0;

    // 安全
    DWORD sessionId = 0;
    std::wstring integrity;
    std::wstring tokenTag;
    std::wstring elevationType;
    std::wstring user;
    std::wstring userSid;

    // 缓解策略
    std::wstring dep;
    std::wstring aslr;
    std::wstring cfg;

    // 线程 / 环境
    std::vector<DWORD> threadIds;
    std::vector<std::wstring> environment; // KEY=VALUE
};

// 以已采集的 ProcessInfo 为基础，按需补全其余字段。
// all 用于在属性里显示父进程名（按 ppid 查）。
ProcessDetails CollectProcessDetails(const ProcessInfo& base,
                                     const std::vector<ProcessInfo>& all);

// 从 exe 路径提取图标；调用方负责 DestroyIcon。返回 nullptr 表示无图标。
HICON LoadProcessIcon(const std::wstring& path, HINSTANCE instance);

} // namespace atm
