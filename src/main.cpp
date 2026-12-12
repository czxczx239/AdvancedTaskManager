#include "targetver.h"
#include "resource.h"
#include "ProcessManager.h"
#include "ProcessDetails.h"
#include "PropertiesDialog.h"
#include "SystemMetrics.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>     // Static_SetText / EM_SETCUEBANNER 相关宏

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

atm::ProcessManager g_manager;
atm::SystemMetrics g_metrics;              // 系统级资源采集（CPU/GPU/内存/显存/网络）
std::vector<atm::ProcessInfo> g_processes;
HWND g_list = nullptr;
HWND g_status = nullptr;
int g_sortColumn = 1;
bool g_sortAscending = true;
bool g_treeMode = true; // true=父子进程树，false=扁平列表

// 顶部工具栏控件
HWND g_searchEdit = nullptr;
HWND g_cpuBar = nullptr;
HWND g_gpuBar = nullptr;
HWND g_memBar = nullptr;
HWND g_vramBar = nullptr;
HWND g_metricLabels[5] = {}; // CPU/GPU/内存/显存/网络 数值文本
constexpr int kToolbarHeight = 64;

// 搜索关键字（小写，用于不区分大小写匹配）
std::wstring g_searchText;

bool MatchesSearch(const atm::ProcessInfo& p) {
    if (g_searchText.empty()) return true;
    // 匹配进程名 / PID / 路径 / 用户，任一命中即可。
    std::wstring name = p.name;
    std::transform(name.begin(), name.end(), name.begin(), ::towlower);
    std::wstring path = p.path;
    std::transform(path.begin(), path.end(), path.begin(), ::towlower);
    std::wstring user = p.user;
    std::transform(user.begin(), user.end(), user.begin(), ::towlower);
    const std::wstring pid = std::to_wstring(p.pid);
    return name.find(g_searchText) != std::wstring::npos ||
           pid.find(g_searchText) != std::wstring::npos ||
           path.find(g_searchText) != std::wstring::npos ||
           user.find(g_searchText) != std::wstring::npos;
}

// 一个可显示的行：指向 g_processes 中的进程，并带上树形信息。
struct DisplayRow {
    int processIndex = 0;   // g_processes 下标
    int depth = 0;          // 树深度（0=根）
    bool hasChildren = false;
    bool collapsed = false; // 该行是否处于折叠状态
    std::wstring prefix;    // 树形导线前缀，如 "│  ├─ "
};
std::vector<DisplayRow> g_rows;                 // 当前显示顺序（树展开后的线性序列）
std::unordered_set<DWORD> g_collapsedPids;      // 被折叠的进程 PID

struct ColumnDef {
    const wchar_t* title;
    int width;
};

// 主列表保持简洁：会话/完整性/令牌/父PID 等信息移到右键「属性」里查看。
const ColumnDef kColumns[] = {
    { L"进程名", 240 },
    { L"PID", 80 },
    { L"CPU(%)", 90 },
    { L"内存", 115 },
    { L"路径", 380 },
    { L"启动用户", 200 }
};
constexpr int kColumnCount = static_cast<int>(sizeof(kColumns) / sizeof(kColumns[0]));

std::wstring FormatBytes(ULONGLONG bytes) {
    wchar_t buffer[64];
    if (bytes >= (1ULL << 30)) {
        std::swprintf(buffer, 64, L"%.2f GB", bytes / 1073741824.0);
    } else if (bytes >= (1ULL << 20)) {
        std::swprintf(buffer, 64, L"%.1f MB", bytes / 1048576.0);
    } else if (bytes >= (1ULL << 10)) {
        std::swprintf(buffer, 64, L"%.1f KB", bytes / 1024.0);
    } else {
        std::swprintf(buffer, 64, L"%llu B", bytes);
    }
    return buffer;
}

std::wstring CurrentTimeString() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t buffer[64];
    std::swprintf(buffer, 64, L"%04d-%02d-%02d %02d:%02d:%02d",
                  time.wYear, time.wMonth, time.wDay,
                  time.wHour, time.wMinute, time.wSecond);
    return buffer;
}

void SetCell(int row, int column, const std::wstring& text) {
    ListView_SetItemText(g_list, row, column, const_cast<wchar_t*>(text.c_str()));
}

