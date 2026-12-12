#pragma once

#include "ProcessDetails.h"

#include <windows.h>

namespace atm {

// 以模态方式显示进程属性对话框。icon 可为 nullptr；调用方在返回后负责销毁 icon。
void ShowProperties(HWND owner, HINSTANCE instance,
                    const ProcessDetails& details, HICON icon);

} // namespace atm
