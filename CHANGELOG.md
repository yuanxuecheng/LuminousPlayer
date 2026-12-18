# Changelog

本格式参考 Keep a Changelog。每条变更标注影响引擎（A = 自研渲染 / B = 系统渲染 / 两者）。

## [Unreleased]

### Added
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