// 按当前排序列比较两个进程（树形模式下用于同级排序）。
int CompareProcess(const atm::ProcessInfo& a, const atm::ProcessInfo& b) {
    int cmp = 0;
    switch (g_sortColumn) {
        case 0: cmp = a.name.compare(b.name); break;
        case 1: cmp = (a.pid > b.pid) - (a.pid < b.pid); break;
        case 2: cmp = (a.cpuPercent > b.cpuPercent) - (a.cpuPercent < b.cpuPercent); break;
        case 3: cmp = (a.workingSetBytes > b.workingSetBytes) -
                       (a.workingSetBytes < b.workingSetBytes); break;
        case 4: cmp = a.path.compare(b.path); break;
        case 5: cmp = a.user.compare(b.user); break;
        default: break;
    }
    return g_sortAscending ? cmp : -cmp;
}

// 把 g_processes 按父子关系展开为线性显示序列 g_rows。
// 算法：pid->下标 映射；ppid 有效则挂到父的子列表；无有效父的为根；对每个根做 DFS。
// 用 visited 集合防止极端情况下的 PID 环导致死循环。
void BuildRows() {
    g_rows.clear();
    const int count = static_cast<int>(g_processes.size());

    // 搜索模式：只用匹配项，扁平展示（父子链被过滤打断，树形无意义）。
    if (!g_searchText.empty()) {
        std::vector<int> matched;
        for (int i = 0; i < count; ++i) {
            if (MatchesSearch(g_processes[i])) matched.push_back(i);
        }
        std::stable_sort(matched.begin(), matched.end(), [](int a, int b) {
            return CompareProcess(g_processes[a], g_processes[b]) < 0;
        });
        for (int idx : matched) g_rows.push_back(DisplayRow{idx, 0, false, false, L""});
        return;
    }

    if (!g_treeMode) {
        // 扁平模式：原先的简单排序
        std::vector<int> order(count);
        for (int i = 0; i < count; ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [](int a, int b) {
            return CompareProcess(g_processes[a], g_processes[b]) < 0;
        });
        for (int idx : order) g_rows.push_back(DisplayRow{idx, 0, false, false, L""});
        return;
    }

    std::unordered_map<DWORD, int> pidToIndex;
    pidToIndex.reserve(count);
    for (int i = 0; i < count; ++i) pidToIndex[g_processes[i].pid] = i;

    std::unordered_map<DWORD, std::vector<int>> children;
    std::unordered_set<DWORD> hasParent;
    for (int i = 0; i < count; ++i) {
        const DWORD ppid = g_processes[i].ppid;
        const DWORD pid = g_processes[i].pid;
        // 自己不能是自己的父；父必须真实存在于快照中
        if (ppid != pid && pidToIndex.find(ppid) != pidToIndex.end()) {
            children[ppid].push_back(i);
            hasParent.insert(pid);
        }
    }

    // 同级按当前列排序
    for (auto& pair : children) {
        std::stable_sort(pair.second.begin(), pair.second.end(), [](int a, int b) {
            return CompareProcess(g_processes[a], g_processes[b]) < 0;
        });
    }

    std::vector<int> roots;
    for (int i = 0; i < count; ++i) {
        if (hasParent.find(g_processes[i].pid) == hasParent.end()) roots.push_back(i);
    }
    std::stable_sort(roots.begin(), roots.end(), [](int a, int b) {
        return CompareProcess(g_processes[a], g_processes[b]) < 0;
    });

    std::unordered_set<DWORD> visited;

    // 递归发射一个节点；ancestorPrefix 是祖先留下的竖线，isLast 决定用 ├ 还是 └。
    std::function<void(int, const std::wstring&, bool)> emit =
        [&](int index, const std::wstring& ancestorPrefix, bool isLast) {
            const DWORD pid = g_processes[index].pid;
            if (visited.find(pid) != visited.end()) return; // 防环
            visited.insert(pid);

            auto it = children.find(pid);
            const bool hasKids = it != children.end() && !it->second.empty();
            const bool collapsed = g_collapsedPids.find(pid) != g_collapsedPids.end();

            DisplayRow row;
            row.processIndex = index;
            row.depth = 0;
            row.hasChildren = hasKids;
            row.collapsed = collapsed;
            // └─ / ├─ 为当前层导线，前面拼祖先留下的 │ 或空格
            row.prefix = ancestorPrefix + (isLast ? L"└─ " : L"├─ ");
            g_rows.push_back(row);

            if (hasKids && !collapsed) {
                const std::wstring nextPrefix =
                    ancestorPrefix + (isLast ? L"   " : L"│  ");
                const std::vector<int>& kids = it->second;
                for (size_t k = 0; k < kids.size(); ++k) {
                    emit(kids[k], nextPrefix, k + 1 == kids.size());
                }
            }
        };

    for (size_t k = 0; k < roots.size(); ++k) {
        emit(roots[k], L"", k + 1 == roots.size());
    }

    // 若有进程因成环而没有被任何根遍历到，作为顶层补上，避免进程丢失。
    for (int i = 0; i < count; ++i) {
        if (visited.find(g_processes[i].pid) == visited.end()) {
            g_rows.push_back(DisplayRow{i, 0, false, false, L""});
            visited.insert(g_processes[i].pid);
        }
    }
}

