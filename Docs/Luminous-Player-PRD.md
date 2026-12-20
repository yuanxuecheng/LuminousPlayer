# Luminous Player 产品与技术需求文档（PRD · 实现级）

> 产品名：**Luminous Player**（不限于 Atmos，泛指沉浸式/多声道内容的展示型播放器）
> 项目代号：**LP**；与既有 **ISA**（分析引擎）、**luminous**（可视化渲染）合并为同一个 macOS 桌面产品
> 文档版本：**v1.3** · 2026-12-18 · 状态：可进入编码
> 目标读者：项目主程（你本人）+ 协作 AI Agent
> 交付形态：macOS 原生应用（`.app` / `.dmg`），开发在 Windows PC 上完成

### 变更记录

| 版本 | 日期 | 变更 |
|---|---|---|
| v1.0 | 2026-12-18 | 首版：双引擎（A 自研渲染 / B 系统渲染）、ISA + luminous 集成 |
| **v1.1** | 2026-12-18 | ① 产品定名 **Luminous Player**，定位改为**民向展示型**产品，与专业产品 **owlocus** 明确分工；② 解码渲染内核抽为独立模块 **ImmersiveCore**，可被 owlocus 复用（新增第 16 章）；③ UI 规范改为「民向前台 + 工程模式」双层，配套 MasterGo 机器可读设计包（第 7 章重写） |
| **v1.2** | 2026-12-18 | 视觉语言定稿：**暖黑 + 金铜 + 香槟字 + 大面积发光**（第 7 章重写为 v1.2）；画板基准 1440×900；新增演示全屏与第二屏输出要求；MasterGo 包同步升级（渐变描边、宋体标题、组件尺寸调整） |
| **v1.3** | 2026-12-18 | 新增**附录 G · 字体与依赖包**：`deps/` 交付（`fonts.json` / `dependencies.yaml` / 四个脚本），把字体与工具链变成可被 Agent 自动执行的清单；明确三款字体族、许可证与安装路径 |

---

## 0. 文档使用约定

### 0.1 事实分级（很重要，避免把"看起来对"当"已验证"）

| 标记 | 含义 | 处理方式 |
|---|---|---|
| ✅ | 已验证的平台能力或规范事实 | 直接实现 |
| 🟡 | 有官方文档但本机未验证 | 实现前跑一次验证用例（第 17 章） |
| ⚠️ | 推断/需实测，结论可能变 | 必须先用探针脚本确认，不得写死 |

文中凡是涉及"某 API 到底给不给多声道 PCM"这类结论，一律标注分级，不允许凭印象写死在代码注释里。

### 0.2 术语

| 术语 | 含义 |
|---|---|
| **Engine A** | 自研链路：FFmpeg demux → 自选解码/渲染 → 多声道 PCM → 硬件 + ISA |
| **Engine B** | 系统链路：AVFoundation 播放 → 系统完成 Atmos 渲染 → Core Audio Process Tap 取回 PCM |
| **JOC** | Joint Object Coding，DD+ 承载 Atmos 对象的联合编码方式（流媒体 Atmos 主力） |
| **MAT** | Metadata-Assisted Transport，TrueHD 中承载 Atmos 对象/元数据的封装层 |
| **bed / object** | 声道床 / 对象（含位置元数据） |
| **renderer** | 把 bed+object 渲染为目标扬声器布局 PCM 的模块（Dolby Atmos Renderer 或等价实现） |
| **指标帧** | ISA 每 10 ms 输出一次的分析结果结构体 |
| **路由（Route）** | 一次"文件 → 引擎 → 输出设备 → 可视化"的完整绑定关系 |

### 0.3 决策记录（ADR 摘要）

| # | 决策 | 理由 |
|---|---|---|
| D1 | 双引擎并存，不做单一路线 | A 可控可分析、B 贴近真实系统渲染，二者回答的是不同问题 |
| D2 | 核心层用 C++20，UI 用 JUCE | Windows 上可编译调试 90% 逻辑，Mac 只做壳 + 平台层 |
| D3 | 巨型单体 Widget 禁止，UI 与引擎严格分层 | 引擎可无 UI 跑（headless 批处理），便于回归测试 |
| D4 | 引擎切换不重载文件、不重建窗口 | 场景切换要在 500 ms 内完成，播放位置保持 |
| D5 | 默认不启用任何云端/CI 自动构建 | 用户明确要求低频触发，见第 13 章 |
| D6 | 分析指标与 Louduck 共用同一 DSP 实现 | 避免两套响度算法打架 |
| D7 | 解码渲染内核（ImmersiveCore）与 App 分层解耦，独立成库 | 同一套内核要供 Luminous Player 与 owlocus 两个产品使用，见第 16 章 |
| D8 | UI 采用「民向前台 + 工程模式」双层，默认隐藏专业面板 | Luminous Player 面向展示/体验，专业参数不干扰普通用户；owlocus 承载专业流程 |

---

## 1. 背景与目标

### 1.1 现状

- **ISA**：已有沉浸式声场分析能力（声道电平、相关系数、极坐标/多边形声场可视化），已用于 5.1.4 分析。
- **luminous**：已有 3D 声场可视化渲染（房间几何、射线、颜色映射）。
- **缺口**：没有一个能"把 Atmos 文件放出来、同时把渲染后的多声道信号喂进 ISA"的播放器外壳。

### 1.2 产品定位

> **一句话**：把一只普通用户手里的「带空间音频的电影/音乐文件」，变成一场看得见的多音箱演出。
>
> **一句话（对内）**：一个消费级、零配置、好看的沉浸式内容播放器 —— 打开文件就能在 2 只到 12 只音箱上放出来，屏幕上同时"看见"声音在房间里怎么走。

三个关键词：

1. **民向**：默认零配置（自动选引擎、自动认布局、自动校准延迟），不出现"JOC""MAT""bed"这类术语；
2. **展示**：可视化是主角，不是附属仪表；支持全屏演示、投影、大屏；
3. **通用**：不绑定 Dolby 生态，DD+JOC / TrueHD / 后续 Audio Vivid 与普通 5.1/7.1 PCM 一视同仁 —— 有对象就渲染对象，没有就按声道放。

**与 owlocus 的分工（重要）**

| 维度 | Luminous Player（本产品） | owlocus（另一产品） |
|---|---|---|
| 用户 | 内容爱好者、展厅、家庭影院、演示场合 | 工程/QC/制作人员 |
| 默认界面 | 大画面可视化 + 播放条 | 多面板 + 表格 + 测量 |
| 核心诉求 | 好听、好看、能用 | 准确、可复现、可出报告 |
| 是否暴露参数 | 默认不暴露（工程模式可选开启） | 全部暴露 |
| 复用关系 | **共用 ImmersiveCore 内核**（解码/渲染/通道映射/时钟） | 同一内核 + 更重的分析与报告层 |

> 因此本产品的架构第一原则是：**内核与外壳彻底分离**，内核可以单独被 owlocus 链接（见第 16 章）。

### 1.3 目标（可验收）

| 编号 | 目标 | 验收指标 |
|---|---|---|
| G1 | 两种容器正确播放 | MP4(EAC3+JOC)、MKV(TrueHD±MAT) 均能出声，通道零错位 |
| G2 | 双引擎可切换 | 同文件 A↔B 切换 ≤ 500 ms，播放位置误差 ≤ 50 ms |
| G3 | 渲染后 PCM 可分析 | Engine A 原生可取；Engine B 经 Process Tap 可取 |
| G4 | 多音箱输出 | 支持 ≥ 12 通道物理输出，支持聚合设备跨多台声卡 |
| G5 | 可视化实时 | 指标帧 100 fps，可视化 ≥ 60 fps，音画偏差 ≤ 120 ms |
| G6 | QC 可交付 | 一键导出 CSV/JSON 指标 + 截图 + 结论报告 |
| G7 | 不依赖云端 | 全离线运行，无遥测、无联网鉴权 |
| G8 | 零配置可用 | 拖入文件 → 自动选引擎/布局/设备 → ≤ 3 次点击开始播放（"一键播放"路径） |
| G9 | 可复用内核 | ImmersiveCore 可脱离 App 独立编译、独立测试、被第三方（owlocus）链接 |

### 1.4 非目标（明确不做，避免范围膨胀）

- ❌ 不抓取、不解密任何流媒体（Apple Music / Netflix 等）受保护音频。
- ❌ 不做 Dolby 认证级一致性测试（除非后续取得官方套件授权）。
- ❌ 不做直播推流、不做 AoIP 发送端协议栈（只做 CoreAudio 输出；AoIP 交给虚拟声卡/硬件）。
- ❌ 不做移动端；iOS 版本不在本期。
- ❌ 不内置任何版权内容/样片分发。

---

## 2. 用户与使用场景

### 2.1 主 Persona

**P1 · 音频系统负责人（你）**
- 目标：验收一段 Atmos 内容在目标多音箱环境里的真实表现；教学演示；写分析结论。
- 痛点：现有工具要么只听不看，要么只能看不能听；系统播放器拿不到渲染后信号。
- 环境：Mac + 专业多声道接口（≥8 通道）/ 聚合设备；常接投影或第二屏做可视化大屏。

### 2.2 场景矩阵（决定引擎选择的产品依据）

| ID | 场景 | 输入 | 引擎 | 输出 | 关键需求 |
|---|---|---|---|---|---|
| S1 | 实验室 QC | MP4(EAC3+JOC) | A | 12 通道声卡 + 可视化 | 通道映射绝对正确、指标可导出 |
| S2 | 系统听感对照 | MP4 | B | 系统渲染 → 当前输出设备 | 听到"Apple 生态渲染结果"；不做二次处理 |
| S3 | 教学演示 | 任一 | A | 大屏可视化 + 扩声 | 大字模式、可隐藏调试信息 |
| S4 | 快速浏览素材 | 任一 | Auto | 默认设备 | 双击即播，不配置 |
| S5 | A/B 对照 | 同一文件 | A↔B | 同设备 | 切换位置对齐、无缝 |
| S6 | 批处理分析 | 一批文件 | A(headless) | 报告 | 无 UI、命令行可跑 |
| S7 | MKV 蓝光素材 | MKV(TrueHD) | A | 多声道 | B 不支持（见 3.3），必须给用户明确提示 |

### 2.3 用户旅程（S1）

1. 拖入 MP4 → 探针面板 1.5 s 内给出：容器、编码、是否有 JOC、声道床布局、时长、视频信息。
2. 顶部横幅提示："检测到 JOC 对象流，建议 Engine A（可分析）｜Engine B（系统渲染对照）"。
3. 选择输出设备（或预设"实验室 7.1.4"）→ 通道映射面板确认 12 条通道一一落位（含测试音逐通道）。
4. 播放 → 主界面左：播放控制；中：声场 3D；右：电平/相关矩阵；底部：时间轴 + 指标帧率。
5. 发现问题 → 打标记（Marker），生成时间戳列表。
6. 结束 → 导出报告（PDF + CSV + 截图）。

---

## 3. 双引擎模型（本文档的核心）

### 3.1 两条链路的本质区别

| 维度 | Engine A（自研渲染） | Engine B（系统渲染） |
|---|---|---|
| 谁解码 | 我们（OpenJOC / TrueHD 解码器 / FFmpeg） | macOS（AVFoundation / AudioToolbox） |
| 谁渲染到扬声器 | 我们（或 OpenJOC 内置渲染） | 系统（含 Apple 空间音频渲染器） |
| 能否直接拿到 PCM | ✅ 原生，PCM 由我们产生 | 🟡 需 Core Audio Process Tap 旁路 |
| 通道布局控制 | 完全可控（自定义几何） | 受系统与设备布局约束 |
| 支持容器 | MP4、MKV、以及未来 WAV/ADM | 仅 MP4/MOV（MKV 需先转封装且 TrueHD 不适用） |
| 结果可信度 | 取决于自研渲染实现质量 | 取决于系统实现，贴近"用户实际听到" |
| 延迟 | 低（可到 20–40 ms） | 高（系统缓冲 + Tap 缓冲，80–200 ms） |
| 许可风险 | 开源实现≠Dolby 认证，对外宣称需谨慎 | 使用系统能力，风险低 |
| 典型用途 | QC、分析、教学 | 对照试听、快速浏览、"Apple 会怎么放" |

### 3.2 Engine A 数据流（详细）

```
[文件] MP4 / MKV
   │
   ├─(M01) MediaProbe ──► MediaInfo{容器, 轨道表, 编码, JOC?, MAT?, 布局, 时长}
   │
   ├─(M02) Demuxer (FFmpeg) ──► 音轨 ES 队列 + 视频轨(可选) + PTS/DTS 时间基
   │        └─ EC3 ES / TrueHD(MLP) ES
   │
   ├─(M04) RendererAdapter
   │        ├─ EC3+JOC → OpenJOC 适配器 → 目标布局 PCM
   │        ├─ TrueHD+MAT → TrueHD 解码（bed）→ [MAT 渲染待定，见 6.4.3]
   │        └─ 纯 EAC3/AC3/TrueHD 无对象 → 直通 bed PCM
   │
   ▼  PCM（planar float32, 目标布局 N 通道, 48 kHz）
   ├─(M10) 输出：CoreAudio AUHAL / AudioUnit 多通道 → 聚合设备 → 多音箱
   ├─(M07) 通道映射表（渲染布局 ↔ 设备布局 ↔ ISA 布局）
   └─(M08) ISA 分析 → 指标帧(100 fps) → (M09) luminous 渲染 → GPU
```

**实时性约束**：PCM 在音频回调线程（real-time thread）里只能"读环形缓冲 + 写设备缓冲"，禁止分配内存、加锁、打印日志、调用 Objective-C 消息。

### 3.3 Engine B 数据流（详细）

```
[文件] MP4/MOV
   │
   ├─(M05) AVPlayer / AVSampleBufferAudioRenderer
   │        └─ 系统解码 + 系统 Atmos 渲染（按当前输出设备能力决定 PCM 还是 MAT 直通）
   │
   ▼  系统输出到设备
   │
   ├─(M05b) Core Audio Process Tap（CATapDescription，macOS 14.2+）
   │        捕获本进程（或指定进程）送往设备的音频 → 多通道 PCM
   │        备选：BlackHole 虚拟设备 + 聚合设备（旧系统 / Tap 不可用）
   │
   ▼  PCM → M07 通道映射 → M08 ISA → M09 luminous
```

