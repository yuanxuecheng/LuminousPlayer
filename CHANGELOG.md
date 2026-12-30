# Changelog

本格式参考 Keep a Changelog。每条变更标注影响引擎（A = 自研渲染 / B = 系统渲染 / 两者）。

## [0.2.3] — 2026-12-30

- **Windows 缺显卡驱动时体积多球自动可用（两者）**：在仅有「Microsoft 基本显示适配器」（GDI Generic / OpenGL 1.1）的 Win10 机器（如缺 Intel HD 核显驱动的双显卡机器）上，v0.2.2 虽然音量/播放正常，但仍因系统 OpenGL 1.1 自动退回经典金球。v0.2.3 在创建主窗口前用隐藏 WGL 上下文探测系统 OpenGL 版本：若 < 3.3 且安装目录存在 `swgl/` 兜底包，则自动以 `GALLIUM_DRIVER=zink`（系统有 Vulkan 时走 NVIDIA/AMD/Intel Vulkan，无 Vulkan 时改 `llvmpipe` 软件渲染）重启到 `swgl/Luminous Player.exe`；该子目录随附 Mesa 26.3.3 x64 `opengl32.dll` + `libgallium_wgl.dll` 与主程序副本，Windows 优先加载同目录 OpenGL 实现，从而在无核显驱动但有 NVIDIA 940MX 等独显驱动的机器上直接获得 OpenGL 4.6 体积多球。系统原生 OpenGL 3.3+ 可用时继续使用原生驱动，不启用 Mesa；若兜底也初始化失败仍回退经典金球不闪退。支持 `LP_FORCE_SWGL=1` 强制走 Mesa 兜底、`LP_DISABLE_SWGL=1` 禁用兜底用于对照测试。
- **OpenGL 兜底子进程文件打开修复**：`swgl/` 子进程仍使用应用根目录的 `ffmpeg.exe`/`ffprobe.exe` 与运行库——`findAdjacentExecutable()` 在 exe 目录未命中且位于 `swgl/` 时回退查找上一级应用目录，重启前同时把 `LP_FFMPEG`/`LP_FFPROBE` 指向根目录并把子进程工作目录设为应用根目录；修复在缺驱动机器上通过 Mesa 兜底打开带空格/中文路径文件时报 `ffprobe not found` 的问题。
- **打包与 CI**：Windows 便携版/安装程序新增 `swgl/` 目录（主程序副本 + Mesa 两枚库 + `licenses/Mesa-LICENSE.txt`）；`package.ps1` 新增 `-MesaDir`（或 `LP_MESA_DIR`），Windows CI 自动下载并解压固定版本 Mesa 26.3.3 x64；安装器卸载时清理 `swgl/`。README、THIRD_PARTY_NOTICES、Release 说明更新 OpenGL 回退行为。
- **版本号统一**：应用、安装程序、`lp-cli` 与 CI 默认版本统一为 `0.2.3`。

## [0.2.2] — 2026-12-25

