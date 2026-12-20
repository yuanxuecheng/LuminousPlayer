# Luminous Player

macOS 空间音频（沉浸式）播放器。Windows 上开发：C++20 内核 **ImmersiveCore** + JUCE 外壳 + `lp-cli` headless 工具。

设计输入：`Docs/Luminous-Player-PRD.md`（v1.3）、`Docs/mastergo-design-pack/mastergo/`（v1.2 黑金设计包）。

## 当前状态（M0 + M1 过渡探针 + M2 过渡解码/通道映射/输出 + M3 JOC 渲染 + A05 设备与房间 + A01 最近播放 + M4 HOA + M5 ISA 驱动可视化 + M6 音频主时钟与视频预览 + M8 首次引导与无障碍 + M9 工程文件 + M10 开源许可页 + M11 崩溃恢复与全样片回归 + M13 设置持久化与输出设备选择 + M14 本地日志与诊断打包 + M15 A02 主音量与静音控制 + M16 A05 声学回环延迟校准 + M17 工程校准同步与状态条）

| 模块 | 状态 | 位置 |
|---|---|---|
| 环境自检脚本 / 依赖清单 | ✅ | `Docs/Luminous-Player-deps/` |
| git 仓库初始化 + `.gitignore` | ✅ | 根目录 |
| ImmersiveCore 独立库（布局/通道映射/决策矩阵/Session 状态机/ISA 分析器） | ✅ 自测 38/38 | `libs/immersive-core` |
| lp-core（JSON 解析 + 日志） | ✅ | `libs/core` |
| M01 过渡探针 `FfprobeCliProbe`（ffprobe JSON → MediaInfo）+ **M1 码流级/容器级 JOC 检测**：MP4/MOV 解析 `ec-3`→`dec3` 盒、MKV 解析 `A_EAC3` CodecPrivate；ffmpeg CLI 抽取 ≤1 s E-AC-3 裸流 → 逐 syncframe 解析头部至 addbsi（`flag_ec3_extension_type_a` + `complexity_index_type_a`，ETSI TS 102 366 / TS 103 420）；码流+容器一致给 HIGH，冲突只信码流级并告警 `WARN_JOC_CONFLICT`，单字节 addbsi 的假 flag 不判 JOC（`WARN_JOC_MALFORMED`） | ✅ | `libs/media/probe`（`eac3_bitstream.{h,cpp}`） |
| `lp-cli probe`（文本/JSON 均输出 JOC 证据明细：码流级/容器级/交叉一致/complexity_index） | ✅ | `apps/lp-cli` |
| M03/M07/M10 过渡实现：`FfmpegCliDecoder`（调用 ffmpeg 进程解码 f32le → planar）+ `lp::WavWriter`（32-bit float WAVE_FORMAT_EXTENSIBLE 多声道）+ Mock 平台后端（`MockAudioOutput` / `NullCapture` / `MockSignalDecoder`） | ✅ | `libs/media/ffmpeg`、`libs/core`、`libs/platform/mock` |
| `lp-cli decode`（Session + 探针 + 解码 + 通道映射 + Mock 输出/WAV） | ✅ | `apps/lp-cli` |
| M2 端到端验证脚本（逐声道主频校验） | ✅ 4/4 PASS | `scripts/verify_m2.ps1` |
| lp_unit_tests（JSON / 探针解析 / WAVE 掩码 / WavWriter / Mock / 布局命名映射 / EC-3 addbsi + dec3 + 真实帧注入 JOC 端到端 / M5 ISA→可视映射 / M6 视频同步策略 / M8 声场摘要 / M9 工程文件 / M15 音量模型 / M16 回环校准模型 / M17 工程回环校准字段） | ✅ 46/46（1090 checks） | `tests/unit` |
| JUCE 8.0.4（浅克隆 gitee 镜像） | ✅ | `libs/third_party/JUCE`（不入库） |
| JUCE 应用外壳（A01 欢迎 + A02 主界面，v1.2 黑金） | ✅ | `apps/LuminousPlayer` |
| GUI 真实播放（M2 接入）：`PlayerEngine` + `JuceAudioOutput`（Windows WASAPI 真实设备；无设备回退 Mock）；A02 指标（LUFS/12 通道/扩散度/球体射线）全部来自真实 `MeterFrame` | ✅ | `apps/LuminousPlayer/Source/{PlayerEngine,JuceAudioOutput}.*` |
| `lp-audio-selftest` 无界面音频输出自检（真实设备 → Session → ISA） | ✅ PASS | `apps/LuminousPlayer/Source/AudioSelfTest.cpp` |
| 可视化（原 Luminous 成型方案 + **M5 ISA 驱动**）：默认视图即原 Luminous 的 `AudioAnalyzer` + `VolumeRenderer` 体积光线步进（GL 4.1 core，HDR RGBA16F）多球声像可视化，暖黑金房间接入 A02 中区，真实音频经 Session PCM 抽头驱动；**M5 已接入**：`VizIsaMapper` 把同一份 `ic::MeterFrame` 映射到 `VolumeParams`——`posA`=声场能量重心 E 方向（单位球 ×1.35 m）、`energyA`=非 LFE 总能量 P 的 -60…0 dB→0…1、`diffusion`=D、逐扬声器射线/LFE 光池=12 槽位 RMS 电平、`correlation`=有信号通道对最小 r（shader 中 r>0.8 球体收缩、r<-0.5 边缘红色脉冲告警）；31 子带球簇仍由原 Luminous 子带分析驱动，不伪造 ISA 不提供的子带信息。暂停时不覆盖 ISA 值，由静音帧自然衰减。顶栏「视图：体积渲染 ⇄」/「视图：经典金球·对照 ⇄」按钮或 `V` 键随时切换（默认启动为体积渲染；`--classic` 仅用于强制经典金球对照/诊断截图）。视图底部常驻口径提示「位置=声道方位 · 亮度=电平 · 颜色=频段」，经典金球明确标注为整体能量/扩散参照、不用于逐声道定位。界面左上角品牌名统一为 **Luminous Player**（A01/A02） | ✅ 实机合成截图 `design/screenshots/a02_luminous_multiball_demo.png`（默认体积渲染、Luminous 多球形态 + 暖黑金房间）、`a05_persisted_joc_514.png`（仅 Ltf 有信号时顶部左前出现单光团，对应 Ltf 电平条起表）、`m5_isa_tfl_714.png`（真实 TFL 片段 JOC 7.1.4 播放中：ISA 能量重心把绿色声像十字移到左前上方，与紫色 Ltf 球簇/电平条一致） | `libs/luminous-viz`、`apps/LuminousPlayer/Source/LuminousVizView.*`、`VizIsaMapper.h` |
| A03 演示全屏（PRD §6.9 / §7.5 / §7.8 / §7.9）：`F` 或点击顶栏整体区域进入（`--present` 启动即进入），隐藏全部控件仅保留可视化 + 左上巨型时间码/标题 + 右上布局/渲染标识 + 细节金线；3 s 无鼠标移动隐藏光标；ESC/F 退出，Space 播放暂停，←/→ ±5 s，V 切视图。体积渲染路径的文字由 `LuminousVizView` 用 GL 纹理叠加合成进帧（Windows 上 JUCE OpenGLContext 是独立原生子窗口，会遮挡普通 JUCE 兄弟组件） | ✅ 截图 `design/screenshots/a03_presentation_{classic,volume_gl}.png` | `MainComponent.{h,cpp}`、`LuminousVizView.{h,cpp}` |
| A07 工程模式·分析（PRD §7.5 / §7.9）：`Cmd/Ctrl+Shift+E`（或 `--engineering` 启动参数，仅进入播放页时）切换；全窗自绘——12 通道电平条（-60..0 dBFS 映射，-6 dBFS 参考线）、12×12 通道相关矩阵（反相 r<-0.5 标红、对角线金色渐变）、响度与声场（Momentary/Short-term/Integrated LUFS、True Peak dBTP（ISA 4× 过采样）、LRA（短时响度 10–95 分位）、扩散度、能量重心方位/仰角）、检查结果（无信号通道 / 反相通道 / 峰值余量 / 欠载，全部由真实 `ic::MeterFrame` 推导）、内容信息与处理状态。**已移除可见「导出报告 / CSV」指标导出按钮**；仅保留几乎隐藏的调试快捷键 `Ctrl/Cmd+Alt+Shift+D`，导出 `文档/LuminousPlayer/reports/luminous_diagnostics_<stamp>.json`（`reportType=diagnostic-log`，含文件探针/解码/JOC 渲染日志/播放设备信息与当前帧指标附录，非主功能）。`PlayerEngine::latestSlotMeter()` 把渲染通道顺序的 MeterFrame 重排为 12 槽位（含相关矩阵上三角）。**M4 HOA 已接入**：`ic::MeterFrame` 尾部追加二阶 HOA 9 系数（ACN/N3D：W/Y/Z/X/XY/YZ/Z2/XZ/X2-Y2），`Session` 从分析器复制、`PlayerEngine` 槽位帧同步复制；A07「响度与声场」显示 9 系数及坐标说明（X 前 / Y 左 / Z 上），诊断导出 `metrics.spatial.hoa` 写入 `order=2, normalization=N3D, orderLabels, values`；`ic_selftest` 新增会话级 HOA 断言（L/R 对称时 W>0、X>0、Y≈0） | ✅ 截图 `design/screenshots/a07_diag_shortcut.png`、`a07_hoa_demo.png` | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}`、`libs/immersive-core/include/ic/meter_frame.h`、`src/session.cpp` |

| **M6 音频主时钟（ClockMaster 基础）**：`ic::Session::positionUs()` 从「解码/预卷进度」改为「输出回调实际消费帧数」，播放中扣除驱动报告延迟帧数；暂停/Seek 精确停在目标位置。解决此前解码线程预卷 200 ms + 环形缓冲填充导致 UI 进度条/可视化领先发声数百毫秒的问题。`ic_selftest` 新增起播位置为 0 断言（38/38，1854 checks；`lp_unit_tests` 20/20，934 checks） | ✅ 单测 + 实机播放正常 | `libs/immersive-core/src/session.cpp` |
| **M6 视频预览（左栏 232×232 动态封面，PRD §6.6）**：新增 `VideoPreview`（ffmpeg 子进程输出 232×232 RGB24 rawvideo @12 fps，独立线程按音频主时钟节流：超前 >80 ms 等待、落后 >80 ms 丢帧；Seek/大跳变重开 ffmpeg `-ss pos-0.05` 精确跟随）；`PlayerSnapshot` 新增 `hasVideo/videoCodecName`；`MainComponent` 打开带视频流文件时启动，左栏「封面」圆角绘制真实视频帧，无视频时保持同心圆装饰；A02 中区仍为可视化，不改变布局。同步重启策略抽为纯函数 `VideoSyncPolicy.h`（大跳变 >0.60 s / 跳回流起点之前 / 持续落后流 >1.20 s 触发重启，重启后 2.5 s 启动宽限期，修复 ffmpeg 启动/Seek 首帧未到时反复重启的活锁）；新增 `tests/unit/test_m6_video.cpp` 6 用例，`lp_unit_tests` 26/26（953 checks）。实机验证 `channelcheck-ddplus_480.mp4`：播放 00:06 左栏为对应线稿帧，点击进度条 Seek 到约 60% 后时间码 00:50、左栏为 50 s 处明亮房间帧（与 ffmpeg 参考帧一致） | ✅ 单测 + 实机截图 `build/testmedia/_m6_seek_ui_fixed.png`（临时，未入库） | `apps/LuminousPlayer/Source/{VideoPreview,VideoSyncPolicy,MainComponent,PlayerEngine}.*` |
| **M8 首次引导、焦点环、全键盘可达与播放文字摘要（PRD §7.9 无障碍 / 适老化）**：首次无参启动（`!firstRunDone`）自动弹出三步向导——① 选择从哪里出声音（2.0 / 5.1 / 7.1.4 三张场景卡，含真实内置布局扬声器点投影）② 设备信息 + 布局声道 chips + 逐只试音（复用 A05 880 Hz 真实试音队列；设备未覆盖声道如实灰显「设备未覆盖」，不伪装出声）③ 设置完成摘要 +「开始聆听」；可选择跳过，完成/跳过写入 `%APPDATA%\LuminousPlayer\settings.json` 的 `firstRunDone=true`，再次启动不再弹出。全部交互支持鼠标与键盘（`Tab`/`Shift+Tab` 焦点环 1.5 px 金 + 3 px 金光、方向键、`1–3`、`Enter`/`Space`、`Esc`）。`MainComponent` 新增 `FocusTarget`/`collectFocusTargets`/`moveKeyboardFocus`/`activateFocusedTarget`/`paintFocusRing`，覆盖引导、欢迎页、播放页（播放/暂停、视图切换、播放方式、声音从哪里出来、返回首页、全屏）、A04/A05/A07；A07 工程模式翻页改为 `M` 键，`Tab` 用于焦点轮转。新增嵌套 `juce::AccessibilityHandler`（group，press/toggle actions，动态 title/description/help）与 `accessibleTitle/accessibleDescription`（引导步骤、欢迎页最近播放、播放页曲目/状态/布局/引擎/声场摘要/12 通道电平数值/当前焦点标签），引导切换/完成/跳过与页面切换调用 `postAnnouncement` 播报，播放时每秒 `notifyAccessibilityEvent(valueChanged)`。新增纯函数 `apps/LuminousPlayer/Source/SpatialSummary.h`（`lp::ui::SpatialSummaryInput` / `spatialDirectionUtf8` / `buildSpatialSummaryUtf8`）与 `PlayerSnapshot::energy[3]`（`PlayerEngine` 从 `ic::MeterFrame::energy` 抓取、重置并复制）；播放页右栏「声场一句话」按能量重心方向与扩散度阈值给出摘要（`d≥0.85` 分布较均匀 / `0.60≤d<0.85` 偏向某方向 / `d<0.60` 集中在某方向），暂停/完毕自动加前缀，无会话/静音有专属提示；实测真实 TFL JOC 7.1.4 片段显示「能量集中在左前方，扩散度 0.08」。引导字号按适老化放大（标题 30、副标题 16.5、场景卡标题 22、按钮 16.5、摘要 20/21）。`lp_unit_tests` 新增 `tests/unit/test_m8_accessibility.cpp` 5 用例，31/31（967 checks）；`ic_selftest` 38/38（1854 checks） | ✅ 截图 `design/screenshots/m8_onboarding_step1_scene.png`、`m8_onboarding_step2_tone.png`、`m8_onboarding_step3_done.png`、`m8_onboarding_focus_ring.png`、`m8_player_focus_ring.png`、`m8_tfl_spatial_summary.png` | `apps/LuminousPlayer/Source/{MainComponent,PlayerEngine,SpatialSummary}.*`、`tests/unit/test_m8_accessibility.cpp` |
| **M9 `.lumenproj` 工程文件（PRD §6.11）与标记**：`lp-core` 新增 `lp/project_file.{h,cpp}`（标准 XXH64 与流式文件哈希、`lumen.project/1` 全字段 JSON 序列化/解析与校验、`checkProjectMedia` 四态）；`lp-cli` 新增 `project-hash <media>`、`project-check <file.lumenproj> [--json]`（实测 TFL 片段 `xxh64:1bc62b3dfe934773`，`state=match`）。GUI：`Ctrl/Cmd+S` 保存工程 / `Ctrl/Cmd+Shift+S` 另存 / `Ctrl/Cmd+O`、拖放或命令行参数打开 `.lumenproj`；打开时恢复目标布局与引擎偏好，媒体 hash 不一致时状态条持续提示「工程提示：文件已变更，映射可能失效（hash 不一致）」；保存真实写入媒体 hash/时长、引擎偏好与解析、布局预设与扬声器表、设备 UID/名称/通道/采样率、三层 channelMap、analysis/viz/calibration、标记；播放页 `M` 打开「添加标记」对话框（真实 TextEditor 支持中文输入法，Enter 保存 / Esc 取消），标记随工程保存，已有工程时自动写回。隐藏诊断导出新增 `project` 段（工程路径/名称/hash/标记）。`lp_unit_tests` 新增 `tests/unit/test_m9_project.cpp` 6 用例，37/37（1036 checks）。实机验证（真实 TFL 30 s 片段）：打开含 1 条标记的工程 → `M` 弹出标记对话框（默认备注 `标记 00:09`）→ Enter 后 Toast「已添加标记并保存工程：00:09」，写回工程文件 `markers=2`（`t=3.5` 初始标记 + `t=8.62` 新标记）、媒体 hash 一致、12 声道扬声器表/设备名 `Windows Audio/扬声器 (Conexant ISST Audio)`/2 ch 映射完整；另用错误 hash 工程启动，状态条持续显示金色「工程提示：文件已变更，映射可能失效（hash 不一致）」。`lp-cli project-check` 复核保存后的工程 `state=match, markers=2` | ✅ 截图 `design/screenshots/m9_marker_dialog.png`、`m9_marker_saved.png`、`m9_project_hash_changed.png` | `libs/core/{include/lp,src}/project_file.*`、`apps/LuminousPlayer/Source/MainComponent.{h,cpp}`、`apps/lp-cli/src/main.cpp`、`tests/unit/test_m9_project.cpp` |
| **M10 开源许可页（部分实现）**：欢迎页右下角新增「开源许可」入口，打开 900×680 黑金对话框，逐项列出 JUCE 8（双许可 AGPLv3/商业）、Luminous 可视化内核（AGPLv3）、OpenJOC 0.22.1（Apache 2.0）、FFmpeg/FFprobe（GPLv3 本机构建，外部调用，不静态链接）、思源黑体/思源宋体与 JetBrains Mono（OFL 1.1），并声明非 Dolby 认证产品与商标归属；新增 `THIRD_PARTY_NOTICES.md` 与 `licenses/`（JUCE / OpenJOC / FFmpeg / 三份 OFL 原文），Esc/关闭按钮可关，焦点环与无障碍描述覆盖。macOS 签名/公证/DMG 仍需在 Mac 上执行，尚未做 | ✅ 实机截图 `design/screenshots/m10_license_dialog.png` | `apps/LuminousPlayer/Source/MainComponent.{h,cpp}`、`THIRD_PARTY_NOTICES.md`、`licenses/` |
| **M11 崩溃恢复与全样片回归（PRD §6.13）**：播放中每 5 s 写一次 `%APPDATA%\LuminousPlayer\recovery.json`（macOS 为 Application Support 同目录；字段 mediaPath/projectPath/posSec/durationSec/trackName/savedAt），自然播完清除，返回欢迎页时落盘当前进度；下次无参启动若存在有效恢复点，欢迎页右上角显示「继续上次播放 HH:MM · 文件名 →」，点击/焦点激活/按 `R` 可续播（有工程路径时先恢复 `.lumenproj` 再 Seek 到原位置）；真实 TFL 30 s 样片实测：播放约 11 s 后强杀进程模拟崩溃 → `recovery.json` 留存（`posSec≈6.35` 首次落盘）→ 重启欢迎页显示恢复条 → 按 `R` 直接续播到 00:11→00:13 且进度条/画面正常。新增 `scripts/test_all_media.ps1` 全样片回归脚本：对 `test-media/` 全部 16 个真实文件逐一 `probe --json` + 2 s `decode --json`，结果 14 个有音轨文件全部 PASS（含 TrueHD-Atmos、EAC3-JOC MP4/MKV、EAC3 5.1 MKV、AAC 立体声），2 个无音轨 MP4 按预期 SKIP（探针 exit 3、无音频轨）；报告输出 `build/testmedia/full_media_report.tsv` | ✅ 实机截图 `design/screenshots/m11_welcome_resume.png`、`m11_resumed.png`；全样片 16/16 无失败 | `apps/LuminousPlayer/Source/MainComponent.{h,cpp}`、`scripts/test_all_media.ps1` |
| **M15 主音量滑杆与静音（PRD §7.5 / A02）**：`VolumeModel.h` 提供音量纯函数（`clampVolume` 非法/NaN 回退 1.0、`effectiveMasterGain` 静音→0、`stepVolume` 5% 步进、`sliderOffsetToVolume`、`volumePercent`）；`JuceAudioOutput::setMasterGain` 以原子目标值在音频线程块内线性平滑施加输出端主增益，A05 试音路径不受影响，LUFS/电平等源内容指标不变；`PlayerEngine` 新增 `setVolume/volume/setMuted/isMuted`。A02 控制条右侧新增 120 px 音量滑杆、矢量喇叭、百分比（静音显示「静音」）与静音按钮（点击/拖拽立即生效并 Toast，拖动到 >0 自动取消静音）；播放页 `↑/↓`（焦点在滑杆时 `←/→`）按 5% 调整，静音按钮与音量滑杆纳入 Tab 焦点环与无障碍描述；`settings.json` 持久化 `volume`/`muted`（缺省 1.0/未静音）。`lp_unit_tests` 新增 `tests/unit/test_m15_volume.cpp` 4 用例，41/41（1058 checks）。真实 TFL 30 s JOC 7.1.4 样片实机验证：点击 40% → 拖拽 65% → 静音保留 65% → 方向键 ↑×2 到 75% → 重启沿用 75%。另用 `H264_EAC3.mkv` 经 `CABLE Input (VB-Audio Virtual Cable)` 输出并由 FFmpeg dshow 录 `CABLE Output` 实测真实输出电平：100% 平均 -41.2 dB / 峰值 -24.1 dB，50% 平均 -47.2 dB / 峰值 -30.2 dB（准确 -6.0 dB），静音平均 -91.0 dB / 峰值 -90.3 dB（底噪） | ✅ 截图 `design/screenshots/m15_volume_{default100,click40,drag65,muted,keyboard75,persisted75}.png` | `apps/LuminousPlayer/Source/{VolumeModel.h,JuceAudioOutput,PlayerEngine,MainComponent}.{h,cpp}`、`tests/unit/test_m15_volume.cpp` |
| **M17 工程文件回环校准同步与状态条（PRD §6.5.3 / §6.11）**：`lp::Project` 的 `calibration` 段新增 `loopbackDelayMs`（缺省 -1 表示未校准）、`loopbackCorrelation`、`loopbackInput` 字段并做范围校验（延迟 -1..2000 ms、相关 0..1）；GUI 保存 `.lumenproj`（`Ctrl/Cmd+S`、标记自动写回等路径）时写入当前 M16 回环校准结果，打开工程时优先恢复工程内校准（旧工程缺省 -1 时保持当前设置）；A02 底部状态条在驱动报告延迟后新增 `· 回环 X ms`（已校准）或 `· 未校准`。`tests/unit/test_m9_project.cpp` 扩展往返字段断言并新增旧版工程缺省字段用例，`lp_unit_tests` 46/46（1090 checks）。真机验证：打开含 `loopbackDelayMs=77.7 / correlation=0.91 / input=CABLE Output` 的工程 → 状态条显示 `回环 77.7 ms`、A05 显示 `回环实测 77.7 ms · 相关 0.91`；运行中篡改磁盘工程校准字段后按 `M` → Enter 添加标记触发真实保存，工程文件写回内存中的 77.7/0.91/CABLE Output（markers=3）；无校准设置启动时状态条显示 `未校准` | ✅ 截图 `design/screenshots/m17_project_calibrated.png`、`m17_a05_project_cal.png`、`m17_status_uncalibrated.png`、`m17_marker_saved.png` | `libs/core/{include/lp,src}/project_file.*`、`apps/LuminousPlayer/Source/MainComponent.cpp`、`tests/unit/test_m9_project.cpp` |
| **M16 A05 声学回环延迟校准（PRD §7.5 / §6.12）**：新增纯算法 `CalibrationModel.h`（0.15 s 800→3200 Hz 线性扫频 + 15 ms 升余弦淡入淡出；块平均降采样归一化互相关检测，去直流/滑窗能量，阈值 0.22，按输入块时间戳映射采集时刻，`computeLoopbackDelayMs` 换算回环延迟，有效范围约 -2..2000 ms）；新增 `LoopbackCalibrator.{h,cpp}`（独立线程临时打开 1 输入 0 输出回环输入采集设备：预热 200 ms → 全物理通道同发扫频（绕过主音量/静音）→ 等待扫频完成 + 多采 1.05 s → 互相关检测并换算延迟；支持原子取消）；`JuceAudioOutput` 新增 `startCalibrationChirp/stopCalibrationChirp/calibrationChirpActive/calibrationChirpOutputStartSec` 及驱动延迟读取；`PlayerSnapshot` 新增 `loopbackRunning/loopbackDone/loopbackFailed/loopbackDelayMs/loopbackCorrelation/loopbackInputSampleRate/loopbackInputName/loopbackMessage`，`PlayerEngine` 新增 `inputDevices/startLoopbackCalibration/cancelLoopbackCalibration/resetLoopbackCalibration`。A05 右下面板改为「延迟校准」：单独展示驱动报告延迟（如「驱动延迟 10.7 ms · 2ch · 48 kHz」，注明非回环实测）；回环输入设备下拉（向上展开，最多 8 行）、状态行（运行中/失败原因/成功时「回环实测 X ms · 相关 0.xx」/尚未校准）、「开始回环校准 / 重新回环校准 / 取消校准」与「重读驱动延迟」按钮；校准期间禁止切设备/试音/布局卡/应用，仅允许取消或 Esc；成功后 `settings.json` 写入 `loopbackDelayMs`、`loopbackCorrelation`、`loopbackInput`，失败/取消不覆盖上次成功设置；`loadSettings` 校验恢复。新增 `tests/unit/test_m16_calibration.cpp` 4 用例（扫频长度/幅值/首尾淡入淡出；48 kHz→44.1 kHz + 噪声 + DC 偏置 + 延迟检测；静音/白噪声不误判；输入块时间戳与回环延迟换算）。`lp_unit_tests` 45/45（1079 checks）。**真机验证**：本机枚举 4 台输入设备（`CABLE Output`、`内装麦克风`、`Waves SoundGrid Line In`、主声音捕获），输出切到 `CABLE Input (VB-Audio Virtual Cable)` 后以 `CABLE Output` 回环，实测约 95.8–108.4 ms、相关 0.96–1.00（含虚拟线缆自身缓冲与约一个输入块量级时间映射误差；本机 VB-Cable 注册表内部延迟 7168 样本 ≈149 ms，量级相符）；内置麦克风作为回环输入时检测失败并显示「未检测到回环扫频信号（请确认输出已路由到该输入，且输入电平不过低）」，旧校准设置保留；重启沿用上次成功输入与结果；取消后保留旧结果且进程存活 | ✅ 截图 `design/screenshots/m16_a05_initial.png`、`m16_input_menu.png`、`m16_output_menu.png`、`m16_running.png`、`m16_done.png`、`m16_fail.png`、`m16_cancel.png`、`m16_persisted.png` | `apps/LuminousPlayer/Source/{CalibrationModel.h,LoopbackCalibrator,JuceAudioOutput,PlayerEngine,MainComponent}.{h,cpp}`、`tests/unit/test_m16_calibration.cpp` |
| **M14 本地日志与一键诊断打包（PRD §6.14）**：新增本地按天滚动日志 `%APPDATA%\LuminousPlayer\logs\luminous_YYYY-MM-DD.log`（macOS 为 `~/Library/Logs/LuminousPlayer/`），格式 `[时间] 模块|ui|播放位置|事件`，自动清理超过 7 天的旧日志，只记本地事件不记文件内容、不联网上传；记录启动/打开成功失败/播放方式切换/恢复续播/诊断导出等。工程模式 A07 隐藏诊断导出扩展：`Ctrl/Cmd+Alt+Shift+D` 仍导出 JSON；新增 `Ctrl/Cmd+Alt+Shift+Z`（或 A07 内单键 `Z`，无可见按钮）调用 `exportDiagnosticZip()`，先导出最新诊断 JSON，再把最新日志 + 诊断 JSON + 设备/会话快照文本打成 `文档/LuminousPlayer/reports/luminous_diag_bundle_<stamp>.zip`。实机验证：A07 单键 Z 生成 4634 字节 zip，解压含 `diagnostics/luminous_diagnostics_20261220_070231.json`、`logs/luminous_2026-12-20.log`、`snapshot/luminous_snapshot_20261220_070231.txt`，底部显示「已打包诊断：…zip（3 项）」；旧日志清理实测 9 天前文件自动删除 | ✅ 截图 `design/screenshots/m14_diag_zip.png`；zip 结构实测 | `apps/LuminousPlayer/Source/MainComponent.{h,cpp}` |
| **M13 设置持久化与引导默认引擎选择（PRD §6.13）**：首次引导第 3 步新增「播放方式」三按钮（自动（推荐）/ 沉浸渲染 / 系统渲染，支持点击、Tab 焦点、数字键 1–3、VoiceOver 描述与播报），完成时应用 `setEnginePreference` 并随 `settings.json` 保存 `engineMode`（`auto`/`immersive`/`system`）；A04 对话框应用播放方式后立即 `saveSettings()`，下次启动 `loadSettings()` 先恢复 `engineMode` 再打开媒体/工程；实测引导选「沉浸渲染」后 settings 写入 `{"targetLayout":"7.1.4","engineMode":"immersive","firstRunDone":true}`，重启打开真实 TFL 30 s 样片 → ⚙ 对话框「沉浸渲染」选中、底部「当前 Engine A · 已按你的设置强制使用 Engine A」。**M13 输出设备选择实装**：`JuceAudioOutput` 枚举当前设备类型（Windows WASAPI 共享 / macOS CoreAudio）全部真实输出设备（名称、UID、可用通道数、标称采样率），`AudioDeviceSetup` 尝试激活设备声明的全部物理输出通道 + 48 kHz + 512 帧；`PlayerEngine::setOutputDevice` 安全释放 Session 后切换并重开当前文件、保持播放位置（JOC 异步准备期间通过 `pendingSeekSec` 在就绪后自动落地）；A05 顶栏新增「输出设备 ▾」下拉与「刷新」，首次引导第 2 步设备卡新增「选择设备 ▾」（同一黑金下拉列表，支持 Tab 焦点与 VoiceOver），切换后立即持久化 `outputDeviceUid`/`outputDevice` 到 `settings.json`，重启恢复，设备缺失时回退系统默认并在 A05 底部提示。实测本机 4 台真实设备（`扬声器 (Conexant ISST Audio)`、`CABLE Input (VB-Audio Virtual Cable)`、`CABLE In 16ch (VB-Audio Virtual Cable)`、`扬声器 (Waves SoundGrid)`，均为 2 ch · 48 kHz）：TFL JOC 7.1.4 播放至 00:08 暂停 → A05 切到 CABLE Input → 当前文件按新设备重开并保持 00:08，再点播放恢复 PLAYING/电平起表；重启沿用 CABLE Input（下拉金色选中点正确）；把 `outputDeviceUid` 改为不存在设备重启 → 回退系统默认且 A05 提示「上次选择的输出设备不可用，已回退系统默认设备」。 | ✅ 截图 `design/screenshots/m13_onboarding_engine.png`、`m13_engine_persisted.png`、`m13_output_device_{onboarding,menu,switched,persisted,fallback}.png` | `apps/LuminousPlayer/Source/{MainComponent,PlayerEngine,JuceAudioOutput}.{h,cpp}` |
| A08 工程模式·通道映射（PRD §7.3 / §7.5 / A08）：工程模式顶栏页签「分析 / 通道映射」（`M` 键切换；`Tab` 用于焦点轮转），居中 980×680 卡片展示真实的「渲染布局 → 内部分析 → 设备输出」三层 `ic::ChannelMap`：逐路显示渲染通道、ISA 槽位、设备 OUT 口与匹配状态（匹配 / 偏移 / 名称不符 / 未输出 / 静音），底部汇总未路由通道（如 Windows 测试设备仅 2 通道时如实提示 4 路未输出），支持导出通道映射 CSV | ✅ 截图 `design/screenshots/a08_channel_map_file.png`（真实 `channelcheck-ddplus_480.mp4`） | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}` |
| A04「播放方式」对话框（PRD §7.5 / §7.8）：播放页顶栏 ⚙ 打开 720×560 三卡（自动 / 沉浸渲染 / 系统渲染，自动带「推荐」徽章）；点击「应用」调用 `PlayerEngine::setEnginePreference` → `ic::Session::switchEngine`（Auto 走决策矩阵，Immersive 强制 Engine A，System 强制 Engine B），不重建解码器、保持播放位置；顶部 Toast 提示切换结果与 `ic::reasonTextZh` 中文理由（2.8 s 自动消失），底部显示当前引擎/决策理由与「当前文件：容器 / 编码」；对话框打开时隐藏原生 GL 体积渲染子窗（避免遮挡自绘面板），关闭后恢复。Windows 开发版 Engine B 为逻辑切换（实际仍由 A 链路出声，界面如实标注） | ✅ 截图 `design/screenshots/a04_playback_mode.png`、`a04_switch_toast.png`（真实 `channelcheck-ddplus_480.mp4`） | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}`、`ic::Session::decision()` |
| A05「声音从哪里出来」设备与房间（PRD §7.5 / 画板 `A05_DeviceRoom.svg`）：A02 左栏底部固定入口按钮打开 980×700 黑金对话框，6 张布局卡（2.0/5.1/7.1/5.1.4/7.1.4/自定义（待开放，点击如实提示）），每卡用 `ic::makeBuiltinLayout` 真实方位/仰角投影绘制声场示意；「逐只试音」按 12 个真实通道名槽位逐只播放 880 Hz 正弦（1.1 s + 0.1 s 间隔，15 ms 淡入淡出，直接写入当前输出设备的物理通道；设备未覆盖声道变灰并给出真实未覆盖提示，不可点出声）；「延迟校准」同时展示驱动报告延迟（`latencyFrames/sampleRate`，注明非回环实测）与 M16 声学回环校准（选择回环输入设备后播放扫频/互相关检测，实测值与上次成功输入持久化到 `settings.json`；「重读驱动延迟」仅刷新驱动报告值，「重新回环校准」重新检测）；「应用」调用 `PlayerEngine::setTargetLayout`，保存到 `%APPDATA%\LuminousPlayer\settings.json`（下次启动自动沿用），并暂停重开当前文件/演示以新目标布局重建会话并恢复原播放位置（Mock 演示按所选布局真实生成通道；JOC 文件按新预设重新调用 OpenJOC 渲染并重建缓存；非 JOC 文件不做上混，Toast 如实提示实际渲染布局）。**实测**：`channelcheck-ddplus_480.mp4`（EAC3 5.1）切 5.1.4 后 Toast「目标布局已设为 5.1.4（10 只音箱）；当前文件实际渲染 5.1(side)（不做上混）」；Dolby 官方 7.1.4 测试音 TFL 30 s 片段切 5.1.4 后 OpenJOC 兼容渲染完成（缓存 WAV `ch7 TFL RMS -21.39 dB`，12→10 声道重排正确），实机播放时 `Ltf` 电平条真实起表、状态 `PLAYING`；重启后直接打开 TFL 片段自动沿用 5.1.4（左栏「全景声 JOC · 5.1.4」、底部 `渲染布局 5.1.4 (10 ch)`、A05 已选 5.1.4 且无「待应用」） | ✅ 截图 `design/screenshots/a05_room_dialog.png`、`a05_speaker_tone.png`、`a05_select_514.png`、`a05_apply_toast.png`、`a05_joc_514_playing.png`、`a05_persisted_joc_514.png`、`a05_persisted_dialog.png` | `MainComponent.{h,cpp}`、`PlayerEngine.{h,cpp}`、`JuceAudioOutput.{h,cpp}`、`ic::makeBuiltinLayout` |
| A01 欢迎页 · 最近播放（PRD §7.5 画板 `A01_Welcome.svg`）：真实读取成功打开过的文件记录（最多 3 条，按最近打开排序，去重，文件不存在自动剔除），持久化到 `%APPDATA%\LuminousPlayer\recent.json`（macOS 为 Application Support 对应目录）；卡片显示文件名、实际渲染布局 + 类别（空间音频/多声道/立体声）、时长，点击重新打开，找不到文件时移除并提示；按实际条数居中排布（286×116）。实测：依次打开 `channelcheck-ddplus_480.mp4`、TFL 30 s 片段、`H264_EAC3.mkv` 后返回欢迎页显示 3 张真实最近卡，点击第一张成功重开（JOC 7.1.4 播放中 `Ltf` 起表） | ✅ 截图 `design/screenshots/a01_recent_cards.png` | `MainComponent.{h,cpp}` |
| 可读性（中老年发烧友）：`Theme.h` 统一字号下限——正文/标签/数值最小 13 px、标题最小 14 px，并整体微放大 6%（`sans/serif/mono` 统一生效）；A02/A07/A08 实机截图复核无溢出 | ✅ 截图 `design/screenshots/a02_real_channelcheck.png` 等 | `Theme.h` |
| 真实测试样片：`test-media/`（`atmos/`、`surround/`、`general/`）存放从 FFmpeg samples、Dolby OTT Kit / Dolby Developer / Heimkino Atmos 测试页、test-videos、Jellyfin、samplelib 下载的真实 MP4/MKV/MKA，含 Dolby 官方 E-AC-3 JOC 样片与 7.1.4 测试音：`dolby_official_livingroom_atmos_720p.{mp4,mkv}`、`dolby_official_voices_ddp_joc_audio.mp4`、`dolby_official_test_tones_7_1_4_atmos.mp4`、`dolby_official_test_tones_7_1_4_TFL_30s_excerpt.mp4`、`dolby_official_amaze_atmos.mp4`、`dolby_developer_{shattered,universe_fury2}_atmos.mp4`；`test-media/README.md` 记录来源、探测结果、SHA-256、渲染结论与授权说明；媒体本体不入库（`.gitignore`） | ✅ `lp-cli probe` 全部验证（JOC MP4 交叉一致、置信度 HIGH） | `test-media/README.md` |
| 可视化房间环境贴合暖黑金 UI：`volume.frag` 的房间框线/FRONT 字/低音音箱/地板网格/LFE 光池/背景空气改为暖黑底 + 古铜金发丝线 + 极淡铜金径向微光与室内薄暖雾（`RenderCoreGl.h` 兜底底色同步）；声像球与扬声器分区分色保持原 Luminous 规则不动；非体素化，保留解析式盒边界薄雾 | ✅ 截图 `design/screenshots/a02_warm_room_channelcheck.png` | `libs/luminous-viz/render/shaders/volume.frag`、`render/src/RenderCoreGl.h` |
| **M3 JOC 渲染（OpenJOC 过渡后端，如实区分对象渲染/兼容渲染）**：`lp::OpenJocCliDecoder`（`ic::IDecoder` 实现）用 ffmpeg 抽 E-AC-3 裸流 → `openjoc render-joc --layout 7.1.4` 整段渲染为 48 kHz / 12 ch f32 WAV（按 WAVE `dwChannelMask` 重排为项目 7.1.4 规范顺序）。**关键修正**：OpenJOC 0.22.1 默认强制 compatibility renderer；本产品显式先尝试对象声像（`OPENJOC_POINT_PANNING=objects`），若上游报需要 OAMD 绑定则同流降级兼容渲染，并把实际 profile/binding/panning 写入缓存侧车 `.meta`/`.log`；缓存键升级 v3，旧缓存自动失效。`ic::IDecoder` / `Session` 保留后台准备状态与取消；无 OpenJOC 时自动降级为 FFmpeg bed 声道床并明确告警。A02 左栏 JOC 状态卡如实区分「对象渲染（绿）/ 兼容渲染（金，标注对象绑定未准入）/ 渲染完成 / 准备中 / bed 降级 / 渲染失败」。**实机验证**：Dolby 官方 7.1.4 测试音 TFL 30 s 片段播放时顶部 `Ltf` 电平条真实起表（缓存 WAV ch9 RMS ≈ -21.39 dB，UI 约 -20.8 dB），证明 7.1.4 12 路映射/电平表/ISA 链路正常；`livingroom`/`voices` 等动态对象流实测在 OpenJOC 兼容渲染下只输出 7.1 床、顶部 4 声道静音（上游 OAMD 绑定未准入），界面如实标注「兼容渲染」；`amaze`/`shattered`/`Universe_Fury2` 走同一“先对象声像、失败兼容、再失败 bed 降级”策略并如实显示状态，不做假读数、不伪称对象渲染成功 | ✅ 截图 `design/screenshots/m3_joc_compat_tfl_excerpt.png`（实机播放中 `Ltf` 起表 + 兼容渲染状态卡）、`m3_joc_{preparing,bed_fallback}.png` | `libs/media/ffmpeg/{include/lp,src}/openjoc_cli_decoder.*`、`libs/immersive-core/{include/ic,src}/session.*`、`apps/LuminousPlayer/Source/{PlayerEngine,MainComponent}.*` |

## 构建（Windows · VS 2026 / MSVC 14.51）

```powershell
# 1) 非 GUI（内核 + lp-core + 探针 + lp-cli + 单测）
cmake -S . -B build/windows -G "Visual Studio 18 2026" -A x64
cmake --build build/windows --config Debug --parallel 4
ctest --test-dir build/windows -C Debug --output-on-failure