**硬限制（要在 UI 上明写，避免用户困惑）**：
- B 链路拿到的 PCM 是"系统渲染后送往设备的那份"，通道数 = 设备布局通道数，**不是**原始对象坐标；对象信息在系统内部，拿不到。
- 若输出设备只有 2 通道，B 链路拿到的就是 2 通道（已下混），此时"多音箱可视化"无意义 → UI 必须拦截并提示。
- MKV 不经转封装无法进 B 链路；TrueHD 无法转封装进 MP4/MOV → **MKV+TrueHD 只能走 A**。
- Tap 需要系统权限（音频录制/屏幕录制类授权），首次要引导。

### 3.4 引擎能力边界表（实现时按此表做功能开关）

| 容器 | 音频编码 | 含 Atmos | Engine A | Engine B | 默认 |
|---|---|---|---|---|---|
| MP4/MOV | EAC3 + JOC | 是 | ✅ 完整 | 🟡 系统渲染后取回 | A |
| MP4/MOV | EAC3 无 JOC | 否 | ✅ bed | 🟡 同左 | B |
| MP4/MOV | AC-3 / AAC / PCM | 否 | ✅ | ✅ | B |
| MKV | TrueHD + MAT | 是 | ✅（bed 确定，对象见 6.4.3） | ❌ | A |
| MKV | TrueHD 无 MAT | 否 | ✅ | ❌ | A |
| MKV | EAC3 + JOC | 是 | ✅ | 🟡 需转封装成 MP4 | A |
| WAV/ADM（后续） | PCM/ADM | — | ✅ | ❌ | A |

---

## 4. 引擎自动决策矩阵

### 4.1 决策输入

```
in:  { container, acodec, hasJOC, hasMAT, layout, deviceChannels,
       macOSVersion, tapPermission, openJOCAvailable, userPreference }
out: { recommended: A|B, reason: string(i18n key), warnings: [] }
```

### 4.2 规则表（自上而下首个命中生效）

| 序 | 条件 | 结论 | 面向用户的理由（中文文案） |
|---|---|---|---|
| R1 | userPreference ∈ {A,B} | 强制该引擎 | "已按你的设置强制使用 Engine A/B" |
| R2 | container == MKV 且 acodec == TrueHD | A | "TrueHD/MKV 只能由自研链路解码" |
| R3 | hasMAT == true | A（并提示对象渲染能力） | "检测到 TrueHD+Atmos，自研链路可分析 bed 层" |
| R4 | hasJOC == true 且 openJOCAvailable | A | "检测到 JOC 对象流，Engine A 可渲染并逐通道分析" |
| R5 | hasJOC == true 且 !openJOCAvailable | B（若 MP4）| "自研渲染器不可用，建议系统渲染对照" |
| R6 | deviceChannels < 6 | B + 强提示 | "当前输出不足 6 通道，无法体现多音箱效果" |
| R7 | macOSVersion < 14.2 | B 且关闭 Tap，改虚拟设备 | "系统版本不支持进程音频捕获" |
| R8 | 文件时长 < 30 s 且无 Atmos | B | "短片段快速试听用系统链路更快" |
| R9 | 其他 | A | 默认走可分析链路 |

### 4.3 界面表现要求

- 顶部**引擎胶囊按钮**：`Engine A 自研渲染` / `Engine B 系统渲染`，右侧一个 `AUTO` 小开关。
- 悬停显示 `reason` 文案 + "为什么不是另一个"（一句话）。
- 引擎不可用时按钮置灰，气泡给出补救动作（如"安装 OpenJOC 运行时"/"转封装为 MP4"）。
- 切换引擎时保留：文件、播放位置、循环区间、标记、可视化相机姿态。

---

## 5. 系统架构

### 5.1 分层

```
┌───────────────────────────────────────────────┐
│ UI 层（JUCE）                                  │
│  MainWindow / Panels / Dialogs / Shortcuts     │
├───────────────────────────────────────────────┤
│ ViewModel 层（纯 C++，无 UI 依赖）              │
│  PlayerVM / ProbeVM / RouteVM / AnalysisVM     │
├───────────────────────────────────────────────┤
│ 应用服务层                                      │
│  SessionController（引擎编排/状态机）            │
│  RouteManager / ProjectStore / ReportExporter  │
├───────────────────────────────────────────────┤
│ 引擎层                                         │
│  EngineA(Pipeline)   EngineB(SystemPlayer+Tap) │
│  ClockMaster / ChannelMap / RingBuffer         │
├───────────────────────────────────────────────┤
│ 平台层（Objective-C++，仅 macOS）               │
│  CoreAudioOutput / ProcessTap / AVFPlayer /     │
│  MetalView / Permissions                       │
├───────────────────────────────────────────────┤
│ 第三方：FFmpeg / OpenJOC / truehdd / JUCE       │
└───────────────────────────────────────────────┘
```

**硬性规则**：`引擎层` 与 `UI 层` 之间只能通过 `SessionController` 暴露的接口和消息队列通信；引擎层不得 `#include` 任何 JUCE GUI 头文件。

### 5.2 线程模型

| 线程 | 职责 | 约束 |
|---|---|---|
| T1 Audio RT（CoreAudio 回调） | 从环形缓冲取 PCM → 写设备 | 无锁、无分配、无系统调用 |
| T2 Demux（1 条） | FFmpeg 读包 → ES 队列 | 可阻塞 IO |
| T3 Decode（1–2 条） | ES → PCM 帧 | CPU 密集，允许 SIMD |
| T4 Analysis | PCM → 指标帧（10 ms 窗） | 可丢帧，不可阻塞 T1 |
| T5 Render/UI（60 fps） | 指标帧 → 可视化 → 绘制 | 主线程，不得做重计算 |
| T6 Tap（Engine B） | Process Tap 回调 → 环形缓冲 | 同 T1 约束（回调在 HAL IO 线程） |
| T7 Video | 视频解码/显示 | 允许独立时钟 |

缓冲策略：PCM 环形缓冲 500 ms；指标帧队列深度 8，满则丢最旧（可视化宁可丢帧不可卡音频）。

### 5.3 跨平台开发策略（关键，决定你能不能只在 Windows 上写）

| 层 | Windows 可编译？ | 说明 |
|---|---|---|
| ViewModel / 服务层 / 引擎层 / DSP | ✅ 100% | 纯 C++20，CMake，无平台头 |
| UI（JUCE） | ✅ | JUCE 在 Windows 上可跑，仅观感差异 |
| 平台层 macOS | ❌ | 用 `IPlatformBackend` 接口 + `MockBackend`（Windows 上假音频设备、假解码器） |
| 打包/签名/公证 | ❌ | Mac 侧脚本，你只在发版时跑 |

Windows 上开发闭环要求：
- `MockBackend` 能在 Windows 上"用内存里的测试 PCM 假装播放"，让 ISA + luminous + UI 全链路可调试；
- 单测覆盖所有 DSP 与决策矩阵；
- 有一台 Mac（或 Mac 虚拟机 / 云 Mac）按第 13 章脚本做"每周一次"的集成验证。

### 5.4 仓库结构

```
luminous-player/
├─ CMakeLists.txt
├─ cmake/                       # FindFFmpeg.cmake, Toolchain-macOS.cmake
├─ libs/
│  ├─ immersive-core/           # ★ 独立可交付内核（第 16 章），无 UI 依赖
│  │  ├─ include/ic/*.h         # 对外唯一公开头目录
│  │  ├─ src/                   # 实现（可私有）
│  │  ├─ tests/                 # 内核自带测试，可单独跑
│  │  └─ CMakeLists.txt         # add_subdirectory 即可被 owlocus 引用
│  ├─ core/                     # 纯 C++：时钟、环形缓冲、通道映射、状态机（App 侧）
│  ├─ dsp/                      # ISA 指标计算（与 Louduck 共享）
│  ├─ media/                    # probe / demux / decoder 适配
│  │  ├─ probe/
│  │  ├─ ffmpeg/
│  │  ├─ openjoc/               # OpenJOC 适配（条件编译）
│  │  └─ truehd/
│  ├─ render/                   # 通道映射、下混、重采样
│  ├─ viz/                      # luminous 核心（平台无关）
│  └─ platform/
│     ├─ include/IPlatformBackend.h
│     ├─ macos/                 # CoreAudio / AVF / Metal（Objective-C++）
│     └─ mock/                  # Windows/Linux 调试后端
├─ apps/
│  ├─ LuminousPlayer/           # JUCE 应用
│  └─ lp-cli/                   # headless 批处理（S6）
├─ tests/
│  ├─ unit/
│  ├─ fixtures/                 # 测试样片清单（不入库大文件）
│  └─ golden/                   # 指标基线 JSON
├─ design/                      # Mastergo 导出、切图、标注
└─ scripts/                     # 构建/公证/打包/探针
```

---

## 6. 模块详设

> 每个模块给出：职责、输入输出、接口、算法要点、异常、验收点。

### 6.1 M01 MediaProbe（媒体探针）

**职责**：在任何播放之前，用 ≤ 1.5 s 给出"这个文件能不能走 A、能不能走 B、有没有对象"。

**输出结构**

```cpp
struct MediaInfo {
  std::string path;
  Container container;          // MP4, MOV, MKV, WAV, UNKNOWN
  double durationSec;
  struct Track {
    int index; TrackType type;  // AUDIO / VIDEO / SUBTITLE
    Codec codec;                // EAC3, AC3, TRUEHD, AAC, PCM, HEVC, H264...
    int sampleRate; int channels;
    ChannelLayout layout;       // 枚举 + 掩码 + 通道名数组
    bool hasJOC;                // ✅ 解析 dec3 + 码流交叉验证
    bool hasMAT;                // 见 6.1.2
    std::string language;
    int64_t bitrate;
  };
  std::vector<Track> tracks;
  ProbeConfidence conf;         // HIGH / MEDIUM / LOW，低置信度要提示"结论待确认"
  std::vector<Warning> warnings;
};
```

#### 6.1.1 JOC 检测算法（三级交叉验证，必须全做）

1. **容器级**：MP4 里找到 audio sample entry `ec-3`，解析子盒 `dec3`（EC3SpecificBox）：读出 data_rate、独立子流数、以及是否带 `complexity_index_type_a` / 扩展字段。
2. **码流级**：解析 EC3 syncframe 头，取 `strmtyp`、`bsid`、`acmod`、`lfeon`；在 `addbsie` 之后的 `addbsi` 扩展区与 EMDF 中查找 JOC 重建信息（`complexity_index`）。若复杂度索引 > 16（含义为"对象数量超出基础渲染能力"），即判定为对象承载。
3. **交叉验证**：把第 1、2 步结论与（可选）第三方工具输出对比，一致才给 `HIGH`。

> ⚠️ 第 2 步的字段偏移在不同 `bsid`/`strmtyp` 下不同，必须写成一个带断言的最小解析器，并用已知样片做回归（见 17 章 V-01）。

#### 6.1.2 MAT/Atmos 检测（TrueHD）

- TrueHD 由 MLP major sync 结构承载：查找 `0xF872 0x4E1F` 同步字，读 `format_info`（采样率、声道分配 `channel_arrangement`）。
- 若 `channel_arrangement` 超过常规 8/12 通道床（>16 通道或出现对象专属分配），视为可能含 MAT 对象负载 → `hasMAT = maybe`。
- 保守策略：`hasMAT` 只有 `yes / maybe / no` 三态，UI 用"疑似 Atmos"表述，**不允许**在报告里把 `maybe` 写成 `yes`。

#### 6.1.3 实现方式（推荐）

- 主路径：进程内调用 FFmpeg 的 `avformat_open_input` + `avformat_find_stream_info`，不 fork 命令行（避免解析文本）。
- 兜底：`scripts/probe.py` 调 `ffprobe -print_format json`，仅在 bug 复现时用。
- 缓存：按 `path + size + mtime + 文件头 64KB 的 xxHash` 做本地 LRU 缓存（SQLite 或 JSON），避免重复探针。

**验收点**：7 类样片（见 14 章）探针结论正确率 100%；单文件探针 ≤ 1.5 s（4 GB MKV）。

---

### 6.2 M02 Demuxer（FFmpeg 封装层）

**职责**：把容器拆成"音频 ES 包队列 + 视频包队列 + 时间基"。

要点：
- 只用 libavformat / libavcodec，不用 ffplay；编译裁剪：`--disable-everything` 后按需 `--enable-decoder/--enable-demuxer`，减小体积、降低 LGPL 传染面（动态链接）。
- 时间基统一到 `AV_TIME_BASE_Q`，对外暴露 `int64_t ptsUs`。
- Seeking：`avformat_seek_file` + 关键帧回退 + 解码到目标位置（Audio 精确 seek 需要丢帧到 PTS）。
- 包队列：`BlockingQueue<AVPacket>`，容量 256；demux 线程根据队列水位自适应 sleep。
- 视频轨：仅 MP4 走 Engine A 时需要，MKV 场景可只出声不显示画面（配置项）。

**异常**：损坏包 → 丢包计数并继续；连续 50 包失败 → 报错 `E_DEMUX_STALL`。

---

### 6.3 M03 Decoder 抽象

```cpp
class IAudioDecoder {
public:
  virtual bool open(const TrackInfo&, const RenderConfig&) = 0;
  virtual int  readFrames(float* const* planar, int maxFrames) = 0; // 返回帧数
  virtual const ChannelLayout& outputLayout() const = 0;
  virtual void seek(int64_t ptsUs) = 0;
  virtual ~IAudioDecoder() = default;
};
```

实现：
- `FfmpegDecoder`：EAC3/AC3/TrueHD/AAC → 多声道 planar float（只给 bed，不做对象）。
- `OpenJocDecoder`：EC3+JOC → 目标布局 PCM（见 6.4.1）。
- `TrueHdDecoder`：TrueHD → bed PCM（见 6.4.3）。

---

### 6.4 M04 Engine A Renderer

#### 6.4.1 JOC 路径（OpenJOC 适配）

```
EC3 ES (bytes)
  → OpenJOC: 解析 EMDF/OAMD/JOC 重建数据
  → 按 TargetLayout 渲染（扬声器坐标表由 ChannelMap 提供）
  → N 通道 float PCM（N = 目标布局通道数）
```