- **Windows 10 音频输出启动失败修复（两者）**：目标机升级到 0.2.1 后已能启动、打开文件并完成视频预处理，但点击播放报 `E_PROBE-FAIL: audio output start failed`。根因是启动阶段音频设备未成功打开时 JUCE 仍保留未打开的 `AudioIODevice` 对象（`hasOutputDevice()` 仅检查声道名非空而误判可用），或切换/恢复已保存的输出设备失败后回滚不彻底，导致起播时 `JuceAudioOutput::open()` 找不到可用设备直接失败。现新增 `JuceAudioOutput::ensureOpenOutputDevice()`：按「当前设备默认参数重开 → 当前驱动类型设备列表逐个尝试 → 其他驱动类型（DirectSound 等）→ 重新初始化系统默认输出设备」多级恢复，恢复过程写入原始日志 `%TEMP%\luminous-player.log`（`JuceAudioOutput:` 前缀）；打开前先 `closeAudioDevice()` 清掉 JUCE 失败残留的设备对象；`open()` 在强制全通道/采样率/512 缓冲重配失败时自动恢复原设置或默认设备，不再把可播放的设备误判为启动失败；`start()` 校验设备确实处于打开状态，否则重新走完整打开流程；`selectOutputDevice()` 回滚失败时也走统一恢复，避免管理器停在无当前设备状态。
- **Windows 双显卡强制独显（两者）**：可执行文件导出 `NvOptimusEnablement=1` 与 `AmdPowerXpressRequestHighPerformance=1`。双显卡笔记本（Optimus / PowerXpress）若只启用了「Microsoft 基本显示适配器」（核显驱动缺失、OpenGL 1.1）但 NVIDIA/AMD 独显驱动正常，Windows 可据此把 OpenGL 交给独显渲染，从而恢复 OpenGL 3.3+ 的「体积多球」；若仍无可用 OpenGL 3.3，继续自动回退经典金球（软件绘制）并在界面/日志提示安装显卡驱动。
- **音频错误原因透传（两者）**：`ic::IAudioOutput` 新增 `lastError()` 虚接口（默认空实现），`Session::play()` 的 `audio output start failed` 事件附带具体原因，`JuceAudioOutput` 输出中文原因（如「未找到可用的音频输出设备（请检查系统声音输出与声卡驱动）」「打开音频输出设备失败：…」「音频输出设备未能启动（可能被其他程序独占）」），不再只给笼统错误码。
- **版本号统一**：应用、安装程序、`lp-cli` 与 CI 默认版本统一为 `0.2.2`。

## [0.2.1] — 2026-12-25

- **Windows 旧显卡 / 无驱动环境闪退修复（A）**：目标机只启用「Microsoft 基本显示适配器」（OpenGL 1.1 / GDI Generic）时，此前体积多球在 OpenGL 初始化阶段调用尚未解析的 GL 3.3+ 函数指针，触发 `0xc0000005` 访问违例（错误模块 `unknown`、偏移 0）。现 `VolumeRenderer::initialise()` 在创建 shader/program 前先检查 `GL_VERSION >= 3.3` 及全部关键入口函数指针非空；渲染器初始化失败或首帧 10 秒超时后，主组件自动切换到不依赖 OpenGL 的**经典金球（软件绘制）**，关闭 GL 上下文并锁定视图切换，界面与日志给出安装显卡驱动的提示。正常 OpenGL 4.1 显卡仍使用完整暖黑金体积多球（前墙视频、多球、声场分析不变）。支持 `LP_DISABLE_GL=1` 强制走该回退路径用于排障/验证。
- **Windows 运行库静态链接（两者）**：顶层 CMake 对 MSVC 设置 `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`，`Luminous Player.exe` 不再动态依赖 `MSVCP140.dll` / `VCRUNTIME140.dll` / `VCRUNTIME140_1.dll`，配合内置 FFmpeg DLL、内嵌字体，Win10/11 全新电脑无需安装 VC++ Redistributable 即可运行安装版或便携版。
- **版本号统一**：应用、安装程序、`lp-cli` 与 CI 默认版本统一为 `0.2.1`。

## [Unreleased] — 2026-12-23

