# YeyeType

<!-- impeccable:product-schema 1 -->

## Platform

Windows 11 桌面应用。ARM64 和 x64 共用管理器，渲染后端与配置归属不同。

| 架构 | 配置与校样 | 目标应用的渲染 |
| --- | --- | --- |
| ARM64 | YeyeType 管理本地 MacType INI 方案 | 自带后端。GDI 使用 MacType 版 FreeType，DirectWrite 和 Direct2D 由 Windows 栅格化 |
| x64 | 连接后直接读写 MacType 原配置，未连接时仅本地预览 | 由官方 MacType 启停和应用方案，退出管理器后仍可运行 |

## Stack

C++/WinRT、WinUI 3、XAML、Windows App SDK 1.8。

## Users

熟悉 Windows 字体渲染的用户，以及希望沿用已有 INI 方案和进程规则的 MacType 用户。

## Product Purpose

对照同一段文字在 Windows 默认设置和当前方案下的字形，按字体调整参数，按进程指定例外。保留系统字体文件和 Windows 显示器校准。

## Operating Context

| 入口 | 任务 |
| --- | --- |
| Wizard | 选择已保存的方案，查看校样，启停 ARM64 渲染或打开 MacType 向导 |
| Tuner | 比较校样，编辑全局参数、单独字体和替换规则，保存或另存方案 |
| 进程管理器 | 按进程名或规则来源筛选，区分全局规则与方案规则 |
| 通用设置 | 管理启动、托盘、外观、语言和配置文件 |
| 通知区域 | 在主窗口隐藏时切换方案或执行平台命令 |

## Product Principles

- **校样可比。** 比较两种渲染时保持文本、字体、字号、样式、底色与滚动位置一致。
- **状态有据。** 配置已连接、进程符合规则、组件已加载、实际绘制字形分别判断。仅当同名活动进程的 FreeType 字形计数大于零时显示「正在使用 FreeType」。
- **编辑可撤销。** 参数先写入草稿。区分撤销本次编辑、恢复方案默认值和回滚上次保存。切换方案或退出前确认是否放弃未保存的修改。
- **后台保留工作现场。** 隐藏主窗口暂停校样刷新，释放缓存时保留草稿、撤销历史和校样输入。

## Accessibility & Inclusion

保留 WinUI 原生键盘导航、辅助功能名称、高对比度与系统动画偏好。布局按显示器 DPI 和可用空间调整。

默认简体中文，可切换繁體中文和 English。仅翻译界面文案。字体名、进程名、方案文件名、用户输入和 INI 键名保持原文。

[界面规范](DESIGN.md) · [方案迁移](README.md#从-mactype-迁移) · [桌面验证](DESKTOP-TEST.md)