适配层要求：
- **输入**：连续 EC3 access unit（每帧一块，头部需带 syncframe 起始信息），由 Demuxer 按 AU 切分。
- **输出**：interleaved 或 planar 均支持，但统一转成 `planar float32` 供后续。
- **目标布局**：以"扬声器坐标数组"（方位角/仰角/距离）表达，而不是只给枚举，才能支持自定义几何（你的实验环境可能不是标准 7.1.4）。
- **失败降级**：OpenJOC 初始化失败或不可用 → 自动降级 FfmpegDecoder(bed) → UI 左栏 JOC 状态卡以黄色告警提示"OpenJOC 不可用，当前为 bed 声道床解码；顶部/后环绕可能被混入侧环绕，不代表 Atmos 最终听感"。
- **线程**：解码在 T3，输出到环形缓冲；OpenJOC 的内部状态机只在 T3 触碰。

**M19 已落地实现（打开即播，2026-12-20）**：
- **接口形态已核实**：OpenJOC 0.22.1 提供 C ABI 1.7 流式接口（`openjoc_stream_decoder_*`），GUI 主路径改用进程内 `lp::OpenJocStreamDecoder`（`ic::IDecoder` 实现），不再走「整段 `openjoc render-joc` 预渲染 WAV」的 CLI 过渡路径；旧 `OpenJocCliDecoder` 保留作核心自测/对照与无流式运行时降级。
- **解复用与切帧**：FFmpeg 子进程 `-c:a copy -f eac3 pipe:1` 输出裸 E-AC-3 字节流；适配器按 syncword `0x0B77` 与 `frmsiz` 切出完整 AU 送入 `send_chunk`，`receive_frame` 取 PCM 帧；`drain/reset` 处理 EOF 与重播/Seek；Seek 用 `pendingSeek` + ffmpeg `-ss pts-0.5s` 预卷并丢弃预卷样本。
- **声道映射与异常处理**：按 OpenJOC 输出语义标签映射到 ImmersiveCore 布局（FL→L、FR→R、FC→C、LFE→LFE、SL→Ls、SR→Rs、BL→Lb、BR→Rb、WL→Lw、WR→Rw、TFL→Ltf、TFR→Rtf、TSL→Ltm、TSR→Rtm、TBL→Ltr、TBR→Rtr）；对首个 voices 类样片中的异常 OAMD AU（首 AU）`reset` 后跳过并计数（上限 64），UI 如实提示 `实时跳过 N 个异常 OAMD 帧（各约 32 ms）`。
- **实时输出与稳定性**：环形缓冲约 4 s（按 2 的幂取整，7.1.4 约 7.28 s）；起播预卷 0.9 s（仅等首段渲染余量，不做整段预渲染）；分析/可视化队列容纳提前解码块（≤1024 块），并用 50 ms 播放同步闸门让电平/HOA/Luminous 抽头只跟随实际发声位置。
- **线程优先级与可视化/UI 让路（M19 性能定位结论）**：旧 2 核核显机器（Intel HD 520，4 逻辑核）上，T3 解码线程接近跑满单核，而 30 Hz 整窗软件重绘（`lp-ui`）与 30–65 fps 的 GL 呈现线程（`lp-gl`，即使 `renderOpenGL` 本体仅 0.1 ms，驱动 `SwapBuffers`/呈现每次仍耗 ~20 ms 级 CPU）共同抢核导致偶发欠载。最终方案：① Windows 下解码线程 `THREAD_PRIORITY_HIGHEST`，分析线程与 GL 线程 `BELOW_NORMAL`；② 主窗口整窗 `repaint()` 节流——JOC 实时播放约 10 Hz（100 ms）、其它播放 15 Hz（66 ms）、空闲 8 Hz（125 ms），交互操作仍即时重绘；③ Luminous 体积视图按最小帧间隔限帧——JOC 实时播放 62 ms（约 15 fps）、其它 31 ms（约 30 fps），被跳过的帧直接返回；**保持全分辨率体积渲染**（不做内部降采样，15 fps 下核显 3D 引擎约 40%）；④ Windows GL 上下文 `setSwapInterval(0)`（`wglSwapIntervalEXT(0)`），关闭驱动在 `SwapBuffers` 内忙等垂直同步；⑤ 解码/分析/GL/UI/音频/视频线程命名（`lp-decode`/`lp-analysis`/`lp-gl`/`lp-ui`/`lp-audio`/`lp-video`）仅用于性能诊断。
- **重播/Seek 状态机**：自然播完（`Ended`）后 `play()`/`seek()` 先停输出、回收已退出的 waitReady/decode 线程、清空 ring/队列/EOF、`decoder->seek(0)`，再重启线程与输出，并清零欠载计数。
- **实机验证（Release，Intel HD 520，1366×768）**：TFL 30 s 片段打开即播，逐 2 s 采样全周期 `PLAYING → ENDED 00:30 → 空格重播` 欠载恒为 0；`→` 快进（约 6.7 s→13.3 s）、暂停（15.65 s）、恢复（17.62 s）全程欠载 0；voices 实时播放欠载 0 且如实显示跳过 1 个异常 OAMD（约 32 ms）；`PrintWindow` 抓取状态条 `PLAYING · 延迟 10.7 ms · 未校准 · 欠载 0`；全样片 16 个失败 0。
- **如实标注**：UI 徽章 `全景声 JOC · <layout> 实时`，JOC 卡标题 `Atmos JOC · 实时 · 兼容渲染`，说明当前为兼容/相位重建渲染且顶部声道有无信号取决于文件内容；混叠/重合成导致的绿色声像重心如实以「主要来自 <声道> 声道」补充解释。
- **未来 macOS**：`OpenJocStreamDecoder` 的 FFmpeg 管道读取已分平台（Windows `PeekNamedPipe` 1 ms 可取消轮询；POSIX 非阻塞 `fread` 分支尚未在 Mac 实机编译验证）；`setSwapInterval(0)`、线程优先级/线程名目前仅在 Windows 分支启用；核心解码/渲染与帧间隔闸门不依赖 Windows，macOS 版开始前须先完成 PC 功能审查，并在 Mac 上重新评估 vsync/ProMotion 与帧节奏策略。

**M20 已落地实现（前墙透视视频 + 预览同步重写 + 兼容串扰说明，2026-12-20）**：
- **FRONT 前墙视频**：`VideoPreview` 统一输出 480×270 RGB24 @24 fps（`scale/pad` 保持 16:9），通过线程安全 `VideoFrameMailbox` 同时供左栏封面与 `LuminousVizView` 的 GL 纹理（仅 mailbox 有新帧时上传 `GL_RGB8`；信箱被清空/Seek 重启时左栏收起旧帧、前墙暂回纯 `FRONT`）。`volume.frag` 仅在从房间内侧观察时对前墙平面 `z = uRoom.z - 0.028` 做光线求交，按墙面局部坐标采样纹理（v 翻转、sRGB→线性、×1.10）并绘制金铜细边框；16:9 幕尺寸 3.20×1.80 m（约 64% 墙宽、60% 墙高），`sh>1.80` 按高度收缩、`sw>4.4` 封顶，随相机 yaw/pitch/dist 保持房间 3D 透视，绕到墙外侧不采样。顶栏「前墙视频：开/关」按钮（默认开）即时切换并写日志+Toast；前墙显示视频时 `FRONT` 字样缩至 0.68 倍、下移至 `BASE_Y=-1.32` 让出幕布；关闭后恢复原居中大号 `FRONT`；经典金球视图无体积房间不显示。当前未做开关持久化。
- **预览同步重写（修复秒级旧帧）**：旧 `VideoPreview` 在 2 核机器上因阻塞 `ReadFile` 无法响应重启、worker `exchange(false)` 后 spawn 期间被 UI 再次判落后重复排队、0.4–0.6 s 的 UI 卡顿被误判为 Seek、2 s 启动宽限期覆盖不了 1080p 精确 seek 的 2–4 s 启动耗时，共同导致缩略图/前墙停在数十秒前的旧帧。重写：① Windows `PeekNamedPipe` + `Sleep(3)` 可中断轮询（POSIX 用 `poll(20 ms)` 分支）；② `restartPending` + `respawning` 两段原子协议，UI 在任一为真时不判落后，只有真正 Seek 才覆盖并重新排队；③ `VideoSyncPolicy` 增加墙钟 `elapsedMs`，`bigJump` 条件为 `delta > 0.40 s && (elapsedMs <= 0 || delta > elapsedMs*1.6 + 0.25 s)`，避免 UI 卡顿误判为 Seek；④ 重启目标改为真正 `spawn` 成功时刻的 `audioPosSec - 0.03`，不再用 UI 决策时的旧位置；⑤ Seek/落后重启开始时立即 `mailbox->clear()`，`copyFrameIfNew` 对清空事件返回 `w=h=0` 使左栏收起旧帧（回到同心圆占位）、`LuminousVizView` 隐藏前墙视频（回到纯 `FRONT`），直到 ffmpeg 追到新位置再显示正确帧；`kRestartGraceMs=6000`、`kWayBehindSec=1.5`，避免误杀正在启动/追帧的 ffmpeg；⑥ 保留 `LP_VIDEO_DEBUG=1` 隐藏诊断日志（`%TEMP%\lp_video_debug.log` + `lp_preview_stderr.log`）。实测：Seek 5:00 后 0.3–4.1 s 追平，60 s 连续播放 `framePts` 与 `pos` 差约 0.1 s 且无额外重启；`lp_unit_tests` 新增“6 s 宽限内不重启 / 宽限后落后 >1.5 s 重启 / UI 卡顿 0.5 s 不算 Seek / 真实 Seek 33 ms 跳 1 s 仍重启”等用例，52/52（1153 checks）。
- **OpenJOC 兼容渲染串扰边界（如实标注）**：官方 12:21 7.1.4 测试音在 OpenJOC 0.22.1 兼容/相位重建（profile `five_x_phase`）下，单声道段会向相邻/床声道泄漏约低 1–2.5 dB（如 Rb→Rs+Rb、TFR→TFR+FR、TBL→TBL+Ls）；并非播放器声道映射错误（离线 `render-joc` 与实时 C ABI 输出一致；实测渲染总延迟 609 samples≈12.7 ms；C ABI 未提供对象导出接口，`OPENJOC_POINT_PANNING=objects` 对该样片无可用对象绑定）。GUI 实时 JOC 卡追加说明行「兼容重建可能向相邻声道少量串扰（约 1~2.5 dB，非声道映射错误）」；该提示位于 A02 左栏状态卡内（约 5 行，实测 1366×768 紧凑布局完整显示）。
- **未决/限制**：用户截图中的大额欠载 `668288 / 1145888 / 1446208` 在干净自动化会话（Seek 5:00 连续 60 s 与旧构建 155 s 长播）均为 0，未复现亦未新增根因结论；5.1/5.1.4/7.1/9.1.6 布局切换/Seek、MKV JOC 抽流与长文件全流式稳定性未逐一实机验证；前墙视频仅 Windows OpenGL 4.1 实机验证，POSIX 分支待 Mac 编译；macOS 工作开始前须先经用户审查 PC 功能。

