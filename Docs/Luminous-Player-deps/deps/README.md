# Luminous Player · 依赖与字体包（deps）

这个目录是给 **人和 Agent** 共用的：拿到 `Luminous Player` 项目后，按这里装依赖、装字体，再开工。

- 面向产品：**Luminous Player**（macOS 桌面播放器，民用展示型；内核 ImmersiveCore 未来复用给 owlocus）
- 关联文档：`../Luminous-Player-PRD.md`、`../mastergo/`（设计包）
- 更新日期：2026-12-18

---

## 1. 目录里有什么

| 文件 | 作用 | 给谁看 |
|---|---|---|
| `fonts.json` | 字体清单（family 名、仓库、资产匹配规则、字重、许可证） | Agent / 脚本 |
| `dependencies.yaml` | 22 条依赖（工具 / 库 / 服务），含 install、verify、confidence | Agent / 脚本 |
| `fetch_fonts.py` | 自动下载并解压字体到 `cache/fonts/` | 脚本 |
| `check_deps.py` | 一键自检：逐条跑 verify，输出表格 + 退出码 | 人 / CI |
| `install_macos.sh` | macOS 批量安装（brew + rustup + 字体拷贝） | 人 |
| `install_windows.ps1` | Windows 批量安装（winget + rustup + 字体注册） | 人 |
| `cache/` | 下载缓存（可删，重新跑脚本会重建） | — |

---

## 2. 三步开工

```bash
# ① 自检，先看缺什么
python3 check_deps.py

# ② 装依赖
bash install_macos.sh            # macOS
powershell -ExecutionPolicy Bypass -File install_windows.ps1    # Windows

# ③ 装字体（关键：缺宋体，整个视觉调性就塌了）
python3 fetch_fonts.py --all
bash install_macos.sh --fonts
# Windows: powershell -ExecutionPolicy Bypass -File install_windows.ps1 -Fonts
```

装完再跑一次 `python3 check_deps.py`，全绿再开始写代码 / 画界面。

---

## 3. 字体（三族，全部 SIL OFL 1.1，可商用、可随 App 分发）

| 角色 | family 名（MasterGo / JUCE 里就填这个） | 来源仓库 | 用到的字重 | 大小 |
|---|---|---|---|---|
| 标题 / 品牌字 | `Source Han Serif SC` | `adobe-fonts/source-han-serif` | Medium / SemiBold / Bold | 解压后约 162 MB |
| 正文 / 按钮 / 标签 | `Source Han Sans SC` | `adobe-fonts/source-han-sans` | Regular / Medium | 约 150 MB |
| 数值 / 时间码 / dB / 日志 | `JetBrains Mono` | `JetBrains/JetBrainsMono` | Regular / Medium | 约 10 MB |

**为什么是这三族**：黑金质感的 70% 来自字体。标题用宋体（衬线、横细竖粗、有笔锋）才有"贵"的感觉；换成黑体立刻变成工具软件。数值必须等宽，否则时间码跳动时数字会左右抖。

**别名注意**：`Source Han Serif SC` 和 `Noto Serif CJK SC` 是同一套字的不同发行版。系统里只要有一个，CSS / JUCE 里写另一个也能命中；但 **MasterGo 里请统一写 `Source Han Serif SC`**，避免与 Noto 版字重错位。

**字号策略**（与 PRD 第 7 章一致）：
- 大标题 34–56pt，字距 +1.5 ~ +4，字重 Medium/SemiBold
- 正文 13–15pt，行高 1.6
- 数值 11–13pt，等宽，大字号时间码字距 −1
- 小标签 10–11pt，字距 +1.2，全大写

**安装位置**
- macOS：`~/Library/Fonts`（当前用户，不用管理员）
- Windows：`%LOCALAPPDATA%\Microsoft\Windows\Fonts` + 写 `HKCU\Software\Microsoft\Windows NT\CurrentVersion\Fonts`

**应用运行时已内置字体（仅设计工具需要系统安装）**：`apps/LuminousPlayer/Resources/fonts/` 随仓库跟踪三份运行字体（`SourceHanSansSC-Regular.otf`、`SourceHanSerifSC-Medium.otf`、`JetBrainsMono-Regular.ttf`）。Windows 构建把三款字体作为 RCDATA 资源（`lp_fonts.rc`）嵌入 exe，并同时复制到 exe 同目录 `fonts/` 作为许可文本与回退；macOS 由 CMake POST_BUILD 复制到 `.app/Contents/Resources/fonts/`。应用启动时直接从内嵌资源或目录读取并内存加载，不查询系统字体列表。因此最终用户电脑无需安装任何字体，Windows/macOS 排版保持一致；上面的系统安装步骤只服务于 MasterGo / 设计稿预览。

**装完必须重启 MasterGo**，否则字体列表不刷新。

---

## 4. 依赖清单要点

完整 22 条在 `dependencies.yaml`，这里只讲必须知道的。

**必需（缺了开不了工）**
- macOS：Xcode（完整版，公证要 `notarytool`）、Homebrew、CMake ≥3.28、Git、Python ≥3.11、Rust ≥1.83、FFmpeg ≥7.0
- Windows：VS 2022 17.10+（C++ 桌面负载）、CMake、Git、Python、Rust（MSVC toolchain）、FFmpeg
- 两平台共用：JUCE 8.0.x（pin 8.0.4，走 submodule）、FFmpeg 库（n7.1.x，`--disable-gpl` 保 LGPL）、spdlog 1.15、nlohmann-json 3.11.3
- 设计：MasterGo 桌面客户端