// 用 WM_SETREDRAW 暂停重绘，构建完成后一次刷新；同时保留选中进程、滚动位置和列宽。
// 来源：Microsoft Learn - WM_SETREDRAW message（FALSE -> 修改 -> TRUE -> RedrawWindow）
void Refresh(HWND hwnd) {
    // 记录刷新前的选中 PID 与首行索引
    DWORD selectedPid = 0;
    const int oldSelected = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (oldSelected >= 0 && oldSelected < static_cast<int>(g_rows.size())) {
        selectedPid = g_processes[g_rows[oldSelected].processIndex].pid;
    }
    const int topIndex = ListView_GetTopIndex(g_list);

    g_processes = g_manager.Snapshot();
    BuildRows();

    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);

    ListView_DeleteAllItems(g_list);
    for (size_t i = 0; i < g_rows.size(); ++i) {
        const DisplayRow& row = g_rows[i];
        const atm::ProcessInfo& process = g_processes[row.processIndex];
        const int r = static_cast<int>(i);

        std::wstring displayName = row.prefix + process.name;

        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_INDENT;
        item.iItem = r;
        item.iSubItem = 0;
        item.pszText = const_cast<wchar_t*>(displayName.c_str());
        item.iIndent = row.depth; // 原生缩进，叠加在字符导线上，层级更清晰
        ListView_InsertItem(g_list, &item);

        wchar_t number[32];
        std::swprintf(number, 32, L"%lu", process.pid);
        SetCell(r, 1, number);
        std::swprintf(number, 32, L"%.2f", process.cpuPercent);
        SetCell(r, 2, number);
        SetCell(r, 3, FormatBytes(process.workingSetBytes));
        SetCell(r, 4, process.path);
        SetCell(r, 5, process.user);
    }

    // 恢复选中项
    if (selectedPid != 0) {
        for (size_t i = 0; i < g_rows.size(); ++i) {
            if (g_processes[g_rows[i].processIndex].pid == selectedPid) {
                ListView_SetItemState(g_list, static_cast<int>(i),
                                      LVIS_SELECTED | LVIS_FOCUSED,
                                      LVIS_SELECTED | LVIS_FOCUSED);
                break;
            }
        }
    }

    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(g_list, nullptr, nullptr,
                 RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN);

    // 恢复滚动位置
    if (topIndex > 0 && topIndex < static_cast<int>(g_rows.size())) {
        ListView_Scroll(g_list, 0, topIndex * 20); // 约 20px/行
    }

    wchar_t status[256];
    const std::wstring searchInfo = g_searchText.empty()
        ? std::wstring() : (L"  |  搜索: \"" + g_searchText + L"\"");
    std::swprintf(status, 256,
                  L"进程数: %zu  |  显示: %zu%s  |  自动刷新: 1 秒  |  SeDebugPrivilege: %s  |  最后刷新: %s",
                  g_processes.size(), g_rows.size(), searchInfo.c_str(),
                  g_manager.HasDebugPrivilege() ? L"已启用" : L"未启用(建议以管理员身份运行)",
                  CurrentTimeString().c_str());
    SendMessageW(g_status, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(status));
}