**M21 已落地实现（三套新可视化：声波池 / 金丝声弦 / 声幕极光，2026-12-20）**：
- **定位与切换**：保留原「体积多球」为默认（含原配色、喷射线、绿十字声像标记，不改动）；新增三套暖黑金视图作为顶栏「视图」按钮/`V` 键循环的后续状态：`体积多球 → 声波池 → 金丝声弦 → 声幕极光 → 体积多球`，`--classic` 经典金球仍为隐藏诊断对照。按钮文案 `视图：<名称> ⇄`，底部口径提示随视图更新，日志/Toast 记录视图名，`publishPresentationModel().engineLabel` 追加当前视图名；启动可用环境变量 `LP_VIZ_STYLE=volume|wavepool|strings|aurora` 指定（仅覆盖本次启动，不覆盖已保存偏好）；切换时写入 `settings.json` 的 `vizStyle`（默认 0=体积多球，重启恢复）。
- **统一数据契约**：`VolumeParams.h` 新增 `VizStyle`、`speakerFreq[16]`（逐扬声器 31 子带能量加权谱质心 0..1）、`speakerHistory[16][32]`（12 Hz 包络历史，窗口 `31/12≈2.58 s`，索引 0 最旧→31 最新）、`historyWindowSec`、`StringSegment{x0,y0,x1,y1,speaker,u,u0,u1,family}` 与 `stringSegments[256]/stringSegCount`；`VolumeRenderer` 上传 `uVizStyle/uSpeakerFreq/uSpeakerHist/uHistWindow`。分区色：前置金 `(1,.70,.32)`、环绕琥珀 `(.98,.46,.13)`、顶置暖草金 `(.82,.72,.50)`；三套新视图扬声器图标采用暖金分区色且隐藏旧体积多球喷射连线。
- **声波池（WavePool）**：`volume.frag` 按真实 12 Hz 包络历史延迟查找（不是装饰性随机波），可视波速 `cViz=2.15 m/s`、波长 `0.58 m` 计算各扬声器同心传播/干涉波前；扩散度→相位抖动+碎雾；最小相关系数 `r<-0.08` 时奇偶槽位加 π 反相涟漪；LFE 驱动整池缓慢起伏与由真实脉冲年龄驱动的扩散波包；多声道同时发声按 `activeNow` 软归一 `1/(1+0.14*max(activeNow-1,0))`（单声道测试音保持不变）防止 7.1.4 全开叠成过曝奶白；池面高度梯度转法线/高光/金色波脊；顶置扬声器向下香槟色光柱与脚点光斑；中央听音环；前墙视频正常叠加。
- **金丝声弦（Strings）**：CPU `LuminousVizView::buildStringSegments()` 与片元相机/投影公式同构；每只活动音箱（电平≥0.012）生成一根 16 段三次贝塞尔光弦，从扬声器拉到中央听音珠 `(0,0.02,0)`，抬高 0.42（顶置 0.10），叠加轻微 3D 摆动与真实 16 点 PCM RMS 抖动，并带 speaker/family/u0/u1 元数据。为避免 Intel HD 520 上逐像素循环 96 段导致卡顿，改为独立叠加几何 pass：`VolumeRenderer` 新增 `stringsProgram_/stringsVao_/stringsVbo_`，编译并热重载 `strings.vert` + `strings.frag`（`shaderMtimes_` 扩为 5 个 shader），`drawStringsPass()` 在主 pass 之后、tonemap 之前以 `GL_BLEND(ONE,ONE)` 加法混合写入同一 HDR FBO，`GL_STREAM_DRAW` 每段膨胀为 30 px 半宽屏幕四边形（6 顶点/段，`StringVertex` 40 字节 stride），画完恢复主 VAO；片元只计算到线段距离、核心/光晕、沿线行进脉冲与 `vSide` 边缘淡出。`stringsScene` 负责地板网格、听音环、中央听音珠（降低过曝：`core*(0.42+0.55e)+glow*(0.16+0.42e)`）、高正相关三股麻花光结、扩散雾与暖白小珠+翡翠核心声像标记。
- **声幕极光（Aurora）**：`boxExitPoint()` 求视线离开房间盒的位置，`auroraScene()` 在墙面/天花远侧按每个扬声器方向做角向 lobe × 距离衰减叠加暖金帷幔（墙面竖向褶皱、天花垂落褶皱）；参数调优为 `sigma=mix(0.55,0.85,diffusion)`、`reach=mix(2.4,3.4,lvl)*(0.85+0.35*diffusion)`、`sharp=mix(3.0,1.1,diffusion)`，并叠加流动亮度、扩散度整圈柔光墙洗与细闪；地板为深色抛光面+中央听音环+LFE 呼吸光池；前墙视频开时前墙极光×0.45；按活跃声道数 `bloomNorm=1/(1+0.24*max(activeCount-1,0))` 归一（单声道 TFL 保持全亮度），整体×0.95、天花额外×0.72；相对位置/前墙视频均正常叠加。
- **验证与截图**：`lp_unit_tests` 55/55（1197 checks）通过（新增 `test_m21_viz.cpp` 覆盖风格解析/四态循环与历史追加/4ms 去抖/4.5s 裁剪/32 点线性重采样）；`LP_VIZ_SNAPSHOT` 实抓三套视图在 `--demo` 与真实 30 s TFL 单声道片段下的 GL 帧缓冲（声波池自 TFL 地面投影扩散、声弦由 TFL 汇向中央珠、极光覆盖顶/左墙），并回归体积多球旧画面未变；12:21 官方 7.1.4 主样片 Seek 5:00 JOC 实时播放，三套视图分别连续约 23 s / 12 s / 18 s，状态条均 `PLAYING · 延迟 10.7 ms · 未校准 · 欠载 0`；顶栏按钮点击 4 次日志顺序正确，`V` 键继续循环；截图 `design/screenshots/m21_wavepool_{tfl,demo}.png`、`m21_strings_{tfl,demo}.png`、`m21_aurora_{tfl,demo}.png`、`m21_view_toggle.png`。实机为 Windows Intel HD 520 / 1366×768，PrintWindow 抓不到 OpenGL 子窗（中区白底为已知现象）。
- **收尾（同日）**：纯函数抽离到 `VizStyleModel.h`/`VizHistoryModel.h`；`settings.json` 增加 `vizStyle` 持久化（切换即存、重启恢复；`LP_VIZ_STYLE` 只覆盖本次启动且不覆盖保存值）；A03 演示叠加层顶部加轻量暗角与文字暗影、右上说明改用 `textSecondary`，三套视图 `--demo --present` 快照均清晰可读并显示当前视图名（`design/screenshots/m21_present_{wavepool,strings,aurora}.png`）；实机验证持久化/恢复/覆盖保护（点击两次→`vizStyle=2`、重启恢复「金丝声弦」、环境覆盖 aurora 后切换仍保留 2）。
- **未决/限制**：三套新视图视觉参数尚待用户主观验收；macOS 相关工作须先经用户审查 PC 功能后再开始。

**M22 视觉返工（HDR 泛光 + 3D 声幕极光 + 深水声波池，2026-12-21）**：
- **HDR 泛光**：`tonemap.frag` 新增 `uBloom/uTexel`，在 ACES 色调映射前以 8 方向 × 2 半径（7/19 px）共 17 次采样对亮部做暖金 tint 模糊并加回场景；`VolumeRenderer::render()` 按视图设置 bloom（WavePool 0.62、Strings 0.34、Aurora 0.70、Volume 0），使丝幕/水波高光/光柱的辉光可溢出房间框线而不把整图洗白。
- **3D 声幕极光**：新增独立世界空间几何 pass `aurora.vert` + `aurora.frag`（`VolumeRenderer::drawAuroraPass()`，`GL_BLEND(ONE,ONE)` 加法混合写入主 HDR FBO，`shaderMtimes_` 扩为 7 个 shader）。CPU 端为每只活动扬声器生成由三次贝塞尔边界展开的 3D 半透明扇面丝幕（3 列 × 20 段，`GL_STREAM_DRAW`），主帆从扬声器根点向天花/地面展开，另有天花顶篷、对角、宽纱三种变体；片元绘制清晰亮边、宽褶丝绸明暗、根部放射细丝、沿线流光和根热点。活跃扬声器数量 ≤2 时每只最多 4 片、≤6 时 3 片、否则 2 片（主帆 + 天花顶篷），亮度按 `1/(1+0.10*max(active-1,0))` 软归一。`volume.frag` 的极光环境改为深暖黑展厅墙面 + 铜缝 + 扬声器柔光晕，深色抛光地板 + 音箱长倒影 + 中央听音环；不再将整面墙刷成米金色。
- **深水声波池**：`volume.frag` 将水面抬高至 `waterY=-uRoom.y+0.42`；重写 `sampleWater()`：三波列（主波 k=8.8、毛细 k=14.6、长涌 k=5.4）+ 角度域扭曲 + 波包包络 + 有机背景涌动 + LFE 慢涌/脉冲波包，仍由真实 12 Hz 扬声器包络历史延迟驱动（可视波速 1.45 m/s），以 `pow(clamp(waveA,0,1),24)` 生成细而清晰的琥珀金波峰线；池壁/天花为深色石材 + 铜缝 + 水线窄带焦散，池沿铜金边，池面有天花灯带反射、Schlick Fresnel、焦散金网与中央听音环；所有活动扬声器向水面投射体积光柱（顶置为垂直香槟金光柱，墙/环绕为斜向内光锥），含光源点、落点光斑与闪环。
- **验证与限制**：`lp_unit_tests` 55/55（1197 checks，0 failures）；`LP_VIZ_SNAPSHOT` 实抓 `--demo` 与真实 30 s TFL 片段极光/声波池快照，以及声弦/体积多球回归快照；12:21 官方 7.1.4 主样片 Seek 5:00 JOC 实时播放声波池约 45 s、极光约 24 s，UI 状态条均为 `PLAYING · 欠载 0`，并抓到真实播放中单只环绕声道驱动的琥珀金扇面 GL 快照；归档截图 `design/screenshots/m22_*`。仅 Windows Intel HD 520 / OpenGL 4.1 实机验证；声波池每像素 3 次 `sampleWater` 与 17 tap bloom 增加核显/CPU 负担，长时间高动态片源建议继续 soak；macOS 相关分支待 Mac 编译，开始前须先经用户 PC 功能审查。

#### 6.4.2 输出布局策略

| 目标布局 | 通道数 | 说明 |
|---|---|---|
| 5.1 | 6 | 最小可用 |
| 7.1 | 8 | |
| 5.1.4 | 10 | |
| 7.1.4 | 12 | 实验室主用 |
| 9.1.6 | 16 | 上限 |
| Custom | N | 用户自定义坐标（最多 32） |

#### 6.4.3 TrueHD / MAT 路径（本期最大不确定性）

分两级实现，**不要一次做完**：

- **L1（必须）**：TrueHD 解码到 bed 多声道 PCM（通道数以 `channel_arrangement` 为准），走 ISA 分析与可视化。此时 UI 明确标注"bed 层分析"。
- **L2（可选/研究）**：MAT 对象解析 + 渲染。当前没有成熟的、可直接嵌入的开源对象渲染链；`truehdd` 类项目主要是"解到 PCM"。因此 L2 设计为**插件位**：
  ```cpp
  struct IObjectRenderer {  // v1 只暴露接口，不实现内部
    virtual bool init(const LayoutTarget&) = 0;
    virtual bool render(const ObjectFrame&, float* const* out) = 0;
  };
  ```
  外部可接：Dolby 官方 SDK（未来）、自研、或第三方。v1 若无实现 → 走 L1 并给出明确提示。

> 这一条写进产品文案，避免"以为买了软件就能做 Atmos 对象 QC"的预期错位。

---

### 6.5 M05 Engine B：系统播放 + 捕获

#### 6.5.1 播放

- 优先 `AVPlayer`（`AVPlayerItem` + `AVPlayerLayer`/`AVPlayerItemVideoOutput` 取画面）。
- 需要精确帧控或音频波形时，用 `AVAssetReader`（但会绕开系统 Atmos 渲染，**不用于 S2 场景**）。

#### 6.5.2 捕获（三级方案，按可用性降级）

| 级 | 方案 | 条件 | 说明 |
|---|---|---|---|
| B1 | Core Audio Process Tap（`CATapDescription` + `AudioHardwareCreateProcessTap`） | macOS ≥ 14.2 | 直接捕获本进程（或指定进程）发往设备的音频，多通道；无需用户装驱动 |
| B2 | 系统输出 → 虚拟设备（BlackHole 等）→ 聚合设备 | 任意版本 | 需要用户安装第三方驱动；启动时检测是否已装 |
| B3 | 回环录音（`AVAudioEngine` tap + manual rendering off） | 不推荐 | 仅调试用，延迟大 |

B1 实现要点（⚠️ 需实测确认签名与行为）：
1. 创建 `CATapDescription`，绑定目标进程（自身 PID，或用户选择的进程）。
2. `AudioHardwareCreateProcessTap` 得到 tap 的 `AudioObjectID`。
3. 把 tap 与输出设备组成私有聚合设备（`AudioHardwareCreateAggregateDevice`，加 `kAudioAggregateDeviceIsPrivateKey`），从聚合设备的 IOProc 拿到多通道 PCM。
4. 参数查询：`kAudioTapPropertyFormat` 取采样率/通道数；若返回 2 通道，说明系统已下混 → UI 必须提示"系统未按多声道输出"。
5. 权限：首次调用会触发系统授权；拒绝后必须给"去系统设置"的深链。

**关键验收**：同一 MP4、同一 7.1.4 输出设备，Engine B 取回的通道数应等于设备通道数；若不等，记录到诊断日志并提示原因（设备不支持 / 系统下混 / 布局不匹配）。

#### 6.5.3 Tap 延迟测量与补偿

- 方法：播放内嵌"脉冲+计数"测试音轨（自带 testsrc 音轨），A/B 双链路同时采集，互相关求峰值偏移 Δ。
- 补偿：在指标帧时间戳上减去 `Δ + 用户微调`，使可视化与"听到的"对齐。
- 校准值存项目文件，换设备需重校（UI 提供"一键校准"）。

---

### 6.6 M06 ClockMaster（时钟与同步）

- **主时钟**：输出设备 `AudioTimeStamp.mHostTime`。所有时间换算成 host time，再做媒体时间映射。
- **视频**：以音频时钟为准，视频落后 > 80 ms 丢帧，超前 > 80 ms 停一帧；不做音频迁就视频。
- **可视化**：渲染时用"最近指标帧 + 插值"，允许 1–2 帧延迟，不允许阻塞。
- **Engine B**：主时钟仍是设备 host time，但媒体时间来自 `AVPlayer.currentTime()`；两者用 `AVPlayerItem.timebase` 校准。
- **Seek**：清空环形缓冲 → 重置解码器 → 重置分析滑窗 → 重建时钟基准；期间静音 1 帧防爆音。

---

### 6.7 M07 ChannelMap（通道映射，最容易出事的地方）

**三层布局必须显式建模，不允许隐式假设**：

```
[渲染布局 renderLayout]  ← 解码器输出（如 7.1.4，Dolby 顺序）
        ↓ Map A
[内部分析布局 isaLayout]  ← ISA 固定顺序 + 坐标
        ↓ Map B
[设备布局 deviceLayout]   ← CoreAudio 实际通道顺序
```

- 每个布局 = `{通道数, 通道名数组, 每通道方位角/仰角, 掩码(可选)}`。
- 映射表用 `int map[N]`（-1 表示丢弃/静音），配置可存可导出。
- **通道顺序陷阱**（来自既有项目经验，必须写进代码注释）：
  - WAV `dwChannelMask` 的顺序与 Dolby 内部顺序不同（例如 BL/BR 与 SL/SR 的先后）。
  - FFmpeg 重混会按 MS/DS 掩码枚举重排声道，**重混后的顺序 ≠ 原始 ADM 顺序**；因此本产品严禁对用户素材做隐式重混。
  - 7.1.4 的顶部 4 通道在不同写器里掩码表达不一致：既有经验值 `0x0002D63F` 对应 10 通道的 7.1.4（含 TFL/TFR 与 SL/SR）；遇到 4 顶布局需按 `chna`/`axml` 回查，不能只靠掩码推断。
- **可视化诊断**：通道映射面板必须提供"逐通道测试音（1 kHz 短脉冲）+ 屏幕高亮"功能，点一个通道响一个位置，这是唯一可信的验证手段。

---

### 6.8 M08 ISA Analyzer（指标定义，算法级）

所有指标按 **10 ms 步进、400 ms 滑窗** 计算，输出 `MetricsFrame`（100 fps）。

#### 6.8.1 电平与响度

| 指标 | 定义 | 备注 |
|---|---|---|
| RMS (dBFS) | `10*log10(mean(x²))` 每通道 | 窗内均值 |
| Peak (dBFS) | `max|x|` 每通道 | |
| True Peak | 4× 过采样后取峰（BS.1770-4 附录 2） | 升采样滤波器系数固定 |
| LUFS-M | K 加权后 400 ms 窗 | 门限：绝对 -70 LUFS |
| LUFS-S | 3 s 窗 | |
| LUFS-I | 门控积分（-70 绝对 + -10 相对） | 与 Louduck 共用实现 |
| LRA | 短时响度 10–95 分位 | |
| PLR / PSR | Peak-to-Loudness / Peak-to-Short-term | |

K 加权（48 kHz，✅ 标准系数）：

```
Stage1 (高架): b=[1.53512485958697, -2.69169618940638, 1.19839281085285]
              a=[1, -1.69065929318241, 0.73248077421585]
Stage2 (高通): b=[1, -2, 1]
              a=[1, -1.99004745483398, 0.99007225036621]
```

