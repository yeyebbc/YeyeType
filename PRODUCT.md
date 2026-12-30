# YeyeType
<!-- impeccable:product-schema 1 -->
## Platform
Windows 11 ARM64 使用自带后端。Windows 11 x64 沿用已有的官方 MacType，缺少时由离线安装包引导安装。YeyeType 管理共享配置与本地校样。
## Stack
WinUI 3 / C++/WinRT / XAML，C++ 原生渲染核心
## Users
使用原生 ARM64 Windows 的 MacType 用户。日常操作为选择方案和开关渲染，进阶操作为比较文字细节、编辑 INI、定位排除来源。
## Product principles
Wizard 是默认入口。托盘只提供快捷操作。预览和实际应用状态独立展示。保留 MacType 配置，用户可以恢复修改。
## Accessibility
支持系统主题、高对比度、键盘、文本缩放和多显示器。

## 窗口
标题栏与顶部导航合为一行，采用 Windows 11 原生 Desktop Acrylic。拖动窗口时页面能透出窗后颜色，字体校样始终以纯色为底。

## 语言
默认使用简体中文，可在通用设置即时切换繁體中文或 English。仅翻译界面与说明。进程、字体、用户输入、配置文件名和 INI 语义保持原样。


## 渲染边界

ARM64 后端使用系统已有字体，保留 Windows 校准。渲染路径由具体控件决定。进程符合规则、后端已加载、正在绘制 FreeType 字形是三个不同状态。

| 路径 | 处理方式 | 验证重点 |
|---|---|---|
| GDI | MacType 定制 FreeType 实现字形栅格化、混合和阴影 | 支持字形索引与纯平移。资源管理器列表需验证静态、悬停和选中。透明 DIB 保留 Alpha，缩放与旋转交回 GDI |
| DirectWrite、Direct2D | Windows 栅格化，YeyeType 调整字体匹配、渲染参数、抗锯齿和网格拟合 | 开始菜单、新版右键菜单等 XAML 控件按实际调用验证，不能用 GDI 字形计数判断 |
| x64 管理器 | 方案和本地校样由前端管理，目标应用由官方 MacType 处理 | 链接成功只说明配置来源 |

### 字体替换与缺字回落

`FontSubstitutes` 按字体名替换。ARM64 的 `[DirectWrite] FallbackCJK` 是独立的方案键。0.5.2 分发的 Default 预设 `Sarasa UI TC`，既有用户文件保留原内容，省略或空值禁用。配置不改变 Windows 全局字体顺序。

两个 `MapCharacters` 接口共用同一决策。原字体已覆盖的字符交回原生匹配。对首个缺字的汉字、指定标点和全角字符，按请求的字重、宽度与样式匹配目标字体。仅返回目标覆盖的连续前缀，UTF-16 代理对占两个码元。目标不可用、字符不在范围内或输入无效时委托系统。按码点处理，空 locale 可用，日文汉字也参与匹配。

### 浏览器覆盖范围

0.5.2 提前检查新启动的 Chromium 主进程，改善可接入窗口的首帧回落。浏览器启动进程、窗口所属进程和网页 renderer 分别判断。Chrome Dev 162 ARM64 的独立测试配置与默认配置实测结果不同。窗口进程受保护时尊重系统限制，不能用启动进程的状态推断窗口结果。证据与复测条件见 [桌面实测](DESKTOP-TEST.md)。

## 方案编辑

Wizard 选择已保存的方案。Tuner 在草稿中调整全局或单独字体的参数。关闭阴影后可以在同一方案内再次开启并继续修改。颜色在界面上使用 RGB，写入 Shadow 时兼容 MacType 的 COLORREF 顺序。
