# Luminous Player

macOS 空间音频（沉浸式）播放器。Windows 上开发：C++20 内核 **ImmersiveCore** + JUCE 外壳 + `lp-cli` headless 工具。

设计输入：`Docs/Luminous-Player-PRD.md`（v1.3）、`Docs/mastergo-design-pack/mastergo/`（v1.2 黑金设计包）。

## 当前状态（M0 + M1 过渡探针）

| 模块 | 状态 | 位置 |
|---|---|---|
| 环境自检脚本 / 依赖清单 | ✅ | `Docs/Luminous-Player-deps/` |
| git 仓库初始化 + `.gitignore` | ✅ | 根目录 |
| ImmersiveCore 独立库（布局/通道映射/决策矩阵/Session 状态机/ISA 分析器） | ✅ 自测 37/37 | `libs/immersive-core` |
| lp-core（JSON 解析 + 日志） | ✅ | `libs/core` |
| M01 过渡探针 `FfprobeCliProbe`（ffprobe JSON → MediaInfo） | ✅ | `libs/media/probe` |
| `lp-cli probe` | ✅ | `apps/lp-cli` |
| lp_unit_tests（JSON / 探针解析 / WAVE 掩码） | ✅ 6/6 | `tests/unit` |
| JUCE 8.0.4（浅克隆 gitee 镜像） | ✅ | `libs/third_party/JUCE`（不入库） |
| JUCE 应用外壳（A01 欢迎 + A02 主界面壳，v1.2 黑金） | ✅ M0 骨架 | `apps/LuminousPlayer` |

## 构建（Windows · VS 2026 / MSVC 14.51）

```powershell
# 1) 非 GUI（内核 + lp-core + 探针 + lp-cli + 单测）
cmake -S . -B build/windows -G "Visual Studio 18 2026" -A x64
cmake --build build/windows --config Debug --parallel 4
ctest --test-dir build/windows -C Debug --output-on-failure

# 2) GUI（需先拉取 JUCE：pwsh scripts/fetch_juce.ps1）
pwsh scripts/fetch_juce.ps1            # gitee 镜像，浅克隆 8.0.4
cmake -S . -B build/windows-gui -G "Visual Studio 18 2026" -A x64 -DLP_BUILD_GUI=ON
cmake --build build/windows-gui --config Debug --target LuminousPlayer --parallel 6
# 产物：build/windows-gui/apps/LuminousPlayer/LuminousPlayer_artefacts/Debug/Luminous Player.exe
# 运行：直接启动 = A01 欢迎页（可拖入文件 / 点击「选择文件」）；加 --demo = 直接进入 A02 演示（Esc 返回欢迎页）
# 实机截图：design/screenshots/a01_welcome.png、a02_playing.png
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
- 本阶段 JOC 仅做**编码参数/标签级**检测（置信度 ≤ MEDIUM，并给出 `WARN_JOC_UNVERIFIED`）；TrueHD+Atmos 只给 `MAYBE`，绝不给 `YES`（PRD §6.1.2）。码流级（EC3 syncframe / dec3 / MLP major sync）解析在后续 M1 迭代补齐。

## 目录

```
CMakeLists.txt / CMakePresets.json
cmake/                     （预留 FindFFmpeg / 工具链）
libs/immersive-core/       ★ 独立内核（对外头 include/ic，自测 tests/）
libs/core/                 lp-core：json、log
libs/media/probe/          FfprobeCliProbe
libs/platform/mock/        （待 M0+：Mock 音频输出/解码器；当前 Mock 在 ic_selftest 内）
libs/viz/                  （待 M5：LuminousModel）
apps/LuminousPlayer/       JUCE 应用（M0 界面骨架）
apps/lp-cli/               lp-cli
tests/unit/                lp_unit_tests
scripts/                   fetch_juce.ps1 / gen_test_media.ps1
Docs/                      PRD、设计包、字体、依赖清单
```