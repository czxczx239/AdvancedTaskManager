#include "PropertiesDialog.h"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>   // GET_X_LPARAM / GET_Y_LPARAM

#include <algorithm>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace atm {
namespace {

const wchar_t kPropClass[] = L"ATMPropertiesWindowClass";
const wchar_t kPageClass[] = L"ATMPropertiesPageClass";

const wchar_t* kTabNames[] = { L"常规", L"统计", L"安全", L"环境", L"线程" };
constexpr int kTabCount = 5;

// 模态对话框单实例，状态用文件内静态结构保存。
struct FieldRow {
    std::wstring label;
    std::wstring value;
    bool fullWidth = false; // 值单独占一行（长文本）
    bool action = false;    // 右侧画「打开」按钮
};

struct State {
    HWND dialog = nullptr;
    HWND tab = nullptr;
    HWND pages[kTabCount] = {};
    HWND openButton = nullptr;
    HWND closeButton = nullptr;
    int activeTab = 0;
    int scroll[kTabCount] = {};
    HFONT font = nullptr;
    HFONT boldFont = nullptr;
    HFONT titleFont = nullptr;
    const ProcessDetails* details = nullptr;
    HICON icon = nullptr;
};
State g_state;

int PageIndex(HWND page) {
    for (int i = 0; i < kTabCount; ++i) {
        if (g_state.pages[i] == page) return i;
    }
    return -1;
}

std::wstring ToWString(ULONGLONG value) {
    wchar_t buffer[32];
    std::swprintf(buffer, 32, L"%llu", value);
    return buffer;
}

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

std::wstring FormatClock(ULONGLONG ticks100ns) {
    const ULONGLONG total = ticks100ns / 10000000ULL;
    wchar_t buffer[64];
    std::swprintf(buffer, 64, L"%llu 分 %llu 秒", total / 60, total % 60);
    return buffer;
}

std::vector<FieldRow> BuildRows(int page) {
    std::vector<FieldRow> rows;
    const ProcessDetails& d = *g_state.details;

    switch (page) {
        case 0: // 常规
            rows.push_back({ L"进程标识 (PID):", std::to_wstring(d.pid) });
            rows.push_back({ L"父进程:", d.parentName + L" (" + std::to_wstring(d.ppid) + L")" });
            rows.push_back({ L"描述:", d.description, true, false });
            rows.push_back({ L"版本:", d.fileVersion });
            if (!d.productVersion.empty() && d.productVersion != d.fileVersion) {
                rows.push_back({ L"产品版本:", d.productVersion });
            }
            if (!d.company.empty()) rows.push_back({ L"公司:", d.company });
            {
                FieldRow pathRow;
                pathRow.label = L"路径:";
                pathRow.value = d.path.empty() ? L"<不可用>" : d.path;
                pathRow.fullWidth = false;
                pathRow.action = true;
                rows.push_back(pathRow);
            }
            rows.push_back({ L"命令行:", d.commandLine.empty() ? L"<不可用>" : d.commandLine, true, false });
            rows.push_back({ L"当前目录:", d.currentDirectory });
            rows.push_back({ L"启动用户:", d.user.empty() ? L"<不可用>" : d.user });
            rows.push_back({ L"启动时间:", d.startTime });
            rows.push_back({ L"映像位数:", d.bitness.empty() ? L"<未知>" : d.bitness });
            break;

        case 1: // 统计
            rows.push_back({ L"CPU 占用:", std::to_wstring(static_cast<int>(d.cpuPercent * 100)) + L"." +
                                       std::to_wstring(static_cast<int>(d.cpuPercent * 100) % 100) + L" %" });
            rows.push_back({ L"工作集 (内存):", FormatBytes(d.workingSet) });
            rows.push_back({ L"私有字节:", FormatBytes(d.privateBytes) });
            rows.push_back({ L"句柄数:", ToWString(d.handleCount) });
            rows.push_back({ L"线程数:", ToWString(d.threadCount) });
            rows.push_back({ L"内核时间:", FormatClock(d.kernelTime100ns) });
            rows.push_back({ L"用户时间:", FormatClock(d.userTime100ns) });
            break;

        case 2: // 安全
            rows.push_back({ L"会话 ID:", std::to_wstring(d.sessionId) });
            rows.push_back({ L"完整性级别:", d.integrity });
            rows.push_back({ L"令牌标记:", d.tokenTag.empty() ? L"<未知>" : d.tokenTag });
            rows.push_back({ L"提升类型:", d.elevationType });
            rows.push_back({ L"运行用户:", d.user.empty() ? L"<不可用>" : d.user });
            rows.push_back({ L"用户 SID:", d.userSid.empty() ? L"<不可用>" : d.userSid, true, false });
            rows.push_back({ L"DEP (数据执行保护):", d.dep });
            rows.push_back({ L"ASLR (地址随机化):", d.aslr });
            rows.push_back({ L"CFG (控制流保护):", d.cfg });
            break;

        case 3: // 环境
            if (d.environment.empty()) {
                rows.push_back({ L"环境变量:", L"<权限不足或不可用>", true, false });
            } else {
                for (const std::wstring& item : d.environment) {
                    const size_t eq = item.find(L'=');
                    if (eq == std::wstring::npos) {
                        rows.push_back({ L"", item, true, false });
                    } else {
                        rows.push_back({ item.substr(0, eq) + L"=", item.substr(eq + 1), false, false });
                    }
                }
            }
            break;

        case 4: // 线程
            if (d.threadIds.empty()) {
                rows.push_back({ L"线程:", L"<权限不足或不可用>", true, false });
            } else {
                for (size_t i = 0; i < d.threadIds.size(); ++i) {
                    rows.push_back({ std::to_wstring(i + 1) + L".",
                                     L"线程 ID: " + std::to_wstring(d.threadIds[i]) });
                }
            }
            break;
        default: break;
    }
    return rows;
}

void UpdateScrollbar(HWND page, int pageIndex) {
    const int rowCount = static_cast<int>(BuildRows(pageIndex).size());
    RECT rect{};
    GetClientRect(page, &rect);
    const int rowHeight = 26;
    const int visible = std::max(1, static_cast<int>(rect.bottom - rect.top) / rowHeight);
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE;
    si.nMin = 0;
    si.nMax = std::max(0, rowCount * rowHeight - 1);
    si.nPage = visible * rowHeight;
    if (g_state.scroll[pageIndex] > si.nMax) g_state.scroll[pageIndex] = 0;
    si.nPos = g_state.scroll[pageIndex];
    SetScrollInfo(page, SB_VERT, &si, TRUE);
}

// 画一个 label/value 行，value 带凹陷边框（仿只读编辑框）。
void DrawRow(HDC hdc, const RECT& client, int& y, const FieldRow& row) {
    constexpr int kLabelWidth = 130;
    constexpr int kRowHeight = 22;
    const int left = 10;
    const int right = client.right - 10;

    if (row.fullWidth) {
        // label 单独一行
        RECT labelRect{ left, y, right, y + 18 };
        SetTextColor(hdc, RGB(90, 90, 90));
        DrawTextW(hdc, row.label.c_str(), -1, &labelRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        y += 18;
        RECT valueRect{ left, y, right - (row.action ? 66 : 0), y + kRowHeight };
        DrawEdge(hdc, &valueRect, BDR_SUNKENOUTER, BF_RECT);
        RECT textRect{ valueRect.left + 4, valueRect.top + 1,
                       valueRect.right - 4, valueRect.bottom - 1 };
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawTextW(hdc, row.value.c_str(), -1, &textRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (row.action) {
            RECT buttonRect{ right - 60, y, right, y + kRowHeight };
            DrawEdge(hdc, &buttonRect, BDR_RAISEDOUTER, BF_RECT | BF_MIDDLE);
            SetTextColor(hdc, RGB(0, 0, 128));
            DrawTextW(hdc, L"打开", -1, &buttonRect,
                      DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        }
        y += kRowHeight + 6;
    } else {
        RECT labelRect{ left, y, left + kLabelWidth, y + kRowHeight };
        SetTextColor(hdc, RGB(90, 90, 90));
        DrawTextW(hdc, row.label.c_str(), -1, &labelRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        RECT valueRect{ left + kLabelWidth, y,
                        right - (row.action ? 66 : 0), y + kRowHeight };
        DrawEdge(hdc, &valueRect, BDR_SUNKENOUTER, BF_RECT);
        RECT textRect{ valueRect.left + 4, valueRect.top + 1,
                       valueRect.right - 4, valueRect.bottom - 1 };
        SetTextColor(hdc, RGB(0, 0, 0));
        DrawTextW(hdc, row.value.c_str(), -1, &textRect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (row.action) {
            RECT buttonRect{ right - 60, y, right, y + kRowHeight };
            DrawEdge(hdc, &buttonRect, BDR_RAISEDOUTER, BF_RECT | BF_MIDDLE);
            SetTextColor(hdc, RGB(0, 0, 128));
            DrawTextW(hdc, L"打开", -1, &buttonRect,
                      DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        }
        y += kRowHeight + 4;
    }
}

LRESULT CALLBACK PageProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    const int pageIndex = PageIndex(hwnd);

    switch (message) {
        case WM_ERASEBKGND:
            return 1; // 在 WM_PAINT 里统一填背景，避免闪烁

        case WM_PAINT: {
            if (pageIndex < 0) break;
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect(hdc, &client, reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1));

            SelectObject(hdc, g_state.font);
            SetBkMode(hdc, TRANSPARENT);
            std::vector<FieldRow> rows = BuildRows(pageIndex);
            int y = 10 - g_state.scroll[pageIndex];
            for (const FieldRow& row : rows) {
                if (y > client.bottom) break;
                const int rowHeight = row.fullWidth ? 46 : 26;
                if (y + rowHeight >= 0) DrawRow(hdc, client, y, row);
                else y += rowHeight;
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_VSCROLL: {
            if (pageIndex < 0) break;
            const int old = g_state.scroll[pageIndex];
            switch (LOWORD(wParam)) {
                case SB_LINEUP:   g_state.scroll[pageIndex] -= 26; break;
                case SB_LINEDOWN: g_state.scroll[pageIndex] += 26; break;
                case SB_PAGEUP:   g_state.scroll[pageIndex] -= 130; break;
                case SB_PAGEDOWN: g_state.scroll[pageIndex] += 130; break;
                case SB_TOP:      g_state.scroll[pageIndex] = 0; break;
                default: break;
            }
            g_state.scroll[pageIndex] = std::max(0, g_state.scroll[pageIndex]);
            if (g_state.scroll[pageIndex] != old) {
                UpdateScrollbar(hwnd, pageIndex);
                InvalidateRect(hwnd, nullptr, TRUE);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (pageIndex < 0) break;
            // 命中「打开」按钮：打开进程文件所在目录并选中文件。
            if (g_state.details->path.empty()) break;
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);
            RECT client{};
            GetClientRect(hwnd, &client);
            std::vector<FieldRow> rows = BuildRows(pageIndex);
            int rowY = 10 - g_state.scroll[pageIndex];
            for (const FieldRow& row : rows) {
                const int rowHeight = row.fullWidth ? 46 : 26;
                if (row.action && y >= rowY && y < rowY + rowHeight &&
                    x >= client.right - 70 && x <= client.right - 10) {
                    const std::wstring params = L"/select,\"" + g_state.details->path + L"\"";
                    ShellExecuteW(g_state.dialog, L"open", L"explorer.exe",
                                  params.c_str(), nullptr, SW_SHOWNORMAL);
                    break;
                }
                rowY += rowHeight;
            }
            return 0;
        }

        default: break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK PropertiesProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE: {
            g_state.dialog = hwnd;
            g_state.font = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
            g_state.boldFont = CreateFontW(-12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
            g_state.titleFont = CreateFontW(-18, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

            g_state.tab = CreateWindowExW(0, WC_TABCONTROLW, nullptr,
                WS_CHILD | WS_VISIBLE | TCS_MULTILINE, 0, 0, 0, 0,
                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(g_state.tab, WM_SETFONT, reinterpret_cast<WPARAM>(g_state.font), TRUE);
            for (int i = 0; i < kTabCount; ++i) {
                TCITEMW item{};
                item.mask = TCIF_TEXT;
                item.pszText = const_cast<wchar_t*>(kTabNames[i]);
                TabCtrl_InsertItem(g_state.tab, i, &item);
            }

            for (int i = 0; i < kTabCount; ++i) {
                g_state.pages[i] = CreateWindowExW(0, kPageClass, nullptr,
                    WS_CHILD | WS_VSCROLL | (i == 0 ? WS_VISIBLE : 0),
                    0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
            }

            g_state.openButton = CreateWindowExW(0, L"BUTTON", L"打开所在目录",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 120, 28,
                hwnd, reinterpret_cast<HMENU>(2), GetModuleHandleW(nullptr), nullptr);
            g_state.closeButton = CreateWindowExW(0, L"BUTTON", L"关闭",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, 90, 28,
                hwnd, reinterpret_cast<HMENU>(1), GetModuleHandleW(nullptr), nullptr);
            SendMessageW(g_state.openButton, WM_SETFONT, reinterpret_cast<WPARAM>(g_state.font), TRUE);
            SendMessageW(g_state.closeButton, WM_SETFONT, reinterpret_cast<WPARAM>(g_state.font), TRUE);
            return 0;
        }

        case WM_SIZE: {
            const int width = LOWORD(lParam);
            const int height = HIWORD(lParam);
            constexpr int kHeaderHeight = 74;
            constexpr int kFooterHeight = 44;
            SetWindowPos(g_state.tab, nullptr, 0, kHeaderHeight,
                         width, height - kHeaderHeight - kFooterHeight, SWP_NOZORDER);
            SetWindowPos(g_state.closeButton, nullptr, width - 104, height - 36,
                         90, 28, SWP_NOZORDER);
            SetWindowPos(g_state.openButton, nullptr, width - 232, height - 36,
                         120, 28, SWP_NOZORDER);

            RECT display{};
            GetClientRect(g_state.tab, &display);
            TabCtrl_AdjustRect(g_state.tab, FALSE, &display);
            MapWindowPoints(g_state.tab, hwnd, reinterpret_cast<POINT*>(&display), 2);
            const int pageWidth = std::max(1, static_cast<int>(display.right - display.left));
            const int pageHeight = std::max(1, static_cast<int>(display.bottom - display.top));
            for (int i = 0; i < kTabCount; ++i) {
                SetWindowPos(g_state.pages[i], nullptr,
                             display.left, display.top, pageWidth, pageHeight, SWP_NOZORDER);
                UpdateScrollbar(g_state.pages[i], i);
                InvalidateRect(g_state.pages[i], nullptr, TRUE);
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect(hdc, &client, reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1));

            // 分隔线
            HBRUSH lineBrush = CreateSolidBrush(RGB(200, 200, 200));
            RECT line{ 0, 70, client.right, 71 };
            FillRect(hdc, &line, lineBrush);
            DeleteObject(lineBrush);

            if (g_state.icon) {
                DrawIconEx(hdc, 12, 18, g_state.icon, 32, 32, 0, nullptr, DI_NORMAL);
            } else {
                HICON fallback = LoadIconW(nullptr, IDI_APPLICATION);
                DrawIconEx(hdc, 12, 18, fallback, 32, 32, 0, nullptr, DI_NORMAL);
            }
            std::wstring title = g_state.details->name + L":" + std::to_wstring(g_state.details->pid) + L" 属性";
            RECT titleRect{ 54, 12, client.right - 12, 42 };
            SelectObject(hdc, g_state.titleFont);
            SetTextColor(hdc, RGB(0, 0, 0));
            DrawTextW(hdc, title.c_str(), -1, &titleRect,
                      DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
            RECT subRect{ 54, 42, client.right - 12, 66 };
            SelectObject(hdc, g_state.font);
            SetTextColor(hdc, RGB(90, 90, 90));
            std::wstring sub = g_state.details->path.empty() ? L"" : g_state.details->path;
            DrawTextW(hdc, sub.c_str(), -1, &subRect,
                      DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_NOTIFY: {
            NMHDR* header = reinterpret_cast<NMHDR*>(lParam);
            if (header && header->code == TCN_SELCHANGE && header->hwndFrom == g_state.tab) {
                g_state.activeTab = TabCtrl_GetCurSel(g_state.tab);
                for (int i = 0; i < kTabCount; ++i) {
                    ShowWindow(g_state.pages[i], i == g_state.activeTab ? SW_SHOW : SW_HIDE);
                }
                UpdateScrollbar(g_state.pages[g_state.activeTab], g_state.activeTab);
                InvalidateRect(g_state.pages[g_state.activeTab], nullptr, TRUE);
            }
            return 0;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id == 1 || id == 2) { // 关闭 / 打开所在目录
                if (id == 2 && !g_state.details->path.empty()) {
                    const std::wstring params = L"/select,\"" + g_state.details->path + L"\"";
                    ShellExecuteW(hwnd, L"open", L"explorer.exe",
                                  params.c_str(), nullptr, SW_SHOWNORMAL);
                } else if (id == 1) {
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            if (g_state.font) DeleteObject(g_state.font);
            if (g_state.boldFont) DeleteObject(g_state.boldFont);
            if (g_state.titleFont) DeleteObject(g_state.titleFont);
            g_state.dialog = nullptr;
            return 0;

        default: break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool EnsureClassesRegistered(HINSTANCE instance) {
    static bool registered = false;
    if (registered) return true;

    WNDCLASSEXW prop{};
    prop.cbSize = sizeof(prop);
    prop.lpfnWndProc = PropertiesProc;
    prop.hInstance = instance;
    prop.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    prop.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    prop.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    prop.lpszClassName = kPropClass;
    if (!RegisterClassExW(&prop)) return false;

    WNDCLASSEXW page{};
    page.cbSize = sizeof(page);
    page.lpfnWndProc = PageProc;
    page.hInstance = instance;
    page.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    page.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    page.lpszClassName = kPageClass;
    if (!RegisterClassExW(&page)) return false;

    registered = true;
    return true;
}

} // namespace

void ShowProperties(HWND owner, HINSTANCE instance,
                    const ProcessDetails& details, HICON icon) {
    if (!EnsureClassesRegistered(instance)) return;

    g_state = State{};
    g_state.details = &details;
    g_state.icon = icon;

    const std::wstring title = details.name + L":" + std::to_wstring(details.pid) + L" 属性";
    HWND dialog = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kPropClass, title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 760, 560,
        owner, nullptr, instance, nullptr);
    if (!dialog) return;

    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    const int x = ownerRect.left + (ownerRect.right - ownerRect.left - 760) / 2;
    const int y = ownerRect.top + (ownerRect.top + (ownerRect.bottom - ownerRect.top) - 560) / 3;
    SetWindowPos(dialog, nullptr, std::max(0, x), std::max(0, y), 760, 560, SWP_NOZORDER);

    EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);

    MSG message{};
    while (IsWindow(dialog) && GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
            DestroyWindow(dialog);
            break;
        }
        if (!IsDialogMessageW(dialog, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
}

} // namespace atm