- **双平台依赖内置、安装程序与自动 Release（两者）**：修复 macOS 真机可视化空白——Apple GLSL 对片元着色器 uniform 组件上限为 4096，`volume.frag` 的 `uSpeakerWave[256]` / `uSpeakerHist[512]` 按 float 数组计入超限导致链接失败，改为 `vec4` 打包数组上传后降至上限内；macOS CI 增加 `--demo` GUI OpenGL 冒烟测试（强校验 `gl.png` 快照与日志），不再放行可视化初始化失败。Windows 版打包内置 BtbN FFmpeg LGPL shared（`ffmpeg.exe` / `ffprobe.exe` + 运行 DLL）与三款字体，新增 `scripts/windows/package.ps1` 与 Inno Setup 安装脚本 `packaging/windows/LuminousPlayer.iss`，产出当前用户安装程序 `LuminousPlayer-Setup-x64.exe` 与免安装 `LuminousPlayer-Windows-x64-portable.zip`，用户无需安装 FFmpeg、字体或配置 PATH。新增 `.github/workflows/windows.yml` 与 `.github/workflows/release.yml`：推送 `v*` 标签自动构建 Windows/macOS 并发布 GitHub Release（附 `SHA256SUMS.txt`）。
- **彻底移除早期外部 JOC 渲染后端（两者）**：删除其源码/头文件、Windows 拉取脚本、许可文本与全部构建发现（CMake 自动查找/运行库部署/动态库拷贝/CI 拉取步骤/macOS bundle 拷贝与签名逻辑）；JOC 对象流仅由仓库内自研 **LP-JOC** 内核渲染（7.1.4 逐声道独立输出）。UI 状态卡、设置页「解码引擎」、开源许可页、无障碍描述与隐藏诊断导出同步去旧后端化；`PlayerSnapshot` 与 `JocRenderDiagnostics` 字段统一为 LP-JOC 语义（`renderer` / `renderMode` / `fromCache` 等）。非 7.1.4 目标或缺少 FFmpeg 时，JOC 文件回退 FFmpeg 多声道 PCM 解码并在界面如实标注「JOC 对象流 · PCM 多声道降级」。ImmersiveCore 决策字段更名为 `jocRendererAvailable`（选项 `IC_WITH_JOC`，主构建开启）。新增 `test_lpjoc_decoder.cpp` 契约单测替代旧实时解码单测；全仓文档（README/PRD/CHANGELOG/THIRD_PARTY_NOTICES/deps/test-media/契约）更新为当前规格。
- **macOS 移植与打包（两者）**：源码可移植性修复（可执行文件路径/主题/QMF NEON 分支/Windows 专用代码隔离）；新增 GitHub Actions `macos.yml`（macos-15 arm64）：构建 GUI/CLI/单测，bundle 内置静态 ffmpeg/ffprobe，清理静态库后 ad-hoc 签名，产出 `LuminousPlayer-macOS-arm64.dmg` 与 `.zip`；主窗口标题栏估算适配 macOS；`finalize_bundle.sh` 精简为仅处理 ffmpeg/ffprobe 与整包签名。README 增补 macOS 构建与打包说明。
- **声场分析页与实时刷新（A）**：左侧电平表改为 DD+JOC 源侧 5.1 声床 / OAMD 对象实时电平（来自 LP-JOC 解码线程的 `.mtr` 边车与实时回调），非 LP-JOC 文件回退 12 输出声道；RTA 与电平表统一采用 attack / hold / release 平滑；移除无意义的声像峰值小圆点；优化分析刷新率与绘制开销；对象位置按 OAMD az/el 投影到俯视房间。
- **设置页重组与 Downmix To ST（A）**：「输出格式」页签更名为「输出扬声器布局」，开屏页「声音从哪来」入口移除并并入该页签；布局图改为真实扬声器位置关系图，支持输出设备选择/刷新、布局预设、逐只试音、驱动延迟与声学回环校准、应用布局。「输出矩阵」页签顶部新增 **Downmix To ST** 开关，逐声道显示目标（L / R / L+R / 关闭）与衰减量（0–60 dB，可输入数值）。「解码引擎」页签如实展示本机无系统级空间解码器、唯一自研 LP-JOC 链路与当前文件实际状态。
- **播放页与独立窗口（A）**：播放页左上角新增可见「返回」按钮（等效 ESC 回开屏页）；视频窗与体积多球窗均可弹出独立窗口，可拖到任意扩展屏全屏（`F`）；可视化独立后主窗自动切到「声场分析」；打开新文件保持独立窗状态；独立窗激活时空格键仍控制播放/暂停。修复双独立窗播放约 40 秒视频卡死/进程退出、独立窗帧率与音画同步（24fps 基准、PTS 跟随）、可视化相对音频滞后数秒的问题。
- **播放预热与流畅度（A）**：打开文件后不自动播放，等待音频头段、视频片头/首帧与可视化首帧预热；准备期播放键慢暗闪，就绪后恢复金色可操作。LP-JOC 首次边渲染边播缓存（开头约 2 秒 PCM 即起播，后台补齐）、视频缓存预抽取与后台线程优先级调整，改善首次打开与长时间播放流畅度。
- **可视化精简（A）**：移除无法给出有效信息的声波池 / 金丝声弦 / 声幕极光三套方案，仅保留「体积多球」（OpenGL 4.1 暖黑金房间 + 前墙透视视频 + 逐声道光团/能量重心）与「声场分析」（2D，DD+JOC 声床/对象电平 + 31 子带 RTA + 俯视声像分布 + 整体指标）。「体积多球」补齐前墙透视视频、视频预览同步重写、HDR 泛光与暖黑金房间。
- **文档与许可（两者）**：README 重写为当前产品规格（双端、解码链路表、可视化、设置页、独立窗、Downmix、构建与限制）；PRD 增补当前实现基线并清理旧渲染依赖；`THIRD_PARTY_NOTICES.md` 移除旧渲染器条目并注明 LP-JOC 自研；`Docs/Luminous-Player-deps`、`test-media/README.md`、`libs/lpjoc/CONTRACT.md` 同步。
- **应用图标与跨平台字体一致化（两者）**：新增暖黑金抽象金色猫头鹰应用图标（参考 Owlocus 猫头鹰轮廓重绘，胸腔融入声波弧线；Windows 与 macOS 各自 1024 PNG，由 JUCE 生成 `.ico` / `Icon.icns`）。思源黑体 SC Regular、思源宋体 SC Medium、JetBrains Mono Regular 移入 `apps/LuminousPlayer/Resources/fonts/` 随应用打包，新增 `lp::fonts` 启动时从 macOS `.app/Contents/Resources/fonts/`、Windows 内嵌 RCDATA 资源（回退 exe 同目录 `fonts/`）直接内存加载；`Theme.h` 去除 macOS 系统字体分支，两端统一使用内置字体，新电脑无需安装任何字体即可保持一致排版，Windows 单文件 exe 也能独立一致渲染。macOS 打包脚本增加字体与 `Icon.icns` 完整性校验。

