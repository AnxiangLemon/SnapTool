# SnapTool

[English](README.md) | **简体中文**

[![Release](https://img.shields.io/github/v/release/AnxiangLemon/SnapTool?color=0078D4)](https://github.com/AnxiangLemon/SnapTool/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/AnxiangLemon/SnapTool/total?color=brightgreen)](https://github.com/AnxiangLemon/SnapTool/releases)
[![Build](https://github.com/AnxiangLemon/SnapTool/actions/workflows/build.yml/badge.svg)](https://github.com/AnxiangLemon/SnapTool/actions/workflows/build.yml)
![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D4)
![License](https://img.shields.io/badge/license-MIT-green)

SnapTool 是一款开源的 Windows 截图工具，使用 C++17 和系统原生 API（Win32 / GDI+ / DWM）编写。**单文件约 0.4 MiB，无第三方 DLL 依赖**。
集智能窗口框选、滚动长截图、原生离线 OCR、常用标注与桌面贴图于一体，绿色免安装，下载即用。

## 快速下载

- **直接下载**：[SnapTool.exe（最新版）](https://github.com/AnxiangLemon/SnapTool/releases/latest/download/SnapTool.exe)
- **历史版本与更新日志**：[GitHub Releases](https://github.com/AnxiangLemon/SnapTool/releases)

> 下载后直接运行，无需安装。推荐在 Windows 10 / 11 x64 上使用，兼容 Windows 7 / Server。系统不支持原生 OCR 时会自动隐藏识别入口。

## 效果演示

| 智能框选与标注 | 滚动长截图 |
| :---: | :---: |
| ![框选与标注](assets/demo-capture.gif) | ![滚动长截图](assets/demo-scroll.gif) |

| 原生离线 OCR | 桌面贴图与鼠标穿透 |
| :---: | :---: |
| ![离线 OCR](assets/demo-ocr.gif) | ![桌面贴图](assets/demo-pin.gif) |

## 功能特性

- **精准框选与窗口探测**支持悬停识别可见窗口（基于 DWM），单击选中窗口，拖拽自由框选（按住 `Shift` 锁定正方形），可用 8 个手柄与方向键微调。
- **多屏工具栏**随选区所在屏幕调整缩放（Per-Monitor DPI V2）。下方空间不足时，工具栏与属性栏一起移到上方、侧面或选区内。窄屏自动换行，切屏时标注字号保持不变。
- **HDR 截图**在支持的 HDR 屏幕上使用色调映射，改善普通截图和滚动长截图的过曝问题，保留 SDR 区域的原有颜色。
- **滚动长截图（长图拼接）**：选区后点击长截图按钮或按 `L` 进入长图模式，**纯 C++ 零依赖拼接引擎**，支持**手动滚轮**与**一键自动滚动**（到达底部自动停止）、自动识别并剔除网页吸顶/吸底固定栏、侧边实时预览拼接进度，完成后可直接复制、保存或贴图。
- **原生离线 OCR 文字识别（Win10/11）**：选区后按 `O` 或点击工具栏 OCR 按钮（贴图右键菜单同样支持），调用系统内置 `Windows.Media.Ocr` 离线识别中英文并自动复制结果到剪贴板。采用全动态加载（`combase.dll`），在 Win7 / Windows Server 等不支持的系统上自动静默隐藏，**零报错、零额外依赖**。
- **复制图片同时支持右键粘贴为文件**：复制截图时同时写入 `CF_DIB` 位图与 `CF_HDROP` 文件路径（自动缓存在 `%TEMP%\SnapTool\` 并滚动保留最近 10 张），聊天/文档里直接粘贴图片，桌面/文件夹里右键即可直接「粘贴」为 `.png` 文件。
- **像素放大镜与取色器**：实时显示 11×11 像素放大格、坐标与色值，悬停态按 `Shift` 切换 `#RRGGBB` / `rgb(r, g, b)` 格式，按 `C` 键一键复制。
- **常用标注工具**：矩形、椭圆、箭头（绘制时按住 `Shift` 锁定正方形、正圆及 0°/45°/90° 方向）、画笔、半透明荧光笔、像素马赛克与高斯模糊（支持涂抹区域 / 矩形框选与效果实时切换）、自动递增序号、中文文字输入（支持系统 IME 与多行换行），支持绘制后二次拖动缩放、3 档粗细/强度/字号、8 种配色与撤销/重做。
- **桌面贴图（钉图）与鼠标穿透**：按 `T` 将截图（含标注或长图）置顶贴在桌面上，也支持从托盘菜单直接把**剪贴板里的图片或文字**贴到桌面；支持缩放（15%～500%）、`Ctrl + 滚轮` 调透明度、右键 OCR、快速保存以及**鼠标穿透**（托盘菜单一键取消）。
- **自定义全局热键与快速保存**：内置多组预设快捷键并支持**自定义快捷键录制**（如 `Ctrl + 1` 等不含 `Alt` 的组合，方便截取右键菜单）；自动记住上次保存目录，支持 `Ctrl + Shift + S` 免弹窗一键快速保存。

## 快捷键一览

| 场景 | 快捷键 | 说明 |
| --- | --- | --- |
| 全局 | `Ctrl + Alt + A`（可自定义） | 开始截图（托盘菜单支持切换预设或录制任意自定义组合键） |
| 悬停取色 | `C` / `Shift` | 复制光标处色值 / 切换 `HEX` 与 `RGB` 显示格式 |
| 拖拽框选 | 按住 `Shift` 拖拽 | 锁定 1:1 正方形选区 |
| 编辑选区 | `Enter` / `Ctrl + C` | 完成并复制（支持粘贴图片或直接粘贴为 `.png` 文件） |
| 未选标注工具 | 拖动已有标注 / 双击已有文字 | 移动标注 / 重新编辑文字 |
| 未选标注工具 | 拖动 / 双击选区内的空白处 | 移动选区 / 完成并复制 |
| 编辑选区 | `L` | 进入滚动长截图模式 |
| 编辑选区 | `O` | 原生离线 OCR 文字识别并复制（Win10/11） |
| 编辑选区 | `T` | 贴图到桌面（置顶悬浮窗） |
| 编辑选区 | `Ctrl + S` / `Ctrl + Shift + S` | 另存为（自动记住上次目录）/ 免弹窗快速保存到上次目录 |
| 编辑选区 | `Ctrl + Z` / `Ctrl + Y` 或 `Ctrl + Shift + Z` | 撤销 / 重做标注 |
| 编辑选区 | 绘制时按住 `Shift` | 锁定正方形 / 正圆 / 45° 对齐箭头 |
| 编辑选区 | 方向键 / `Shift + 方向键` | 1px / 10px 微调选区位置 |
| 编辑选区 | 右键 / `Esc` | 右键取消当前选区重选；未选区时右键或 `Esc` 退出 |
| 文字输入 | `Ctrl + Enter` | 确认提交文字 |
| 桌面贴图 | 滚轮 / `Ctrl + 滚轮` | 缩放大小（15%～500%）/ 调节透明度 |
| 桌面贴图 | `Ctrl + S` / `Ctrl + Shift + S` | 另存为图片 / 快速保存 |
| 桌面贴图 | 双击 / 中键 / `Esc` | 复制图片 / 关闭当前贴图 |

## 从源码编译

### 使用 MinGW-w64 构建（推荐）

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -RunSelfTest
powershell -ExecutionPolicy Bypass -File .\tests\run.ps1
```

`-RunSelfTest` 使用合成图，第二条命令单独编译并运行回归测试。两者都保留当前剪贴板。编译器支持时使用 `-Oz`，否则使用 `-Os`。文件大小随工具链略有变化。

**仅在专用测试环境中使用 `-RunDesktopSelfTest`**。此模式会截取真实桌面、创建贴图并覆盖剪贴板。

### 使用 CMake 构建（兼容 MinGW / MSVC）

```powershell
cmake -B build
cmake --build build --config Release
```

> 也可前往 [Releases](https://github.com/AnxiangLemon/SnapTool/releases) 或 [Actions](https://github.com/AnxiangLemon/SnapTool/actions) 页面获取自动构建的 `SnapTool.exe`。

## 目录结构

```text
├── src/
│   ├── common.h          # 虚拟桌面截屏、DWM 窗口枚举、剪贴板与图片保存
│   ├── hdr_capture.h     # HDR 屏幕采集与色调映射
│   ├── overlay_layout.h  # 多屏工具栏定位、换行与按钮区域
│   ├── ocr.h             # 动态加载 Windows 10/11 原生离线 OCR（兼容 Win7/Server）
│   ├── renderer.h        # GDI+ 标注渲染、像素马赛克、放大镜与矢量图标
│   ├── pin_window.h      # 桌面置顶贴图悬浮窗（缩放、透明、鼠标穿透、OCR）
│   ├── scroll_capture.h  # 纯 C++ 垂直长图拼接引擎、外侧边框、控制条与实时预览
│   ├── capture_overlay.h # 全屏双缓冲截图遮罩与交互状态机
│   └── main.cpp          # 程序入口、托盘菜单、自定义热键录制、配置与自测
├── tests/                # 独立回归测试与 run.ps1
├── .github/workflows/
│   └── build.yml         # GitHub Actions 自动编译与 Release 发布
├── build.ps1             # PowerShell 一键编译脚本
├── CMakeLists.txt        # CMake 构建配置
├── LICENSE               # MIT 开源协议
├── README.md             # 英文说明文档（默认）
└── README_CN.md          # 简体中文说明文档
```

## 开源协议

本项目基于 [MIT License](LICENSE) 开源。

## 作者

**AnxiangLemon**
