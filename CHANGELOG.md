# Changelog

本格式参考 Keep a Changelog。每条变更标注影响引擎（A = 自研渲染 / B = 系统渲染 / 两者）。

## [Unreleased]

### Added
- （两者）A08 工程模式·通道映射（PRD §7.3 / A08）：工程模式顶栏新增「分析 / 通道映射」页签（`M`/`Tab` 切换，ESC 在映射页先返回分析页）；`PlayerEngine` 快照新增真实 `ic::ChannelMap` 三层数据（渲染/分析/设备通道名、`renderToIsa`、`isaToDevice`、`isaLayout`）。`paintChannelMap` 按 A08 980×680 画板居中绘制：逐行显示渲染通道 → `chNN·名称` → `OUT n·名称` 与状态（匹配/偏移/名称不符/未输出/静音），底部汇总未到达设备的通道并说明设备布局通道数；「导出 CSV」写 `文档/LuminousPlayer/reports/luminous_channelmap_*.csv`，「返回分析」切回 A07。真实 `channelcheck-ddplus_480.mp4`（EAC3 5.1）验证：L/R→OUT1/2 匹配、C/LFE/Ls/Rs 未输出并告警；截图 `design/screenshots/a08_channel_map_file.png`。
- （两者）UI 适老化字号：`Theme.h` 为 `sans/serif/mono` 增加统一字号下限与微放大（正文/标签/数值 ≥ 13 px、标题 ≥ 14 px、整体 ×1.06），A02/A07/A08 全界面生效并截图复核；A02 真实 MP4 播放截图 `design/screenshots/a02_real_channelcheck.png`。
- （两者）真实测试样片库 `test-media/`：新增 `atmos/`（`channelcheck-ddplus_480.mp4` EAC3 5.1、`sample-eac3.mkv`、`Dolby_Atmos_Music_Demo.mka` TrueHD+Atmos 7.1）、`surround/H264_EAC3.mkv`、`general/`（`samplelib_5s.mp4` AAC 立体声、`Mushishi24-head.mkv`、两段无音轨 MP4），全部经 `lp-cli probe` 验证；`README.md` 记录来源 URL、探测结果、SHA-256 与已知缺口（真实 EAC3-JOC 样片因 Google Drive/MEGA 不可达暂缺，链接已记录）；`.gitignore` 忽略媒体本体仅保留 README。
- （两者）M4 ISA 指标补全并贯通契约（PRD §6.8 / §16.3）：`ic::MeterFrame` 尾部追加 `truePeakDb`（每通道 dBTP，4× 过采样）与 `lra`（响度范围 LU，短时响度 10–95 分位；短时样本 <2 时为 NaN）；`Session` 把 `AnalyzerOutput.truePeakDb/lra` 填入 MeterFrame；`PlayerEngine::latestSlotMeter()` 同步重排真峰到 12 槽位并透传 LRA；A07 工程模式「Peak」改为真实「True Peak（dBTP）」、LRA 显示真实值（数据不足才显示「—」），检查结果峰值余量优先使用 True Peak，CSV/JSON 报告新增 `truePeakDb`/`lra`（移除原占位说明）。`ic_selftest` 新增 LRA 动态测试（-23/-33 dBFS 两段 → 约 10 LU），38/38 通过（1850 checks）。实机 7.1 素材截图 `a07_engineering_file.png` 显示 Short-term -8.0 LUFS、True Peak -14.0 dBTP（对应 -17 dBFS RMS 单音理论幅值）；真实点击导出多行缩进 JSON（309 行，含 `truePeakDb`/`lraLu` 与逐通道真峰）。
- （两者）A07 工程模式·分析（PRD §7.5 / §7.9，`Cmd/Ctrl+Shift+E` 或 `--engineering` 启动进入）：JUCE 全窗自绘面板（按 1440×900 设计画板等比适配）：左「通道电平」12 通道（真实 `MeterFrame` RMS，-60..0 dBFS 映射 + -6 dBFS 参考线 + 数值）、中「通道相关矩阵」12×12（`ic::MeterFrame::correlation`，r<-0.5 反相标红，对角线金色渐变）、中下「响度与声场」（Momentary/Short-term/Integrated LUFS、Peak、扩散度、能量重心方位/仰角、声场评价）、右栏「检查结果」（无信号通道 / 最小相关 / 峰值余量 / 输出欠载，全部由真实数据推导并如实标注）、「内容信息」「处理状态」、底部状态条。「导出报告」写真实指标 JSON、「CSV」写指标 CSV 到 `文档/LuminousPlayer/reports/`（含逐通道 dB、12×12 相关矩阵、元信息；经窗口消息真实点击验证生成 2197B CSV 与 3794B JSON）。`PlayerEngine` 新增 `latestSlotMeter()`：把渲染通道顺序的 MeterFrame 重排为 12 槽位（含相关矩阵上三角，未映射槽位保持静音/0）。截图 `design/screenshots/a07_engineering_{demo,file}.png`（file 版真实检出 7.1 素材 4 个顶部通道无信号）。（True Peak 与 LRA 随后已接入，见首条 M4 记录。）新增 `scripts/capture_window.ps1`（PrintWindow 截自绘窗口工具）。
- （两者）M1 码流级 / 容器级 JOC 交叉验证（PRD §6.1.1）：新增 `lp::parseEc3SyncframeHeader` / `scanEc3Stream` / `parseEc3SpecificBox` / `findDec3BoxesInMp4` / `findEac3CodecPrivatesInMkv`（`libs/media/probe/{include/lp,src}/eac3_bitstream.*`）。`FfprobeCliProbe::probe` 对 E-AC-3 轨：① 解析 MP4 `ec-3`→`dec3` 盒或 MKV `A_EAC3` CodecPrivate；② 用 ffmpeg CLI `-c copy -f eac3` 抽取 ≤1 s 裸流，逐 syncframe 解析头部到 `addbsi`，读 `flag_ec3_extension_type_a` + `complexity_index_type_a`（ETSI TS 102 366 §4.4.2.31 / TS 103 420 §8.3）；③ 一致 → `ProbeConfidence::High` + `jocCrossVerified`；冲突 → 只信码流级 + `WARN_JOC_CONFLICT`；码流级不可用 → 保留 `WARN_JOC_UNVERIFIED`；标签声称但码流无扩展 → `WARN_JOC_TAG_ONLY`；单字节 addbsi 假 flag / 索引越界 → `WARN_JOC_MALFORMED`。`TrackInfo` 新增 `jocBitstreamChecked/jocBitstreamJoc/jocDec3Present/jocDec3Joc/jocCrossVerified/jocComplexityIndex`；`lp-cli probe` 文本与 JSON 输出这些字段。单测新增 6 个用例（含 ffmpeg 生成真实 5.1 E-AC-3 帧并注入 JOC 扩展的端到端验证），`lp_unit_tests` 16/16、886 checks。真实样片 `tones_5_1_eac3.mp4` 验证：码流级+dec3 均成功解析、无 JOC 扩展、`conf=MEDIUM`；ffmpeg 生成的 MKV 无 CodecPrivate 时容器级如实标注“缺失”。
- （两者）A03 演示全屏（PRD §6.9 大屏模式 / §7.5 画板 A03 / §7.8 / §7.9）：`F`、顶栏整块区域或 `--present` 进入；隐藏全部控件，暖黑径向铜金背景 + 可视化 + 左上巨型时间码/总时长/曲名/副题 + 右上布局标识/渲染方式 + 左下金线与角落细线（按 1440 基准等比缩放）；3 s 无鼠标移动隐藏光标；ESC/F 退出，Space 播放/暂停，←/→ ±5 s，V 切换体积渲染/经典金球，点击画面播放暂停。经典金球路径由透明 `PresentationOverlay` 子组件绘制；体积渲染路径由 `LuminousVizView::setOverlayPainter` 把文字按 15 Hz 渲染成预乘 ARGB 纹理并在 GL 帧末尾合成（Windows 上 JUCE `OpenGLContext` 是独立原生子窗口会盖住 JUCE 兄弟组件；`LP_VIZ_SNAPSHOT` 快照亦包含叠加层）。演示文字经 `PresentationModel` 锁拷贝传给 GL 线程。截图：`design/screenshots/a03_presentation_{classic,volume_gl}.png`。
- （两者）集成原有 Luminous 项目反复调试过的可视化成型方案：迁入 `libs/luminous-viz`（`AudioAnalyzer` 31 子带/rE/扩散度/NCC + `VolumeRenderer` GL 3.3 体积光线步进 + `volume.frag` 光核/球簇/房间盒/3D 扬声器/粒子束/LFE 光池 + `FeatureMapper`）。`ic::Session` 新增分析线程 PCM 抽头（`setPcmTapCallback`，暂停/结束时喂静音块驱动包络衰减）→ `PlayerEngine::vizLatest()` → `LuminousVizView`（OpenGL 子组件，拖动环绕/滚轮缩放/双击复位）。A02 中区默认显示体积渲染，顶栏「视图」开关或 `V` 键切换回经典金球（`--classic` 可直接以经典视图启动）。支持 `LP_VIZ_SNAPSHOT` 从 GL 帧缓冲导出回归截图（`design/screenshots/a02_luminous_volume_demo.png`、`a02_luminous_volume_file.png`）。
- （两者）M2 过渡实现：`FfmpegCliDecoder`（ffmpeg 子进程解码 f32le → planar，按规范通道名重排）、`lp::WavWriter`（32-bit float WAVE_FORMAT_EXTENSIBLE + dwChannelMask）、Mock 平台后端（`MockAudioOutput` / `NullCapture` / `MockSignalDecoder`）。
- （两者）`lp-cli decode`：探针 → 解码 → 通道映射（仅按通道名、不隐式重混）→ Mock 多通道输出 / WAV。
- （两者）GUI 真实播放：`PlayerEngine` + `JuceAudioOutput`（Windows WASAPI / macOS CoreAudio），A02 的 LUFS、12 通道电平、扩散度、球体射线由 ImmersiveCore ISA 真实 `MeterFrame` 驱动；支持打开文件参数、拖放、播放/暂停、进度条 seek、Esc 返回。
- （两者）`lp-audio-selftest`：无界面验证「系统默认输出设备 → ic::Session → ISA 指标」链路。
- 验证脚本：`scripts/gen_m2_tones.ps1`、`scripts/verify_m2.ps1`（逐声道主频校验 4/4 PASS）。

### Changed
- （两者）`ic::Session::play()` / `seek()`：先启动解码线程并预卷环形缓冲 200 ms 再启动输出；EOF 尾块补零不再计入欠载。
- （两者）`lp_unit_tests` 扩充至 10 个用例（WavWriter、Mock 信号解码器、Mock 输出、ffmpeg 通道布局命名映射）。

## [0.1.0] - 2026-12-18

### Added
- M0：仓库骨架、ImmersiveCore 独立库（布局/通道映射/决策矩阵/Session/ISA，自测 37/37）、`lp-core`（JSON/日志）、JUCE 8.0.4 黑金 A01/A02 界面骨架。
- M1（过渡）：`FfprobeCliProbe`（ffprobe JSON → MediaInfo，编码参数级 JOC 检测 ≤ MEDIUM / TrueHD+ATMOS 仅 MAYBE）、`lp-cli probe`。