通道权重 `G_i`：L/R/C = 1.0；环绕（Ls/Rs/Lb/Rb/侧）= 1.41（+1.5 dB）；**LFE 不计入**；顶部声道按环绕处理（若与内部规范不同，做成可切换的 profile，默认 1.41）。

#### 6.8.2 通道相关矩阵

零延迟归一化互相关（窗长 400 ms）：

```
r_ij = Σ(x_i·x_j) / sqrt(Σx_i² · Σx_j²)      ∈ [-1, 1]
```

- 对角线恒 1；对称矩阵只算上三角。
- 时差用 GCC-PHAT 估计 `τ_ij`，用于判断"是否被延迟/极性反相"。
- 判定规则：`r < -0.5` 强反相告警；`|r| < 0.2 且 τ≈0` 判为去相关（扩散感）。

#### 6.8.3 声场能量向量（可视化主驱动）

以扬声器单位方向向量 `u_i`（由布局坐标算）与通道能量 `g_i = RMS_i²`：

```
E = Σ g_i · u_i            （能量重心向量）
P = Σ g_i                  （总能量）
D = 1 - |E| / P            （扩散度 diffuseness，0=点声源，1=全扩散）
方位角 = atan2(E_y, E_x)，仰角 = asin(E_z / |E|)
```

这套量直接驱动 luminous 的"光团位置 + 半径（=D）+ 亮度（=P）"。

#### 6.8.4 HOA 投影（二阶，用于球形能量图）

采用 ACN 顺序 + N3D 归一化（`x` 前、`y` 左、`z` 上）：

```
Y00 = 1
Y1-1 = √3·y        Y10 = √3·z        Y11 = √3·x
Y2-2 = √15/2·xy    Y2-1 = √15/2·yz   Y20 = √5/4·(3z²-1)
Y21  = √15/2·xz    Y22  = √15/4·(x²-y²)
```

编码：`B = Y · s`（s 为通道信号，Y 为扬声器方向上的 SH 矩阵）；解码显示用伪逆 `s' = pinv(Y) · B`；球形热力图直接把 `B` 的 9 个系数重建成方向函数。

#### 6.8.5 其它诊断

- **通道活跃度图**：每通道 RMS 归一化，用于发现"某只音箱没声"。
- **缺失通道告警**：某通道 RMS < -60 dBFS 持续 5 s → 提示（可能是映射错或内容本身静音）。
- **相位一致性**：对 L/R、Ls/Rs 等成对通道给 `r` 与 `τ`。

#### 6.8.6 数据结构

```cpp
struct MetricsFrame {
  int64_t  mediaPtsUs;
  int64_t  hostTime;
  uint32_t chCount;
  float    rmsDb[32], peakDb[32], truePeakDb[32];
  float    lufsM, lufsS, lufsI, lra;
  float    corr[32][32];      // 上三角有效
  float    tauUs[32][32];
  float    energyVec[3];
  float    diffuseness;
  float    hoa[9];
};
```

**性能预算**：12 通道、400 ms 窗、100 fps → 单帧 ≤ 3 ms（M1 Pro 单核）。超预算则降窗长或降到 50 fps（可配置）。

---

### 6.9 M09 luminous Renderer

- 渲染后端：macOS Metal（v1 可用 OpenGL 过度，但必须在 M4 前切 Metal）。
- 视觉编码规则（要固定下来，否则每次都不一样）：

| 视觉属性 | 映射量 | 映射函数 |
|---|---|---|
| 光团位置 | `E` 方向 | 单位球投影 |
| 光团半径 | 扩散度 `D` | 0.1–1.2 |
| 光团亮度 | 总能量 `P`（dB） | -60…0 dB → 0…1，对数 |
| 射线长度 | 单通道 RMS | -60…0 dB → 0…1 |
| 射线颜色 | 通道身份（固定色环） | 每通道固定 hue，不允许随机 |
| 房间线框 | 自定义几何 | JSON 导入 |
| 闪烁/抖动 | 相关系数 | `r>0.8` 球簇轻微收缩；房间不做整间红闪（2026-12-20 按用户反馈移除 `r<-0.5` 反相红闪，保持暖黑金环境稳定） |

- 大屏模式：隐藏控制条、字号 ×1.5、可隐藏调试叠加层。
- 性能：12 通道 × 60 fps，GPU 占用 ≤ 35%。

---

### 6.10 M10 Output（CoreAudio 输出）

- 使用 AudioUnit（`kAudioUnitSubType_HALOutput`）或 `AVAudioEngine` + `AVAudioSinkNode`；推荐直接 HAL AU，通道控制更直接。
- 支持：
  - 物理设备直出（多通道接口，如 8/12/16 通道）；
  - 聚合设备（多台声卡拼一个虚拟设备，`AudioHardwareCreateAggregateDevice`）；
  - 采样率：设备不接受时用 `AVAudioConverter` 重采样（报告里要注明"已重采样"）。
- 缓冲：默认 512 帧（约 10.7 ms @48k），可调 128–2048；UI 显示实测 IO 延迟。
- 通道选择：允许"只用设备的 9–12 通道"这类子集映射。

---

### 6.11 M11 项目与预设（`.lumenproj`）

```json
{
  "schema": "lumen.project/1",
  "name": "验收-某晚会片段",
  "media": { "path": "/Volumes/Media/a.mp4", "hash": "xxh64:...", "durationSec": 312.4 },
  "engine": { "mode": "auto", "resolved": "A" },
  "targetLayout": { "preset": "7.1.4", "speakers": [{"name":"FL","az":-30,"el":0}, ...] },
  "device": { "uid": "AppleUSBAudioEngine:...", "channels": 12, "sampleRate": 48000 },
  "channelMap": { "render": [0,1,2,3,4,5,6,7,8,9,10,11], "isa": [...], "device": [...] },
  "analysis": { "windowMs": 400, "hopMs": 10, "loudnessProfile": "itu-1770-4" },
  "viz": { "camera": [0,0,3,0,0,0], "theme": "amber" },
  "markers": [{ "t": 42.5, "note": "左前上方对象漂移异常" }],
  "calibration": { "engineBLatencyMs": 92.0, "userTrimMs": 0 }
}
```

要求：打开工程时校验 `hash`，不一致则提示"文件已变更，映射可能失效"。

---

### 6.12 M12 QC 报告与导出

- **CSV**：每 10 ms 一行（时间、12 通道 RMS/Peak、LUFS-M/S、扩散度、能量方位角/仰角）。1 小时 12 通道约 36 万行，需流式写。
- **JSON**：汇总统计（积分响度、真峰、LRA、通道相关矩阵时均、告警清单）。
- **截图**：可视化当前帧 PNG（含时间码水印）。
- **PDF 报告**（v1 可先用 Markdown → PDF）：文件信息、引擎与链路说明、设备与布局、指标表、标注截图、结论与"未验证项"声明。
- **必须包含免责段**：说明 Engine A 使用开源渲染、非 Dolby 认证；Engine B 为系统渲染结果。

---

### 6.13 M13 设置 / 权限 / 引导

- 权限清单：音频输入（若需）、音频捕获（Tap）、文件访问（用户选择目录）、屏幕录制（若截图跨窗口）。
- 首次启动三步向导：① 选输出设备 ② 通道试音 ③ 选默认引擎。
- 崩溃恢复：每 5 s 写一次播放位置到 `~/Library/Application Support/LuminousPlayer/recovery.json`。

---

### 6.14 M14 诊断

- 本地日志：`~/Library/Logs/LuminousPlayer/`，按天滚动，默认 info，可切 debug。
- 日志内容规范：每条带 `模块|线程|mediaPts|事件`；**禁止**记录文件内容、禁止联网上传。
- "一键打包诊断"：把日志 + 探针结果 + 系统音频设备快照（`system_profiler SPAudioDataType`）打成一个 zip，供你发我排查。

---

## 7. UI / UX 规范（民向前台 + 工程模式，v1.2 · 黑金）

> 本章是设计真源。配套机器可读设计包在 `mastergo/`（v1.2 黑金版），可直接导入 MasterGo 或由 Agent 按协议执行。
> v1.2 相对 v1.1 的核心变化：**视觉语言从"扁平蓝色工程风"改为"暖黑 + 金铜 + 香槟字 + 大面积发光"的奢华路线**；画板基准从 1280×800 提升到 1440×900。

### 7.1 设计原则

1. **先给结果，再给参数**：打开就能播、就能看到声场；参数藏在工程模式。
2. **术语归零**：前台不出现 JOC / MAT / bed / 相关系数。用户看到的是"影院模式""房间""空间音频"。
3. **画面优先**：可视化占屏 ≥ 70%，控制条压到 92 px，只留一根金线。
4. **奢而不闹**：金色只用于**描边、选中、数值强调**，绝不铺面积；没有彩色按钮墙。
5. **一屏三个事实**：底部状态条只写"布局 / 引擎 / 校准状态"。
6. **失败可自救**：任何失败都给"一键修复"（换引擎、换设备、重新试音）。

### 7.2 双层界面

| 层 | 默认 | 内容 | 切换 |
|---|---|---|---|
| **前台（Consumer）** | ✅ 默认 | 播放、可视化、布局、设备、最近播放 | — |
| **工程模式（Engineering）** | 关闭 | 12 通道电平、相关矩阵、响度、通道映射、检查结果、导出 | `Cmd+Shift+E` |

规则：工程模式复用同一套 token 与组件，不另建语言；关闭时数据管线仍可后台运行，但不上屏。

### 7.3 视觉语言（v1.2）

| 要素 | 规定 |
|---|---|
| 底色 | 暖黑 `#0A0806`，深底 `#050403`；禁止纯黑与冷灰 |
| 面板 | 竖向渐变 `#1A1512 → #100D0B`，1 px 金铜描边（透明度 0.5–0.9），顶部 1 px 高光（香槟 10%） |
| 金色 | 三档：`#F5D9A6`（高光）→ `#D9A25A`（主体）→ `#A9743A`（暗部）；铜色 `#B4703C` 做过渡 |
| 文字 | 主 `#F3EDE3`，次 `#C6B8A6`，弱 `#8A7D6E`；标题用**宋体**（Noto Serif CJK SC / 思源宋体），正文用无衬线，数值用等宽 |
| 描边 | 全局 1 px，禁止 2 px 以上；分割线 `#33291F`，弱线 `#241D16` |
| 发光 | 只出现在可视化核心区与选中态；用径向渐变叠层实现，不用模糊滤镜（保证 SVG 导入一致） |
| 圆角 | 卡片 14，按钮 8，胶囊 11/14 |
| 留白 | 8 pt 栅格；栏间距 24；卡片内边距 20/24 |

**排版规则（避免"廉价感"的关键）**

- 中文标题一律**宋体 + 字距 1.5–4**，不用粗黑体；
- 数值一律等宽 + **字距 -1（大字号）/ +0.5（小字号）**；
- 英文标签用大写 + 字距 1.4–2（`LOUDNESS`、`CHANNELS`），字号 9；
- 一屏最多三种字号层级；禁止 4 种以上。

### 7.4 Design Token（唯一真源 = `mastergo/tokens.json`）

| 类别 | Token | 值 |
|---|---|---|
| 背景 | `color/bg/deep` | `#050403` |
| 背景 | `color/bg/base` | `#0A0806` |
| 背景 | `color/bg/panel` | `#141110` |
| 背景 | `color/bg/elevated` | `#1C1714` |
| 背景 | `color/bg/inset` | `#070605` |
| 文字 | `color/text/primary` | `#F3EDE3` |
| 文字 | `color/text/secondary` | `#C6B8A6` |
| 文字 | `color/text/muted` | `#8A7D6E` |
| 文字 | `color/text/gold` | `#E8C88F` |
| 金 | `color/gold/1` | `#F5D9A6` |
| 金 | `color/gold/2` | `#D9A25A` |
| 金 | `color/gold/3` | `#A9743A` |
| 金 | `color/gold/4` | `#6B4A24` |
| 铜 | `color/copper` | `#B4703C` |
| 线 | `color/hairline` | `#33291F` |
| 线 | `color/hairline-2` | `#241D16` |
| 数据 | `color/cool` / `sage` / `plum` / `rose` | `#6FB7C9` / `#8FA98A` / `#9B7FA6` / `#C08A86` |
| 语义 | `color/semantic/success` | `#8FA98A` |
| 语义 | `color/semantic/warn` | `#D9A25A` |
| 语义 | `color/semantic/danger` | `#C9563F` |

字体三族：`font/serif`（Noto Serif CJK SC / Source Han Serif SC）、`font/sans`（Noto Sans CJK SC / PingFang SC）、`font/mono`（DejaVu Sans Mono / JetBrains Mono）。
字阶：42/32/26/20/17/15/13/11/10/9。间距：4/8/12/16/20/24/32。圆角：8/11/14。

**通道配色（数据色，低饱和以贴合金色）**

| 通道 | Token | 值 |
|---|---|---|
| L | `color/ch/L` | `#D9A25A` |
| R | `color/ch/R` | `#B4703C` |
| C | `color/ch/C` | `#F5D9A6` |
| LFE | `color/ch/LFE` | `#6B4A24` |
| Ls / Rs | `color/ch/surround` | `#6FB7C9` |
| Lb / Rb | `color/ch/back` | `#8FA98A` |
| Ltf / Rtf | `color/ch/top` | `#9B7FA6` |
| Ltr / Rtr | `color/ch/rearTop` | `#C08A86` |

### 7.5 画板清单（v1.2）

| ID | 画板 | 尺寸 | 层级 | 说明 |
|---|---|---|---|---|
| `A01` | 欢迎 / 空状态 | 1440×900 | 前台 | 巨型暗球背景 + 宋体主标题 + 金框拖放区 + 三张最近卡 |
| `A02` | 播放中 · 主界面 | 1440×900 | 前台 | 左栏 272 / 中区可视化 / 右栏 272；控制条 92；状态条 30 |
| `A03` | 演示全屏 | 2560×1440 | 前台 | 仅球体 + 巨型时间码 + 标题；无任何控件 |
| `A04` | 播放方式 | 720×560 | 前台 | 三选一卡片，选中态金色渐变描边 + 微光 |
| `A05` | 声音从哪里出来 | 980×700 | 前台 | 6 张布局卡（2×3）+ 逐只试音 + 延迟校准 |
| `A07` | 工程模式 · 分析 | 1440×900 | 工程 | 12 通道电平 / 12×12 相关矩阵 / 响度 / 检查结果 / 导出 |
| `A08` | 工程模式 · 通道映射 | 980×680 | 工程 | 三层映射表 + 偏移告警 + 重新试音 |
| `A10` | 组件总览 | 1440×1400 | 资产 | 按钮、播放键、房间卡、徽章、工程仪表、对话框、token、字阶 |