# 2) GUI（需先拉取 JUCE：pwsh scripts/fetch_juce.ps1）
pwsh scripts/fetch_juce.ps1            # gitee 镜像，浅克隆 8.0.4
pwsh scripts/fetch_openjoc.ps1         # 可选：下载 OpenJOC 0.22.1 Windows CLI 到 libs/third_party/_deps/openjoc（不入库）
cmake -S . -B build/windows-gui -G "Visual Studio 18 2026" -A x64 -DLP_BUILD_GUI=ON
cmake --build build/windows-gui --config Debug --target LuminousPlayer lp_audio_selftest --parallel 6
# 产物：build/windows-gui/apps/LuminousPlayer/LuminousPlayer_artefacts/Debug/Luminous Player.exe
#       build/windows-gui/apps/LuminousPlayer/lp_audio_selftest_artefacts/Debug/lp_audio_selftest.exe
# 运行：直接启动 = A01 欢迎页（拖入文件 / 点击「选择文件」/ 点击最近播放卡 / 回车进入 Mock 7.1.4 演示）
#       Ctrl/Cmd+S 保存 .lumenproj 工程、Ctrl/Cmd+Shift+S 另存、Ctrl/Cmd+O 打开音频或工程；播放页 M 添加标记
#       首次无参启动自动弹出三步引导（从哪出声音 → 逐只试音 → 完成）；可跳过，完成/跳过写入 settings.json 的 firstRunDone
#       Tab / Shift+Tab 轮转焦点环，Enter / Space 激活焦点；播放页右栏「声场一句话」实时摘要能量方向与扩散度
#       最近播放持久化在 %APPDATA%\LuminousPlayer\recent.json（最多 3 条，只显示真实存在文件）
#       目标房间布局持久化在 %APPDATA%\LuminousPlayer\settings.json（A05 应用后记住，下次启动沿用）
#       `Luminous Player.exe <媒体文件>` = 直接打开并播放；`--demo` = 进入 A02（MockSignalDecoder 驱动真实指标）
#       `--classic` = 以经典金球视图启动（默认中区为原 Luminous 体积渲染多球；顶栏「视图：体积渲染 ⇄」/「视图：经典金球·对照 ⇄」或 V 键随时切换）
#       `--present` = 启动后直接进入 A03 演示全屏（`--demo --present` 或 `<文件> --present`）
#       `--engineering` = 启动后直接进入 A07 工程模式（需配合 `--demo` 或文件参数）
#       工程模式（A07）：Cmd/Ctrl+Shift+E 或 ESC 退出，Space 播放/暂停，M 切换「分析 / 通道映射」页签，Tab 轮转焦点；主界面不显示导出按钮
#       隐藏调试快捷键（仅 A07）：Ctrl/Cmd+Alt+Shift+D 导出解析/解码/渲染诊断日志到 文档/LuminousPlayer/reports/luminous_diagnostics_<stamp>.json
#       Esc 返回欢迎页（演示模式下 ESC 退出演示）；F 进入演示；点击进度条 seek；空格 / ▶ 暂停继续；
#       A02 左栏底部「声音从哪里出来」打开 A05：布局卡选择目标布局（2.0/5.1/7.1/5.1.4/7.1.4），逐只试音（真实 880 Hz 测试音），延迟校准（驱动报告延迟 + 选择回环输入设备后开始声学回环校准）
#       演示模式：←/→ ±5 s，Space 播放/暂停，V 切视图，3 s 无鼠标移动隐藏光标
#       体积视图：拖动环绕 / 滚轮缩放 / 双击复位
# 回归截图（GL 帧缓冲直接导出，避免 PrintWindow 截 OpenGL 子窗口为空白；演示模式下快照含文字叠加层）：
#       $env:LP_VIZ_SNAPSHOT="D:\...\out.png"; $env:LP_VIZ_SNAPSHOT_DELAY="2.0"; 启动 `--demo` 或文件
# 实机截图：design/screenshots/a01_welcome.png、a01_recent_cards.png、a02_live_demo.png、a02_live_file.png、
#           a02_luminous_multiball_demo.png（默认 Luminous 体积渲染多球合成图）、m5_isa_tfl_714.png（M5 ISA 驱动真实 TFL 片段）、a02_luminous_volume_demo.png、a02_luminous_volume_file.png（旧 M0 骨架图 a02_playing.png 保留）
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

