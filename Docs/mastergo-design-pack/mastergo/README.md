# Luminous Player · MasterGo 设计包 v1.2（黑金）

> 目的：让这套界面**不靠口头描述**就能落到 MasterGo，并且以后可以**交给 Agent 自动执行**。
> v1.2 变更：视觉改为**暖黑 + 金铜 + 香槟字**的奢华路线；画板基准 1440×900；渐变描边与宋体标题已写进 SVG，导入即生效。
> 全部内容可重建：改 `build_frames.py` → 重跑 → 重新导入，设计与代码不脱节。

## 1. 包里有什么

```
mastergo/
├─ tokens.json          # 设计令牌（DTCG），含 3 组渐变（面板/金色/金属描边）
├─ components.yaml      # 24 个组件：尺寸、变体、状态、对应实现类
├─ artboards.yaml       # 8 个画板：尺寸、页面归属、验收断言
├─ frames/*.svg         # 8 个画板的矢量源文件（可直接拖进 MasterGo）
├─ icons/*.svg          # 18 个 24×24 单色图标
├─ preview/*.png        # 渲染预览图（只用于看效果，不用于开发）
├─ build_frames.py      # 生成器：改参数即可重出全部画板
└─ README.md            # 本文件
```

## 2. 三条导入路径（按顺序做）

### 路径 A：令牌（先做，5–10 分钟）

1. MasterGo 打开新文件 → 左侧「本地样式 / 变量」→ 新建集合 `LP/Tokens`。
2. 按 `tokens.json` 建：颜色 22 个、文字样式 6 个、间距 6 个、圆角 3 个、尺寸 5 个。
3. 命名**必须**与 JSON 的键路径一致（`color/bg/panel`、`typography/mono`）。
   > 键名是设计侧与代码侧的唯一契约，`Theme::getColour("bg.panel")` 直接对应。

### 路径 B：画板（得到可编辑图层）

1. 把 `frames/*.svg` 逐个拖进 `03_Screens` 页面（A10 拖进 `02_Components`）。
2. 导入后每块画板是一个 Frame，内部是**分层矢量**（矩形 / 文本 / 路径），可直接改。
3. **字体必须先装**：`Noto Serif CJK SC`（或 Source Han Serif SC，标题用）、`Noto Sans CJK SC` / `PingFang SC`（正文）、`JetBrains Mono`（数值）。缺字体时宋体会回退成黑体，整个调性会塌 —— 这是本版最容易翻车的一步。
4. 渐变：卡片描边与按钮是 `linearGradient`，导入后应保留；若被拍平为纯色，按 `tokens.json > gradient` 重建。
5. 画板命名改成 `A01 欢迎`、`A02 播放中` …（与 `artboards.yaml` 的 `name` 一致）。

### 路径 C：组件（把图层升级成组件）

1. 打开 `02_Components` 页面，把 A10 里的每组图形分别选中 → 创建组件，命名按 `components.yaml` 的 `name`（`C/Button` 等）。
2. 逐条按 `components.yaml` 加变体属性：
   - `variant`（primary/secondary/ghost/danger）
   - `state`（default/hover/pressed/focus/disabled）
   - `size`（md/sm）
3. 所有组件容器设为 **Auto Layout**，间距引用 `spacing/*`，颜色引用 token。
4. 组件描述里写两行：`implements: PlayButton` / `states: play,pause,loading,disabled`。
5. 完成后用 `03_Screens` 的画板替换实例（原 SVG 图层可删）。

## 3. Agent 执行协议（为以后自动操作准备）

> 目标：让一个 Agent 在没有人工拖拽的情况下，把上面 A/B/C 三步做完。协议写死在这里，Agent 只读本文件即可执行。

### 3.1 前置

| 项 | 要求 |
|---|---|
| 环境 | Windows 桌面（MasterGo 客户端已登录），分辨率 ≥ 1920×1080 |
| 输入 | 本目录；`tokens.json`、`components.yaml`、`artboards.yaml`、`frames/*.svg` |
| 工具 | 桌面自动化（截图 + 点击 + 键盘 + 拖放），禁止改文件内容 |

### 3.2 执行清单（按序，每步都要验证）