// 返回选中行对应的 g_processes 下标（经 g_rows 映射）。
int SelectedProcessIndex() {
    const int selected = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (selected < 0 || selected >= static_cast<int>(g_rows.size())) return -1;
    return g_rows[selected].processIndex;
}

// 双击一行：若有子进程，切换其展开/折叠状态。
void ToggleExpand(HWND hwnd, int row) {
    if (row < 0 || row >= static_cast<int>(g_rows.size())) return;
    const DWORD pid = g_processes[g_rows[row].processIndex].pid;
    if (g_collapsedPids.find(pid) != g_collapsedPids.end()) {
        g_collapsedPids.erase(pid);
    } else {
        g_collapsedPids.insert(pid);
    }
    Refresh(hwnd);
}

void ExpandAll(bool expand) {
    if (expand) {
        g_collapsedPids.clear();
    } else {
        // 折叠所有「有子进程」的进程
        for (const atm::ProcessInfo& p : g_processes) {
            bool hasChild = false;
            for (const atm::ProcessInfo& c : g_processes) {
                if (c.ppid == p.pid && c.pid != p.pid) { hasChild = true; break; }
            }
            if (hasChild) g_collapsedPids.insert(p.pid);
        }
    }
}

void ShowError(HWND hwnd, const wchar_t* action, DWORD error) {
    wchar_t message[512];
    std::swprintf(message, 512, L"%s失败。\n\nWindows 错误码: %lu", action, error);
    MessageBoxW(hwnd, message, L"Advanced Task Manager", MB_ICONERROR | MB_OK);
}

void TerminateSelected(HWND hwnd) {
    const int index = SelectedProcessIndex();
    if (index < 0) {
        MessageBoxW(hwnd, L"请先在列表中选择一个进程。", L"结束进程", MB_ICONINFORMATION);
        return;
    }
    const atm::ProcessInfo& process = g_processes[index];
    if (process.pid == 0 || process.pid == 4) {
        MessageBoxW(hwnd, L"系统空闲进程和 System 进程不能结束。",
                    L"结束进程", MB_ICONWARNING);
        return;
    }

    const std::wstring prompt = L"确定要结束进程 \"" + process.name + L"\" (PID " +
        std::to_wstring(process.pid) + L") 吗？\n\n强制结束可能导致未保存数据丢失或系统不稳定。";
    if (MessageBoxW(hwnd, prompt.c_str(), L"确认结束进程",
                    MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) {
        return;
    }

    HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, process.pid);
    if (!handle) {
        ShowError(hwnd, L"打开进程", GetLastError());
        return;
    }
    const BOOL ok = TerminateProcess(handle, 1);
    const DWORD error = ok ? 0 : GetLastError();
    CloseHandle(handle);
    if (!ok) ShowError(hwnd, L"结束进程", error);
    Refresh(hwnd);
}

void OpenSelectedFolder(HWND hwnd) {
    const int index = SelectedProcessIndex();
    if (index < 0) {
        MessageBoxW(hwnd, L"请先在列表中选择一个进程。",
                    L"打开文件所在目录", MB_ICONINFORMATION);
        return;
    }
    const atm::ProcessInfo& process = g_processes[index];
    if (process.path.empty()) {
        MessageBoxW(hwnd, L"无法获取该进程的路径（可能是系统保护进程）。",
                    L"打开文件所在目录", MB_ICONWARNING);
        return;
    }
    const std::wstring parameters = L"/select,\"" + process.path + L"\"";
    const HINSTANCE result = ShellExecuteW(hwnd, L"open", L"explorer.exe",
                                           parameters.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        ShowError(hwnd, L"打开资源管理器",
                  static_cast<DWORD>(reinterpret_cast<INT_PTR>(result)));
    }
}

