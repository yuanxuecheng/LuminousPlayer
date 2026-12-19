# Luminous Player

macOS 空间音频（沉浸式）播放器。Windows 上开发：C++20 内核 **ImmersiveCore** + JUCE 外壳 + `lp-cli` headless 工具。

设计输入：`Docs/Luminous-Player-PRD.md`（v1.3）、`Docs/mastergo-design-pack/mastergo/`（v1.2 黑金设计包）。

## 当前状态（M0 + M1 过渡探针 + M2 过渡解码/通道映射/输出）

| 模块 | 状态 | 位置 |
|---|---|---|
| 环境自检脚本 / 依赖清单 | ✅ | `Docs/Luminous-Player-deps/` |
| git 仓库初始化 + `.gitignore` | ✅ | 根目录 |
| ImmersiveCore 独立库（布局/通道映射/决策矩阵/Session 状态机/ISA 分析器） | ✅ 自测 37/37 | `libs/immersive-core` |
| lp-core（JSON 解析 + 日志） | ✅ | `libs/core` |
| M01 过渡探针 `FfprobeCliProbe`（ffprobe JSON → MediaInfo）+ **M1 码流级/容器级 JOC 检测**：MP4/MOV 解析 `ec-3`→`dec3` 盒、MKV 解析 `A_EAC3` CodecPrivate；ffmpeg CLI 抽取 ≤1 s E-AC-3 裸流 → 逐 syncframe 解析头部至 addbsi（`flag_ec3_extension_type_a` + `complexity_index_type_a`，ETSI TS 102 366 / TS 103 420）；码流+容器一致给 HIGH，冲突只信码流级并告警 `WARN_JOC_CONFLICT`，单字节 addbsi 的假 flag 不判 JOC（`WARN_JOC_MALFORMED`） | ✅ | `libs/media/probe`（`eac3_bitstream.{h,cpp}`） |
| `lp-cli probe`（文本/JSON 均输出 JOC 证据明细：码流级/容器级/交叉一致/complexity_index） | ✅ | `apps/lp-cli` |
| M03/M07/M10 过渡实现：`FfmpegCliDecoder`（调用 ffmpeg 进程解码 f32le → planar）+ `lp::WavWriter`（32-bit float WAVE_FORMAT_EXTENSIBLE 多声道）+ Mock 平台后端（`MockAudioOutput` / `NullCapture` / `MockSignalDecoder`） | ✅ | `libs/media/ffmpeg`、`libs/core`、`libs/platform/mock` |
| `lp-cli decode`（Session + 探针 + 解码 + 通道映射 + Mock 输出/WAV） | ✅ | `apps/lp-cli` |
| M2 端到端验证脚本（逐声道主频校验） | ✅ 4/4 PASS | `scripts/verify_m2.ps1` |
| lp_unit_tests（JSON / 探针解析 / WAVE 掩码 / WavWriter / Mock / 布局命名映射 / EC-3 addbsi + dec3 + 真实帧注入 JOC 端到端） | ✅ 16/16 | `tests/unit` |
| JUCE 8.0.4（浅克隆 gitee 镜像） | ✅ | `libs/third_party/JUCE`（不入库） |
| JUCE 应用外壳（A01 欢迎 + A02 主界面，v1.2 黑金） | ✅ | `apps/LuminousPlayer` |
| GUI 真实播放（M2 接入）：`PlayerEngine` + `JuceAudioOutput`（Windows WASAPI 真实设备；无设备回退 Mock）；A02 指标（LUFS/12 通道/扩散度/球体射线）全部来自真实 `MeterFrame` | ✅ | `apps/LuminousPlayer/Source/{PlayerEngine,JuceAudioOutput}.*` |
| `lp-audio-selftest` 无界面音频输出自检（真实设备 → Session → ISA） | ✅ PASS | `apps/LuminousPlayer/Source/AudioSelfTest.cpp` |
| 可视化（原 Luminous 成型方案）：`AudioAnalyzer` + `VolumeRenderer` 体积光线步进（GL 4.1 core，HDR RGBA16F）接入 A02 中区，真实音频经 Session PCM 抽头驱动；顶栏或 `V` 切换经典金球 | ✅ 实机截图 `design/screenshots/a02_luminous_volume_{demo,file}.png` | `libs/luminous-viz`、`apps/LuminousPlayer/Source/LuminousVizView.*` |
| A03 演示全屏（PRD §6.9 / §7.5 / §7.8 / §7.9）：`F` 或点击顶栏整体区域进入（`--present` 启动即进入），隐藏全部控件仅保留可视化 + 左上巨型时间码/标题 + 右上布局/渲染标识 + 细节金线；3 s 无鼠标移动隐藏光标；ESC/F 退出，Space 播放暂停，←/→ ±5 s，V 切视图。体积渲染路径的文字由 `LuminousVizView` 用 GL 纹理叠加合成进帧（Windows 上 JUCE OpenGLContext 是独立原生子窗口，会遮挡普通 JUCE 兄弟组件） | ✅ 截图 `design/screenshots/a03_presentation_{classic,volume_gl}.png` | `MainComponent.{h,cpp}`、`LuminousVizView.{h,cpp}` |
| A07 工程模式·分析（PRD §7.5 / §7.9）：`Cmd/Ctrl+Shift+E`（或 `--engineering` 启动参数，仅进入播放页时）切换；全窗自绘——12 通道电平条（-60..0 dBFS 映射，-6 dBFS 参考线）、12×12 通道相关矩阵（反相 r<-0.5 标红、对角线金色渐变）、响度与声场（Momentary/Short-term/Integrated LUFS、True Peak dBTP（ISA 4× 过采样）、LRA（短时响度 10–95 分位）、扩散度、能量重心方位/仰角）、检查结果（无信号通道 / 反相通道 / 峰值余量 / 欠载，全部由真实 `ic::MeterFrame` 推导）、内容信息与处理状态；「导出报告」写 JSON、`CSV` 写 CSV 到 `文档/LuminousPlayer/reports/`。`PlayerEngine::latestSlotMeter()` 把渲染通道顺序的 MeterFrame 重排为 12 槽位（含相关矩阵上三角） | ✅ 截图 `design/screenshots/a07_engineering_{demo,file}.png`；导出 JSON/CSV 经真实点击验证 | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}` |

| A08 工程模式·通道映射（PRD §7.3 / §7.5 / A08）：工程模式顶栏页签「分析 / 通道映射」（或 `M`/`Tab` 切换），居中 980×680 卡片展示真实的「渲染布局 → 内部分析 → 设备输出」三层 `ic::ChannelMap`：逐路显示渲染通道、ISA 槽位、设备 OUT 口与匹配状态（匹配 / 偏移 / 名称不符 / 未输出 / 静音），底部汇总未路由通道（如 Windows 测试设备仅 2 通道时如实提示 4 路未输出），支持导出通道映射 CSV | ✅ 截图 `design/screenshots/a08_channel_map_file.png`（真实 `channelcheck-ddplus_480.mp4`） | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}` |
| A04「播放方式」对话框（PRD §7.5 / §7.8）：播放页顶栏 ⚙ 打开 720×560 三卡（自动 / 沉浸渲染 / 系统渲染，自动带「推荐」徽章）；点击「应用」调用 `PlayerEngine::setEnginePreference` → `ic::Session::switchEngine`（Auto 走决策矩阵，Immersive 强制 Engine A，System 强制 Engine B），不重建解码器、保持播放位置；顶部 Toast 提示切换结果与 `ic::reasonTextZh` 中文理由（2.8 s 自动消失），底部显示当前引擎/决策理由与「当前文件：容器 / 编码」；对话框打开时隐藏原生 GL 体积渲染子窗（避免遮挡自绘面板），关闭后恢复。Windows 开发版 Engine B 为逻辑切换（实际仍由 A 链路出声，界面如实标注） | ✅ 截图 `design/screenshots/a04_playback_mode.png`、`a04_switch_toast.png`（真实 `channelcheck-ddplus_480.mp4`） | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}`、`ic::Session::decision()` |
| 可读性（中老年发烧友）：`Theme.h` 统一字号下限——正文/标签/数值最小 13 px、标题最小 14 px，并整体微放大 6%（`sans/serif/mono` 统一生效）；A02/A07/A08 实机截图复核无溢出 | ✅ 截图 `design/screenshots/a02_real_channelcheck.png` 等 | `Theme.h` |
| 真实测试样片：`test-media/`（`atmos/`、`surround/`、`general/`）存放从 FFmpeg samples、Dolby OTT Kit、test-videos、Jellyfin、samplelib 下载的真实 MP4/MKV/MKA，含 Dolby 官方 E-AC-3 JOC 样片（`dolby_official_livingroom_atmos_720p.{mp4,mkv}`、`dolby_official_voices_ddp_joc_audio.mp4`）；`test-media/README.md` 记录来源、探测结果、SHA-256 与授权说明；媒体本体不入库（`.gitignore`） | ✅ `lp-cli probe` 全部验证（JOC MP4 交叉一致、置信度 HIGH） | `test-media/README.md` |
| 可视化房间环境贴合暖黑金 UI：`volume.frag` 的房间框线/FRONT 字/低音音箱/地板网格/LFE 光池/背景空气改为暖黑底 + 古铜金发丝线 + 极淡铜金径向微光与室内薄暖雾（`RenderCoreGl.h` 兜底底色同步）；声像球与扬声器分区分色保持原 Luminous 规则不动；非体素化，保留解析式盒边界薄雾 | ✅ 截图 `design/screenshots/a02_warm_room_channelcheck.png` | `libs/luminous-viz/render/shaders/volume.frag`、`render/src/RenderCoreGl.h` |

## 构建（Windows · VS 2026 / MSVC 14.51）

```powershell
# 1) 非 GUI（内核 + lp-core + 探针 + lp-cli + 单测）
cmake -S . -B build/windows -G "Visual Studio 18 2026" -A x64
cmake --build build/windows --config Debug --parallel 4
ctest --test-dir build/windows -C Debug --output-on-failure

