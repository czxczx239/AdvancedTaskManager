#pragma once

#include "ProcessInfo.h"
#include <unordered_map>
#include <vector>

namespace atm {

class ProcessManager {
public:
    ProcessManager();

    // 采集当前所有进程，并用「本次 - 上次」的 CPU 时间差计算 CPU 百分比。
    // 第一次采样时 CPU 显示为 0（没有基准）。
    std::vector<ProcessInfo> Snapshot();

    // 尝试启用 SeDebugPrivilege，以便读取其他账户进程（含 SYSTEM）的令牌信息。
    // 非管理员运行时会失败，此时仍可采集自身进程信息。
    bool EnableDebugPrivilege();
    bool HasDebugPrivilege() const { return debugPrivilege_; }

private:
    struct CpuSample {
        ULONGLONG ticks = 0;  // kernel + user time, in 100ns units
        ULONGLONG timeMs = 0; // GetTickCount64() at sampling moment
    };

    std::unordered_map<DWORD, CpuSample> lastCpu_;
    bool debugPrivilege_ = false;
};

} // namespace atm
