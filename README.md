# Luminous Player

面向发烧友与音频工程师的本地桌面空间音频播放器。**Windows / macOS 共用同一份 C++20 源码**：内核库 **ImmersiveCore**（布局 / 通道映射 / 决策矩阵 / 会话状态机 / 实时分析）+ 自研 **LP-JOC** 对象音频渲染内核 + FFmpeg 外部工具解码 + JUCE 8 黑金界面 + `lp-cli` headless 工具。

> 本软件是独立本地播放器，**非 Dolby 认证产品**；Dolby Atmos / 杜比全景声为 Dolby Laboratories 商标。

## 当前版本能力（2026-12）

### 解码与渲染链路

当前 **Windows PC 与 macOS 都没有可用的系统级空间音频解码渲染器**，本机唯一可用的播放引擎是 Luminous 自研渲染链路：

| 输入 / 输出条件 | 实际使用 | 说明 |
|---|---|---|
| 含 DD+/E-AC-3 JOC 对象流，目标布局 **7.1.4** | **自研 LP-JOC** | 逐 AU 解码 + QMF 重建 + OAMD 对象声像，直接输出 7.1.4 12 声道；Lb/Rb、Ltf/Rtf、Ltr/Rtr 逐声道独立，无跨声道串扰 |
| 含 JOC 对象流，目标布局非 7.1.4 | FFmpeg 多声道 PCM 解码 | LP-JOC 当前仅输出 7.1.4；界面明确标注「JOC 对象流 · PCM 多声道降级」，不做对象渲染，不代表 Atmos 最终听感 |
| 无 JOC 的普通音轨 | FFmpeg 多声道 PCM 解码 | 按源声道布局直接解码输出，不做上混 |

