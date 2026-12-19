# 第三方组件与开源许可声明

Luminous Player 是一个本地空间音频播放器，**不是 Dolby 认证产品**。Dolby Atmos、Dolby Digital Plus、Dolby TrueHD 等名称是其各自权利人的商标。

本文件汇总当前构建直接使用或通过外部进程调用的第三方组件。许可原文副本位于 `licenses/` 目录。

| 组件 | 使用方式 | 许可 | 原文/出处 |
|---|---|---|---|
| JUCE 8.0.4 | 源码引入，构建桌面应用 | 双许可：AGPLv3 或商业许可 | `licenses/JUCE-LICENSE.md`、https://juce.com/legal |
| Luminous 可视化内核 | 源码迁入（原 Luminous 项目 commit `f69eff1`）：`libs/luminous-viz/` | AGPLv3 | `libs/luminous-viz/NOTICE.md` |
| OpenJOC 0.22.1 | 外部渲染器，经子进程调用（JOC 兼容渲染） | Apache License 2.0 | `licenses/OpenJOC-LICENSE.txt` |
| FFmpeg / FFprobe | 外部可执行文件，经子进程调用；不静态链接 | GPLv3（本机随附构建）；其他构建可能为 LGPL/GPL | `licenses/FFmpeg-LICENSE.txt` |
| 思源黑体 Source Han Sans SC | 随应用加载的字体文件 | SIL Open Font License 1.1 | `licenses/OFL-SourceHanSans.txt` |
| 思源宋体 Source Han Serif SC | 随应用加载的字体文件 | SIL Open Font License 1.1 | `licenses/OFL-SourceHanSerif.txt` |
| JetBrains Mono | 随应用加载的字体文件 | SIL Open Font License 1.1 | `licenses/OFL-JetBrainsMono.txt` |

## 备注

- **JUCE / Luminous**：本仓库当前以 AGPLv3 兼容方式使用 JUCE 与 Luminous 可视化内核；如需闭源/商业分发，需要另行取得 JUCE 商业许可并处理 Luminous 内核授权。
- **FFmpeg**：应用通过 `LP_FFMPEG` / `LP_FFPROBE` 环境变量或系统 PATH 定位外部 ffmpeg/ffprobe，不将 FFmpeg 静态链接进应用二进制。打包分发时请随包附带对应 FFmpeg 构建的 `ffmpeg -L` 输出与许可文本。
- **OpenJOC**：应用同样通过 `LP_OPENJOC` 或内置搜索路径调用外部 OpenJOC 可执行文件；实际采用对象渲染还是兼容渲染会如实写入界面与缓存侧车日志。
- 测试样片（`test-media/`）仅用于本机技术测试，版权归原作者/站点所有，不再分发。

许可证原文与上述说明如与上游发布版本有差异，以上游正式发布文本为准。