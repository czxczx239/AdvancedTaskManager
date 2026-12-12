#pragma once

#include <windows.h>
#include <pdh.h>       // PDH_HQUERY / PDH_HCOUNTER

namespace atm {

// 一次系统级资源采样结果。
struct SystemMetricsSnapshot {
    double cpuPercent = 0.0;        // 系统总体 CPU 利用率（0-100）
    DWORD  memoryLoad = 0;          // 物理内存使用率（百分比）
    ULONGLONG memoryUsed = 0;       // 已用物理内存（字节）
    ULONGLONG memoryTotal = 0;      // 物理内存总量（字节）
    double gpuPercent = -1.0;       // GPU 利用率；-1 表示本机无可用计数器
    ULONGLONG vramUsed = 0;         // 专用显存已用（字节）
    bool vramAvailable = false;     // 显存计数器是否读到有效数据
    double netRxBytesPerSec = 0.0;  // 接收速率（字节/秒，所有网卡累加）
    double netTxBytesPerSec = 0.0;  // 发送速率（字节/秒，所有网卡累加）
    bool netAvailable = false;      // 网络计数器是否读到有效数据
};

// 系统资源采集器。内部持有 PDH 查询，需长期存活。
// 采集项：CPU(GetSystemTimes) / 内存(GlobalMemoryStatusEx) /
//         GPU 利用率与显存、网络速率（均为 PDH 通配符计数器）。
// 所有 API 用法来自 Microsoft Learn，见 README「资料来源」表。
class SystemMetrics {
public:
    SystemMetrics();
    ~SystemMetrics();

    SystemMetrics(const SystemMetrics&) = delete;
    SystemMetrics& operator=(const SystemMetrics&) = delete;

    // 首次调用部分计数器为 0，属正常（PDH 速率计数器需两次采样）。
    SystemMetricsSnapshot Sample();

private:
    void SampleCpu(SystemMetricsSnapshot& out);
    void SampleMemory(SystemMetricsSnapshot& out);
    void SampleGpu(SystemMetricsSnapshot& out);
    void SampleNetwork(SystemMetricsSnapshot& out);

    PDH_HQUERY m_pdhQuery = nullptr;
    PDH_HCOUNTER m_gpuCounter = nullptr;
    PDH_HCOUNTER m_vramCounter = nullptr;
    PDH_HCOUNTER m_netRxCounter = nullptr;
    PDH_HCOUNTER m_netTxCounter = nullptr;
    bool m_pdhReady = false;

    ULONGLONG m_prevIdle = 0;
    ULONGLONG m_prevKernel = 0;
    ULONGLONG m_prevUser = 0;
    bool m_cpuHasPrevious = false;
};

} // namespace atm