# 2) GUI（需先拉取 JUCE：pwsh scripts/fetch_juce.ps1）
pwsh scripts/fetch_juce.ps1            # gitee 镜像，浅克隆 8.0.4
cmake -S . -B build/windows-gui -G "Visual Studio 18 2026" -A x64 -DLP_BUILD_GUI=ON
cmake --build build/windows-gui --config Debug --target LuminousPlayer lp_audio_selftest --parallel 6
# 产物：build/windows-gui/apps/LuminousPlayer/LuminousPlayer_artefacts/Debug/Luminous Player.exe
#       build/windows-gui/apps/LuminousPlayer/lp_audio_selftest_artefacts/Debug/lp_audio_selftest.exe
# 运行：直接启动 = A01 欢迎页（拖入文件 / 点击「选择文件」/ 回车进入 Mock 7.1.4 演示）
#       `Luminous Player.exe <媒体文件>` = 直接打开并播放；`--demo` = 进入 A02（MockSignalDecoder 驱动真实指标）
#       `--classic` = 以经典金球视图启动（默认中区为原 Luminous 体积渲染；顶栏「视图」或 V 键随时切换）
#       `--present` = 启动后直接进入 A03 演示全屏（`--demo --present` 或 `<文件> --present`）
#       `--engineering` = 启动后直接进入 A07 工程模式（需配合 `--demo` 或文件参数）
#       工程模式（A07）：Cmd/Ctrl+Shift+E 或 ESC 退出，Space 播放/暂停；点击「导出报告 / CSV」写真实指标到 文档/LuminousPlayer/reports/
#       Esc 返回欢迎页（演示模式下 ESC 退出演示）；F 进入演示；点击进度条 seek；空格 / ▶ 暂停继续；
#       演示模式：←/→ ±5 s，Space 播放/暂停，V 切视图，3 s 无鼠标移动隐藏光标
#       体积视图：拖动环绕 / 滚轮缩放 / 双击复位
# 回归截图（GL 帧缓冲直接导出，避免 PrintWindow 截 OpenGL 子窗口为空白；演示模式下快照含文字叠加层）：
#       $env:LP_VIZ_SNAPSHOT="D:\...\out.png"; $env:LP_VIZ_SNAPSHOT_DELAY="2.0"; 启动 `--demo` 或文件
# 实机截图：design/screenshots/a01_welcome.png、a02_live_demo.png、a02_live_file.png、
#           a02_luminous_volume_demo.png、a02_luminous_volume_file.png（旧 M0 骨架图 a02_playing.png 保留）
# 无界面音频自检：
#   lp_audio_selftest.exe --demo --seconds 1.5
#   lp_audio_selftest.exe --file build/testmedia/tones_7_1.wav --seconds 5
```

也可直接使用预设：`cmake --preset windows-vs` / `cmake --preset windows-vs-gui`。

## lp-cli

```powershell
$cli = "build/windows/apps/lp-cli/Debug/lp-cli.exe"
& $cli version
pwsh scripts/gen_test_media.ps1                       # 用本机 ffmpeg 生成 3 个合成样片到 build/testmedia
& $cli probe build/testmedia/test_5_1.mkv             # 文本摘要
& $cli probe build/testmedia/test_7_1.wav --json      # JSON
```

- `ffprobe` 查找顺序：环境变量 `LP_FFPROBE` → `PATH`。
- 退出码：0 成功；2 探针失败/容器未知；3 无音轨；64 参数错误。
- JOC 检测（PRD §6.1.1 三级交叉验证）：
  - **码流级**（优先）：`ffmpeg -c copy -f eac3` 抽取 ≤1 s E-AC-3 裸流，逐 syncframe 解析头部到 `addbsi`：`flag_ec3_extension_type_a=1` 且其后 `complexity_index_type_a ∈ 1..16`（ETSI TS 103 420 §8.3/§8.3.2.2：bed + ISF + 动态对象总数，规范上限 16）→ 确认 JOC；`addbsi` 只有 1 字节的 flag 不计数（`WARN_JOC_MALFORMED`）。
  - **容器级**：MP4/MOV 的 `dec3` 盒（`ec-3` 采样条目下）与 MKV `A_EAC3` 的 CodecPrivate；JOC 扩展为末尾 2 字节 `reserved(7) + flag_ec3_extension_type_a(1) + complexity_index_type_a(8)`（Dolby 官方样本 `ChID_voices_Atmos_6ch_640kbps_ddp_joc.mp4` 的 `dec3` 载荷 `14 00 20 0F 00 01 10` 已作为真实字节回归用例）。
  - **交叉判定**：码流+容器一致 → `conf=HIGH` 且 `jocCrossVerified=true`；冲突只信码流级并 `WARN_JOC_CONFLICT`；ffmpeg 不可用/无法抽流时退回标签/编码参数级，置信度 ≤ MEDIUM 并 `WARN_JOC_UNVERIFIED`；标签声称 Atmos 而码流无扩展 → `WARN_JOC_TAG_ONLY`。
  - 说明：PRD §6.1.1 原文“复杂度索引 > 16 判定对象承载”与 ETSI TS 103 420 §8.3.2.2 不符（索引 1..16 为合法对象总数，>16 属非规范值），实现按规范执行并把越界值记为 `WARN_JOC_MALFORMED`。
  - TrueHD+Atmos 仍只给 `MAYBE`，绝不给 `YES`（PRD §6.1.2）；TrueHD major sync / EMDF 深度解析待后续迭代。

### decode（M2：解码 → 通道映射 → Mock 多通道输出 → WAV）

```powershell
& $cli decode build/testmedia/tones_7_1.wav --target 7.1.4 --out build/testmedia/out.wav        # 文本摘要
& $cli decode build/testmedia/tones_7_1.wav --target 7.1.4 --json                               # JSON 摘要
& $cli decode <file> --target 5.1 --device-ch 6 --seconds 1.5                                   # 6 通道 Mock 设备，最多播 1.5 s
pwsh scripts/verify_m2.ps1                                                                       # 生成分频样片并做逐声道主频校验
```

- 参数：`--out <wav>`（32-bit float + dwChannelMask，设备布局顺序）、`--target 2.0|5.1|7.1|5.1.4|7.1.4|9.1.6`（默认 7.1.4）、`--device-ch N`（默认 12）、`--seconds N`、`--json`。
- 管道：`FfprobeCliProbe` → `FfmpegCliDecoder`（`ffmpeg -f f32le -acodec pcm_f32le` 子进程，ffmpeg 原生通道顺序按名字映射为规范通道名 L/R/C/LFE/Ls/Rs/Lb/Rb/Ltf/Rtf/Ltr/Rtr）→ `ic::Session`（三层布局 `buildChannelMap`，仅按通道名对齐，**不做隐式重混**）→ `MockAudioOutput`（默认 12ch 设备布局 7.1.4）→ `WavWriter`/ISA 分析。
- 起播预卷：`Session::play()` 先启动解码线程并等待环形缓冲预填 200 ms（或 EOF）再启动输出，避免设备一开就欠载；EOF 尾块补零不计入欠载。
- `ffmpeg` 查找顺序：环境变量 `LP_FFMPEG` → `PATH`。退出码：0 成功；2 探针失败；3 无音轨；4 会话打开/输出启动失败；5 写 WAV 失败；6 解码/运行期错误；64 参数错误。
- 过渡说明：本机只有 ffmpeg/ffprobe 可执行文件、无开发头文件与导入库，故 M03 用子进程封装 `FfmpegCliDecoder` 实现 `ic::IDecoder` 契约，后续获取 FFmpeg 开发包后替换为进程内 `libavcodec` 解码器，Session/CLI/GUI 无需改动；M10 正式实现为 macOS CoreAudio HAL，Windows 上以 `MockAudioOutput` + WAV 落盘闭环验证（验收标准：bed 多声道各声道按规范名字正确出声）。

## 目录

```
CMakeLists.txt / CMakePresets.json
cmake/                     （预留 FindFFmpeg / 工具链）
libs/immersive-core/       ★ 独立内核（对外头 include/ic，自测 tests/）
libs/core/                 lp-core：json、log
libs/media/probe/          FfprobeCliProbe
libs/platform/mock/        Mock 音频输出 / NullCapture / MockSignalDecoder（Windows/Linux 调试后端）
libs/media/ffmpeg/          FfmpegCliDecoder（M2 过渡：ffmpeg 子进程解码）
libs/luminous-viz/         原 Luminous 的 core（AudioAnalyzer）+ render（VolumeRenderer/FeatureMapper/shaders），见 NOTICE.md
libs/viz/                  （待 M5：LuminousModel 数据驱动映射）
apps/LuminousPlayer/       JUCE 应用：M2 真实播放（PlayerEngine/JuceAudioOutput）+ LuminousVizView + lp-audio-selftest
apps/lp-cli/               lp-cli
tests/unit/                lp_unit_tests
scripts/                   fetch_juce.ps1 / gen_test_media.ps1 / gen_m2_tones.ps1 / verify_m2.ps1
Docs/                      PRD、设计包、字体、依赖清单
```