### 7.6 主界面布局（A02，像素级）

```
┌───────────────────────────────────────────────────────────────┐
│ 顶栏 72： [◉ LUMINOUS]  ── 文件名（等宽 11，两侧细金线）──   ⚙ ⛶ │
├───────────┬───────────────────────────────────┬───────────────┤
│ 左栏 272  │        可视化（自发光球体）        │  右栏 272      │
│ 封面 232  │        球心 r=0.42、12 条射线      │  LUFS 大字 44  │
│ 标题/副题 │                                   │  12 条细电平   │
│ 4 行元数据│                                   │  扩散度环 34   │
│ 空间音频  │                                   │                │
│ 均衡装饰  │  「现场 · 前左对象掠过」居中 11px  │                │
├───────────┴───────────────────────────────────┴───────────────┤
│ 控制条 92： [▶ 26 金环] 01:24 ──●────────────  🔊 ───  ⛶       │
├───────────────────────────────────────────────────────────────┤
│ 状态条 30： ● 影院模式 7.1.4 · 沉浸渲染 · USB 12ch · 已校准   延迟 10.7 ms │
└───────────────────────────────────────────────────────────────┘
```

规则：左/右栏固定 272；中区自适应，最小 720；球体半径 `min(中区宽, 可用高) × 0.29`；射线长度按通道 RMS 映射（-60…0 dB → 0…1）；球体必须带地面倒影椭圆（`ry = r*0.10`）。

**小屏与适老化补充（2026-12-20，1280×720 PC 验收反馈）**：
- 初始窗口尺寸按屏幕工作区自适应（含原生标题栏边框），最小可缩至 1024×600，确保顶栏「打开文件」「关闭」、左右栏、控制条与状态条完整可见。
- 当客户区宽 `< 1400` 或高 `< 860` 时切紧凑布局：顶栏 54、控制条 68、状态条 26、侧栏 `clamp(224, 248, w/5)`、封面 `clamp(150, 176, 0.27h)`；不隐藏关键控件，不缩小到不可读。
- 播放页与欢迎页顶栏常驻可见「打开文件」「关闭」按钮（保留 `Ctrl/Cmd+O` 打开、`Esc` 返回），解决进入播放模式后无可见打开其他文件与关闭窗口入口的问题。
- A02 右栏 7.1.4 输出电平表显示名为 `L R C LFE Lss Rss Lsr Rsr Ltf Rtf Ltr Rtr`（侧环绕 Lss/Rss、后环绕 Lsr/Rsr、前顶 Ltf/Rtf、后顶 Ltr/Rtr）；内部规范槽位与工程文件仍为 `L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr`。

### 7.7 组件清单（= `mastergo/components.yaml`）

| 组件 | 变体 | 尺寸 | 说明 |
|---|---|---|---|
| `C/Button` | variant: primary/secondary/ghost/danger × state × size | h 38/32 | 主按钮金色渐变 + 顶部高光 |
| `C/IconButton` | state × active | 36×36 | 金线圆环 14 |
| `C/PlayButton` | state: play/pause/loading | 52 | 金色径向渐变 + 内阴影环 |
| `C/Segmented` | items: 2/3 | h 34 | 用于播放方式 |
| `C/FileCard` | state: idle/dragover/loading/error | 600×190 | 金框虚线区 |
| `C/RecentItem` | state | 286×116 | 缩略图 64 + 两行文本 |
| `C/RoomCard` | selected × layout | 276×156 | 同心圆图标 + 宋体标题 |
| `C/RoomCanvas` | mode: sphere/room/polar | 自适应 | 仅画占位与参考球线 |
| `C/ProgressBar` | state | h 3 | 细金线 + 发光把手 |
| `C/Timecode` | role | — | 等宽，主 13 / 次 10 |
| `C/VolumeSlider` | state | 120×24 | |
| `C/Switch` | state | 54×28 | 金色轨道 |
| `C/Dropdown` | state × size | h 34 | |
| `C/Badge` | tone: gold/success/warn/danger/neutral | h 22 | 描边胶囊，无填充 |
| `C/Toast` | tone | 460×58 | 深色玻璃 + 金点 |
| `C/Banner` | tone | 通栏 44 | |
| `C/Dialog` | size | 480/560 宽 | 宋体标题 16 |
| `C/MeterBar` | channels 6/8/12 | 150×10 | 仅工程模式 |
| `C/CorrelationMatrix` | size 8/12 | 288×288 | 暖色梯度，对角金色 |
| `C/SpeakerDot` | channel × state | 12 | 发光点 + 外环 |
| `C/StepIndicator` | step 1–3 | — | |
| `C/Tooltip` | side | — | |
| `C/EmptyState` | kind | 480×240 | |
| `C/ChannelRow` | state: active/muted/mismatch | 848×34 | |

### 7.8 交互与状态

**流程 1 · 打开到出声（≤ 3 次点击）**
拖入 → 「正在识别…」（金线扫过，不做转圈）→ 自动跳 A02 → 自动选引擎/设备 → 播放即出声。

**流程 2 · 换播放方式**
A04 三张卡 + 一句人话解释；切换 ≤ 500 ms，Toast「已切换」，保持位置与相机。

**流程 3 · 首次引导**
① 从哪出声音（耳机 / 电视 / 多只音箱）→ ② 逐只试音（响一只亮一只）→ ③ 完成。

**失败态**：一句话 + 一个金按钮，例：「这个文件是 MKV 封装，系统播放器不支持，已自动改用沉浸渲染。」

**演示模式（A03）**：`F` 或 `⛶` 进入；ESC 退出；支持第二屏输出（`NSWindow` 全屏到指定 `NSScreen`）；进入后 3 s 内鼠标隐藏。

### 7.9 无障碍与键位

- 正文对比度 ≥ 4.5:1（暖白 on 暖黑 ≈ 13:1，达标）；
- 焦点环：1.5 px 金色 + 外侧 3 px 15% 金光，**必须可见**；
- 键盘：Space 播放、←/→ ±5 s、F 演示、ESC 退出、`Cmd+Shift+E` 工程模式；
- VoiceOver：可视化提供文字摘要（"能量集中在左前方，扩散度 0.42"）。

### 7.10 MasterGo 落地：机器可读设计包

MasterGo **没有公开的文件写入 API**，所以按三条路径实现，产物全部在 `mastergo/`：

| 路径 | 产物 | 导入方式 | 到什么程度 |
|---|---|---|---|
| ① 令牌 | `tokens.json`（DTCG） | 建变量/样式（能批量导入则导入，否则按表手建约 10 min） | 颜色/字号/间距完全对齐 |
| ② 图层 | `frames/A01…A10.svg` | 直接拖进画布 | 得到**可编辑矢量画板**，渐变描边保留 |
| ③ 结构 | `components.yaml` / `artboards.yaml` | 人按表建组件；或 Agent 走 `README.md` 协议 | 组件/变体/Auto Layout 完整复刻 |

**Agent 操作协议**（详见 `mastergo/README.md` 第 3 节）：S0→S8 九步，每步带断言（画板数=8、尺寸匹配、组件数≥24），幂等（同名先查再建），失败回退表齐备。

### 7.11 与代码的对应

| 设计侧 | 代码侧 |
|---|---|
| `tokens.json` 的 `color/gold/2` | `Theme::colour("gold.2")` |
| `C/PlayButton` | `PlayButton : juce::Button` |
| `C/RoomCanvas` | `LuminousCanvas`（CAMetalLayer 宿主） |
| `A07` / `A08` | `EngineeringPanel`（`Cmd+Shift+E`） |
| `A03` | `PresentationWindow`（可指定 `NSScreen`） |

## 8. 非功能需求

### 8.1 性能预算（M1 Pro / 16 GB 基准）

| 项 | 目标 | 上限 |
|---|---|---|
| 冷启动到可交互 | ≤ 1.2 s | 2.0 s |
| 探针（4 GB MKV） | ≤ 1.5 s | 3.0 s |
| 播放 7.1.4 + 可视化 CPU | ≤ 18% | 30% |
| Engine B（含 Tap）额外延迟 | ≤ 120 ms | 200 ms |
| 指标帧计算 | ≤ 3 ms/帧 | 6 ms |
| 视频预览（M6/M20，左栏封面 + FRONT 前墙） | 480×270@24 fps，音频主时钟驱动；Seek 后尽量 2 s 内追平，稳态与音频位置差 ≤0.2 s（M20 实测约 0.1 s） | 启动/Seek 后允许短暂追帧（2 核机器实测 0.3–4.1 s），稳态不得停留在旧帧 |
| 可视化帧率 | 60 fps | ≥ 50 fps |
| 内存（12 通道 4K 视频） | ≤ 900 MB | 1.5 GB |
| 连续播放稳定性 | 2 h 无丢帧 | — |
| 音频回调超时（xrun） | 0 | ≤ 2/h |

### 8.2 可靠性

- 音频路径任何异常不得崩溃：解码失败 → 静音 + 错误码，不 terminate。
- 设备热插拔：监听 `kAudioHardwarePropertyDevices`；设备消失 → 暂停 + 提示 + 切默认设备（不自动续播）。
- 崩溃恢复：重开时提示"上次播放到 00:42:10，是否继续"。

### 8.3 可访问性

- 全键盘可达；焦点环 2px `color/accent/amber`。
- VoiceOver：所有控件有 label；电平条提供数值 label。
- 支持 200% 缩放（缩放系数作用于 UI，不影响可视化画布分辨率）。

### 8.4 本地化

- v1：简体中文为主，英文文案同步写入 `i18n/en.json`；所有文案走 key，禁止硬编码中文到 UI 代码。

---

## 9. 错误码与用户提示

| 码 | 场景 | 用户文案 | 处置 |
|---|---|---|---|
| `E_PROBE_FAIL` | 探针失败 | "无法识别该文件容器，可能是损坏或非标准封装" | 提供"用 ffprobe 详情"按钮 |
| `E_NO_AUDIO` | 无音轨 | "文件内没有可识别的音频轨道" | — |
| `E_JOC_UNSUPPORTED` | JOC 无法渲染 | "检测到 JOC 对象流，但渲染器不可用，已切换到 bed 声道床模式" | 提示安装/启用 OpenJOC |
| `E_MAT_UNSUPPORTED` | MAT 无渲染 | "该 TrueHD 含 Atmos 元数据，当前版本仅分析 bed 层" | 说明 L2 未实现 |
| `E_ENGINE_B_MKV` | MKV 选 B | "MKV 无法交给系统播放器，请使用 Engine A" | 一键切 A |
| `E_TAP_DENIED` | 无捕获权限 | "系统音频捕获未授权" | 深链到设置 |
| `E_TAP_STEREO` | 捕获到 2 通道 | "系统按立体声输出，无法做多音箱可视化" | 检查设备/布局 |
| `E_DEVICE_CHANNELS` | 设备通道不足 | "当前设备仅 N 通道，目标布局需 M 通道" | 打开音频 MIDI 设置 |
| `E_FORMAT_MISMATCH` | 布局不匹配 | "渲染布局与设备布局不一致，已启用默认映射" | 打开映射编辑器 |
| `E_DEMUX_STALL` | 连续坏包 | "读取中断，文件可能损坏" | 停止并保留日志 |
| `E_DECODE_FALLBACK` | 解码降级 | "对象渲染失败，已降级为声道床" | 记录并继续 |
| `E_LICENSE` | 开源许可缺失 | "缺少开源许可声明，请检查安装完整性" | 阻止启动 |

文案原则：**说清"发生了什么 + 现在是什么状态 + 下一步点哪"**，不写"错误 -1"。

---

## 10. 构建、打包与发布（含"低频 CI"策略）

### 10.1 双环境开发模型

| 环境 | 用途 | 工具 |
|---|---|---|
| **Windows PC（主战场）** | 写 90% 代码、跑单测、调试 UI 与 DSP、Mock 播放 | VS 2022 + CMake + vcpkg（仅 Windows 侧依赖）+ JUCE |
| **Mac（发版/集成）** | 平台层真机验证、多声道声卡测试、打包签名公证 | Xcode CLT + CMake + Homebrew，建议每周一次集中跑 |

代码同步：`git` 私有仓库（局域网裸仓库或 GitHub 私有库均可）。**只作为代码源，不挂自动构建**。

```bash
# Windows → Mac 同步（任选其一）
git push origin main                 # 走仓库
git bundle create lp.bundle main     # 离线
rsync -av --exclude build/ ./ mac:/Users/you/dev/luminous-player/
```

### 10.2 CMake 预设

```jsonc
// CMakePresets.json（节选）
{
  "version": 6,
  "configurePresets": [
    { "name": "windows-dev",  "generator": "Visual Studio 17 2022", "binaryDir": "${sourceDir}/build/win",
      "cacheVariables": { "LP_PLATFORM": "mock", "LP_ENABLE_OPENJOC": "OFF" } },
    { "name": "macos-debug",  "generator": "Xcode", "binaryDir": "${sourceDir}/build/mac",
      "cacheVariables": { "LP_PLATFORM": "macos", "LP_ENABLE_OPENJOC": "ON", "CMAKE_OSX_ARCHITECTURES": "arm64;x86_64" } },
    { "name": "macos-release","inherits": "macos-debug",
      "cacheVariables": { "CMAKE_BUILD_TYPE": "Release" } }
  ]
}
```

CMake 选项（必须实现）：

| 选项 | 默认 | 说明 |
|---|---|---|
| `LP_PLATFORM` | `mock` | `mock` / `macos` |
| `LP_ENABLE_OPENJOC` | `OFF` | 打开后链接 OpenJOC 后端 |
| `LP_ENABLE_TAP` | `OFF` | Engine B 捕获（仅 macos） |
| `LP_BUILD_CLI` | `ON` | headless 批处理 |
| `LP_BUILD_TESTS` | `ON` | 单测 |
| `LP_STRICT_WARNINGS` | `ON` | `-Wall -Wextra -Werror`（CI 关闭 Werror 以免阻塞） |

### 10.3 本地构建脚本（Mac 侧，只在你需要时手动跑）

