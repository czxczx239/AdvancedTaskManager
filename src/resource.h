#pragma once

// 菜单命令
#define IDM_FILE             40001
#define IDM_PROCESS          40002
#define IDM_VIEW             40003
#define IDM_HELP             40004
#define IDM_EXPORT           40005
#define IDM_TERMINATE        40006
#define IDM_OPEN_FOLDER      40007
#define IDM_REFRESH          40008
#define IDM_EXIT             40009
#define IDM_ABOUT            40010
#define IDM_TREE_MODE        40011
#define IDM_EXPAND_ALL       40012
#define IDM_COLLAPSE_ALL     40013
#define IDM_PROPERTIES       40014

// 控件
#define IDC_PROCESS_LIST     40020
#define IDC_STATUS_BAR       40021
#define IDC_SEARCH_EDIT      40022   // 顶部搜索框
#define IDC_CPU_PROGRESS     40023   // CPU 占用条
#define IDC_GPU_PROGRESS     40024   // GPU 占用条
#define IDC_MEM_PROGRESS     40025   // 内存占用条
#define IDC_VRAM_PROGRESS    40026   // 显存占用条
#define IDM_CLEAR_SEARCH     40027   // 清除搜索（快捷键/菜单）

// 顶部指标静态文本（自绘区域用，占位）
#define IDC_METRIC_PANEL     40030
