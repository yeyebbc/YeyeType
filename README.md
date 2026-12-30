# YeyeType

> **免责声明**　本项目由 6.3 Astra + DeepSeek V4.1 Flash 构建，是 100% 的 AI Slop。使用风险请自行承担。

简体中文 · [English](README.en.md)

Windows 11 字体渲染工具与 MacType 方案编辑器。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/zh-tuner-dark.webp">
  <img src="docs/screenshots/zh-tuner-light.webp" alt="Tuner 中的 GDI 字重调整与 Windows 默认渲染对照" width="100%">
</picture>

| 架构 | 安装包 | 渲染后端 |
| --- | --- | --- |
| ARM64 | `YeyeType-0.5.5-arm64.msi` | 自带原生 ARM64 后端 |
| x64 | `YeyeType-0.5.5-x64-Setup.exe` | 复用已安装的 MacType，或安装随包的 [MacType 2025.6.9](https://github.com/snowie2000/mactype/releases/tag/v1.2025.6.9) |

## 从 MacType 迁移

**ARM64**　将原方案复制到 `%LOCALAPPDATA%\YeyeType\ini`，在 Wizard 中选用。全局配置为 `%LOCALAPPDATA%\YeyeType\MacType.ini`。`AlternativeFile` 仅支持 `ini\方案名.ini`。

**x64**　直接读写 MacType 原配置，保存前生成 `.bak`。支持 `AlternativeFile` 指向外部 INI。通过 MacType 向导应用更改。单独的 x64 MSI 和 ZIP 只含管理器。

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/zh-wizard-dark.webp">
  <img src="docs/screenshots/zh-wizard-light.webp" alt="Wizard 中的方案选择与中英文校样" width="49%">
</picture> <picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/zh-rules-dark.webp">
  <img src="docs/screenshots/zh-rules-light.webp" alt="进程管理器中的全局排除和当前方案规则" width="49%">
</picture>

## ARM64 渲染

| 路径 | 栅格化 | 可调参数 |
| --- | --- | --- |
| GDI | MacType 版 FreeType | 字重、斜度、微调、滤波、Gamma、字偶距、阴影 |
| DirectWrite / Direct2D | Windows | 渲染模式、抗锯齿、像素排列、网格拟合、字体匹配 |

`Default` 使用 RGB 子像素渲染。灰度抗锯齿可选 `Clean Light Greyscale` 和 `Clean Dark Greyscale`。

`YeyeHook.dll` 仅加载到符合规则的原生 ARM64 进程。`UnloadDll` 和 `ExcludeModule` 优先于允许名单。`ExcludeSub` 只跳过字体替换。升级后需重启已加载旧版组件的应用。

### DirectWrite 缺字回落

```ini
[DirectWrite]
FallbackCJK=Sarasa UI TC
```

[Default.ini](profiles/ini/Default.ini) 默认将缺失的汉字、CJK 标点和全角字符回落到更纱黑体 UI TC。目标字体未安装或缺字时沿用系统回落。清空 `FallbackCJK` 可禁用此项。

## 构建与验证

Windows 11 ARM64 · Visual Studio 2022 v143 · Windows SDK 10.0.26100.0 · CMake 3.24+ · PowerShell 7.2+

| 目标 | 构建与测试 | 打包 | 输出目录 |
| --- | --- | --- | --- |
| ARM64 | `./build.ps1 -TestVisual` | `./package.ps1 -Installer` | `build-ms/releases/` |
| x64 | `./build.ps1 -Arch x64 -TestVisual` | `./package.ps1 -Arch x64 -Installer` | `build-x64/releases/` |

[桌面测试](DESKTOP-TEST.md) · [Chrome 标签栏排查](DESKTOP-TEST.md#chrome-标签栏排查) · [第三方组件](THIRD_PARTY.md) · [GPL-3.0](LICENSE)