`scripts/macos/build.sh`

```bash
#!/usr/bin/env bash
set -euo pipefail
cmake --preset macos-release
cmake --build build/mac --config Release --target LuminousPlayer -j"$(sysctl -n hw.ncpu)"
echo "built: build/mac/Release/LuminousPlayer.app"
```

`scripts/macos/sign-notarize.sh`（变量从 `scripts/macos/env.sh` 读，**不入库**）

```bash
#!/usr/bin/env bash
set -euo pipefail
APP="build/mac/Release/LuminousPlayer.app"
IDENTITY="${LP_SIGN_ID:?set LP_SIGN_ID}"
TEAM="${LP_TEAM_ID:?set LP_TEAM_ID}"
PROFILE="${LP_NOTARY_PROFILE:?set LP_NOTARY_PROFILE}"

codesign --force --deep --options runtime --timestamp \
  --entitlements packaging/entitlements.plist --sign "$IDENTITY" "$APP"

ditto -c -k --keepParent "$APP" build/LP.zip
xcrun notarytool submit build/LP.zip --keychain-profile "$PROFILE" --wait
xcrun stapler staple "$APP"
spctl -a -vvv -t exec "$APP"
```

`scripts/macos/package-dmg.sh`：`create-dmg --volname "Luminous Player" --window-size 640 400 ...`

**entitlements 要点**：`com.apple.security.device.audio-input`（Tap 需要）、关闭 App Sandbox（专业音频工具需直接访问设备与文件系统；若要上架 App Store 另议，本期走 Developer ID 分发）。

### 10.4 GitHub 触发策略（严格执行，避免刷构建）

| 触发 | 是否启用 | 说明 |
|---|---|---|
| `push` 到任意分支 | ❌ | 完全不挂 |
| `pull_request` | ❌ | 不做 PR 预览构建 |
| `push: tags: v*` | ✅ | 唯一自动触发：生成 dmg + 校验和 + Release Notes |
| `workflow_dispatch` | ✅ | 手动按钮，参数化（是否公证、是否上传） |
| 定时 | ❌ | 不设 cron |

`.github/workflows/release.yml` 骨架：

```yaml
name: release
on:
  push:
    tags: ['v*']
  workflow_dispatch:
    inputs:
      tag: { description: 'version tag', required: true }
      notarize: { description: 'notarize?', type: boolean, default: true }

concurrency:
  group: release-${{ github.ref }}
  cancel-in-progress: true

jobs:
  build:
    # 二选一：
    # A) runs-on: macos-14（GitHub 托管，按次计费，仅发版时跑）
    # B) runs-on: [self-hosted, macOS, lp-mac]（自己的 Mac，零分钟消耗）
    runs-on: macos-14
    steps:
      - uses: actions/checkout@v4
      - name: build
        run: ./scripts/macos/build.sh
      - name: sign & notarize
        if: inputs.notarize
        run: ./scripts/macos/sign-notarize.sh
      - name: dmg
        run: ./scripts/macos/package-dmg.sh
      - uses: actions/upload-artifact@v4
        with:
          name: LuminousPlayer-${{ github.ref_name }}
          path: build/*.dmg
          retention-days: 7
```

配套约束：
- 依赖预编译缓存（FFmpeg/OpenJOC 产物）走仓库 Release 附件或自建制品目录，避免每次从源码编译；
- 只在发版当天打 tag，**不要每改一行就打 tag**；
- 若用自托管 Mac runner，务必设置 `--labels lp-mac` 并关闭"允许公共仓库 PR 触发"。

### 10.5 版本与变更记录

- 语义化版本 `MAJOR.MINOR.PATCH`；`BUILD = YYYYMMDD.N` 写入 `Info.plist` 的 `CFBundleVersion`。
- `CHANGELOG.md` 用 Keep a Changelog 格式；每条变更标注"影响引擎（A/B/两者）"。

---

## 11. 测试计划与验收

### 11.1 样片矩阵（必须备齐，缺失不算通过）

| ID | 容器 | 音频 | 视频 | 布局 | 特征 | 用途 |
|---|---|---|---|---|---|---|
| F01 | MP4 | EAC3+JOC | H.264 | 5.1.4 | 标准流媒体 Atmos | Engine A JOC 主用例 |
| F02 | MP4 | EAC3+JOC | HEVC 4K | 7.1.4 | 高码率 | 性能/同步 |
| F03 | MP4 | EAC3 无 JOC | H.264 | 5.1 | 普通 DD+ | 降级路径 |
| F04 | MKV | TrueHD+MAT | HEVC | 7.1.4 | 蓝光原盘 | Engine A L1 |
| F05 | MKV | TrueHD 无 MAT | H.264 | 5.1 | 普通 TrueHD | 兼容性 |
| F06 | MP4 | AAC 立体声 | H.264 | 2.0 | 最低配 | 边界/告警 |
| F07 | MKV | EAC3+JOC（转封装用） | H.264 | 5.1.4 | 容器差异 | 转封装验证 |
| F08 | MP4 | PCM 12ch | 无 | 7.1.4 | 逐通道测试音 | 通道映射金标准 |
| F09 | — | 损坏文件 | — | — | 截断/坏包 | 错误处理 |
| F10 | MP4 | EAC3+JOC 长片 | — | 7.1.4 | ≥ 60 min | 稳定性 |

> F08 自己生成（见附录 A.4），是判断"通道是否错位"的唯一权威依据。

### 11.2 单元测试（Windows 上必须全绿）

- 决策矩阵：19 条规则组合（表驱动，含边界）；
- 通道映射：8 种布局 × 6 种设备布局 = 48 组合，断言输出索引；
- K 加权滤波器：与 BS.1770 参考实现误差 < 0.1 LU；
- LUFS 积分：对 EBU 3341 测试序列，误差 < 0.1 LU；
- True Peak：4x 过采样对 -1 dBFS 方波不超 0.3 dB；
- 相关矩阵：已知极性与延迟的合成信号，`r` 与 `τ` 误差 < 1%；
- HOA：单声源编码/解码往返误差 < -40 dB；
- 探针：对 F01/F04/F05/F07 的 `hasJOC/hasMAT` 断言；
- 环形缓冲：并发读写压力 1e7 次无数据竞争（TSan）；
- 项目文件：schema 往返序列化一致。

### 11.3 客观音频测试（Mac 上跑，每版一次）

1. **通道身份测试**：播 F08（逐通道 1 kHz），观察电平条 → 只应有一条亮；点亮位置与物理音箱一致。
2. **极性测试**：F08 内置反相脉冲对，`r` 应显示 ≈ -1。
3. **A/B null test**：同文件 Engine A 与 Engine B 同时采集，做差；理想情况下差值能量应显著低于原信号（不是完全为零，两者渲染不同，只用于发现 gross error）。
4. **延迟测量**：按 6.5.3 求 Δ，记录到工程与日志。
5. **xrun 统计**：播放 30 min，`xrun == 0`。

### 11.4 验收标准（DoD）

- [ ] F01/F04 在 12 通道设备上播放，逐通道测试全对
- [ ] Engine 切换 ≤ 500 ms，位置误差 ≤ 50 ms
- [ ] 指标帧 100 fps 稳定，CPU ≤ 18%
- [ ] 可视化 ≥ 60 fps，音画偏差 ≤ 120 ms
- [ ] 全部错误码有对应 UI 与恢复路径
- [ ] 导出 CSV/JSON/PDF 内容完整、可复现
- [ ] 冷启动 ≤ 1.2 s，无 Dock 图标二次弹跳
- [ ] 崩溃率：连续 2 h 播放 0 次
- [ ] 安装包通过 `spctl` 验证，首次启动无 Gatekeeper 阻断
- [ ] 开源许可页完整（FFmpeg LGPL、OpenJOC、JUCE 等）

---

## 12. 里程碑与工作量

| 阶段 | 内容 | 产出 | 预估人日 |
|---|---|---|---|
| **M0** | 仓库骨架、CMake 预设、Mock 后端、日志、i18n 框架 | 能跑空窗口 + 单测 | 4 |
| **M1** | M01 探针 + M02 Demux + 命令行验证脚本 | `lp-cli probe` 可用 | 6 |
| **M2** | M03 解码（FFmpeg）+ M07 通道映射 + M10 输出 | bed 多声道能出声 | 8 |
| **M3** | M04 JOC 路径（OpenJOC 适配 + 降级） | F01 能渲染 | 10 |
| **M4** | M08 ISA 指标（电平/响度/相关/HOA） | 指标帧 + 单测 | 9 |
| **M5** | M09 luminous 渲染 + 数据驱动视觉编码 | 可视化跑起来 | 9 |
| **M6** | M06 时钟同步 + seek + 视频 | 音画同步达标 | 7 |
| **M7** | M05 Engine B（AVPlayer + Process Tap + 校准） | A/B 切换可用 | 9 |
| **M8** | UI 全量（A01–A10）+ 快捷键 + 可访问性 | 可交付界面 | 12 |
| **M9** | M11 工程文件 + M12 报告导出 | QC 闭环 | 6 |
| **M10** | 打包、签名、公证、DMG、许可页 | 可分发 app | 4 |
| **M11** | 稳定性/性能打磨、样片全测 | 达到 DoD | 8 |
| **缓冲** | 未知项（MAT 对象、TrueHD 异常样片等） | — | 12 |
| **合计** | | | **≈ 104 人日** |

关键路径：M1 → M2 → M3（JOC 是最大风险）→ M4/M5 可并行 → M6 → M7。

---

## 13. 风险登记册

| # | 风险 | 概率 | 影响 | 缓解 |
|---|---|---|---|---|
| R1 | OpenJOC 只提供 CLI，无法进程内集成 | 中 | 高 | 先做 `IOpenJocBackend` 双实现（进程内/管道），M3 第一周就验证 |
| R2 | OpenJOC 对部分 JOC 变体解析失败 | 中 | 高 | 建立样片库早发现；失败降级 bed + 明确提示 |
| R3 | TrueHD+MAT 对象渲染无成熟开源实现 | 高 | 中 | v1 只做 bed（L1），留 `IObjectRenderer` 插件位 |
| R4 | Process Tap 拿到的不是多声道 / 签名变化 | 中 | 高 | M7 第一周做技术验证（V-04），失败则退回 B2 虚拟设备方案 |
| R5 | 通道顺序错位（最难查） | 高 | 高 | 逐通道测试音 + F08 金标准 + 映射单测 48 组合 |
| R6 | 许可/专利风险（Dolby 相关） | 中 | 高 | 仅本地文件、不宣称认证、报告写明实现来源；商用前评估授权 |
| R7 | FFmpeg LGPL 合规 | 低 | 中 | 动态链接 + 提供源码获取方式 + 许可页 |
| R8 | 公证/签名流程卡住 | 中 | 中 | 提前跑一次全流程；保留不公证的内部包 |
| R9 | Windows 上无法调平台层，问题积压 | 高 | 中 | Mock 后端要足够真（可注入测试 PCM）；每周一次 Mac 集成 |
| R10 | 性能不达标（12 通道 + 4K） | 中 | 中 | 指标计算 SIMD 化；可视化降分辨率；提供"性能模式" |

---

## 14. 待核实清单（编码前必须逐条实测）

| 编号 | 待核实项 | 验证方法 | 失败后方案 |
|---|---|---|---|
| V-01 | EC3 `dec3` 盒与码流中 JOC 复杂度的解析偏移 | 用 F01/F03 对比，打印字段，人工核对 | 只信码流级检测，容器级仅作提示 |
| V-02 | OpenJOC 的接口形态（库/CLI）、License、是否支持自定义扬声器坐标 | 读仓库 README/Cargo.toml，跑最小 demo | 子进程 + 管道；不支持自定义坐标则只支持标准布局 |
| V-03 | TrueHD 中 MAT 的可靠识别方法 | 用 F04/F05 对比 `channel_arrangement` 与帧结构 | 三态 `maybe`，不承诺 |
| V-04 | `CATapDescription` + `AudioHardwareCreateProcessTap` 在 14.2+ 的实际行为：能否拿到多通道、权限提示、是否影响原播放 | 写 60 行 demo，在 7.1.4 设备上跑 | 退回聚合设备 + BlackHole |
| V-05 | 系统在 12 通道 USB 设备上对 MP4 Atmos 的实际渲染通道数 | 播放 F02，读 Tap 格式 | UI 提示"系统下混" |
| V-06 | 聚合设备跨两台声卡的时钟同步稳定性 | 30 min 播放观察 xrun | 建议单台多通道接口 |
| V-07 | MKV(EAC3+JOC) 转封装到 MP4 后 JOC 是否保留 | F07 转封装后跑探针 + 播放 | Engine B 不支持该文件，只走 A |
| V-08 | `dwChannelMask` 0x2D63F 在目标素材中的实际含义 | 对 F04 解析 `chna`/`axml` 交叉验证 | 按文件实测，不硬编码 |
| V-09 | Metal 与 JUCE 混合渲染（JUCE 组件内嵌 CAMetalLayer）可行性与性能 | 最小 demo，测 60 fps | 用 JUCE OpenGL 或独立 NSView |
| V-10 | 公证后 Process Tap 权限是否正常（entitlements 影响） | 公证包实机测试 | 调整 entitlements 或改 Developer ID 直装 |

> 规则：任何一条 `⚠️` 在代码里都必须有 `// VERIFY(V-xx)` 注释，验证后改成结论并删标记。

---

## 15. 附录

### A. FFmpeg 命令速查（探针期自用，不进入产品主路径）

```bash
# 1. 基本信息
ffprobe -v error -show_streams -show_format -of json input.mp4

# 2. 只看音频流关键字段
ffprobe -v error -select_streams a:0 \
  -show_entries stream=codec_name,profile,sample_rate,channels,channel_layout,bit_rate \
  -of default=nw=1 input.mkv

# 3. 提取音频 ES（媒体流）
ffmpeg -v error -i input.mp4 -map 0:a:0 -c:a copy -f data out_audio.es

# 4. 提取视频（保留时间戳）
ffmpeg -v error -i input.mkv -map 0:v:0 -c:v copy out_video.hevc

# 5. MKV → MP4 转封装（仅当编码兼容时；TrueHD 不适用）
ffmpeg -v error -i input.mkv -map 0 -c copy -movflags +faststart out.mp4

# 6. 拆成多声道 WAV 以便逐通道检查（注意：会改变容器，不用于 QC 结论）
ffmpeg -v error -i input.mp4 -map 0:a:0 -c:a pcm_s24le -rf64 always out.wav
```