- LP-JOC 首次打开边渲染边播：开头约 2 秒音频就绪即可播放，后台继续补齐全片并写入本地缓存（`%LOCALAPPDATA%\LuminousPlayer\lpjoc_cache\` / macOS `~/.cache/luminous_player/lpjoc_cache/`，文件名为 `lpjoc_<hash>_7.1.4.wav`），再次打开秒开。
- 缓存旁附带 `.mtr` 边车（声床 / OAMD 对象逐 AU 源电平），供「声场分析」页的 DD+JOC 声床/对象电平表使用。
- 打开文件后不自动播放：先完成音频头段、视频片头/首帧与可视化首帧预热，播放键在准备期慢暗闪，就绪后恢复金色可操作；准备期与播放期分离，避免卡顿。
- 项目**不依赖、不附带任何外部 JOC 渲染器**；全仓检索外部 JOC 渲染器名称与依赖应为空。

### 界面与交互

- **开屏页 A01**：选择文件、拖放文件、最近播放（最多 3 条，真实文件去重）、首次引导（输出设备 / 房间布局 / 试音 / 播放方式）、继续上次播放（崩溃恢复）。
- **播放页 A02**：左上角「返回」回退开屏页（与 ESC 等效）；左栏曲目/封面/12 声道电平与 JOC 状态卡；中区可视化；底部进度条、播放/暂停、音量/静音、锁屏与全屏。
- **可视化（仅两套有效视图）**：
  1. **体积多球（默认）**：OpenGL 4.1 暖黑金三维房间 + 前墙透视视频 + 逐声道光团/射线/能量重心（原 Luminous 体积渲染内核）。
  2. **声场分析（2D）**：DD+JOC **声床（5.1 bed）/ 对象（OAMD essence）实时电平表**（来自 LP-JOC 解码线程，非普通输出声道）、31 子带 RTA、OAMD 俯视声像分布（对象 az/el 投影 + 房间框 + 能量重心向量）、整体定位/能量/扩散度指标。声场分析页的 RTA 与电平表采用与主窗电平表一致的 **attack / hold / release** 平滑；非 LP-JOC 文件回退显示渲染后 12 声道电平并如实说明。
- **独立窗口**：视频窗与体积多球窗均支持「独立窗 / 收回」按钮，可拖到任意扩展屏并全屏（`F`）；可视化独立后主窗原位置自动切换为「声场分析」；视频/多球是否独立在打开新文件后保持不变；独立窗口处于激活状态时空格键同样控制播放/暂停。
- **设置页（⚙）三页签**：
  1. **解码引擎**：本机平台能力（Windows PC / macOS 均无系统级空间音频解码器）、唯一自研渲染链路说明、当前文件的实际解码 / 缓存状态（LP-JOC 渲染 / 缓存命中 / 准备中 / PCM 多声道降级）。
  2. **输出扬声器布局**：输出设备选择与刷新、房间布局按下拉（2.0 / 5.1 / 7.1 / 5.1.4 / 7.1.4）与**真实扬声器位置关系图**、点击音箱逐只试音（880 Hz）、驱动延迟 + 声学回环延迟校准（扫频互相关）、应用布局。开屏页旧「声音从哪来」入口已移除，内容统一并入此页签。
  3. **输出矩阵**：渲染布局 → 内部 ISA 槽位 → 设备输出声道三层映射表；顶部 **Downmix To ST** 开关，开启后逐声道显示目标（L / R / L+R / 关闭）与衰减量（0–60 dB，可直接输入数值），未覆盖声道可混入设备 L/R。
- **快捷键**：`Space` 播放/暂停；`←/→` ±5 s；`F` 全屏/演示；`V` 切换「体积多球 / 声场分析」；`Esc` 返回开屏页或退出全屏；`M` 添加工程标记；`Ctrl/Cmd+O` 打开、`Ctrl/Cmd+S` 保存 `.lumenproj`、`Ctrl/Cmd+Shift+S` 另存、`Ctrl/Cmd+Shift+E` 工程模式；`Ctrl/Cmd+Alt+Shift+D` / `Z` 导出诊断 JSON / 诊断 zip。

### 输出、校准与工程

- 输出设备真实枚举与切换（Windows WASAPI / macOS CoreAudio），切换后重开当前会话并保持位置（暂停态）。
- 输出布局：2.0 / 5.1 / 7.1 / 5.1.4 / 7.1.4；内部规范槽位顺序 `L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr`（界面显示名使用 Lss/Rss/Lsr/Rsr 等常用称呼）。
- 主音量滑杆（0–100%，5% 步进）、静音（静音不改写保存音量）。
- 声学回环延迟校准：0.15 s 800→3200 Hz 对数扫频 + 归一化互相关，结果持久化到 `settings.json` 并同步写入 `.lumenproj` 工程。
- `.lumenproj` 工程文件（XXH64 媒体校验、设备/布局/通道映射/校准/标记）；媒体变化时提示映射可能失效。
- 首次引导、键盘焦点环与无障碍描述、A07 工程模式（分析 / 通道映射）、本地按天滚动日志与一键诊断打包。
- 高 DPI 与小屏（1024×600 起）自适应紧凑布局。
- 品牌视觉：暖黑金圆角应用图标（参考 Owlocus 猫头鹰轮廓重绘的抽象金色猫头鹰，胸腔为声波）；思源黑体 / 思源宋体 / JetBrains Mono 随应用打包并由程序直接从应用资源目录加载，不依赖用户电脑是否安装字体，Windows 与 macOS 排版一致。

### 平台状态

| 平台 | 构建 | 系统级空间音频渲染器 | 自研 LP-JOC | 产物 |
|---|---|---|---|---|
| Windows 10/11 x64 | VS 2026 / MSVC（本地 preset 或 GitHub Actions `windows-latest`） | 无 | 内置（7.1.4） | `LuminousPlayer-Setup-x64.exe`（安装程序）、`LuminousPlayer-Windows-x64-portable.zip`（便携包）、`lp-cli.exe` |
| macOS 13+ Apple Silicon（arm64） | Xcode 16 / CMake + GitHub Actions `macos-15` | 无 | 内置（7.1.4） | `LuminousPlayer-macOS-arm64.dmg` / `.zip`（ad-hoc 签名，无公证） |

说明：macOS 版与 Windows 版共用同一份源码与功能逻辑；两端安装包均由 GitHub Actions 构建并发布到 GitHub Releases（`v*` 标签触发，见 `.github/workflows/release.yml`）。macOS 包内置 arm64 ffmpeg/ffprobe 与字体，当前不提供 Intel x64 构建；首次打开若被 Gatekeeper 拦截，请右键应用 →「打开」，或执行 `xattr -dr com.apple.quarantine "/Applications/Luminous Player.app"`。Windows 安装包（Inno Setup，当前用户安装，无需管理员权限）与便携包均内置 `ffmpeg.exe` / `ffprobe.exe` 及全部运行 DLL 与字体，MSVC 运行库已静态链接进 exe，用户无需单独安装任何依赖。

**Windows 显卡 / OpenGL 说明**：完整「体积多球」视图需要显卡驱动提供 OpenGL 3.3+（建议 4.1 Core）。若设备管理器显示适配器只有「Microsoft 基本显示适配器」（GDI Generic / OpenGL 1.1，常见于未安装 Intel 核显或 NVIDIA 驱动、或显示器接在核显/远程桌面虚拟显示上），0.2.3 起程序会在创建主窗口前探测系统 OpenGL：若 < 3.3 且安装目录存在 `swgl/` 兜底目录，则自动改用随包附带的 **Mesa 26.3.3**（有 Vulkan 时走 `zink` 使用 NVIDIA/AMD/Intel Vulkan 显卡，无 Vulkan 时走 `llvmpipe` 软件渲染）启动 `swgl/Luminous Player.exe`，在缺核显驱动的双显卡机器上无需安装驱动也能看到完整体积多球；`swgl/` 不存在或兜底也失败时仍自动回退经典金球（软件绘制），不会闪退，音频、视频、声场分析与设置均可正常使用。安装对应显卡驱动（如 Intel HD Graphics 或 NVIDIA 官方驱动）并重启后，程序会检测到原生 OpenGL 3.3+ 并自动恢复原生驱动渲染。可用 `LP_DISABLE_GL=1` 强制禁用 GL、`LP_FORCE_SWGL=1` 强制测试 Mesa 兜底、`LP_DISABLE_SWGL=1` 禁用 Mesa 兜底。

**Windows 音频输出说明**：播放依赖 Windows 正常工作的音频输出设备与声卡驱动。若设备管理器「声音、视频和游戏控制器」缺失或有黄色感叹号（常见于全新系统只装了基础显示驱动），请安装主板/笔记本厂商的 Realtek、Conexant 或 Intel SST 音频驱动并重启；或在「设置 → 系统 → 声音」中确认已选择可用的输出设备且系统提示音能发声。0.2.2 起，程序在起播前会自动恢复未成功打开的设备、重试设备列表与系统默认设备；仍失败时，左下角错误会附带具体原因（如未找到可用输出设备、设备被独占），而不是笼统的 `audio output start failed`。

## 构建

### Windows（VS 2026 / MSVC）

```powershell
# 1) 非 GUI（内核 + lp-core + 探针 + lp-cli + 单测）
cmake -S . -B build/windows -G "Visual Studio 18 2026" -A x64
cmake --build build/windows --config Debug --parallel 4
ctest --test-dir build/windows -C Debug --output-on-failure