### M3：JOC 渲染（OpenJOC CLI 过渡后端）

- 依赖：OpenJOC 0.22.1 Windows CLI（`openjoc.exe`，GPL/上游 `chyinan/OpenJOC` release，二进制**不入库**）。运行前用环境变量指定：
  ```powershell
  $env:LP_OPENJOC = "D:\My Documents\My development\LuminousPlayer\libs\third_party\_deps\openjoc\bin\openjoc-0.22.1-x86_64-pc-windows-msvc\bin\openjoc.exe"
  $env:LP_FFPROBE = "E:\Software\ffmpeg20251224\bin\ffprobe.exe"
  $env:LP_FFMPEG  = "E:\Software\ffmpeg20251224\bin\ffmpeg.exe"
  ```
  `LP_OPENJOC` 也可指向其所在目录，或把 `openjoc.exe` 加入 `PATH`；未找到时 GUI 对 JOC 文件自动退回 FFmpeg bed 声道床并在左栏显示黄色降级告警（明确说明不代表 Atmos 最终听感）。
- 流程（`lp::OpenJocCliDecoder`）：ffmpeg `-map 0:<audio stream> -c:a copy -f eac3` 抽裸流 → 先以环境变量 `OPENJOC_POINT_PANNING=objects` 调 `openjoc render-joc <ec3> --layout <目标布局预设，默认 7.1.4> --output <wav> --no-progress --overwrite`（支持 2.0/5.1/7.1/5.1.4/7.1.4，由 A05 目标布局决定），争取 `decoded objects at OAMD positions`；若上游返回 `object panning requires a decoded JOC/OAMD object binding...`，则同流改为默认 compatibility renderer 重试。若因首帧/异常 AU 的 OAMD 被拒（如官方 `ChID_voices` 样本 AU 0），先 `openjoc inspect --json` 定位异常 AU（≤8 个），按 E-AC-3 syncframe 切帧跳过后带 `--validation-profile observed-vendor-compat` 重试（优先对象声像，失败再兼容渲染）。每一步尝试与实际 `selected profile` / `semantic binding` / `speaker panning` / 输出声道顺序都解析并写入缓存侧车 `.meta` / `.log`。
- 状态如实标注：A02 左栏 JOC 状态卡按实际渲染模式区分「Atmos JOC · 对象渲染」（绿，`speaker panning: decoded objects at OAMD positions`）、「Atmos JOC · 兼容渲染」（金，说明对象绑定未准入、输出 7.1.4 12 声道、顶部声道有无信号取决于文件内容）、「Atmos JOC · 渲染完成」（未知模式）、准备中、失败、bed 降级；徽章显示「Atmos JOC · JOC 渲染准备中 / 对象渲染 / 兼容渲染」。
- **实测结论（2026-12-19）**：
  - OpenJOC 0.22.1 默认即使对 `ETSI_STRICT` 合规流也使用 compatibility renderer，只有显式 `OPENJOC_POINT_PANNING=objects` 才尝试对象声像；对动态对象流（实测 livingroom / voices）仍因 OAMD binding 未准入而回落兼容渲染，输出为 7.1 床，顶部 4 声道静音；其余动态对象样片（amaze / shattered / Universe_Fury2）按同一策略尝试，若上游拒绝则降级 bed 并由界面如实显示。
  - Dolby 官方 `dolby_official_test_tones_7_1_4_atmos.mp4` 的 7.1.4 测试音（S8 TFL 等 11 个重建行可固定投影）在兼容渲染下也能真实点亮顶部声道：30 s TFL 片段缓存 WAV 实测 `ch1 FL RMS -22.98 dB`、`ch9 TFL RMS -21.39 dB`（其余顶声道 -inf）；实机播放中 UI `Ltf` 电平条约 -20.8 dB，证明 7.1.4 12 声道映射、电平表与 ISA 分析链路正常。动态对象流顶部静音不是电平表 bug。
