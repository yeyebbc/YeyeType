# YeyeType

Windows 11 字体渲染与 MacType 方案编辑器。界面采用 C++/WinRT 和 WinUI 3，支持简体中文、繁体中文和英语。

| 系统架构 | 安装包 | 渲染引擎 |
| --- | --- | --- |
| ARM64 | `YeyeType-0.5.5-arm64.msi` | YeyeType 自带 ARM64 后端 |
| x64 | `YeyeType-0.4.40-x64-Setup.exe` | [MacType 2025.6.9](https://github.com/snowie2000/mactype/releases/tag/v1.2025.6.9) |

## 安装与使用

### ARM64

双击 MSI 安装到当前用户目录，或解压 ZIP 后运行 `YeyeType.exe`。升级前从托盘选择「完全退出」。已经加载旧版渲染组件的应用需要重启。

1. 在 **Wizard** 选择配置文件。`Default` 使用 RGB 子像素渲染。想减少彩色边缘，可选 `Clean Light Greyscale` 或 `Clean Dark Greyscale`。
2. 在 **Tuner** 对照 Windows 和当前方案的校样。调整字重、微调、抗锯齿或阴影后，点击「保存」或「另存为」。
3. 在**进程管理器**查看应用命中的规则。右键单击进程可选择全局排除，或仅在当前方案中排除。

YeyeType 启动时默认启用渲染。加载器按进程规则将 `YeyeHook.dll` 载入符合条件的原生 ARM64 进程。受保护或禁止扩展的进程会被跳过。Windows 字体文件和显示器校准保持原样。

### x64

离线安装程序优先使用已有的 MacType。未安装时先启动随包的官方安装程序。若检测到残缺安装或遗留配置，安装程序会停止。单独的 x64 MSI 和 ZIP 只包含管理器。

Wizard 显示「配置已链接」或「直接读取」时，保存会写入 MacType 的原配置，需有原目录的写权限。未连接时只能本地预览。保存后点击「打开向导」在 MacType 中应用。退出 YeyeType 后，MacType 继续运行。

### 托盘菜单

左键单击图标打开主窗口。右键菜单中的「配置文件」列出可用方案，当前方案带有选中标记。ARM64 版可开关或重启渲染，x64 版可打开 MacType 向导或下载页。

关闭主窗口默认缩至托盘，校样停止刷新。隐藏 60 秒后释放校样位图、模糊缓存和进程列表，保留草稿与撤销历史。WinUI 3 菜单独立显示，文字由系统绘制。收起菜单后，闲置的菜单窗口最多保留 60 秒。

## 配置文件

| 路径 | 内容 |
| --- | --- |
| `%LOCALAPPDATA%\YeyeType\MacType.ini` | ARM64 全局设置、当前方案和全局进程规则 |
| `%LOCALAPPDATA%\YeyeType\ini` | ARM64 用户方案。首次启动补齐缺失文件，升级保留同名文件 |
| `%LOCALAPPDATA%\YeyeType.x64\MacType` | 指向 MacType 原配置的链接。无法创建链接时直接读取原路径 |
| `%LOCALAPPDATA%\YeyeType.x64\Preferences.ini` | x64 管理器界面偏好 |

保存前保留 `.bak` 备份。x64 版还支持 `AlternativeFile` 指向方案目录以外的自定义 INI。卸载管理器会保留用户方案。

### ARM64 渲染参数

| 绘制路径 | 生效的设置 |
| --- | --- |
| GDI | MacType 定制版 FreeType 负责栅格化，支持字重、斜度、滤波、Gamma、字偶距和文字阴影 |
| DirectWrite、Direct2D | Windows 负责栅格化，支持渲染模式、抗锯齿、像素排列、网格拟合和字体匹配 |

同一个应用可以混用多条路径。例如，资源管理器文件列表和新版右键菜单分别使用 GDI 和 XAML。`RenderingMode=6` 在 DirectWrite 中映射为自然对称，在 Direct2D 中保留轮廓。

### 中文字体回落

`FontSubstitutes` 按字体名替换。`FallbackCJK` 只在原字体缺字时生效。随包的 [Default.ini](profiles/ini/Default.ini) 使用以下设置。

```ini
[DirectWrite]
FallbackCJK=Sarasa UI TC
```

目标字体需自行安装。使用 Segoe UI 时，英文保留原字形，缺少的汉字、CJK 标点和全角字符优先使用更纱黑体 UI TC。日文中的汉字也适用。假名、韩文、常规表情符号及目标字体缺少的字符沿用系统回落。

其他方案需在各自的 `[DirectWrite]` 段中设置该键。清空或删除该键可关闭自定义回落。

### GDI 文字阴影

```ini
[General]
Shadow=1,1,60,FFFFFF,35,000000
```

前三项为水平偏移、垂直偏移和浓度。偏移单位为设备像素，负值向左或向上。第四项为主色，省略时使用黑色。第五、六项为副色浓度和副色。INI 颜色按 Windows `COLORREF` 的 `BBGGRR` 顺序写入，界面使用 RGB。

### 进程与字体规则

| 规则 | 作用 |
| --- | --- |
| `UnloadDll`、`ExcludeModule` | 排除进程，优先于允许名单 |
| `AllowOnly`、`IncludeModule` | 开启允许名单后，仅匹配的进程可以启用渲染 |
| `ExcludeSub` | 跳过字体替换 |
| `Individual` | 按字体依次指定微调、抗锯齿、常规字重、粗体字重、斜度和字偶距，空位继承全局值 |
| `General@程序名`、`Individual@程序名`、`FontSubstitutes@程序名` | 仅对指定程序覆盖相应配置 |

默认全局排除 49 项，Default 方案排除 24 项，去重后共 68 项。

### Chrome 标签栏排查

Chrome 的启动进程、窗口进程和网页渲染进程可能不同。标签栏字体取决于窗口进程。进程隔离可能限制访问，已排版的标题也可能保留缓存字形。

在 ARM64 安装目录运行只读检查，按窗口 PID 对照结果。

```powershell
Get-Process -Name chrome | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object Id, MainWindowTitle
./YeyeLoader.exe --once --verbose --list --dry-run
./YeyeLoader.exe --status
```

`native`、`restricted`、`loaded` 分别表示架构匹配、访问受限和组件已加载。`--status` 只列出能读取共享状态的进程。`glyphs` 统计 GDI 的 FreeType 字形，`dwRuns` 统计 DirectWrite 字形分析调用。两者都不记录实际回落字体。

## 构建与验证

构建环境为 Windows 11 ARM64、PowerShell 7.2+、CMake 3.24+、Visual Studio 2022 v143 C++ 工具链和 Windows SDK 10.0.26100.0。交叉编译 x64 时还需安装 x64 工具链。

| 目标 | 构建与测试 | 打包 | 输出目录 |
| --- | --- | --- | --- |
| ARM64 | `./build.ps1 -TestVisual` | `./package.ps1 -Installer` | `build-ms/releases/<版本>/` |
| x64 | `./build.ps1 -Arch x64 -TestVisual` | `./package.ps1 -Arch x64 -Installer` | `build-x64/releases/<版本>/` |

构建脚本运行 CTest。`-TestVisual` 追加 WinUI 自检和渲染测试。打包脚本读取 `YeyeType.exe` 的产品版本，生成 MSI、ZIP 和 SHA-256 校验文件。x64 另生成离线 Setup。

[桌面测试](DESKTOP-TEST.md) · [界面规范](DESIGN.md) · [第三方组件](THIRD_PARTY.md) · [GPL-3.0](LICENSE)
