# Luminous 可视化内核（迁入说明）

本目录源码来自原有 Luminous 项目（`D:\My Documents\My development\Luminous`，commit `f69eff1`，AGPLv3）：

- `core/`：`AudioAnalyzer`（多声道 PCM → 31 子带 / 3 频带 / rE / 扩散度 / 事件 / NCC）、
  `SpeakerLayout`、`Fft`、`Biquad`、`AudioVisualData` 契约。
- `render/`：`VolumeRenderer`（GL 3.3 core、RGBA16F HDR、112 步体积光线步进 + ACES 色调映射）、
  `FeatureMapper`（`AudioVisualData → VolumeParams`，含球簇融合 / 分裂 / 主体显著度 / 逐帧平滑）、
  `shaders/volume.frag`（光核、31 子带信号驱动球簇、房间盒、3D 扬声器箱体、喷射物 / 波形体、LFE 低频光池）。

迁入时只做了两处适配：

1. `render/src/GlBackend.cpp`：`describeGlContext()` 不再使用 JUCE 9 的 `OpenGLContext::getVersion()`，
   改为直接读 `GL_VERSION` 字符串（LuminousPlayer 使用 JUCE 8.0.4）。
2. CMake 目标名保持 `luminous_core` / `luminous_render` / `LuminousShaders`；
   shader 热重载目录指向 `libs/luminous-viz/render/shaders`。

驱动方式：`ic::Session` 在分析线程按 10 ms 块回调渲染布局的 planar PCM（`setPcmTapCallback`）→
`PlayerEngine` 把它喂给 `luminous::AudioAnalyzer` → GL 线程每帧取 `latest()` 经
`luminous::render::applyAudioFrame()` 映射成 `VolumeParams` → `VolumeRenderer::render()`。