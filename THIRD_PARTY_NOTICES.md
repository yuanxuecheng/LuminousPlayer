# 第三方组件与开源许可声明

Luminous Player 是一个本地空间音频播放器，**不是 Dolby 认证产品**。Dolby Atmos、Dolby Digital Plus、Dolby TrueHD 等名称是其各自权利人的商标。

本文件汇总当前构建直接使用或通过外部进程调用的第三方组件。许可原文副本位于 `licenses/` 目录。

| 组件 | 使用方式 | 许可 | 原文/出处 |
|---|---|---|---|
| JUCE 8.0.4 | 源码引入，构建桌面应用 | 双许可：AGPLv3 或商业许可 | `licenses/JUCE-LICENSE.md`、https://juce.com/legal |
| Luminous 可视化内核 | 源码迁入（原 Luminous 项目 commit `f69eff1`）：`libs/luminous-viz/` | AGPLv3 | `libs/luminous-viz/NOTICE.md` |
| LP-JOC 自研渲染内核 | 本仓库自研源码（`libs/lpjoc/`），随应用静态链接；7.1.4 逐声道独立渲染 | 与项目源码一致 | `libs/lpjoc/` |
| FFmpeg / FFprobe | 独立可执行文件，经子进程调用；不静态链接进应用二进制。Windows 包随附 BtbN LGPL 共享构建（`ffmpeg.exe`、`ffprobe.exe` 与 `avcodec`/`avformat` 等运行 DLL）；macOS 包随附 darwin-arm64 静态构建 | Windows 随附构建为 LGPL；macOS 静态构建按其上游许可（GPL/LGPL） | `licenses/FFmpeg-LICENSE.txt`、https://ffmpeg.org/legal.html |
| 思源黑体 Source Han Sans SC | 随应用打包（`apps/LuminousPlayer/Resources/fonts/`；Windows 同时嵌入 exe RCDATA 资源），由应用直接加载，不依赖系统安装 | SIL Open Font License 1.1 | `licenses/OFL-SourceHanSans.txt` |
| 思源宋体 Source Han Serif SC | 随应用打包（`apps/LuminousPlayer/Resources/fonts/`；Windows 同时嵌入 exe RCDATA 资源），由应用直接加载，不依赖系统安装 | SIL Open Font License 1.1 | `licenses/OFL-SourceHanSerif.txt` |
| JetBrains Mono | 随应用打包（`apps/LuminousPlayer/Resources/fonts/`；Windows 同时嵌入 exe RCDATA 资源），由应用直接加载，不依赖系统安装 | SIL Open Font License 1.1 | `licenses/OFL-JetBrainsMono.txt` |
| Mesa 3D（llvmpipe / zink） | Windows 可选 OpenGL 兜底：`swgl/` 子目录随附 Mesa 26.3.3 x64 `opengl32.dll` + `libgallium_wgl.dll`，仅当系统 OpenGL < 3.3 时由应用自动切换；原生 OpenGL 3.3+ 可用时不启用 | Mesa MIT 风格许可（llvmpipe/LLVM 等组件见上游许可清单） | `licenses/Mesa-LICENSE.txt`、https://docs.mesa3d.org/license.html |

## 备注

- **JUCE / Luminous**：本仓库当前以 AGPLv3 兼容方式使用 JUCE 与 Luminous 可视化内核；如需闭源/商业分发，需要另行取得 JUCE 商业许可并处理 Luminous 内核授权。
- **FFmpeg**：应用通过 `LP_FFMPEG` / `LP_FFPROBE` 环境变量、应用同目录或系统 PATH 定位外部 ffmpeg/ffprobe，不将 FFmpeg 静态链接进应用二进制。Windows 安装程序与便携包把 LGPL 共享构建的 `ffmpeg.exe` / `ffprobe.exe` 及运行 DLL 放在应用同目录，随包附带 `licenses/FFmpeg-LICENSE.txt`；macOS `.app` 内置 arm64 静态版本。两个构建均未启用 `--enable-nonfree`，分发时请遵循对应构建的 LGPL/GPL 条款并保留许可文本。
- **LP-JOC**：应用内置的自研 JOC 渲染链路（`libs/lpjoc/`），不调用任何外部对象渲染器；渲染模式与缓存状态由内置诊断如实写入界面与日志。
- 测试样片（`test-media/`）仅用于本机技术测试，版权归原作者/站点所有，不再分发。

许可证原文与上述说明如与上游发布版本有差异，以上游正式发布文本为准。