void ShowPropertiesForSelection(HWND hwnd) {
    const int index = SelectedProcessIndex();
    if (index < 0) {
        MessageBoxW(hwnd, L"请先在列表中选择一个进程。", L"属性", MB_ICONINFORMATION);
        return;
    }

    // 按需采集详细信息（命令行/版本/缓解策略等较重，不进每秒刷新循环）。
    const atm::ProcessDetails details =
        atm::CollectProcessDetails(g_processes[index], g_processes);

    HICON icon = atm::LoadProcessIcon(details.path,
                                      reinterpret_cast<HINSTANCE>(GetModuleHandleW(nullptr)));
    atm::ShowProperties(hwnd,
                        reinterpret_cast<HINSTANCE>(GetModuleHandleW(nullptr)),
                        details, icon);
    if (icon) DestroyIcon(icon);
}

void ExportLog(HWND hwnd) {
    wchar_t fileName[MAX_PATH] = L"ATM_ProcessList.log";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = fileName;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrFilter = L"Log Files (*.log)\0*.log\0Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
    ofn.lpstrDefExt = L"log";
    if (!GetSaveFileNameW(&ofn)) return;

    std::wstring log = L"Advanced Task Manager - Process List Log\r\n";
    log += L"Exported: " + CurrentTimeString() + L"\r\n";
    log += std::wstring(L"SeDebugPrivilege: ") +
           (g_manager.HasDebugPrivilege() ? L"Enabled" : L"Disabled") + L"\r\n";
    log += L"================================================================================\r\n";
    log += L"Name\tPID\tPPID\tCPU(%)\tWorkingSet\tPath\tUser\tSession\tIntegrity\tToken\r\n";

    for (const atm::ProcessInfo& process : g_processes) {
        log += process.name + L"\t" + std::to_wstring(process.pid) + L"\t" +
               std::to_wstring(process.ppid) + L"\t" +
               std::to_wstring(process.cpuPercent) + L"\t" +
               FormatBytes(process.workingSetBytes) + L"\t" + process.path + L"\t" +
               process.user + L"\t" + std::to_wstring(process.sessionId) + L"\t" +
               atm::IntegrityLevelName(process.integrity) + L"\t" + process.tokenTag + L"\r\n";
    }

    HANDLE file = CreateFileW(fileName, GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        ShowError(hwnd, L"创建日志文件", GetLastError());
        return;
    }
    DWORD written = 0;
    const wchar_t bom = 0xFEFF; // UTF-16LE BOM，记事本可直接正确显示
    WriteFile(file, &bom, sizeof(bom), &written, nullptr);
    WriteFile(file, log.c_str(),
              static_cast<DWORD>(log.size() * sizeof(wchar_t)), &written, nullptr);
    CloseHandle(file);

    MessageBoxW(hwnd, (L"进程列表已导出到：\n" + std::wstring(fileName)).c_str(),
                L"导出完成", MB_ICONINFORMATION);
}

void ShowAbout(HWND hwnd) {
    MessageBoxW(hwnd,
        L"Advanced Task Manager v1.0.0\n\n"
        L"一个基于 Win32 API 的任务管理器学习项目。\n"
        L"顶部工具栏：进程搜索 + CPU/GPU/内存/显存/网络实时占用。\n"
        L"进程树、多标签属性（命令行/版本/会话/完整性/令牌/DEP 等）、\n"
        L"结束进程与日志导出。\n"
        L"双击有子进程的项可展开/折叠；右键进程可查看属性。\n\n"
        L"仅支持 Windows，使用 Visual Studio + C++ 编译。\n"
        L"开源协议：MIT",
        L"关于 Advanced Task Manager", MB_ICONINFORMATION);
}