## 历史里程碑（摘要）

- **M22 / M21**：三套实验可视化（声波池/金丝声弦/声幕极光）与 HDR 泛光、3D 声幕、深水声波池；后续按用户反馈精简移除，仅保留体积多球与声场分析（见上）。
- **M20**：FRONT 前墙透视视频、视频预览同步重写（`VideoFrameMailbox`、可中断轮询、墙钟同步判据、6 s 启动宽限）。
- **M19**：环形缓冲扩容、起播预卷、分析队列同步闸门、线程优先级与命名、整窗重绘节流、GL 限帧、Ended 重播修复。
- **M18**：小屏紧凑布局（1024×600 起）、可见打开/关闭入口、7.1.4 显示声道名、视频预览帧率提升、移除房间红闪。
- **M17 / M16**：声学回环延迟校准（扫频 + 互相关）、工程文件校准字段同步与状态条显示。
- **M15**：主音量滑杆与静音（5% 步进、输出端增益、持久化）。
- **M14**：本地按天滚动日志、一键诊断 zip 打包。
- **M13**：设置持久化（布局/输出设备/引擎偏好/音量/回环校准/视图）与真实输出设备枚举切换。
- **M11 / M10 / M9**：崩溃恢复续播；开源许可页与第三方声明；`.lumenproj` 工程文件（XXH64 校验/标记/设备/布局/校准）。
- **M8 / M6 / M5 / M4**：首次引导、焦点环与无障碍摘要；音频主时钟与视频预览；ISA 驱动体积可视化；二阶 HOA 分析。
- **M3 / M2 / M1 / M0**：JOC 证据三级交叉验证（码流 `addbsi` / 容器 `dec3` / 交叉一致）；FFmpeg 多声道解码与通道映射；端到端声学校验；ImmersiveCore 独立内核与 Mock 后端。
- **A01–A08**：欢迎页与最近播放、播放主界面、演示全屏、播放方式、输出设备与房间布局、集成试音/回环校准、工程模式分析/通道映射、声道映射导出。