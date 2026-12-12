#pragma once

// QueryFullProcessImageNameW 需要 Vista (0x0600)；
// GetProcessMitigationPolicy (DEP/ASLR/CFG) 最低 Windows 8 (0x0602)。
// 来源：Microsoft Learn - QueryFullProcessImageNameW / GetProcessMitigationPolicy。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// 避免 windows.h 的 min/max 宏与 std::min/std::max 冲突。
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
// netioapi.h（GetIfTable2/MIB_IF_TABLE2）受 NTDDI_VERSION >= NTDDI_VISTA 门槛控制，
// 必须显式定义，否则 iphlpapi.h 不会间接包含 netioapi.h。
#ifndef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN8
#endif