| 步 | 动作 | 断言（不满足则停止并报告） |
|---|---|---|
| S0 | 打开 MasterGo，新建文件「Luminous Player v1.1」 | 标题栏含该名称 |
| S1 | 建 7 个页面，名称取 `artboards.yaml: meta.pages` | 页面数 = 7 |
| S2 | 建 token：颜色 22 / 文字 6 / 间距 6 / 圆角 3 | 各类型数量与 `tokens.json` 一致 |
| S3 | 导入 `frames/A01…A08` 到 `03_Screens`；`A10` 到 `02_Components` | 画板数 = 8，且每个 Frame 尺寸与 `artboards.yaml.size` 相同 |
| S4 | 逐画板跑 `asserts`（见 `artboards.yaml`） | 每条为真；失败则截图记录并停 |
| S5 | 在 `02_Components` 按 `components.yaml` 建 24 个组件 | 组件数 ≥ 24，命名前缀均为 `C/` |
| S6 | 给组件加变体属性 | 每个组件的变体属性名与 yaml 的 `variants` 键一致 |
| S7 | 建原型连线（A01→A02→A03；A02→A04） | 连接数 ≥ 4 |
| S8 | 导出图标 SVG 到 `design/icons/` | 文件数 = 18 |

### 3.3 幂等与安全

- 每步操作前先查同名对象，存在则跳过（**不重复创建**）；
- 只允许在「Luminous Player v1.1」文件内操作，禁止动其他文件；
- 禁止修改 token 键名、画板尺寸、页面名；
- 单步失败：截图 + 记录当前步编号，停止，不要连续重试超过 2 次。

### 3.4 失败回退

| 失败点 | 处理 |
|---|---|
| SVG 导入后文字错乱 | 保留形状，文字层删除，按 `artboards.yaml` 的文案表重打 |
| 组件变体不支持 | 用「多画板 + 命名后缀」代替变体（`C/Button_Primary_Default`） |
| 拖放不可用 | 用「文件 → 导入」菜单逐文件导入 |

## 4. 与代码的对应

| 设计 | 代码 |
|---|---|
| `tokens.json` 键 `color.bg.panel` | `Theme::colour("bg.panel")` |
| `C/PlayButton` | `class PlayButton : public juce::Button` |
| `C/RoomCanvas` | `LuminousCanvas`（Metal 层宿主，设计稿只画占位） |
| `A07` / `A08` | `EngineeringPanel`（`Cmd+Shift+E` 显隐） |
| `artboards.yaml: asserts` | 可在 CI 外的本地脚本里当"界面回归检查清单" |

## 5. 重新生成

```bash
cd mastergo
python3 build_frames.py            # 重出 frames/ 与 icons/
python3 -c "import cairosvg,glob,os;[cairosvg.svg2png(url=f,write_to=f'preview/{os.path.basename(f)[:-4]}.png') for f in glob.glob('frames/*.svg')]"
```

改颜色：只改 `build_frames.py` 顶部 `C = {...}` 与 `tokens.json`，两边必须同步（建议以后直接由 tokens.json 驱动生成，见 TODO）。

## 6. 视觉验收（自查 6 条，缺一条就是"廉价感"）

1. 底色是**暖黑**（`#0A0806`），不是中性黑或冷灰；
2. 金色只出现在描边/选中/数值，任何面积 > 200×60 的金色填充都算错；
3. 中文标题是**宋体 + 字距 ≥1.5**，正文才用黑体；
4. 卡片都有一条 1 px 顶部高光（香槟 10%），没有高光的卡片会显得"贴上去的"；
5. 电位/矩阵的彩度必须低于金色（`cool/sage/plum/rose` 四色，不得用高饱和 RGB）；
6. 一屏字号层级不超过 4 级。

## 7. 已知限制（别踩）

1. **SVG 导入得到的是图层，不是组件**：组件必须在 MasterGo 里手动/自动"升级"，这一步无法绕过（MasterGo 没有公开的文件写入 API）。
2. **文本会变成文本层但字体会回退**：中文字体必须按本机替换一次。
3. **设计稿里的声场是示意**：真实渲染由 Metal 完成，画板里的球体/射线只是占位，不要按它做像素对齐。
4. **不要导出位图切图**：除图标外全部用矢量/代码实现，位图会导致 Retina 模糊。