// 刷新顶部 5 个指标卡片（标签数值 + 进度条）。
// Progress 控件原生双缓冲，SetPos 不会引起闪烁。
void UpdateMetrics() {
    const atm::SystemMetricsSnapshot s = g_metrics.Sample();
    wchar_t text[96];

    // CPU
    std::swprintf(text, 96, L"CPU  %.1f%%", s.cpuPercent);
    Static_SetText(g_metricLabels[0], text);
    SendMessageW(g_cpuBar, PBM_SETPOS, static_cast<WPARAM>(s.cpuPercent), 0);

    // GPU（无计数器时显示 N/A）
    if (s.gpuPercent < 0) {
        Static_SetText(g_metricLabels[1], L"GPU  N/A");
        SendMessageW(g_gpuBar, PBM_SETPOS, 0, 0);
    } else {
        std::swprintf(text, 96, L"GPU  %.1f%%", s.gpuPercent);
        Static_SetText(g_metricLabels[1], text);
        SendMessageW(g_gpuBar, PBM_SETPOS, static_cast<WPARAM>(s.gpuPercent), 0);
    }

    // 内存
    std::swprintf(text, 96, L"内存  %lu%%  (%s / %s)", s.memoryLoad,
                  FormatBytes(s.memoryUsed).c_str(), FormatBytes(s.memoryTotal).c_str());
    Static_SetText(g_metricLabels[2], text);
    SendMessageW(g_memBar, PBM_SETPOS, s.memoryLoad, 0);

    // 显存：PDH 只提供已用量、无总量，故只显示数值；进度条按 8GB 参考上限做视觉指示。
    if (s.vramAvailable) {
        std::swprintf(text, 96, L"显存  %s 已用", FormatBytes(s.vramUsed).c_str());
        Static_SetText(g_metricLabels[3], text);
        constexpr double kReferGB = 8.0 * 1024 * 1024 * 1024;
        const DWORD pct = static_cast<DWORD>(std::min<double>(100.0, s.vramUsed / kReferGB * 100.0));
        SendMessageW(g_vramBar, PBM_SETPOS, pct, 0);
    } else {
        Static_SetText(g_metricLabels[3], L"显存  N/A");
        SendMessageW(g_vramBar, PBM_SETPOS, 0, 0);
    }

    // 网络（无单位后缀靠 FormatBytes 输出 B/KB/MB）
    std::swprintf(text, 96, L"网络  ↓%s/s  ↑%s/s",
                  FormatBytes(static_cast<ULONGLONG>(s.netRxBytesPerSec)).c_str(),
                  FormatBytes(static_cast<ULONGLONG>(s.netTxBytesPerSec)).c_str());
    Static_SetText(g_metricLabels[4], text);
}

// 创建一个指标卡片：返回静态文本 HWND，进度条存到对应 outBar。
HWND CreateMetricCard(HWND parent, const wchar_t* label, int x, int width,
                      HWND& outBar, DWORD barColor) {
    HWND staticText = CreateWindowExW(0, L"Static", label,
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        x, 4, width, 18, parent, nullptr, GetModuleHandleW(nullptr), nullptr);

    outBar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
        WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
        x, 24, width, 12, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(outBar, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    SendMessageW(outBar, PBM_SETBARCOLOR, 0, barColor);

    return staticText;
}

void CreateToolbar(HWND hwnd) {
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    constexpr int margin = 8;
    constexpr int labelH = 20;

    // 搜索框 + 提示标签
    CreateWindowExW(0, L"Static", L"搜索:", WS_CHILD | WS_VISIBLE | SS_LEFT,
        margin, 6, 44, labelH, hwnd, nullptr, inst, nullptr);
    g_searchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"Edit", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        margin + 46, 4, 240, 22, hwnd, reinterpret_cast<HMENU>(IDC_SEARCH_EDIT),
        inst, nullptr);
    // 搜索框提示（未获得焦点且为空时显示灰色占位文字）
    SendMessageW(g_searchEdit, EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"进程名 / PID / 路径 / 用户"));

    // 5 个指标卡片：CPU / GPU / 内存 / 显存 / 网络
    const int gap = 12;
    int x = margin + 46 + 240 + gap;
    constexpr int cardW = 170;
    g_metricLabels[0] = CreateMetricCard(hwnd, L"CPU", x, cardW, g_cpuBar, RGB(0, 120, 215));
    x += cardW + gap;
    g_metricLabels[1] = CreateMetricCard(hwnd, L"GPU", x, cardW, g_gpuBar, RGB(0, 153, 188));
    x += cardW + gap;
    g_metricLabels[2] = CreateMetricCard(hwnd, L"内存", x, cardW, g_memBar, RGB(16, 137, 62));
    x += cardW + gap;
    g_metricLabels[3] = CreateMetricCard(hwnd, L"显存", x, cardW, g_vramBar, RGB(237, 116, 0));
    x += cardW + gap;
    // 网络没有进度条，仅数值文本
    g_metricLabels[4] = CreateWindowExW(0, L"Static", L"网络",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        x, 4, 220, labelH, hwnd, nullptr, inst, nullptr);
}

