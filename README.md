# Advanced Task Manager

> 一个类似 Sysinternals Process Explorer 的 Windows 任务管理器**学习项目**。

## 项目定位

- **这是学习项目**：用于练习 Win32 API、Windows 安全模型（令牌 / 完整性级别 / 特权）和 Visual Studio C++ 工程组织。不是 Process Explorer 的替代品，也不追求产品级稳定性。
- **仅支持 Windows**：代码直接使用 Win32 / Native API，不支持 Linux 或 macOS。
- **当前状态**：首个版本 `1.0.0`，尚未上传/发布。仓库里的全部内容为这一个版本所包含的功能，不存在已发布的历史版本。
- **编译环境**：Visual Studio 2026（v145 平台工具集 / MSVC 14.52），C++17。已在本机 VS 18 Community 实测。
  - 来源：[MSVC 生成工具的新增功能](https://learn.microsoft.com/zh-cn/CPP/overview/what-s-new-for-msvc) —— "Visual Studio 2026 附带 MSBuild C++ 项目的 v145 平台工具集"。若用 VS 2022 打开，需在「项目属性 → 常规 → 平台工具集」改回 `v143`。

## 功能

### 0. 顶部工具栏：搜索 + 系统资源占用
窗口顶部一行工具栏，1 秒刷新一次：

- **进程搜索框**：输入关键字即时过滤，匹配 **进程名 / PID / 路径 / 启动用户**（不区分大小写），边输入边生效。搜索时切换为扁平结果列表，清空即恢复原视图。
- **资源占用卡片**：
  - **CPU**：系统总体利用率（`GetSystemTimes` 差分，多核折算为平均值）
  - **GPU**： GPU 利用率；按引擎类型（3D/VideoDecode/Copy…）取各实例最大值求和，封顶 100%，口径接近任务管理器
  - **内存**：使用率百分比 + 已用/总量（`GlobalMemoryStatusEx`），带进度条
  - **显存**：专用显存已用量（PDH `\GPU Adapter Memory(*)\Dedicated Usage`），进度条以 8GB 为参考上限（仅视觉指示）
  - **网络**：所有网卡接收/发送速率累加（PDH `\Network Interface(*)\Bytes Received/sec` 与 `Bytes Sent/sec`，直接读速率，无需自己做差值）
- 无 GPU/显存计数器时对应卡片显示 `N/A`，不影响其它功能。用 Progress 原生控件显示占用条，无闪烁。

### 1. 进程树（树形视图）
- 子进程紧跟父进程，用 `├─ / └─` 导线 + 原生缩进表示层级（类似 Process Explorer）
- 双击有子进程的项可展开/折叠；「查看」菜单可切换树形视图、全部展开、全部折叠
- 父进程找不到（PPID 已退出）的孤儿进程自动归为顶层，不会丢失
- 刷新用 `WM_SETREDRAW` 暂停重绘、重建后一次性 `RedrawWindow`，并保留选中项与滚动位置，**消除闪烁**

### 2. 进程基础列表（保持简洁）
- 进程名、PID、CPU 占用率（两次采样差值，多核可超过 100%）、内存、完整路径、启动用户
- 会话 / 完整性级别 / 令牌这些拓展信息**不在主列表里堆列**，改到右键「属性」中查看

### 3. 进程属性（右键 → 属性，多标签页）
仿 Process Explorer 的属性窗口，内容是通用采集的（不针对任何特定程序）：

| 标签页 | 内容 |
| --- | --- |
| **常规** | 进程名 / PID / 图标、文件说明、版本、产品版本、公司、路径（可点「打开」）、命令行、当前目录、启动用户、启动时间、映像位数（32/64 位）、父进程 |
| **统计** | CPU、工作集、私有字节、句柄数、线程数、内核/用户时间 |
| **安全** | 会话 ID、完整性级别、令牌标记（SYSTEM/TI/Elevated/Limited）、提升类型、运行用户、用户 SID、DEP / ASLR / CFG 缓解策略 |
| **环境** | 目标进程环境变量（`KEY=VALUE`，可滚动） |
| **线程** | 线程 ID 列表（可滚动） |

- 右键进程 →「属性」，或「进程 → 属性」。命令行通过读取目标进程 PEB 获得（x64/x86 分别处理），读取失败会显示 `<权限不足>` 等占位符。
- 属性信息只在打开时采集一次，不进入每秒刷新循环，避免拖慢列表。

### 4. 基础操作
- 结束进程（带确认对话框；禁止结束 PID 0 和 4）
- 打开文件所在目录（资源管理器中选中该进程的可执行文件）
- 点击列头排序、1 秒自动刷新、右键菜单

### 5. 导出功能
- 「文件 → 导出进程列表」把当前列表保存为 UTF-16LE 文本日志（含 BOM，记事本直接可读），含采样时间、特权状态及会话/完整性/令牌等完整字段。

## 编译

1. 用 Visual Studio 打开 `AdvancedTaskManager.sln`。
2. 选择配置 `Release`、平台 `x64`（也支持 Win32 / Debug）。
3. 菜单「生成 → 生成解决方案」（`Ctrl+Shift+B`）。
4. 输出到 `bin\x64\Release\AdvancedTaskManager.exe`。

命令行方式（在 VS 的 Developer Command Prompt 中）：

```bat
msbuild AdvancedTaskManager.sln /p:Configuration=Release /p:Platform=x64
```

链接库：`advapi32.lib`、`psapi.lib`、`comdlg32.lib`、`shell32.lib`、`comctl32.lib`、`version.lib`、`pdh.lib`（性能计数器，用于 GPU/显存/网络；已在源码中 `#pragma comment(lib, "pdh.lib")` 声明）。

最低系统：Windows 8 / Windows Server 2012（`GetProcessMitigationPolicy` 的最低要求，用于属性页 DEP/ASLR/CFG）。
源码为 UTF-8，项目已设置 `/utf-8` 编译选项和 Unicode 字符集。

## 使用

- **建议以管理员身份运行**。程序启动时会尝试启用 `SeDebugPrivilege`；成功时状态栏显示「已启用」，此时才能读取 SYSTEM 等其他账户进程的用户名和完整性级别。非管理员下这些字段显示为 `<access denied>` 或 `N/A`，属于正常现象。
- 第一次刷新时 CPU 列为 `0.00`，因为 CPU 占用率需要与上一次采样做差。
- 系统保护进程（如 Idle、System、部分 antivirus 进程）无法打开句柄，路径等字段会为空；右键「属性」中的命令行/版本/缓解策略也会显示 `<权限不足>` 或 `<不可用>`，属正常现象。
- 默认以树形视图显示。**双击**带子进程的项（如 `services.exe`）展开/折叠；「查看 → 树形视图」可切回扁平列表。
- 查看某个进程的详细信息：**右键该进程 → 属性**。会话、完整性级别、令牌、命令行、版本、DEP/ASLR/CFG 都在属性窗口里。

## 项目结构

```text
AdvancedTaskManager/
├── AdvancedTaskManager.sln          # VS 解决方案
├── README.md                        # 本文件
├── LICENSE                          # MIT 协议
├── .gitignore                       # 排除 exe/obj/.vs 等
├── CONTRIBUTING.md                  # 贡献指南
├── CHANGELOG.md                     # 版本记录（首版）
└── src/
    ├── main.cpp                     # Win32 GUI：顶部工具栏、ListView、菜单、树形视图、搜索、操作、导出
    ├── ProcessManager.cpp/.h        # 进程列表采集（CPU/内存/令牌/完整性）
    ├── ProcessInfo.h                # 数据结构与完整性级别枚举
    ├── ProcessDetails.cpp/.h        # 属性页按需采集（命令行/版本/句柄/线程/缓解策略/环境）
    ├── PropertiesDialog.cpp/.h      # 多标签属性对话框（Tab 控件 + 自绘字段页）
    ├── SystemMetrics.cpp/.h         # 系统资源采集（CPU/GPU/内存/显存/网络，PDH + Win32）
    ├── resource.h                   # 控件/菜单 ID
    ├── targetver.h                  # _WIN32_WINNT=0x0602（Windows 8）
    ├── app.manifest                 # Common Controls v6 / DPI / asInvoker
    ├── app.rc                       # manifest 与版本信息
    ├── AdvancedTaskManager.vcxproj
    └── AdvancedTaskManager.vcxproj.filters
```

## 技术实现与资料来源

以下为本项目中用到的关键技术点及查证来源（查证日期：2026-12-12）：

| 技术点 | 实现方式 | 来源 |
| --- | --- | --- |
| 进程树 | 按 PPID 建父子映射，从根做 DFS 展开为线性序列；`LVIF_INDENT` 设置原生缩进，`├─ / └─` 字符画层级线；visited 集合防 PID 环 | [LVITEMW.iIndent](https://learn.microsoft.com/en-us/windows/win32/api/commctrl/ns-commctrl-lvitemw) |
| 防闪烁 | 刷新时 `WM_SETREDRAW=FALSE` → 全量重建 → `WM_SETREDRAW=TRUE` + `RedrawWindow(RDW_ERASE\|RDW_FRAME\|RDW_INVALIDATE\|RDW_ALLCHILDREN)`；配合 `LVS_EX_DOUBLEBUFFER` | [WM_SETREDRAW](https://learn.microsoft.com/zh-cn/windows/win32/gdi/wm-setredraw)、[Extended List-View Styles](https://learn.microsoft.com/zh-cn/windows/win32/controls/extended-list-view-styles) |
| 保留滚动位置 | `ListView_GetTopIndex` 刷新前记录，重建后用 `ListView_Scroll` 恢复 | [LVM_GETTOPINDEX](https://learn.microsoft.com/zh-cn/windows/win32/controls/lvm-gettopindex) |
| 展开/折叠交互 | `WM_NOTIFY` 捕获 `NM_DBLCLK`，切换折叠 PID 集合后重建 | [NM_CUSTOMDRAW / List-View 通知](https://learn.microsoft.com/en-us/windows/win32/controls/nm-customdraw-list-view) |
| 枚举进程 | `CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS)` + `Process32FirstW` / `Process32NextW`，先设置 `PROCESSENTRY32.dwSize` | [Taking a Snapshot and Viewing Processes](https://learn.microsoft.com/zh-cn/windows/win32/toolhelp/taking-a-snapshot-and-viewing-processes) |
| CPU 占用率 | `GetProcessTimes` 取 kernel+user（100ns 单位），与上次采样做差；多核下可超过 100% | [GetProcessTimes](https://learn.microsoft.com/zh-cn/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocesstimes) |
| 进程路径 | `QueryFullProcessImageNameW`，`lpdwSize` 输入为字符数；`PROCESS_QUERY_LIMITED_INFORMATION` 足够 | [QueryFullProcessImageNameW](https://learn.microsoft.com/zh-cn/windows/win32/api/winbase/nf-winbase-queryfullprocessimagenamew) |
| 内存占用 | `GetProcessMemoryInfo`，使用 `PROCESS_MEMORY_COUNTERS.WorkingSetSize` / `PagefileUsage` | [GetProcessMemoryInfo](https://learn.microsoft.com/zh-cn/windows/win32/api/psapi/nf-psapi-getprocessmemoryinfo) |
| 启动用户 | `OpenProcessToken` + `GetTokenInformation(TokenUser)` + `LookupAccountSidW` 两次调用取缓冲区大小 | [GetTokenInformation](https://learn.microsoft.com/en-us/windows/win32/api/securitybaseapi/nf-securitybaseapi-gettokeninformation)、[LookupAccountSidW](https://learn.microsoft.com/zh-cn/windows/win32/api/winbase/nf-winbase-lookupaccountsidw) |
| 完整性级别 | `TokenIntegrityLevel` 返回 `TOKEN_MANDATORY_LABEL`，从 `Label.Sid` 最后一个子权限读 RID | [TOKEN_MANDATORY_LABEL](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-token_mandatory_label) |
| 完整性 RID | Untrusted `0x0` / Low `0x1000` / Medium `0x2000` / Medium+ `0x2100` / High `0x3000` / System `0x4000` / Protected `0x5000` | [Well-known SIDs](https://learn.microsoft.com/en-us/windows/win32/secauthz/well-known-sids) |
| 提升状态 | `TokenElevation` → `TOKEN_ELEVATION`；`TokenElevationType` → Default=1 / Full=2 / Limited=3 | [TOKEN_ELEVATION_TYPE](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ne-winnt-token_elevation_type) |
| 查看其他账户进程 | 启用 `SeDebugPrivilege`：`OpenProcessToken` → `LookupPrivilegeValue` → `AdjustTokenPrivileges`，并检查 `ERROR_NOT_ALL_ASSIGNED` | [Enabling and Disabling Privileges in C++](https://learn.microsoft.com/en-us/windows/win32/secauthz/enabling-and-disabling-privileges-in-c--) |
| SYSTEM / TI 标记 | SYSTEM = `S-1-5-18`；TrustedInstaller = `S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464` | [Well-known SIDs](https://learn.microsoft.com/en-us/windows/win32/secauthz/well-known-sids)、[New ACLs Improve Security in Windows Vista](https://learn.microsoft.com/zh-hk/previous-versions/technet-magazine/cc138011(v=msdn.10)) |
| 打开所在目录 | `ShellExecuteW` 调用 `explorer.exe /select,"路径"` | [ShellExecuteW](https://learn.microsoft.com/zh-cn/windows/win32/api/shellapi/nf-shellapi-shellexecutew) |
| 属性对话框 Tab 页 | `WC_TABCONTROL` + `TCM_INSERTITEM` 插入标签，`TCN_SELCHANGE` 切换页面，`TCM_ADJUSTRECT` 计算显示区 | [About Tab Controls](https://learn.microsoft.com/en-us/windows/win32/controls/tab-controls) |
| 命令行 / 当前目录 / 环境 | `NtQueryInformationProcess(ProcessBasicInformation)` 取 PEB → `ReadProcessMemory` 读 `ProcessParameters` → `RTL_USER_PROCESS_PARAMETERS.CommandLine`；x64 偏移 `+0x70` / x86 `+0x40`，WOW64 用 `ProcessWow64Information` | [NtQueryInformationProcess](https://learn.microsoft.com/en-us/windows/win32/api/winternl/nf-winternl-ntqueryinformationprocess)、[RTL_USER_PROCESS_PARAMETERS](https://learn.microsoft.com/en-us/windows/win32/api/winternl/ns-winternl-rtl_user_process_parameters)、[IsWow64Process](https://learn.microsoft.com/en-us/windows/win32/api/wow64apiset/nf-wow64apiset-iswow64process) |
| 文件版本信息 | `GetFileVersionInfoSizeW` → `GetFileVersionInfoW` → `VerQueryValueW` 取 `VS_FIXEDFILEINFO` 与 `StringFileInfo` 的 FileDescription / CompanyName | [GetFileVersionInfoW](https://learn.microsoft.com/zh-cn/windows/win32/api/winver/nf-winver-getfileversioninfow)、[VerQueryValueW](https://learn.microsoft.com/zh-cn/windows/win32/api/winver/nf-winver-verqueryvaluew) |
| 进程图标 | `ExtractIconW(path, 0)` 提取第一个图标（返回 1 表示无图标，需销毁 HICON） | [ExtractIconW](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-extracticonw) |
| 启动时间 / CPU 时间 | `GetProcessTimes` 取 `ftCreationTime`，`FileTimeToLocalFileTime` + `FileTimeToSystemTime` 转本地时间 | [GetProcessTimes](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocesstimes) |
| 句柄数 | `GetProcessHandleCount`（`PROCESS_QUERY_INFORMATION` 权限） | [GetProcessHandleCount](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocesshandlecount) |
| 用户 SID | `GetTokenInformation(TokenUser)` → `ConvertSidToStringSidW` | [ConvertSidToStringSidW](https://learn.microsoft.com/en-us/windows/win32/api/sddl/nf-sddl-convertsidtostringsidw) |
| DEP / ASLR / CFG | `GetProcessMitigationPolicy` 配 `PROCESS_MITIGATION_DEP_POLICY` / `_ASLR_POLICY` / `_CONTROL_FLOW_GUARD_POLICY` | [GetProcessMitigationPolicy](https://learn.microsoft.com/zh-cn/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocessmitigationpolicy) |
| 系统 CPU 利用率 | `GetSystemTimes` 取 idle/kernel/user（100ns）；官方明确 **kernel 已包含 idle**，故 `busy = kernel+user-idle`，`利用率 = busy/(kernel+user)`，多核返回各核之和 | [GetSystemTimes](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getsystemtimes) |
| 系统内存占用 | `GlobalMemoryStatusEx` + `MEMORYSTATUSEX`，`dwLength` 先设为 sizeof，`dwMemoryLoad` 即百分比，Phys 字段单位字节 | [GlobalMemoryStatusEx](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-globalmemorystatusex) |
| GPU / 显存 / 网络 | PDH：`PdhOpenQueryW` → `PdhAddEnglishCounterW`（language-neutral 英文计数器名，中文系统免本地化）→ `PdhCollectQueryData` → `PdhGetFormattedCounterArrayW`（两次调用取大小 + 逐实例检查 CStatus） | [PdhAddEnglishCounterW](https://learn.microsoft.com/en-us/windows/win32/api/pdh/nf-pdh-pdhaddenglishcounterw)、[PdhGetFormattedCounterArrayW](https://learn.microsoft.com/en-us/windows/win32/api/pdh/nf-pdh-pdhgetformattedcounterarrayw) |
| GPU 计数器路径 | `\GPU Engine(*)\Utilization Percentage`、`\GPU Adapter Memory(*)\Dedicated Usage`；实例名由 OS/驱动定义（如 `pid_1234_engtype_3D_0`），按 `engtype_` 解析引擎类型分组 | [PDH 计数器消费步骤](https://learn.microsoft.com/en-us/windows/win32/perfctrs/using-the-pdh-functions-to-consume-counter-data)、[PDH 错误码](https://learn.microsoft.com/en-us/windows/win32/perfctrs/pdh-error-codes) |
| 网络速率计数器 | `\Network Interface(*)\Bytes Received/sec` 与 `Bytes Sent/sec`（本机 `Get-Counter -ListSet` 实测存在），值是每秒字节数 | [PDH 计数器消费步骤](https://learn.microsoft.com/en-us/windows/win32/perfctrs/using-the-pdh-functions-to-consume-counter-data) |
| 搜索框 | EDIT 控件 `EN_CHANGE` 经 `WM_COMMAND` 通知父窗口（LOWORD=控件 ID，HIWORD=EN_CHANGE，lParam=HWND）；占位提示用 `EM_SETCUEBANNER` | [EN_CHANGE](https://learn.microsoft.com/en-us/windows/win32/controls/en-change) |
| 占用条 | `PBS_SMOOTH` 进度条 + `PBM_SETRANGE(0,100)` / `PBM_SETPOS`，原生双缓冲 | [Progress Bar Controls](https://learn.microsoft.com/en-us/windows/win32/controls/progress-bar-control) |
| VS 工程结构 | `.vcxproj` XML 结构、`CharacterSet=Unicode`、`SubSystem=Windows` | [项目文件](https://learn.microsoft.com/zh-cn/cpp/build/reference/project-files?view=msvc-170) |

## 已知限制

- 结束进程使用 `TerminateProcess`，属于强制终止，不会给目标程序保存数据的机会。
- 命令行来自读取目标进程 PEB，属于未文档化内部 structures；微软可能在新版 Windows 改变布局。读取失败时属性页会显示占位符，不影响程序其它功能。
- GPU / 显存依赖 PDH 的 `GPU Engine` / `GPU Adapter Memory` 计数器。部分虚拟机、远程桌面会话、或 WDDM 遥测缺失的驱动上，这些计数器可能始终为 0 或不存在（微软社区有相关已知反馈），此时工具栏显示 `N/A` 或 0，属环境限制，非程序故障。
- 显存只显示"已用量"（PDH 不提供显存总量），进度条以 8GB 参考上限作视觉指示，不代表实际容量占比。
- 网络速率为所有网卡累加（含虚拟网卡，环回口通常为 0），未做按进程归属拆分。
- 无签名验证、无模块列表 / 网络 TCP-IP 连接 / Strings / 性能曲线图（这些是后续可扩展方向）。
- 受保护进程（PPL）即使有 SeDebugPrivilege 也无法打开完整句柄。
- 学习项目，请勿用于生产环境或作为唯一的系统管理工具。

## 协议

[MIT](LICENSE) — 宽松开源，允许商用、修改和分发，只需保留版权声明。