# 2) GUI（需先拉取 JUCE 8.0.4）
pwsh scripts/fetch_juce.ps1
cmake -S . -B build/windows-gui -G "Visual Studio 18 2026" -A x64 -DLP_BUILD_GUI=ON -DLPJOC_BUILD_TESTS=ON
cmake --build build/windows-gui --config Release --target LuminousPlayer lp_audio_selftest lp-cli lp_unit_tests ic_selftest lpjoc_tests --parallel 6
# 产物：build/windows-gui/apps/LuminousPlayer/LuminousPlayer_artefacts/Release/Luminous Player.exe
```

运行与分发依赖：Windows 发行包使用 **BtbN FFmpeg LGPL shared**（`ffmpeg.exe`、`ffprobe.exe` + 全部运行 DLL，放在 exe 同目录）随包分发；配置时通过 `-DLP_BUNDLED_TOOLS_DIR=<ffmpeg-bin目录>` 让 CMake POST_BUILD 自动复制这些文件。程序查找顺序为环境变量 `LP_FFMPEG` / `LP_FFPROBE` → 应用同目录 → `PATH`，因此安装版与便携包在全新电脑上无需安装 FFmpeg、无需配置 `PATH`。三款字体（思源黑体 / 思源宋体 / JetBrains Mono）作为 RCDATA 资源嵌入 exe（`Resources/fonts/lp_fonts.rc`），运行时优先读取内嵌资源，缺失时回退到同目录 `fonts/`；即使只拷贝 `Luminous Player.exe` 也能保持一致排版。

打包 Windows 安装程序与便携包：

```powershell
# 依赖目录示例：FFmpeg LGPL shared 解压后的 bin 目录，含 ffmpeg.exe / ffprobe.exe / *.dll
pwsh scripts/windows/package.ps1 `
  -ReleaseDir 'build/windows-gui/apps/LuminousPlayer/LuminousPlayer_artefacts/Release' `
  -ToolsDir '<FFmpeg LGPL shared>/bin' `
  -OutDir 'dist/windows' `
  -IsccPath '<Inno Setup 6>/ISCC.exe' `
  -MesaDir '<Mesa x64 目录，含 opengl32.dll 与 libgallium_wgl.dll>'
# 产物：dist/windows/LuminousPlayer-Setup-x64.exe（当前用户安装，无需管理员权限）
#       dist/windows/LuminousPlayer-Windows-x64-portable.zip（解压即用，含全部 DLL）
```