> 注意：`-f data` 是"裸流"通用做法；具体 `eac3`/`truehd` 专用 muxer 是否存在取决于编译配置（⚠️ V-02 一并确认）。

### B. 逐通道测试音生成（Python，生成 F08）

```python
# gen_chan_test.py —— 12 通道，每通道 1 kHz 0.5 s 脉冲，间隔 0.5 s
import numpy as np, soundfile as sf
sr, ch, dur = 48000, 12, 0.5
gap = np.zeros(int(sr*dur))
frames = []
for c in range(ch):
    t = np.arange(int(sr*dur))/sr
    tone = 0.5*np.sin(2*np.pi*1000*t)*np.hanning(len(t))
    blk = np.zeros((len(tone), ch)); blk[:, c] = tone
    frames += [blk, np.zeros((len(gap), ch))]
sf.write("chan_test_12ch.wav", np.vstack(frames), sr, subtype='PCM_24')
```

### C. WAVE 声道掩码位表（用于与 `dwChannelMask` 对照）

| 位 | 掩码 | 通道 | 位 | 掩码 | 通道 |
|---|---|---|---|---|---|
| 0 | `0x1` | FL | 9 | `0x200` | SL |
| 1 | `0x2` | FR | 10 | `0x400` | SR |
| 2 | `0x4` | FC | 11 | `0x800` | TC |
| 3 | `0x8` | LFE | 12 | `0x1000` | TFL |
| 4 | `0x10` | BL | 13 | `0x2000` | TFC |
| 5 | `0x20` | BR | 14 | `0x4000` | TFR |
| 6 | `0x40` | FLC | 15 | `0x8000` | TBL |
| 7 | `0x80` | FRC | 16 | `0x10000` | TBC |
| 8 | `0x100` | BC | 17 | `0x20000` | TBR |

规则：WAVE 内通道物理顺序 = 位序升序。`0x2D63F` 展开为 FL/FR/FC/LFE/BL/BR/SL/SR/TFL/TFR（10 通道），是既有项目经验值，**遇到 4 顶部布局必须回查 `chna`/`axml`，不可只按掩码推断**（经验来源见项目既有声道顺序分析记录）。

### D. 关键 CoreAudio / AVFoundation API 清单

| 用途 | API |
|---|---|
| 枚举设备 | `kAudioHardwarePropertyDevices` + `AudioObjectGetPropertyData` |
| 设备通道能力 | `kAudioDevicePropertyStreamConfiguration` |
| 设备首选布局 | `kAudioDevicePropertyPreferredChannelLayout` |
| 缓冲/延迟 | `kAudioDevicePropertyBufferFrameSize` / `SafetyOffset` / `Latency` |
| 输出 IO | `AudioDeviceCreateIOProcIDWithBlock` 或 HAL Output AudioUnit（`kAudioUnitSubType_HALOutput`） |
| 聚合设备 | `AudioHardwareCreateAggregateDevice` / `AudioHardwareDestroyAggregateDevice` |
| 进程音频捕获 | `CATapDescription` + `AudioHardwareCreateProcessTap`（macOS 14.2+，⚠️ V-04） |
| 引擎内取数 | `AVAudioEngine` + `AVAudioSinkNode` |
| 系统播放 | `AVPlayer` / `AVPlayerItem` / `AVPlayerItemVideoOutput` |
| 时间基准 | `CMClockGetHostTimeClock` / `CMTimebase` |

布局标签（数值以 `CoreAudioTypes.h` 为准，不要凭记忆写常量）：`kAudioChannelLayoutTag_MPEG_5_1_A/B/C`、`_MPEG_7_1_A/B/C`、`_Atmos_5_1_2`、`_Atmos_5_1_4`、`_Atmos_7_1_4`、`_Atmos_9_1_6`、`_DiscreteInOrder`。

### E. 代码规范（简）

- C++20；`snake_case` 函数、`PascalCase` 类型；头文件 `#pragma once`。
- 实时线程函数前缀 `rt_`，并在文件顶部注明"RT-safe"。
- 禁止在 `dsp/` 与 `core/` 里出现平台宏；平台差异一律走接口。
- 每个模块一个 `README.md`，写清"输入/输出/线程/失败模式"。
- 提交信息：`模块: 动作`（如 `media/probe: 增加 dec3 解析`）。

### G. 字体与依赖包（`deps/`，Agent 可直接执行）

字体与工具链不在正文里零散描述，统一收在项目根目录 `deps/`，人读 `deps/README.md`，Agent 读结构化文件。

| 文件 | 内容 |
|---|---|
| `deps/fonts.json` | 3 款字体：`family` 名、仓库、asset 匹配规则、字重、许可证、`otf_glob` |
| `deps/dependencies.yaml` | 22 条依赖（工具/库/服务），字段 `id / kind / required / platform / version / source / install / verify / confidence / notes` |
| `deps/check_deps.py` | 逐条跑 verify，输出表格；缺 `required` 项返回退出码 1 |
| `deps/fetch_fonts.py` | 从 GitHub Releases 下载并解压字体；API 403 时自动回退 HTML 解析，无需 token |
| `deps/install_macos.sh` | brew + rustup + 字体拷入 `~/Library/Fonts` |
| `deps/install_windows.ps1` | winget + rustup + 字体拷入 `%LOCALAPPDATA%\Microsoft\Windows\Fonts` 并写 HKCU 注册表 |

**三款字体（均 SIL OFL 1.1，可随 App 分发）**

| 角色 | family | 字重 | 用法约束 |
|---|---|---|---|
| 标题 / 品牌 | `Source Han Serif SC` | Medium / SemiBold / Bold | 34–56pt，字距 +1.5 ~ +4；**禁止用黑体替代**，会丢失奢华调性 |
| 正文 / 按钮 | `Source Han Sans SC` | Regular / Medium | 13–15pt，行高 1.6；小标签 10–11pt，字距 +1.2，全大写 |
| 数值 / 时间码 | `JetBrains Mono` | Regular / Medium | 11–13pt；大字号时间码字距 −1；**禁止用于中文**（无 CJK 字形，会显示 □） |

三族在 MasterGo 与 JUCE 中必须写同一 `family` 名；`Noto Serif/Sans CJK SC` 为同源别名，可作为系统回退，但设计文件统一用 `Source Han *`。

**编码前强制动作**：先跑 `python3 deps/check_deps.py`，全绿再开工；`openjoc` 与 `truehdd` 两项 `confidence: low`（见第 14 章 V-02/V-03），集成前必须人工确认仓库地址与接口形态。

### F. 术语与免责

- 本文所有"Dolby/Atmos/JOC/MAT"仅作技术描述；Engine A 使用开源实现，**不代表**经 Dolby 认证，输出不可用于对外合规声明。
- 本产品仅处理用户本地合法持有的文件，不提供任何内容获取能力。
- 待核实项（第 14 章）未闭环前，相关功能一律标为"实验性"并在 UI 上明示。

---

## 16. ImmersiveCore：可复用解码渲染内核（供 owlocus 复用）

> 本章是 v1.1 新增的**硬性架构约束**：解码/渲染/通道/时钟这一层，必须能脱离 Luminous Player 单独编译、单独测试、单独授权给 owlocus 使用。做不到这一条，未来一定会变成"两个产品各维护一套、行为不一致"。

### 16.1 分层与边界

```
┌─────────────────────────────────────────────┐
│ Shell（产品外壳，各产品各自实现）             │
│  Luminous Player（民向 UI） / owlocus（专业 UI）│
├─────────────────────────────────────────────┤
│ ImmersiveCore（本文档定义的库，唯一内核）      │
│  ic::Session / ic::Decoder / ic::Renderer    │
│  ic::ChannelMap / ic::Clock / ic::Meter      │
├─────────────────────────────────────────────┤
│ Platform Backends（可替换）                   │
│  ic::IAudioOutput  ic::ICapture  ic::IFileIO │
└─────────────────────────────────────────────┘
```

**边界判据（代码评审用）**：ImmersiveCore 目录下若出现 `#include <juce_*>`、`NSView`、`JUCE` 类型、任何 UI 概念（窗口/主题/图标），即视为越界，必须打回。

### 16.2 分层职责

| 层 | 允许依赖 | 禁止 |
|---|---|---|
| ImmersiveCore | C++ 标准库、FFmpeg（静态/动态）、可选 OpenJOC、平台抽象接口 | UI 框架、产品配置、网络、云服务 |
| Platform Backend | CoreAudio / AVFoundation / （后续 Windows WASAPI） | 业务逻辑、DSP 算法 |
| Shell | 全部 | 直接调用 FFmpeg（必须经 ImmersiveCore） |

### 16.3 对外 API（v1 契约，尽量小而稳）

```cpp
namespace ic {

// ---- 会话 ----
struct OpenOptions {
  std::string path;
  EnginePreference engine = EnginePreference::Auto;  // Auto / Immersive / System
  LayoutTarget target;            // 目标扬声器布局（坐标数组，非仅枚举）
  int preferredSampleRate = 48000;
  bool enableAnalysis = true;     // 关闭可省 CPU（纯播放场景）
};

enum class EventType { Opened, ProbeReady, Playing, Paused, Ended,
                       WarningRaised, ErrorRaised, EngineSwitched };

struct Event { EventType type; int64_t ptsUs; std::string code; std::string msg; };

class ICORE_API Session {
public:
  static std::unique_ptr<Session> create(OpenOptions, IAudioOutput*, ICapture*);
  bool open();                       // 探针 + 建链，不阻塞 UI 线程
  bool play(); bool pause(); bool seek(int64_t ptsUs);
  bool switchEngine(EnginePreference);   // 目标：≤ 500ms，位置保持
  bool setLayout(const LayoutTarget&);
  void setEventCallback(std::function<void(const Event&)>);
  void setMeterCallback(std::function<void(const MeterFrame&)>); // 30–100Hz，可丢
  const MediaInfo& mediaInfo() const;
  const ChannelMap& channelMap() const;
  ~Session();
};

// ---- 数据契约（跨产品共用，版本化）----
struct ICORE_API MeterFrame {
  int64_t ptsUs; int64_t hostTime;
  uint16_t channels;
  std::vector<float> rmsDb, peakDb;     // 每通道
  std::vector<float> corr;              // 上三角打包
  float lufsM, lufsS, lufsI;
  float energy[3]; float diffuseness;
};
} // namespace ic
```

**版本与稳定性**

| 规则 | 说明 |
|---|---|
| 语义化版本 | `ImmersiveCore 1.x`；破坏性变更升 2.0 |
| ABI | v1 只保证源码级兼容；二进制分发时用 `ICORE_API` + 稳定 C 接口子集 |
| 数据结构变更 | `MeterFrame` 只允许**尾部追加**字段，不允许改已有字段含义 |
| 行为文档 | 每个版本附 `CHANGELOG.md`，明确"引擎行为变化"（会影响 owlocus 的测量口径） |

### 16.4 交付给 owlocus 的三种形态

| 形态 | 产物 | 适用 |
|---|---|---|
| 源码级 | `libs/immersive-core/` 目录，`add_subdirectory` 直接用 | **首选**，两边同步最快 |
| 静态库 | `libimmersive-core.a` + `include/ic/*.h` | owlocus 不想跟 CMake 耦合时 |
| XCFramework | `ImmersiveCore.xcframework`（arm64 + x86_64） | 需要二进制分发或给第三方时 |

CMake 约束（保证可独立编译）：

```cmake
# libs/immersive-core/CMakeLists.txt
project(ImmersiveCore VERSION 1.0.0 LANGUAGES CXX)
add_library(immersive-core STATIC ${IC_SOURCES})
target_include_directories(immersive-core PUBLIC include)
target_compile_features(immersive-core PUBLIC cxx_std_20)
option(IC_WITH_OPENJOC "Enable JOC rendering" ON)
option(IC_WITH_ANALYSIS "Enable metering/DSP" ON)
# 不得 REQUIRED 任何 UI 依赖；FFmpeg 通过 IC_FFMPEG_ROOT 注入
```

必须满足的可独立编译验证（CI 外的本地脚本）：

```bash
cmake -S libs/immersive-core -B /tmp/ic -DIC_WITH_ANALYSIS=ON
cmake --build /tmp/ic -j
ctest --test-dir /tmp/ic --output-on-failure
```

### 16.5 与 owlocus 的分工红线

| 事项 | Luminous Player | owlocus | 谁负责 |
|---|---|---|---|
| 解码（EC3/JOC/TrueHD） | ✅ 调用内核 | ✅ 调用内核 | ImmersiveCore |
| 渲染到目标布局 | ✅ | ✅ | ImmersiveCore |
| 通道映射数据结构 | ✅ | ✅ | ImmersiveCore |
| 电平/响度/相关/扩散度 | 只用于展示 | 用于 QC 与报告 | ImmersiveCore（算法）+ 各自呈现 |
| 报告导出（PDF/CSV） | ❌ 不做 | ✅ | owlocus |
| 多文件批处理 | ❌ | ✅ | owlocus |
| 演示/大屏/动效 | ✅ | ❌ | Luminous Player |

**一句话**：内核负责"放对、算准"，外壳负责"好看"或"可交付"。

### 16.6 例外与升级路径

- 若未来开放 Dolby 官方套件：只替换 `ic::Renderer` 的实现，`Session` 接口不变 → 两个产品同时获益；
- 若未来接 Audio Vivid：新增 `ic::AvsDecoder` 实现同一 `IDecoder` 接口，外壳无感；
- 任何"只在某一个产品里能用"的能力，不允许写进内核。

---

### 附：本 PRD 的下一步

1. 先做第 14 章的 V-01…V-10（尤其 V-02 OpenJOC 接口形态、V-04 Process Tap 多通道），这两条决定架构走向。
2. 按第 16 章先把 `libs/immersive-core/` 的空壳立起来（含 `ic::Session` 接口 + 假实现 + ctest），再往里填实现 —— 这样两个产品从第一天就共用一条内核线。
3. 设计侧：`mastergo/` 包按 7.9 的三条路径导入，先落 `A02` 与 `A10`，其余按需。
4. M0 骨架（CMake + MockBackend + 探针 CLI + 单测壳）可直接生成。

> （注：部分内容由豆包 AI 生成）