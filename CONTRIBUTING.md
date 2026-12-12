# 贡献指南

欢迎对 Advanced Task Manager 提出改进。这是一个学习项目，任何 Issue 和 Pull Request 都有价值。

## 环境准备

- Windows 10 / 11
- Visual Studio 2022 或更高版本，安装「使用 C++ 的桌面开发」工作负载
- Git

## 提交前的检查

1. 用 `Release | x64` 配置完整生成一次，确保无编译错误。
2. 以管理员身份运行，确认进程列表、结束进程、打开目录、导出日志都能工作。
3. 不要提交 `bin/`、`obj/`、`.vs/` 等生成物（已在 `.gitignore` 中排除）。
4. 不要提交导出的 `*.log` 日志文件。

## 代码风格

- C++17，Windows Unicode API（一律用 `W` 后缀函数和 `std::wstring`）
- 两个空格缩进，花括号另起一行
- 新增 Win32 API 调用时，请在 README 的「技术实现与资料来源」表格中补上官方文档链接，注明查证日期
- 不要凭记忆写 API 签名和权限要求，先查 Microsoft Learn

## Commit 信息

使用简短的祈使句，例如：

```text
Add module list view
Fix CPU percentage after PID reuse
Update README with API references
```

## 报告问题

提交 Issue 时请附上：

- Windows 版本和 VS 版本
- 重现步骤
- 实际现象与期望现象
- 如果是显示异常，请附截图

## 协议

提交即表示你同意你的贡献以 MIT 协议发布。
