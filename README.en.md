# YeyeType

> **Disclaimer** — This project was built by 6.3 Astra + DeepSeek V4.1 Flash. It is 100% AI slop. Use at your own risk.

[简体中文](README.md) · English

Font rendering and MacType profile editing for Windows 11.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/en-tuner-dark.webp">
  <img src="docs/screenshots/en-tuner-light.webp" alt="Tuner comparing a GDI weight adjustment with Windows default rendering" width="100%">
</picture>

| Architecture | Installer | Rendering engine |
| --- | --- | --- |
| ARM64 | `YeyeType-0.5.5-arm64.msi` | YeyeType’s native ARM64 engine |
| x64 | `YeyeType-0.5.5-x64-Setup.exe` | Uses your existing MacType installation or installs the bundled [MacType 2025.6.9](https://github.com/snowie2000/mactype/releases/tag/v1.2025.6.9) |

## Migrating from MacType

**ARM64** · Copy your profiles to `%LOCALAPPDATA%\YeyeType\ini` and select one in Wizard. Global settings live in `%LOCALAPPDATA%\YeyeType\MacType.ini`. `AlternativeFile` accepts only paths of the form `ini\profile.ini`.

**x64** · YeyeType edits your MacType configuration in place and creates a `.bak` file before saving. `AlternativeFile` can point to an external INI file. Apply changes in the MacType Wizard. The standalone x64 MSI and ZIP contain only the manager.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/en-wizard-dark.webp">
  <img src="docs/screenshots/en-wizard-light.webp" alt="Wizard showing the active profile and sample text in English and Chinese" width="49%">
</picture> <picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/screenshots/en-rules-dark.webp">
  <img src="docs/screenshots/en-rules-light.webp" alt="Processes showing global and profile-specific exclusions" width="49%">
</picture>

## ARM64 rendering

| API | Rasterizer | Settings |
| --- | --- | --- |
| GDI | MacType’s FreeType fork | Weight, slant, hinting, filtering, gamma, kerning, shadows |
| DirectWrite / Direct2D | Windows | Rendering mode, antialiasing, pixel geometry, grid fitting, font matching |

`Default` uses RGB subpixel rendering. For grayscale antialiasing, select `Clean Light Greyscale` or `Clean Dark Greyscale`.

Only eligible native ARM64 processes load `YeyeHook.dll`. `UnloadDll` and `ExcludeModule` take precedence over the allowlist. `ExcludeSub` disables font substitution only. After an upgrade, restart any apps that loaded the previous version.

### DirectWrite font fallback

```ini
[DirectWrite]
FallbackCJK=Sarasa UI TC
```

[Default.ini](profiles/ini/Default.ini) uses Sarasa UI TC for missing Han characters, CJK punctuation, and fullwidth characters. If the font is unavailable or lacks the glyph, DirectWrite uses system fallback. Leave `FallbackCJK` empty to disable the override.

## Build and test

Windows 11 ARM64 · Visual Studio 2022 v143 · Windows SDK 10.0.26100.0 · CMake 3.24+ · PowerShell 7.2+

| Target | Build and test | Package | Output |
| --- | --- | --- | --- |
| ARM64 | `./build.ps1 -TestVisual` | `./package.ps1 -Installer` | `build-ms/releases/` |
| x64 | `./build.ps1 -Arch x64 -TestVisual` | `./package.ps1 -Arch x64 -Installer` | `build-x64/releases/` |

[Desktop tests (Chinese)](DESKTOP-TEST.md) · [Chrome tab troubleshooting (Chinese)](DESKTOP-TEST.md#chrome-标签栏排查) · [Third-party notices](THIRD_PARTY.md) · [GPL-3.0](LICENSE)