**运行时能力（装不了，只能检查）**
- `coreaudio-process-tap`：macOS **14.2+**。Engine B 靠它抓系统渲染后的多声道 PCM。低于 14.2 自动降级到虚拟设备（BlackHole）方案。
- `dolby-atmos-renderer`：商业授权，本期**不使用**。将来拿到官方套件，只替换 `ic::Renderer` 实现，`ic::Session` 接口不动。

**⚠️ confidence = low（必须人工确认后再评估）**
- `truehdd`：TrueHD 解码，**只解 bed，不做 MAT 对象渲染**。开源侧没有成熟的 TrueHD 对象渲染实现，对外不要承诺 MKV/TrueHD 的空间对象还原。
- **JOC 渲染**：当前已由仓库内自研 C++ 内核 `libs/lpjoc/`（LP-JOC）内置实现，输出 7.1.4 12 声道，不再需要任何外部 JOC 渲染依赖或 Rust 工具链。

---

## 5. 给 Agent 的执行协议（D0–D6）

后面的 Agent 接手时按这个顺序跑，每步都有断言，失败就停、别硬往下走。

| 步 | 动作 | 断言 |
|---|---|---|
| D0 | 读 `dependencies.yaml` + `fonts.json` | YAML / JSON 能解析 |
| D1 | `python3 check_deps.py` | 退出码 0，或缺失项均 `required: false` |
| D2 | 按 `platform` 跑 `install` 字段 | 命令退出码 0；`winget`/`brew` 不可用则报错停止，不要改用手工下载源码 |
| D3 | `python3 fetch_fonts.py --all` | 每个字体目录下 `*.otf`/`*.ttf` 数量 ≥ 2；失败项允许手动下载 `fallback_url` |
| D4 | 字体安装 + 重启设计工具 | 字体目录中存在对应 `family` 文件名 |
| D5 | 再跑 `check_deps.py` | 退出码 0 |
| D6 | 记录结果 | 把实际版本写回 `dependencies.yaml` 的 `notes`，并把 `confidence: low` 的项更新为确认值 |

**幂等**：D1–D5 可重复执行，脚本不会重复下载（已存在且 >1MB 的 zip 跳过）、不会重复注册字体（同名覆盖）。

**失败回退**：`fetch_fonts.py` 先走 GitHub API，403 / 限流时自动回退到 release 页面 HTML 解析，不需要 token。两条路都失败才打印 `fallback_url` 请人工下载。

---

## 6. 脚本里没有、必须人工做的事

1. **Xcode**：App Store 安装完整版（只装 Command Line Tools 会导致 `notarytool` 缺失）。
2. **MasterGo**：官网下载客户端并登录；设计文件导入见 `../mastergo/README.md`。
3. **Visual Studio 2022**：winget 装完后打开 Installer 确认勾选"使用 C++ 的桌面开发"。
4. **签名证书 / 公证凭据**：Apple Developer 账号、`notarytool` 的 keychain profile（`xcrun notarytool store-credentials`）。**绝不入库**。
5. **Dolby 官方套件**：需商务渠道申请，本期不阻塞开发。

---

## 7. 故障排查

| 现象 | 原因 | 处理 |
|---|---|---|
| MasterGo 里字体名带黄色感叹号 | 字体没装到当前用户目录，或客户端未重启 | 重启 MasterGo；确认 `~/Library/Fonts` 下有 `SourceHanSerifSC-*.otf` |
| 界面中文显示成方块 □□□ | 用了等宽字体渲染中文（JetBrains Mono 无 CJK 字形） | 中文一律走 `Source Han Sans SC`；只有纯数字/ASCII 用等宽 |
| `fetch_fonts.py` 报 403 | GitHub API 限流 | 脚本会自动回退 HTML 解析；仍失败则手动下 `fallback_url` 的 zip 放进 `cache/fonts/<id>/` |
| 需要 LP-JOC 渲染 | 自研内核已内置，无需安装外部依赖 | 见 `libs/lpjoc/` 与 `README.md`「解码与渲染链路」 |
| `brew install ffmpeg` 版本太新与链接库不匹配 | Homebrew 滚动更新 | 用 `scripts/build_ffmpeg.sh` 自编译 n7.1.x，或 `brew extract` 指定版本 |
| Windows 上字体装了但 App 里不生效 | 只拷文件没写注册表 | 重跑 `install_windows.ps1 -Fonts`（脚本会写 HKCU 注册表） |

---

## 8. 许可证合规

- 三款字体均为 **SIL OFL 1.1**：可商用、可嵌入、可随安装包分发；**不得单独售卖字体文件本身**；若修改字形，衍生字体不得沿用原名。
- FFmpeg 采用 `--disable-gpl` 构建，按 **LGPL v3** 动态链接；App 内需提供 FFmpeg 源码获取方式与许可证文本。
- 随包分发字体时，安装包内需附 OFL 许可证全文与版权声明（`fonts/LICENSE-*.txt`）。

---

## 9. 已预置字体包

`../Luminous-Fonts/` 里已放好本项目实际用到的 **7 个字重文件**（104 MB），直接安装即可，不必跑下载脚本：

| 文件 | 用途 |
|---|---|
| `SourceHanSerifSC-Medium / SemiBold / Bold.otf` | 标题、品牌字、大时间码 |
| `SourceHanSansSC-Regular / Medium.otf` | 正文、按钮、标签 |
| `JetBrainsMono-Regular / Medium.ttf` | 数值、dB、日志 |

含三份 OFL 许可证原文与中文安装说明。要全字重（Light/Heavy 等）或要重新拉取，仍用 `python3 fetch_fonts.py --all`。
