# YeyeType

**2026-12-30 发布记录** · Windows 11 ARM64 **0.5.2** · Windows 11 x64 **0.4.40**。ARM64 自带渲染后端，x64 管理官方 MacType。版本核对和桌面实测见源码目录的 `DESKTOP-TEST.md`。

## Windows 11 x64

1. 运行 x64-Setup.exe 离线安装包。它会检查常见目录和卸载记录，找到 MacType x64 时仅安装前端。未安装时先运行内附的[官方 MacType 2025.6.9 安装程序](https://github.com/snowie2000/mactype/releases/tag/v1.2025.6.9)，完成后接着安装 YeyeType。若仅发现旧配置或残缺的安装，安装器会停止以保护配置。单独的 MSI 和 ZIP 只包含前端。
2. 打开 Wizard。显示“配置已链接”或“直接读取”时，编辑的是原版配置。未连接时使用本地预览。
3. 在 Tuner 保存方案后，通过“打开向导”在 MacType 中应用。加载方式、启停、服务及第三方应用渲染由原版管理。退出前端不会停止 MacType。进程列表显示配置规则，不能确认实际渲染。

%LOCALAPPDATA%\YeyeType.x64\MacType 下的 MacType.ini 和 ini 分别指向原版同名文件和目录，包括子目录内的自定义方案。如果 AlternativeFile 指向目录外的本地自定义 INI，Custom 下还会单独链接该文件。连接时不移动或覆盖原文件，不能创建链接时直接读取原路径。更改方案或规则需要原目录写权限，修改前保留 .bak。界面偏好保存在前端的 Preferences.ini。卸载前端保留用户文件，MacType 可单独卸载。

在项目根目录运行 PowerShell 7 的 `./build.ps1 -Arch x64 -TestVisual` 和 `./package.ps1 -Arch x64 -Installer` 生成对应安装包。产物按版本写入 `build-x64/releases/<版本>/`。以下为 ARM64 版说明。

## Windows 11 ARM64

Windows 11 原生 ARM64 的字体渲染核心、WinUI 3 方案编辑器和托盘程序，使用 MacType 定制版 FreeType。项目不安装字体，不修改 Windows 字体校准。YeyeLoader 按原版分层名单把 YeyeHook.dll 注入第三方 ARM64 进程，用 FreeType 接管 GDI 文本绘制；DirectWrite 与 Direct2D 按 MacType 原版方式调整渲染参数、抗锯齿与网格拟合对齐，字形仍由 Windows 原生栅格化。

### 快速使用

1. 双击 `YeyeType-<版本>-arm64.msi`，或解压同版本 ZIP 后运行 `YeyeType.exe`。从 0.5.1 起，完整交互安装或修复完成后会启动管理器，静默安装和卸载不启动。首次运行将缺少的方案复制到 `%LOCALAPPDATA%\YeyeType\ini`，保留已有同名方案。
2. 在 Wizard 选择方案。Default 使用原版 RGB 参数。Clean Light Greyscale 和 Clean Dark Greyscale 可减少彩边。FT Opt 和 CRT 自带单色阴影。
3. 在 Tuner 编辑草稿并保存。GDI 参数控制 FreeType 的字重、斜度、抗锯齿、微调、滤波、Gamma、对比度、字偶距与阴影。字体替换支持多条映射，关闭整组会保留规则，编辑和移除可通过页面撤销。
4. 启动时默认启用渲染，具体进程受分层名单约束。窗口默认关闭到托盘。连续隐藏 60 秒后释放校样、模糊缓存和进程列表，保留草稿及撤销历史。关闭渲染开关或完全退出可停止渲染。

### DirectWrite 中文回落

例如，想让 Segoe UI 继续显示英文，缺少的汉字改用更纱黑体 UI TC，先确认系统中已安装 `Sarasa UI TC`，再检查 **Wizard 当前选中的方案**。在该 INI 已有的段中设置以下键。

```ini
[DirectWrite]
FallbackCJK=Sarasa UI TC
```

0.5.2 随包方案中只有 `profiles/ini/Default.ini` 预设此值。升级保留旧文件，选择 FT Opt 等其他方案时也要单独检查。清空或省略该键即可关闭。此项独立于 Tuner 中按字体名替换的 `FontSubstitutes`。应用内的设置变更可随方案重载生效，已缓存的字形需由宿主重新排版。更新 DLL 后须重启目标程序。

| 文本 | 选择规则 |
|---|---|
| 原字体已有的字符 | 沿用原生匹配 |
| 原字体缺少的汉字、指定区间内的 CJK 标点和全角字符 | 目标字体有该字时优先选用它 |
| 目标字体不存在或缺字，假名、韩文及常规表情字符 | 使用系统回落 |

按码点判定。日文中的汉字也在范围内，例如「日本語」。应用显式指定字体、自带字体或缓存布局时，实际效果取决于是否调用了系统回落接口。YeyeType 不随包安装更纱黑体。

### Chrome 标签栏排查

**先确认实际拥有窗口的进程。** Chrome 的启动进程与窗口进程可能不同。仅看到一个 `chrome.exe` 显示 `active=1` 不能证明标签栏已改变。网页正文由独立的 renderer 绘制。

0.5.2 发布时，Chrome Dev 162 ARM64 的独立测试配置成功显示 Sarasa，默认配置的窗口进程受隔离保护。用户随后反馈，在进程隔离未启用的环境下，默认配置的 Chrome 界面也已实现字体替换。请保留浏览器安全设置。

在 ARM64 安装或解压目录用 PowerShell 只读检查，按 PID 对照结果。

```powershell
Get-Process -Name chrome | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object Id, MainWindowTitle
./YeyeLoader.exe --once --verbose --list --dry-run
./YeyeLoader.exe --status
```

- `native`、`restricted`、`loaded` 描述架构、访问限制和加载状态。`restricted=1` 不能单独判定是哪一种保护机制。
- `--status` 只列出已加载且可读取共享状态的进程。`active`、`dwrite` 和方案名帮助核对渲染路径，`glyphs` 只计 GDI 的 FreeType 字形。状态里没有具体的回落字体名。
- 用混合标题 `Hello 中文测试 日本語 한국어` 分别检查新标签与重新排版后的标题。可注入的 Chromium 浏览器主进程通常在首个窗口创建时即被接入；受保护进程或极端时序下首次绘制可能沿用系统字体，已缓存的文字可能保留原字形。网页正文单独验证。

### 文字阴影

在 Tuner 的字形区域勾选“启用阴影”。水平和垂直偏移用设备像素表示，负值向左或向上。点击颜色按钮使用原生颜色选择器。双色模式分别设置主色、副色和浓度。切换“深色背景”可在相同背景上比较 Windows 和当前方案。

MacType INI 支持三项、四项和六项 Shadow。前三项为水平偏移、垂直偏移和浓度。第四项为十六进制 COLORREF，按 BBGGRR 排列。第五、六项为副色浓度和颜色。只有三项时使用黑色。双色模式按文字相对亮度选择反差更大的颜色，过渡区降低阴影强度。浓度为零时关闭。

```ini
[General]
Shadow=1,1,60,FFFFFF,35,000000
```

### 方案和进程规则

原版 MacType.ini 全局排除 49 项。Default.ini 排除 24 项，其中 5 项重合，默认共 68 项。UnloadDll 和 ExcludeModule 禁止渲染，ExcludeSub 只跳过字体替换。启用允许名单后还需匹配 IncludeModule。受保护或禁止扩展的进程不启用。进程管理器可以搜索进程名、规则来源与 INI 段名。

Individual 使用 HintingMode、AntiAliasMode、NormalWeight、BoldWeight、ItalicSlant、EnableKerning 六个逗号分隔值，空位继承全局。支持 Exclude 和 Include 字体列表、General@程序名、Individual@程序名 与 FontSubstitutes@程序名。方案切换、另存、撤销和上一版本恢复从主窗口操作。

### 第三方进程渲染

YeyeType 启动时在同目录拉起 `YeyeLoader.exe --loop`。加载器按 `MacType.ini` 的 `[YeyeType]` 开关、加载模式与 `Policy` 的分层名单筛选进程，只处理原生 ARM64、非保护、允许扩展点的进程。`UnloadDll`、`ExcludeModule` 和允许名单的语义与原版一致。

加载器不再轮询 PID。它用系统窗口创建通知（`SetWinEventHook`）被动唤醒：Chromium 主程序创建首个窗口时，按同一套分层名单检查并注入仍在内存中的 `YeyeHook.dll`，不导入 `EnumProcesses`；带 `--type=` 的 renderer/GPU/utility/crashpad 辅助进程只参加常规扫描。监听线程平时阻塞等待通知，不消耗 CPU。常规扫描保持不变，每轮结束后等待 700 ms，负责已有进程、名单变更和未触发窗口通知的场景，实际间隔还包括扫描耗时；刷新和停止信号可提前结束等待。首次绘制是否已用上替换字体取决于注入与浏览器首次排版的时序，不保证每次都在首帧前完成。

DLL 不修改任何程序文件：它按原版 hooklist 写入 16 字节 ARM64 LDR-literal 跳转接管 `gdi32` / `gdi32full` 的文本出口 `ExtTextOutW/A`、`TextOutW/A`（ANSI 入口按代码页转 Unicode 并映射 DBCS `lpDx`）。在 ARM64 上 `user32!DrawTextW/ExW` 不经过这些导出：内存 DC 直接调用 `win32u!NtGdiExtTextOutW` 系统调用存根，窗口 DC 交给 GDI 批处理再下发内核。因此 DLL 还把该存根首条 `svc` 改成跳转到就近转发页（保留未改动的存根副本用于直通），并用线程局部重入标志区分自己绘制的嵌套输出；这样 `DrawTextW/ExW`（含 Uniscribe 输出的 `ETO_GLYPH_INDEX` 字形索引串，索引直接送 FreeType）与控件、菜单文本都进入同一渲染路径。渲染时先读回目标 DC 的背景，再用同一套定制 FreeType、`Individual` 覆盖、字重斜度和阴影设置绘制字形，最后贴回 DC。字体创建 `CreateFontIndirectW/ExW`、`CreateFontW` 按 `ForceChangeFont` 与 `FontSubstitutes` 改写 `LOGFONTW` 并通过 `GetObjectW/A`、`GetTextFaceW/A`、`GetTextFaceAliasW`、`GetFontData`（`name` 表）向应用隐藏替换；`GetStockObject(DEFAULT_GUI_FONT)` 返回替换后的 GUI 字体。`GetGlyphOutlineW/A` 按 `[Experimental] ClipBoxFix`（默认开启）修正度量裁剪框；`BeginPath`/`EndPath`/`AbortPath` 标记路径录制 DC，避免 FreeType 干扰 `TextOut` 转入路径；`RemoveFontResourceExW` 失效 FreeType face 缓存；`CreateCompatibleDC`/`DeleteDC`/`GetDC`/`ReleaseDC` 维护原版的 DC 关系表。字体创建标记 `lfClipPrecision=0xA8` 的内部字体直通不替换。Windows 11 资源管理器的文件列表（DirectUI `UIItemsView`）在 `GM_ADVANCED` 的 DC 上以 `ETO_GLYPH_INDEX` 输出文本，并用世界变换做条目局部缓存的平移（悬停与选中高亮重绘也是这种形态）：钩子接受线性部分为单位矩阵的平移变换，把平移计入设备像素，并在 `BitBlt` 读回与 `SetDIBitsToDevice` 写回前临时把世界变换还原为单位矩阵（否则 GDI 会对设备像素坐标再变换一次）。Windows 11 桌面图标标签画在 32 位透明 DIB 上（背景与 Alpha 均为 0，桌面合成时再与壁纸叠加），而 GDI 的 `OPAQUE` 背景填充和文字输出只改 RGB、不碰 Alpha：钩子在填充不透明文字单元时保留读回的 Alpha 字节，避免把透明单元写成不透明黑底（否则每个图标标签下会出现黑块）。缩放、旋转、切变、`ETO_PDY`、打印、复杂排版等无法可靠表示的路径则调用原函数，不丢字。系统导出为 ARM64X 跳转桩时优先落到真实实现体（`gdi32full`）再安装钩子。

现代程序多走 DirectWrite/Direct2D：DLL 按 MacType 原版做法接管 `DWriteCreateFactory`，在 factory 上挂 `CreateGlyphRunAnalysis`（Factory/Factory2/Factory3）、`GetGdiInterop`、`CreateTextFormat`、`GetSystemFontFallback`，并继续挂 `IDWriteGdiInterop::CreateBitmapRenderTarget`、`IDWriteBitmapRenderTarget::DrawGlyphRun` 与 `IDWriteGlyphRunAnalysis::GetAlphaBlendParams`。`GetSystemFontFallback` 返回自定义包装器（同时实现 `IDWriteFontFallback` 与 `IDWriteFontFallback1`）：读取方案 `[DirectWrite] FallbackCJK`，先让原字体覆盖的字符保持原样，再把原字体缺字且落在汉字及扩展区、CJK 标点、全角字符范围的文本段映射到指定字体并保留字重、宽度、斜体请求；目标字体缺字、假名、韩文、Emoji 与其他字符交回系统原生回落。逐字符与多字符文本、UTF-16 代理对、空 locale 均按 UTF-16 码元返回映射长度。`IDWriteFontFallbackBuilder::AddMappings` 在进入原生实现前会把包装器还原为系统回落对象，避免原生构建器读取内存布局不匹配的包装器。字体替换还挂 `IDWriteFont` / `IDWriteFont3` 的 `CreateFontFace` 与 `IDWriteFontFaceReference::CreateFontFace` / `CreateFontFaceWithSimulations`：按 `FontSubstitutes` / `ForceChangeFont` 用 `ConvertFontFaceToLOGFONT` → `CreateFontFromLOGFONT` 重建字体 face。`CreateGlyphRunAnalysis` 按原版的多级回退重试：先尝试更高版本 factory，再用方案中的 `RenderingMode` / `GridFitMode` 重建；`HintingMode=1`（禁用网格拟合）时把 `1/0xFFFF` 加到 transform 的 `m12`、`m21` 以破坏像素对齐，失败再退回调用方参数。`GetAlphaBlendParams` 与 `DrawGlyphRun` 使用按 `[DirectWrite]` 创建的渲染参数对象；DirectWrite 侧 `RenderingMode=6` 修正为自然对称。

Direct2D 侧按原版挂导出函数 `D2D1CreateFactory`、`D2D1CreateDevice`、`D2D1CreateDeviceContext`，沿原版传播图在 `ID2D1Factory` 及 Factory1..7 上挂 `CreateWicBitmapRenderTarget`、`CreateHwndRenderTarget`、`CreateDxgiSurfaceRenderTarget`、`CreateDCRenderTarget` 与 `CreateDevice1..7`，在 `ID2D1Device` 及 Device1..6 上挂 `CreateDeviceContext` 各版本，并在目标上挂 `DrawText`、`DrawTextLayout`、`DrawGlyphRun`、`DrawGlyphRun1`、`SetTextAntialiasMode`、`SetTextRenderingParams`、`CreateCompatibleRenderTarget`。文字方法在禁用网格拟合时做 `m12/m21` 扰动；`SetTextAntialiasMode` 强制为方案对应的抗锯齿模式（LCD 模式为 DEFAULT，其余为 GRAYSCALE），`SetTextRenderingParams` 强制为方案渲染参数；新建 render target / device context 时立即下发这两项。D2D 1.0 与 1.1 是两套实现，按函数体去重后分别安装。Windows 始终负责字形栅格化，DLL 不生成覆盖率或位图。

DirectWrite 与 Direct2D 共用 `[DirectWrite]` 参数。模式 6 在 DirectWrite 中映射为自然对称，在 Direct2D 中保留轮廓。旧键 `DirectWriteFreeType` 和 `D2DText` 已停用。两条路径均由 Windows 栅格化，GDI 的轮廓加重、文字阴影和 Gamma 表只用于 FreeType。开始菜单和新版右键菜单等 XAML 表面与资源管理器 DirectUI 文件列表的渲染路径不同，须按具体控件验证。

为避免 GDI 密集窗口被拖慢，绘制线程各自缓存一个 FreeType 库与字体 face（`cachedRaster`），方案内容变化才重建；每次文本调用不再重新解析字体文件与重算 gamma 表。

加载器也会扫描已运行的程序。已载入旧版 DLL 的进程在重启后使用新版本。

进程内的看门狗跟随 `Generation`、方案和排除名单变化；关闭开关后只停用钩子并直通原函数，不卸载其它线程可能正在执行的代码。每个进程通过命名映射公开 `active`、`generation`、方案名与累计 FreeType 字形数，进程管理器据此区分「符合规则」和「正在使用 FreeType」。

诊断时，`dwRuns` 统计 DirectWrite 字形分析调用，`params` 统计参数下发，`d2dCalls` 统计 Direct2D 调用，`dwPerturb` 和 `d2dPerturb` 统计网格拟合扰动。服务模式要求 YeyeService 正在运行，加载器仍在用户会话中执行。

## 构建与验证

需要 Windows 11 ARM64、PowerShell 7.2+、CMake 3.24+、VS 2022 v143 ARM64 C++ 及 Windows SDK 10.0.26100.0。在项目根目录执行以下命令。

```powershell
./build.ps1 -TestVisual
./package.ps1 -Installer
```

从 0.5.1 起，打包脚本读取管理器 EXE 的 ProductVersion 生成文件名与 MSI 版本。ARM64 产物按版本写入 `build-ms/releases/<版本>/`：`YeyeType-<版本>-arm64.msi`、`YeyeType-<版本>-arm64.zip` 与对应 `.sha256`。`build-ms` 根目录不再保留安装包副本。

构建脚本使用固定版本的 Windows App SDK 和 FreeType。CTest 校验渲染、通道、阴影、混合文字、原生菜单、方案、语言、恢复、注入分层名单，以及实际 hook 安装与远程注入（hook、remote 两项使用隔离配置和专用测试进程，不影响正在运行的程序）。WinUI 自检使用独立目录，截图保存在 build-ms/app/check。可选的 MenuTest.exe 以 profiles 目录及 --popup 参数实际显示短时菜单并报告绘制统计。

ARM64 构建后可单独运行 `./tests/loader-idle.ps1`。它核对旧的 PID 轮询依赖已移除、窗口创建通知钩子已导入，并在禁用渲染、不带 Hook DLL 的临时目录内验证就绪、空闲、刷新和停止。该测试只覆盖加载器生命周期；浏览器字形和实际待机功耗需另测，Chrome 首帧实测脚本位于构建探针目录。

窗口实测可用 `YeyeType.exe --window-test` 在工作目录的 `window-check` 下打开独立配置，不占用正常实例和托盘。离屏 XAML 截图不含桌面合成层。需要验证真实透光时，在已构建的测试副本中用 MSBuild 添加 `/p:AcrylicProbe=true` 重新编译 `ui/YeyeType.vcxproj`，再运行同一命令。保持桌面解锁、透明效果开启且窗口位于前台。测试会移动自己的窗口，经过固定底板的蓝色与橙色区域，用 Windows Graphics Capture 读取自身窗口，记录 `window-check/acrylic.txt` 和对照图。常规发行构建不包含该抓帧代码。

YeyeService 提供服务模式所需的全局可用状态；替其它进程接入渲染的是 YeyeLoader 与 YeyeHook.dll。卸载前请关闭登录启动并完全退出。便携版可以删除解压目录，安装版从 Windows 设置卸载。用户方案和备份保存在 %LOCALAPPDATA%\YeyeType。

GPLv3。详见 LICENSE 与 [第三方来源](THIRD_PARTY.md)。