可用 `LP_VIZ_SNAPSHOT=<out.png>` 导出 GL 帧缓冲快照（`LP_VIZ_SNAPSHOT_DELAY` 延迟秒数）用于实机/CI 自检。

### macOS（Apple Silicon · arm64）

与 CI 等价的本地构建：

```bash
git clone --depth 1 --branch 8.0.4 --single-branch https://github.com/juce-framework/JUCE.git libs/third_party/JUCE
# 下载静态 ffmpeg/ffprobe（darwin-arm64）到任意目录 <TOOLS>：
#   https://github.com/eugeneware/ffmpeg-static/releases/download/b6.1.1/ffmpeg-darwin-arm64
#   https://github.com/eugeneware/ffmpeg-static/releases/download/b6.1.1/ffprobe-darwin-arm64

cmake -S . -B build/macos -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  -DLP_BUILD_TESTS=ON -DLP_BUILD_CLI=ON -DLP_BUILD_GUI=ON -DLPJOC_BUILD_TESTS=ON \
  -DLP_BUNDLED_TOOLS_DIR=<TOOLS>
cmake --build build/macos --config Release -j 4
ctest --test-dir build/macos -C Release --output-on-failure

APP="build/macos/apps/LuminousPlayer/LuminousPlayer_artefacts/Release/Luminous Player.app"
bash scripts/macos/finalize_bundle.sh "$APP" "<TOOLS>"
# 产物：Luminous Player.app（内置 ffmpeg/ffprobe、fonts 与金色猫头鹰图标 Icon.icns，ad-hoc 签名；GitHub Actions 另打 .dmg/.zip）
```

说明：`apps/LuminousPlayer/Resources/fonts` 中的三款字体（思源黑体 SC Regular、思源宋体 SC Medium、JetBrains Mono Regular）随仓库跟踪并由 CMake 复制进 `.app/Contents/Resources/fonts`，应用启动时用 `Typeface::createSystemTypefaceFor` 直接加载内存数据；即使目标 Mac 未安装任何字体的排版也保持一致。`Docs/Luminous-Fonts/` 仅供 MasterGo 等设计工具使用，不是运行依赖。

CI 工作流：
- `.github/workflows/macos.yml`（`macos-15`）：拉取 JUCE/静态 ffmpeg、配置、编译、`ctest`、bundle 整理签名，并运行 `--demo` GUI OpenGL 冒烟测试（验证 `gl.png` 快照产出且日志无 `renderer initialise FAILED`），最后打包并上传 `LuminousPlayer-macOS-arm64.dmg` / `.zip`。
- `.github/workflows/windows.yml`（`windows-latest`，自动探测 VS 2026 / 2022 生成器）：拉取 JUCE 与 FFmpeg LGPL shared、构建、`ctest`、安装 Inno Setup 并调用 `scripts/windows/package.ps1` 生成安装程序与便携包；上传前在清理 `PATH` 的环境下验证随包 `ffmpeg.exe` / `ffprobe.exe` 可运行。
- `.github/workflows/release.yml`：推送 `v*` 标签（或手动触发并填写 tag）时调用两个平台构建工作流，汇总 4 个产物与 `SHA256SUMS.txt` 发布到 GitHub Releases。
- 触发范围：分支推送仅在 `apps/`、`libs/`、`tests/`、`scripts/`、`packaging/`、`licenses/`、`CMakeLists.txt` 等源码/构建/打包路径变更时触发对应平台 CI；仅改文档或工作流本身不会拉起整套双平台构建。Windows 安装程序版本号由 `release.yml` 的 tag（或手动输入）传入 `package.ps1` / `ISCC /DMyAppVersion`。

## 测试

- `ic_selftest`：ImmersiveCore 布局 / 通道映射 / 决策矩阵 / 会话状态机 / 分析器自测。
- `lpjoc_tests`：LP-JOC 内核测试（解析、QMF、OAMD、渲染器隔离等）；`lpjoc_ic_tests` 可选构建。
- `lp_unit_tests`：媒体探针 / E-AC-3 JOC 证据 / 可视化映射 / 视频同步策略 / 工程文件 / 音量 / 回环校准 / 无障碍摘要 / LP-JOC 解码器契约等。
- `lp_audio_selftest`：真实输出设备 → Session → ISA 指标的无界面自检。