- 缓存：`%LOCALAPPDATA%\LuminousPlayer\openjoc_cache\oj_<hash>_<preset>.wav`，键升级为 `lp-oj-v3|inputPath|size|mtime|preset|openjocExe|ojSize|ojMtime`（含 OpenJOC 版本/路径与算法版本，旧缓存自动失效）；同名 `.meta` 记录实际渲染模式/profile/binding/panning/channels/fromCache/sanitized/skippedAUs，同名 `.wav.log` 保存 OpenJOC 原始日志便于诊断。首次约几十秒（本机首次实测约 3 分钟为 Intel 核显驱动异常导致 GL 线程抢占；正常空闲环境手动实测约 29 秒/75 s 素材），之后秒开；单文件约 174 MB（48 kHz/12ch/f32/75 s），当前无自动清理策略。
- 通道重排：OpenJOC 输出 WAV `WAVE_FORMATEXTENSIBLE`、`dwChannelMask=0x2D63F`，WAV 通道位序为 `FL FR FC LFE BL BR SL SR TFL TFR TBL TBR`；解码器按掩码重排为项目 7.1.4 规范顺序（`L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr`），避免 Lb/Rb 与 Ls/Rs 颠倒在仪表/可视化里错位。
- 异步准备：`ic::IDecoder` 新增 `isPreparing()/preparingStatus()/lastError()/cancel()`，`ic::Session` 新增 `decoderPreparing()/decoderPreparingStatus()/decoderError()`；`Session::play()` 在 decoder 准备期间启动等待线程（不阻塞 UI、不启动输出避免长时间静音欠载），准备完成后预卷 200 ms 再启动输出；打开文件后的自动播放在准备完成后自动开始；`shutdownThreads()` 会取消子进程并回收等待线程。
- 诊断导出（几乎隐藏）：A07 工程模式按 `Ctrl/Cmd+Alt+Shift+D` 写 `文档/LuminousPlayer/reports/luminous_diagnostics_<YYYYMMDD_HHMMSS>.json`，`reportType=diagnostic-log`，含 `media`（探针/JOC 证据）、`joc`（后端/模式/summary/cachePath/fromCache/renderLog）、`playback`（设备/引擎/布局/延迟/欠载）、`metrics` 附录（响度、逐通道 RMS/Peak/TruePeak、相关矩阵、检查结果）；不再提供可见「导出报告 / CSV」指标按钮。
- 范围说明：M3 为**过渡实现**（CLI + 整段 WAV 缓存），非进程内解码；OpenJOC CLI 不支持 MKV 输入（本实现统一先抽 EC-3 裸流，因此 MKV 容器里的 JOC 同样可渲染）；GUI 目标布局由 A05「声音从哪里出来」选择（2.0/5.1/7.1/5.1.4/7.1.4，默认 7.1.4；应用后写入 `%APPDATA%\LuminousPlayer\settings.json` 并在下次启动沿用），JOC 文件按所选目标布局重新调用 OpenJOC 渲染；A05「自定义」摆位编辑暂未开放；延迟同时显示驱动报告值与 M16 声学回环校准实测值（需选择回环输入设备，结果基于扫频互相关，包含驱动/缓冲量级误差，不代表样本级声学飞行时间）。
- 实机验证截图：`design/screenshots/m3_joc_preparing.png`（首次渲染准备中）、`m3_joc_compat_tfl_excerpt.png`（TFL 30 s 片段播放中：顶部 `Ltf` 紫色电平条真实起表、12 路电平、状态卡标注「Atmos JOC · 兼容渲染」）、`m3_joc_openjoc_room.png`（GL 帧缓冲原始快照，暖黑金房间 + 7.1.4 顶部扬声器 + 对象声像）、`m3_joc_bed_fallback.png`（无 OpenJOC 时 bed 降级告警）、`a07_diag_shortcut.png`（A07 隐藏诊断导出成功 Toast + 顶部 `Ltf` 起表，无可见导出按钮）。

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
libs/media/ffmpeg/          FfmpegCliDecoder（M2 过渡）+ OpenJocCliDecoder（M3 JOC 对象渲染过渡）
libs/luminous-viz/         原 Luminous 的 core（AudioAnalyzer）+ render（VolumeRenderer/FeatureMapper/shaders），见 NOTICE.md
# M5：用同一份 ISA MeterFrame 驱动体积渲染的整体声场/逐通道视觉编码（`VizIsaMapper`）；31 子带球簇仍由 Luminous 子带分析提供
apps/LuminousPlayer/       JUCE 应用：M2 真实播放（PlayerEngine/JuceAudioOutput）+ LuminousVizView + lp-audio-selftest
apps/lp-cli/               lp-cli
tests/unit/                lp_unit_tests
scripts/                   fetch_juce.ps1 / fetch_openjoc.ps1 / gen_test_media.ps1 / gen_m2_tones.ps1 / verify_m2.ps1 / capture_window.ps1
Docs/                      PRD、设计包、字体、依赖清单
```