void CreateControls(HWND hwnd) {
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&controls);

    HMENU menuBar = CreateMenu();

    HMENU fileMenu = CreatePopupMenu();
    AppendMenuW(fileMenu, MF_STRING, IDM_EXPORT, L"导出进程列表(&E)...");
    AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(fileMenu, MF_STRING, IDM_EXIT, L"退出(&X)");
    AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"文件(&F)");

    HMENU processMenu = CreatePopupMenu();
    AppendMenuW(processMenu, MF_STRING, IDM_PROPERTIES, L"属性(&I)...");
    AppendMenuW(processMenu, MF_STRING, IDM_OPEN_FOLDER, L"打开文件所在目录(&O)");
    AppendMenuW(processMenu, MF_STRING, IDM_TERMINATE, L"结束进程(&T)");
    AppendMenuW(processMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(processMenu, MF_STRING, IDM_REFRESH, L"立即刷新(&R)");
    AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(processMenu), L"进程(&P)");

    HMENU viewMenu = CreatePopupMenu();
    AppendMenuW(viewMenu, MF_STRING | MF_CHECKED, IDM_TREE_MODE, L"树形视图(父子进程)(&T)");
    AppendMenuW(viewMenu, MF_STRING, IDM_EXPAND_ALL, L"展开所有(&E)");
    AppendMenuW(viewMenu, MF_STRING, IDM_COLLAPSE_ALL, L"折叠所有(&C)");
    AppendMenuW(viewMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(viewMenu, MF_STRING, IDM_REFRESH, L"立即刷新(&R)");
    AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(viewMenu), L"查看(&V)");

    HMENU helpMenu = CreatePopupMenu();
    AppendMenuW(helpMenu, MF_STRING, IDM_ABOUT, L"关于(&A)...");
    AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(helpMenu), L"帮助(&H)");
    SetMenu(hwnd, menuBar);

    // 顶部工具栏：搜索框 + 资源占用卡片（先创建，ListView 排在它下面）
    CreateToolbar(hwnd);

    g_list = CreateWindowExW(0, WC_LISTVIEWW, nullptr,
        WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_PROCESS_LIST),
        GetModuleHandleW(nullptr), nullptr);
    ListView_SetExtendedListViewStyle(g_list,
        LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

    for (int i = 0; i < kColumnCount; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<wchar_t*>(kColumns[i].title);
        column.cx = kColumns[i].width;
        column.iSubItem = i;
        ListView_InsertColumn(g_list, i, &column);
    }

    g_status = CreateWindowExW(0, STATUSCLASSNAMEW, nullptr,
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_STATUS_BAR),
        GetModuleHandleW(nullptr), nullptr);

    SetTimer(hwnd, 1, 1000, nullptr);
    UpdateMetrics();
    Refresh(hwnd);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            CreateControls(hwnd);
            return 0;

        case WM_TIMER:
            if (wParam == 1) {
                UpdateMetrics();  // 顶部资源占用
                Refresh(hwnd);    // 进程列表
            }
            return 0;

        case WM_COMMAND:
            // 搜索框文本变化：实时过滤进程列表
            if (HIWORD(wParam) == EN_CHANGE &&
                LOWORD(wParam) == IDC_SEARCH_EDIT) {
                const int len = GetWindowTextLengthW(g_searchEdit);
                // 注意：缓冲区要留 1 个 wchar 给结尾 NUL，GetWindowTextW 的
                // cchMaxCount 含结尾 NUL，按 len 分配会越界写 1 个字符。
                std::wstring text(static_cast<size_t>(len) + 1, L'\0');
                if (len > 0) {
                    GetWindowTextW(g_searchEdit, text.data(), len + 1);
                }
                text.resize(static_cast<size_t>(len));
                std::transform(text.begin(), text.end(), text.begin(), ::towlower);
                if (text != g_searchText) {
                    g_searchText = text;
                    Refresh(hwnd);
                }
                return 0;
            }
            switch (LOWORD(wParam)) {
                case IDM_EXPORT:      ExportLog(hwnd);        break;
                case IDM_TERMINATE:   TerminateSelected(hwnd); break;
                case IDM_OPEN_FOLDER: OpenSelectedFolder(hwnd); break;
                case IDM_PROPERTIES:  ShowPropertiesForSelection(hwnd); break;
                case IDM_REFRESH:     Refresh(hwnd);          break;
                case IDM_ABOUT:       ShowAbout(hwnd);        break;
                case IDM_EXIT:        DestroyWindow(hwnd);    break;
                case IDM_TREE_MODE:
                    g_treeMode = !g_treeMode;
                    CheckMenuItem(GetMenu(hwnd), IDM_TREE_MODE,
                                  MF_BYCOMMAND | (g_treeMode ? MF_CHECKED : MF_UNCHECKED));
                    Refresh(hwnd);
                    break;
                case IDM_EXPAND_ALL:
                    ExpandAll(true);
                    Refresh(hwnd);
                    break;
                case IDM_COLLAPSE_ALL:
                    ExpandAll(false);
                    Refresh(hwnd);
                    break;
                default: break;
            }
            return 0;

        case WM_NOTIFY: {
            NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
            if (!header || header->idFrom != IDC_PROCESS_LIST) break;
            if (header->code == NM_DBLCLK) {
                const int row = reinterpret_cast<NMLISTVIEW*>(lParam)->iItem;
                if (g_treeMode) ToggleExpand(hwnd, row);
            } else if (header->code == LVN_COLUMNCLICK) {
                const int column = reinterpret_cast<NMLISTVIEW*>(lParam)->iSubItem;
                if (column == g_sortColumn) g_sortAscending = !g_sortAscending;
                else { g_sortColumn = column; g_sortAscending = true; }
                Refresh(hwnd);
            } else if (header->code == NM_RCLICK) {
                POINT point{};
                GetCursorPos(&point);
                int index = SelectedProcessIndex();
                if (index < 0) {
                    LVHITTESTINFO hit{};
                    ScreenToClient(g_list, &point);
                    hit.pt = point;
                    index = ListView_HitTest(g_list, &hit);
                    if (index >= 0) {
                        ListView_SetItemState(g_list, index,
                                              LVIS_SELECTED | LVIS_FOCUSED,
                                              LVIS_SELECTED | LVIS_FOCUSED);
                    }
                }
                if (index >= 0) {
                    HMENU popup = CreatePopupMenu();
                    AppendMenuW(popup, MF_STRING, IDM_PROPERTIES, L"属性(&I)...");
                    AppendMenuW(popup, MF_STRING, IDM_OPEN_FOLDER, L"打开文件所在目录(&O)");
                    AppendMenuW(popup, MF_STRING, IDM_TERMINATE, L"结束进程(&T)");
                    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(popup, MF_STRING, IDM_REFRESH, L"刷新(&R)");
                    TrackPopupMenu(popup, TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd, nullptr);
                    DestroyMenu(popup);
                }
            }
            break;
        }

        case WM_SIZE: {
            const int width = LOWORD(lParam);
            const int height = HIWORD(lParam);
            SendMessageW(g_status, WM_SIZE, 0, 0);
            RECT statusRect{};
            GetWindowRect(g_status, &statusRect);
            const int statusHeight = static_cast<int>(statusRect.bottom - statusRect.top);
            // 列表顶端让出工具栏高度
            SetWindowPos(g_list, nullptr, 0, kToolbarHeight, width,
                         height - statusHeight - kToolbarHeight, SWP_NOZORDER);
            return 0;
        }

        case WM_CLOSE:
            KillTimer(hwnd, 1);
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int showCommand) {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = L"AdvancedTaskManagerWindowClass";

    if (!RegisterClassExW(&windowClass)) {
        MessageBoxW(nullptr, L"窗口类注册失败。", L"Advanced Task Manager", MB_ICONERROR);
        return 1;
    }

    HWND window = CreateWindowExW(
        0, L"AdvancedTaskManagerWindowClass", L"Advanced Task Manager",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 720,
        nullptr, nullptr, instance, nullptr);
    if (!window) {
        MessageBoxW(nullptr, L"主窗口创建失败。", L"Advanced Task Manager", MB_ICONERROR);
        return 1;
    }

    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