## lp-cli

```powershell
$cli = "build/windows/apps/lp-cli/Debug/lp-cli.exe"
& $cli version
pwsh scripts/gen_test_media.ps1                       # 用本机 ffmpeg 生成合成样片到 build/testmedia
& $cli probe build/testmedia/test_5_1.mkv             # 文本摘要
& $cli probe build/testmedia/test_7_1.wav --json      # JSON
& $cli decode <media> --seconds 2 --json              # 解码 + 通道映射验证
```

- `ffprobe` / `ffmpeg` 查找顺序：环境变量 `LP_FFPROBE` / `LP_FFMPEG` → 应用同目录 → `PATH`。
- 退出码：0 成功；2 探针失败/容器未知；3 无音轨；64 参数错误。
- JOC 检测三级交叉验证：码流级 E-AC-3 `addbsi` 扩展（ETSI TS 102 366 / TS 103 420：`flag_ec3_extension_type_a` + `complexity_index_type_a` 1..16）、容器级 `dec3` / MKV CodecPrivate、两者交叉一致给 HIGH；冲突只信码流级并告警；TrueHD+Atmos 仅给 `MAYBE`。

## 目录结构

```
apps/LuminousPlayer/     JUCE 桌面应用（Windows/macOS 共用源码、主题、独立窗、诊断；Resources/ 内置图标与字体）
apps/lp-cli/             headless 探针/解码/工程校验/版本工具
libs/immersive-core/     ImmersiveCore 独立内核（布局、通道映射、决策、会话、ISA 分析）
libs/lpjoc/              自研 LP-JOC 内核（EMDF/JOC 侧信息、OAMD、QMF、对象渲染、ic 适配器）
libs/media/probe/        容器/码流探针与 E-AC-3 JOC 证据解析
libs/media/ffmpeg/       FFmpeg CLI 解码器与 LP-JOC 缓存解码器
libs/core/               JSON/日志/工程文件/音量/校准等公共模型
libs/luminous-viz/       Luminous 体积渲染可视化内核
libs/platform/mock/      Mock 音频输出 / 采集 / 演示信号
scripts/                 构建、JUCE 拉取、macOS bundle 整理、Windows 打包（package.ps1）、测试脚本
packaging/windows/       Inno Setup 安装程序脚本与安装图标
Docs/                    PRD、依赖清单、设计资料
test-media/              真实样片说明与来源（媒体本体不入库）
```

## 第三方组件与许可

详见 `THIRD_PARTY_NOTICES.md` 与 `licenses/`：

- JUCE 8.0.4 — AGPLv3 或商业许可
- Luminous 可视化内核（原 Luminous 项目，AGPLv3）— 已在应用内改造为暖黑金房间/地板/空气
- LP-JOC 自研渲染内核 — 本仓库自研，随应用静态链接
- FFmpeg / FFprobe — 通过外部可执行文件调用，不静态链接进应用：Windows 包的 LGPL 共享构建（`ffmpeg.exe`/`ffprobe.exe` + 共享 DLL），macOS 包的静态构建；详见 `THIRD_PARTY_NOTICES.md`
- 思源黑体 / 思源宋体、JetBrains Mono — SIL Open Font License 1.1（随应用打包并由应用直接加载，不依赖系统安装）
- 应用图标 — Luminous Player 原创暖黑金抽象猫头鹰（参考 Owlocus 猫头鹰轮廓重新设计）

## 已知限制

- LP-JOC 目前仅支持 7.1.4 目标布局与 48 kHz 12 声道输出；其他目标布局的 JOC 文件回退 FFmpeg PCM 多声道解码。
- macOS 产物为 arm64、ad-hoc 签名，无 Developer ID 公证；Windows 与 macOS 均未接入系统级空间音频渲染器。
- 尚未支持 TrueHD+Atmos 对象渲染（探针仅标记 `MAYBE`，按 PCM 多声道播放）。
- 缓存当前无自动清理机制；媒体本体不入库，需按 `test-media/README.md` 自行准备样片。
- Windows 安装包（Inno Setup，当前用户安装，无需管理员权限）与便携 zip 均已内置 `ffmpeg.exe` / `ffprobe.exe`、全部运行 DLL 与三款字体，用户无需安装任何依赖；macOS 版为 `.dmg` 拖入 Applications 即用（`.dmg` 是磁盘映像，不是需要安装的 pkg），同样内置全部依赖与字体。两平台均无需用户单独安装字体、FFmpeg 或配置 `PATH`。