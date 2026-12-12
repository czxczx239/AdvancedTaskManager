#include "targetver.h"
#include "SystemMetrics.h"

#include <pdh.h>
#include <pdhmsg.h>     // PDH_MORE_DATA 等状态码

#include <algorithm>
#include <string>
#include <vector>

#pragma comment(lib, "pdh.lib")

namespace atm {
namespace {

ULONGLONG FileTimeToTicks(const FILETIME& ft) {
    return (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

struct CounterItem {
    std::wstring name;
    double value = 0.0;
};

// 取回通配符计数器匹配的所有实例值。
// 来源：Microsoft Learn - PdhGetFormattedCounterArrayW（两次调用，先取缓冲区大小）。
bool QueryCounterItems(PDH_HCOUNTER counter, DWORD format, std::vector<CounterItem>& out) {
    out.clear();
    if (!counter) return false;

    DWORD bufferSize = 0;
    DWORD itemCount = 0;
    PDH_STATUS status = PdhGetFormattedCounterArrayW(
        counter, format, &bufferSize, &itemCount, nullptr);
    if (status != PDH_MORE_DATA) return false; // 无实例 / 计数器不可用

    std::vector<BYTE> buffer(bufferSize);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    status = PdhGetFormattedCounterArrayW(
        counter, format, &bufferSize, &itemCount, items);
    if (status != ERROR_SUCCESS) return false;

    out.reserve(itemCount);
    for (DWORD i = 0; i < itemCount; ++i) {
        // CStatus 必须检查：PDH 调用成功不代表该实例数据有效。
        if (items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
        out.push_back(CounterItem{
            items[i].szName ? items[i].szName : L"",
            items[i].FmtValue.doubleValue
        });
    }
    return !out.empty();
}

// 从 GPU Engine 实例名提取引擎类型（"engtype_3D" -> "3D"）。
// 实例名由 OS/驱动定义（如 pid_1234_engtype_3D_0），不能猜，只能解析。
std::wstring EngineKindOf(const std::wstring& instanceName) {
    const std::wstring marker = L"engtype_";
    const size_t pos = instanceName.find(marker);
    if (pos == std::wstring::npos) return instanceName;
    const size_t begin = pos + marker.size();
    const size_t end = instanceName.find(L'_', begin);
    return end == std::wstring::npos ? instanceName.substr(begin)
                                     : instanceName.substr(begin, end - begin);
}

} // namespace

SystemMetrics::SystemMetrics() {
    // 来源：Microsoft Learn - PdhOpenQueryW / PdhAddEnglishCounterW。
    // 用 language-neutral 英文计数器名，避免中文系统需本地化名称。
    PDH_STATUS status = PdhOpenQueryW(nullptr, 0, &m_pdhQuery);
    if (status != ERROR_SUCCESS) {
        m_pdhQuery = nullptr;
        return;
    }

    PdhAddEnglishCounterW(m_pdhQuery, L"\\GPU Engine(*)\\Utilization Percentage",
                          0, &m_gpuCounter);
    PdhAddEnglishCounterW(m_pdhQuery, L"\\GPU Adapter Memory(*)\\Dedicated Usage",
                          0, &m_vramCounter);
    // 网络速率计数器（本机实测路径存在）。Bytes/sec 已是速率，直接格式化即可。
    PdhAddEnglishCounterW(m_pdhQuery, L"\\Network Interface(*)\\Bytes Received/sec",
                          0, &m_netRxCounter);
    PdhAddEnglishCounterW(m_pdhQuery, L"\\Network Interface(*)\\Bytes Sent/sec",
                          0, &m_netTxCounter);

    m_pdhReady = true;
    // 预热一次：速率计数器需两次采样才有有效值。
    PdhCollectQueryData(m_pdhQuery);
}

SystemMetrics::~SystemMetrics() {
    if (m_pdhQuery) {
        PdhCloseQuery(m_pdhQuery); // 会一并关闭其下所有 counter 句柄
        m_pdhQuery = nullptr;
    }
}

SystemMetricsSnapshot SystemMetrics::Sample() {
    SystemMetricsSnapshot out;
    SampleCpu(out);
    SampleMemory(out);
    if (m_pdhReady && PdhCollectQueryData(m_pdhQuery) == ERROR_SUCCESS) {
        SampleGpu(out);
        SampleNetwork(out);
    }
    return out;
}

void SystemMetrics::SampleCpu(SystemMetricsSnapshot& out) {
    // 来源：Microsoft Learn - GetSystemTimes。
    // 官方明确 lpKernelTime 已含 idle。多核返回各核之和。
    //   dTotal = dKernel + dUser，busy = dTotal - dIdle，利用率 = busy / dTotal
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return;

    const ULONGLONG curIdle = FileTimeToTicks(idle);
    const ULONGLONG curKernel = FileTimeToTicks(kernel);
    const ULONGLONG curUser = FileTimeToTicks(user);

    if (m_cpuHasPrevious) {
        const ULONGLONG dIdle = curIdle > m_prevIdle ? curIdle - m_prevIdle : 0;
        const ULONGLONG dKernel = curKernel > m_prevKernel ? curKernel - m_prevKernel : 0;
        const ULONGLONG dUser = curUser > m_prevUser ? curUser - m_prevUser : 0;
        const ULONGLONG dTotal = dKernel + dUser;
        if (dTotal > 0) {
            const ULONGLONG busy = dTotal > dIdle ? dTotal - dIdle : 0;
            out.cpuPercent = std::clamp(
                100.0 * static_cast<double>(busy) / static_cast<double>(dTotal),
                0.0, 100.0);
        }
    }

    m_prevIdle = curIdle;
    m_prevKernel = curKernel;
    m_prevUser = curUser;
    m_cpuHasPrevious = true;
}

void SystemMetrics::SampleMemory(SystemMetricsSnapshot& out) {
    // 来源：Microsoft Learn - GlobalMemoryStatusEx / MEMORYSTATUSEX。
    // dwLength 必须先设为 sizeof；dwMemoryLoad 即百分比；Phys 字段单位字节。
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (!GlobalMemoryStatusEx(&mem)) return;

    out.memoryLoad = mem.dwMemoryLoad;
    out.memoryTotal = mem.ullTotalPhys;
    out.memoryUsed = mem.ullTotalPhys > mem.ullAvailPhys
        ? (mem.ullTotalPhys - mem.ullAvailPhys) : 0;
}

void SystemMetrics::SampleGpu(SystemMetricsSnapshot& out) {
    // GPU 利用率：按引擎类型（3D/VideoDecode/Copy...）取各实例最大值再求和，封顶 100。
    // 避免同类型多进程实例重复相加，口径接近任务管理器。
    if (m_gpuCounter) {
        std::vector<CounterItem> items;
        if (QueryCounterItems(m_gpuCounter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, items)) {
            std::vector<std::wstring> kinds;
            for (const auto& item : items) {
                const std::wstring kind = EngineKindOf(item.name);
                if (std::find(kinds.begin(), kinds.end(), kind) == kinds.end()) {
                    kinds.push_back(kind);
                }
            }
            double total = 0.0;
            for (const auto& kind : kinds) {
                double maxValue = 0.0;
                for (const auto& item : items) {
                    if (EngineKindOf(item.name) == kind) {
                        maxValue = std::max(maxValue, item.value);
                    }
                }
                total += maxValue;
            }
            out.gpuPercent = std::clamp(total, 0.0, 100.0);
        }
    }

    // 专用显存：\GPU Adapter Memory(*)\Dedicated Usage，所有适配器实例累加（字节）。
    if (m_vramCounter) {
        std::vector<CounterItem> items;
        if (QueryCounterItems(m_vramCounter, PDH_FMT_DOUBLE, items)) {
            ULONGLONG sum = 0;
            for (const auto& item : items) {
                if (item.value > 0) sum += static_cast<ULONGLONG>(item.value);
            }
            out.vramUsed = sum;
            out.vramAvailable = true;
        }
    }
}

void SystemMetrics::SampleNetwork(SystemMetricsSnapshot& out) {
    // 网络：累加所有网卡实例的 Bytes/sec（已是速率，单位字节/秒）。
    // 环回口通常计数值为 0，影响可忽略。
    auto sumRates = [](PDH_HCOUNTER counter) -> std::pair<double, bool> {
        std::vector<CounterItem> items;
        if (!QueryCounterItems(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, items)) {
            return {0.0, false};
        }
        double sum = 0.0;
        for (const auto& item : items) {
            if (item.value > 0) sum += item.value;
        }
        return {sum, true};
    };

    const auto rx = sumRates(m_netRxCounter);
    const auto tx = sumRates(m_netTxCounter);
    out.netRxBytesPerSec = rx.first;
    out.netTxBytesPerSec = tx.first;
    out.netAvailable = rx.second || tx.second;
}

} // namespace atm
