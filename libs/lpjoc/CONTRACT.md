# lp-joc 实现契约（feat/lp-joc-impl，2026-12-21 夜间实现）

本文件是三个并行实现子线的共同契约。**不要修改本文件、`types.h`、`bitreader.*`、`tests/lpjoc_test.h`、
`tests/test_main.cpp`、两个 `CMakeLists.txt`；如确需变更接口，在自己的头文件里向后兼容地追加字段/函数，
并在最终汇报里写明。** 共享文件变更一律找 Organizer。

## 0. 环境与路径（Windows 本机，env_id=client:582478:4443553143775507）

- 工作树（你唯一可写的地方）：`D:\LPWork\lp-joc-impl`（分支 `feat/lp-joc-impl`，基于 `feat/lp-joc-step0` e291b18）。
  **不得**碰主仓库 `D:\My Documents\My development\LuminousPlayer`（main 47da2bf，含 M22 可视化改动，禁止触碰 `libs/luminous-viz/**`、`apps/**`）。
  **不要 git commit / checkout / push**（Organizer 统一提交）。
- 规范全文（本机可读文本，2026-12-21 从 ETSI 官网下载）：
  - `D:\LPWork\specs\ts_103420.txt`（ETSI TS 103 420 V1.1.1；JOC/OAMD/QMF）
  - `D:\LPWork\specs\ts_102366.txt`（ETSI TS 102 366 V1.4.1；E-AC-3 + Annex H EMDF）
  - `D:\LPWork\specs\zip103420\ts_103420_tables.c`（ETSI 规范附件：Huffman 码树 `joc_huff_code_*`、QMF 窗 `prot64[640]` 等；**这是 ETSI 官方附件，可合法把表数据移植进 `src/tables_*.cpp`，注明出处**）
  - PDF 原文：`D:\LPWork\specs\ts_103420v010101p.pdf`、`ts_102366v010401p.pdf`
- 测试素材：
  - 30 s TFL 摘录：`D:\My Documents\My development\LuminousPlayer\test-media\atmos\dolby_official_test_tones_7_1_4_TFL_30s_excerpt.mp4`（946 AU，每 AU 1792 B，总 1 695 232 B）
  - 全片 7.1.4：`...\test-media\atmos\dolby_official_test_tones_7_1_4_atmos.mp4`（740.736 s，23148 AU）
  - 已抽好的 30 s 裸 ES：`D:\LPWork\scratch\excerpt.es`（ffmpeg `-c:a copy -f eac3`）
  - 真实 payload 夹具（从 strace 位区间切出，SHA-256 已对齐 openjoc 取证）：`libs\lpjoc\tests\fixtures\au000000_p11.bin`(50B)、`au000000_p14.bin`(109B)、`au000001_p11.bin`(50B)、`au000001_p14.bin`(115B)
- 黑盒对照（**只可调用 CLI，严禁阅读/复制 OpenJOC 源码，严禁进入 `D:\LPBuild\oj_src`**）：
  `D:\My Documents\My development\LuminousPlayer\libs\third_party\_deps\openjoc\bin\openjoc-0.22.1-x86_64-pc-windows-msvc\bin\openjoc.exe`
  - `openjoc inspect <mp4> --json <out.json>`（字段基线见 `D:\LPWork\lp-joc-step0\tools\lp-joc\step0\out\inspect.json`；30 s 摘录证据见 `D:\LPWork\lp-joc-step0\Docs\lpjoc\evidence\openjoc-inspect-tfl-excerpt.json`）
  - `openjoc diagnose-oamd <mp4> -o <dir> --au 0..1 --force`（位区间取证，已生成：`D:\LPWork\scratch\oamd\oamd_forensics.json/.txt`）
  - `openjoc render-joc <mp4> --layout 7.1.4 --output <wav> --validation-profile observed-vendor-compat --no-progress --overwrite`（成品对照；全片 WAV 在 `D:\LPWork\lp-joc-step0\tools\lp-joc\step0\out\product_714_full.wav`，1.63 GB，12ch f32，声道序 FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR）
- ffmpeg：`E:\Software\ffmpeg20251224\bin\ffmpeg.exe`（`-c:a copy -f eac3` 抽 ES；`-c:a pcm_f32le -f f32le` 解 5.1 床；WAV 转换）
- 工具链：cmake 4.4.4 + `Visual Studio 18 2026`（x64）生成器；Python 3.13（numpy 可用，无 scipy）；4 逻辑核。
- 文档基线（架构/验收阈值）：`Docs/lpjoc/lp-joc-Architecture-and-Acceptance.md`、`Docs/lpjoc/Step0-Crosstalk-Attribution.md`。

## 1. 构建与测试（所有子线通用）

```powershell
$env:PATH = "C:\Windows\System32;C:\Windows;C:\Program Files\CMake\bin;C:\Program Files\Git\cmd;$env:PATH"
cd D:\LPWork\lp-joc-impl
cmake -S libs/lpjoc -B build-lpjoc -G "Visual Studio 18 2026" -A x64
cmake --build build-lpjoc --config Release
.\build-lpjoc\Release\lpjoc_tests.exe
# 工具（含 lib）：
cmake -S tools/lpjoc -B build-lpjoc-tools -G "Visual Studio 18 2026" -A x64
cmake --build build-lpjoc-tools --config Release --target lpjoc-probe   # / lpjoc-render / lpjoc-compare
.\build-lpjoc-tools\Release\lpjoc-probe.exe ...
```

- 两个 `CMakeLists.txt` 对 `src/*.cpp` 与 `tests/*.cpp` 用 `file(GLOB ... CONFIGURE_DEPENDS)`：三条子线并行落地
  各自文件即可增量编译（先落地的先跑）。**若对方模块头文件/实现还没出现**：不要卡等——先按本契约签名把自己的
  文件写完并用你自己的 `tests/test_<area>.cpp` 验证（链接只依赖已存在的符号；probe/render 等工具里对尚未落地的
  依赖可用 `#if __has_include("lpjoc/joc_side_info.h")` 保护，后续再补）。
- 单元测试用 `tests/lpjoc_test.h` 的 `LPJOC_TEST(name){ CHECK_EQ/CHECK_NEAR/CHECK_TRUE/... }`，每个子线放自己的
  `tests/test_<area>.cpp`（CMake GLOB 自动纳入）。测试不能依赖大文件缺失就崩：用 `LPJOC_REPO_ROOT` 宏拼路径，文件不存在时
  `std::printf("[SKIP]...")` 并 return（不失败）。
- 全库纯 C++20，**无 JUCE、无 ic 依赖**（`lpjoc_ic` 适配器除外，默认 OFF）；不抛异常穿透边界；不 `abort`。
- 所有写文件放 `D:\LPWork\lp-joc-impl\build-*` 或 `D:\LPWork\scratch\*`；不要把大中间产物放进 git 版本目录。
- 代码中文注释优先，文件头注明规范条款。MSVC 下 `/utf-8` 已加；**源文件请存 UTF-8（无 BOM 可）**。

## 2. 文件所有权（严禁写别人的文件）

| 子线 | 所有权（新建/修改仅限） |
|---|---|
| **P**（demux/EMDF/probe） | `include/lpjoc/emdf_parser.h`, `include/lpjoc/es_au_demuxer.h`, `src/emdf_parser.cpp`, `src/es_au_demuxer.cpp`, `tests/test_demux_emdf.cpp`, `tools/lpjoc/lpjoc-probe/main.cpp` |
| **J**（OAMD/JOC side info） | `include/lpjoc/oamd_decoder.h`, `include/lpjoc/joc_side_info.h`, `src/oamd_decoder.cpp`, `src/joc_side_info.cpp`, `src/tables_ts103420.cpp`, `tests/test_oamd_joc.cpp` |
| **R**（DSP/解码器/工具） | `include/lpjoc/qmf_bank.h`, `include/lpjoc/reconstructor.h`, `include/lpjoc/object_renderer.h`, `include/lpjoc/lp_joc_decoder.h`, `include/lpjoc/lp_joc_ic_decoder.h`, `src/qmf_bank.cpp`, `src/tables_qmf_prot64.cpp`, `src/reconstructor.cpp`, `src/object_renderer.cpp`, `src/lp_joc_decoder.cpp`, `src/lp_joc_ic_decoder.cpp`, `tests/test_qmf_recon_render.cpp`, `tools/lpjoc/lpjoc-render/main.cpp`, `tools/lpjoc/lpjoc-compare/main.cpp` |
| **Organizer** | `types.h`, `bitreader.*`, `tests/lpjoc_test.h`, `tests/test_main.cpp`, `tests/fixtures/*`, 两个 `CMakeLists.txt`, `CONTRACT.md`, `Docs/lpjoc/impl/*` |

跨子线依赖（按契约签名编码即可，头文件由 owner 创建；若对方头文件还没出现，可先按本契约签名写代码，编译前等对方落地）。

## 3. 各模块 API 契约

### 3.0 已完成（Organizer）
- `lpjoc/bitreader.h`：`BitReader(data, sizeBytes)` / `resetBits(data,totalBits)` / `readBits(n)` / `peekBits(n)` / `readFlag()` / `readSigned(n)` / `skipBits(n)` / `alignToByte()` / `readVariableBits(n)`（EMDF variable_bits 伪代码）/ `seek(bit)` / `ok()` / `bitPos()` / `bitsLeft()`。
- `lpjoc/types.h`：`kQmfSubbands=64, kQmfLength=640, kSamplesPerBlock=256, kQmfTimeslotsPerBlock=4, kMaxBlocksPerFrame=6, kMaxQmfTimeslotsPerFrame=24, kEmdfPayloadIdOamd=11, kEmdfPayloadIdJoc=14, kMaxJocObjects=16, kMaxJocChannels=7, kMaxJocBands=23, kMaxJocDataPoints=2, kBedChannels51=6, kBedLfeIndex=5`。

### 3.1 P：`emdf_parser.h`

```cpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
namespace lpjoc {

struct EmdfPayload {
  int id = 0;                 // 11=OAMD, 14=JOC（其它值也保留，原样报告）
  int version = 0;            // emdf_version（0）
  int keyId = 0;
  bool smploffste = false; uint16_t smploffst = 0;
  bool duratione = false; uint32_t duration = 0;
  bool groupide = false; uint32_t groupid = 0;
  bool codecdatae = false; uint8_t codecdataReserved = 0;
  bool discardUnknownPayload = false;
  bool payloadFrameAligned = false;
  bool createDuplicate = false, removeDuplicate = false;
  uint8_t priority = 0, procAllowed = 0;
  std::vector<uint8_t> data;  // payload body（emdf_payload_size 字节，MSB-first 打包）
  size_t bodyStartBit = 0;    // 相对 EMDF container 起点（含 sync）的位偏移（可选）
  size_t bodyLenBits = 0;
};

struct EmdfContainer {
  bool ok = false;
  std::string error;
  int containerBytes = 0;                 // emdf_container_length
  int version = 0, keyId = 0;
  std::vector<EmdfPayload> payloads;
  int protectionLengthPrimary = 0, protectionLengthSecondary = 0;
  size_t consumedBits = 0;                // 从 container 起点消费的总位数（含 32-bit sync）
};

// 从 bytes[totalBits]（MSB-first）的 startBit 开始解析一个 EMDF container
// （syncword 0x5838 + emdf_container_length + emdf_container + emdf_protection）。
// 失败不抛异常：ok=false + error。
bool parseEmdfAt(const uint8_t* bytes, size_t totalBits, size_t startBit, EmdfContainer& out);
}
```

### 3.2 P：`es_au_demuxer.h`

```cpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "lpjoc/emdf_parser.h"
namespace lpjoc {

struct SyncframeHeader {
  uint8_t strmtyp = 0, substreamid = 0;
  uint16_t frmsiz = 0; uint32_t frameSizeBytes = 0;
  uint8_t fscod = 0; uint32_t sampleRate = 0;
  uint8_t numblkscod = 0, numBlocks = 0; uint32_t numSamples = 0;
  uint8_t acmod = 0; bool lfeon = false; uint8_t bsid = 0;
  bool addbsie = false; uint8_t addbsil = 0;
  bool flagExtensionTypeA = false; bool hasComplexityIndex = false; int complexityIndex = -1;
  bool skipflde = false;                 // bsi E.1.3.2.10
  bool bsiOk = false;
};
bool parseSyncframeHeader(const uint8_t* data, size_t size, SyncframeHeader& out);

struct AuRecord {
  size_t offset = 0, size = 0;           // 在 ES 中的字节偏移/长度
  SyncframeHeader hdr;
  bool skipfldFound = false;
  size_t skipfldStartBitInFrame = 0;     // 相对该帧首 bit 的偏移（MSB-first）
  size_t skipfldLenBits = 0;             // skipl*8
  bool emdfOk = false; std::string emdfError;
  int emdfContainerBytes = 0;
  std::vector<EmdfPayload> payloads;     // 按出现顺序
  int blocksWalked = 0; bool audblkWalkOk = false;
};

struct DemuxStats {
  size_t syncframes = 0, badFrames = 0, totalBytes = 0;
  size_t skipfldFound = 0, skipfldMissing = 0, emdfMalformed = 0;
};

// 解析整段 E-AC-3 基本流；按 syncword/frmsiz 切帧；对 skipflde=1 的帧走 audblk() 语法
// （TS 102 366 E.1.2.3/E.1.2.2，只走到 skipflde 分支读 skiple/skipl/skipfld），
// 从 skipfld 起始位解析 EMDF container。
bool parseEsStream(const uint8_t* data, size_t size, std::vector<AuRecord>& out,
                   DemuxStats* stats = nullptr, std::string* error = nullptr);
}
```

**P 的硬验证点（必须全中，才算通过）**：
- 30 s 摘录：946 个 AU，每个 1792 B，总 1 695 232 B；每个 AU `addbsie=1, addbsil…, flagExtensionTypeA=1, hasComplexityIndex=1, complexityIndex=12, strmtyp=0, substreamid=0, acmod=7, lfeon=true, bsid=16, fscod=0(48k), numblkscod=3(6 blocks)`。
- AU0：`skipfldStartBitInFrame == 5887`，`skipfldLenBits == 1424`（178 B），`emdfContainerBytes == 178`；`payloads.size()==2`、id 顺序 [11, 14]；p11 `bodyLenBits==400`（50 B），p14 `bodyLenBits==872`（109 B）；p11 的 `data` SHA-256 = `67c6a78e2f6dd62b6c9f79bb8903daf130230624b4e5195d9daee18d0502556d`（与 `diagnose-oamd` 取证一致）。
- AU1：`skipfldStartBitInFrame == 5845`，`skipfldLenBits == 1472`（184 B），p14 `bodyLenBits==920`（115 B）。
- 全片：23148 AU、每个都有 payload 11 与 14；payload 11 长度分布 `{50:23146, 52:1, 61:1}`，payload 14 长度范围 98..154（55 种长度）。`addbsi` 宽度（addbsil）逐帧统计也记录。
- ETSI strict 偏差复现：payload 11/14 的 `codecdatae` 观测 0（expected 1）——probe 输出需保留 `codecdatae` 字段。
- 越界/损坏流健壮性：截断尾部不崩、返回已解析帧数并计入 badFrames。

**`tools/lpjoc/lpjoc-probe/main.cpp` CLI（P 写）**：
```
lpjoc-probe <input.es|.mp4> [--json out.json] [--summary] [--limit N] [--dump-payloads DIR]
```
- `input.es` 直接解析；`input.mp4` 用 ffmpeg.exe 抽 ES 到临时文件（`LPJOC_FFMPEG` 环境变量可覆盖路径；默认 `E:\Software\ffmpeg20251224\bin\ffmpeg.exe`），或自行解析 MP4 mdat（如太麻烦就只支持 .es + 说明）。
- 输出 JSON 顶层含：`eac3{access_unit_count,total_bytes,total_samples,duration_seconds,block_partitions,acmod,lfeon,bsid,complexity_indices}`，`emdf{containers,payloads:[{id,occurrences,length_min,length_max,unique_lengths}]}`，`joc{present,profile_index,coded_objects}`（可借助 J 的 `parseJocPayload` 填）、`oamd{objects}`（可借助 J 的 `parseOamdPayload` 填，可选；若 J 未就绪则省略字段不报错——用 `#include "lpjoc/joc_side_info.h"` 等，P 可以等 J 落地后再补这两个字段）。`--dump-payloads DIR`：写 `au<6位>_p<id>.bin`（所有 AU 的 payload body，按 id 各一个文件；如太大则支持 `--limit`）。
- `--summary` 打印人类可读摘要（AU 数、skip 起始 bit 前 3 帧、payload 长度分布、profile/complexity）。

### 3.3 J：`oamd_decoder.h`

```cpp
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace lpjoc {

enum class OamdObjectKind : uint8_t { Unknown = 0, Bed = 1, Isf = 2, Dynamic = 3 };

struct OamdObject {
  int index = 0;
  OamdObjectKind kind = OamdObjectKind::Unknown;
  bool hasPosition = false;
  bool positionIsCartesian = false;   // true: x=right,y=front,z=up 归一化[-1,1]；false: azimuth/elevation 度
  double x = 0.0, y = 0.0, z = 0.0;
  double azimuthDeg = 0.0, elevationDeg = 0.0;
  bool hasSize = false; double width = 0.0, depth = 0.0, height = 0.0;   // 归一化
  bool hasGain = false; double gainDb = 0.0;
  bool hasPriority = false; int priority = 0;
  bool hasChannelLock = false; int channelLock = 0;
  bool hasZone = false; int zoneConstraintsIdx = 0;
  bool inBedOrIsf = false;             // b_object_in_bed_or_ISF
  bool muted = false;
};

struct OamdPayload {
  bool ok = false;
  std::string error;
  int version = 0;
  int objectCount = 0;                 // OAMD 对象槽位数（样片=12）
  int elementCount = 0;
  bool dynObjectOnlyProgram = false;
  bool lfePresent = false;
  int numBedInstances = 0, numDynamicObjects = 0, numIsfObjects = 0;
  int bitsConsumed = 0;
  std::vector<OamdObject> objects;     // size == objectCount（解析放不下的保留默认值）
};

// TS 103 420 §5.5/§5.6 OAMD payload（payload_id 11）解码。
bool parseOamdPayload(const uint8_t* data, size_t size, OamdPayload& out);
}
```
**J 的 OAMD 硬验证点**：AU0/AU1 payload 11（50 B）解析成功、`objectCount == 12`、`elementCount == 1`（对应 `diagnose-oamd` 的 `object_count=12 element_count=1`）；
检查消费位数与 400 bits 一致性（存在 padding 时允许 0..7 bit 余量）；12 个对象的属性/位置字段填出合理值（与测试音 7.1.4 的 12 个点位自洽，例如顶置/后环绕/前场/中置/LFE 等；如解码假设存疑，在汇报中写明假设并给原始位转储）。
全片 23148 AU 全部解析成功（长度 50/52/61 三种）且不崩。注：样片 `trim_config_count=9` 提示可能存在 trim 配置表，需从 §5.5/§5.6 正确读取/跳过；若 §5.6 有本实现不覆盖的扩展元素，必须保证「正确跳读并消费整个 payload」，并把未解码字段列在汇报里，**不能假装解析出全部语义**。

### 3.4 J：`joc_side_info.h`

```cpp
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace lpjoc {

struct JocObjectConfig {
  bool present = false;
  int numBandsIdx = 0; int numBands = 1;     // 表 35：0→1,1→3,2→5,3→7,4→9,5→12,6→15,7→23
  bool sparse = false;
  int numQuantIdx = 0; int numQuant = 96;    // 表 36
  int slopeIdx = 0; int numDataPoints = 0;   // joc_num_dpoints = bits+1
  std::vector<int> offsetTs;                 // size numDataPoints（slopeIdx==1 才在码流里）
  // 原始 Huffman 解码值（布局见规范 §6.2.5）：
  std::vector<int> channelIdx;               // sparse: [dp][pb]；pb=0..numBands-1
  std::vector<int> vec;                      // sparse: [dp][pb]
  std::vector<int> mtx;                      // 非 sparse: [dp][ch][pb]
};

struct JocHeader { int dmxConfigIdx = 0; int numChannels = 0; int numObjects = 0; int extConfigIdx = 0; };

struct JocFrame {
  bool ok = false; std::string error;
  JocHeader header;
  int clipGainX = 0, clipGainY = 0; double clipGain = 1.0;
  int seqCount = 0;
  int bitsConsumed = 0;
  std::vector<JocObjectConfig> objects;      // size == header.numObjects
};

bool parseJocPayload(const uint8_t* data, size_t size, JocFrame& out);

// 带状态的 JOC 解码器：§6.6.2 差分解码 + §6.6.3 Huffman + §6.6.4 反量化 +
// §6.6.5 时间插值（维护 joc_mix_mtx_prev，reset() 时清零）+ §6.5 带映射（表 39）。
class JocSideInfoDecoder {
 public:
  JocSideInfoDecoder();
  void reset();
  // 解码一帧 JOC payload 并产出本帧插值后的重建矩阵：
  //   mixMtxInterp[(obj*numChannels + ch)*numTs + ts]*64 + sb，共 numObjects*numChannels*numTs*64 个 float。
  // 若 payload 解析失败返回 false（mixMtxInterp 保持不变）。
  bool decodeFrame(const uint8_t* data, size_t size, int numQmfTimeslots,
                   std::vector<float>& mixMtxInterp, JocFrame* frameOut = nullptr);
  int numChannels() const;
  int numObjects() const;
  int numBands(int obj) const;        // 便于诊断；未知返回 0
};
}
```
**J 的 JOC 硬验证点**：
- AU0 payload 14（109 B）：`dmxConfigIdx==3`（five_x_phase）、`numChannels==5`、`numObjects==11`（JOC 重建行 11，而 OAMD 槽位 12——两个数字不要混）、`extConfigIdx==0`；`bitsConsumed` 落在 872 bits 内（padding 0..7 bit）；`objects.size()==11`。AU1（115 B）同样成功。
- 全片 23148 AU 全部解析成功（payload 14 长度 98..154 全部 55 种）；并对「同一帧内对象数 / 每对象 numBands / sparse 标志」做统计，汇报与 openjoc inspect 的一致性。
- JocSideInfoDecoder 对 AU0..945 连续 `decodeFrame`，输出每帧 11×5×24×64 = 84,480 个 float，无 NaN/Inf（允许极小值），并抽查数值范围合理（反量化 |x| ≤ ~9.6）。
- `tables_ts103420.cpp`：从 ETSI 附件 `ts_103420_tables.c` 移植 6 棵 Huffman 码树 + 表 39 带映射（注明出处+条款）。不得使用 OpenJOC 任何表/码。

### 3.5 R：`qmf_bank.h`（TS 103 420 §7.2–§7.4，QWIN=官方附件 `prot64[640]`）

```cpp
#pragma once
#include <complex>
#include <vector>
namespace lpjoc {
class QmfAnalysis {            // 64 带复分析：n=64 样本/次 → 64 复子带样本（1 时隙）
 public:
  QmfAnalysis();
  void reset();
  // pcm: n 个实样本（n % 64 == 0）；out: [n/64][64] 复子带（行主序 ts*64+sb，std::complex<float>）。
  void process(const float* pcm, int n, std::complex<float>* out);
 private: std::vector<float> qanaFilt_;  // 640
};
class QmfSynthesis {           // 64 带复综合：n 时隙 → n*64 实样本
 public:
  QmfSynthesis();
  void reset();
  void process(const std::complex<float>* in, int nTimeslots, float* pcmOut);
 private: std::vector<float> qsynFilt_;  // 2*640
};
}
```
- 验收（写进 `test_qmf_recon_render.cpp` 并汇报实测数）：分析→综合往返（零变换，随机/扫频信号 ≥ 2 s）延迟对齐后 SNR：目标 ≥ 60 dB（建议 ≥ 90 dB 以 prob）；延迟用互相关峰测量并报告（预期接近 640−63=577 样本）；正弦/白噪声通过 QMF 子带能量校验。

### 3.6 R：`reconstructor.h`

```cpp
#pragma once
#include <complex>
#include <vector>
namespace lpjoc {
// TS 103 420 §6.6.6 伪代码 7：z[obj][ts][sb] = sum_ch x[ch][ts][sb]*M[obj][ch][ts][sb]
// x: [numCh][numTs][64]（行主序 (ch*numTs + ts)*64 + sb）；M: 同 JocSideInfoDecoder::decodeFrame 的布局；
// z: [numObj][numTs][64]。
void reconstructObjects(const std::complex<float>* x, int numCh, int numTs,
                        const float* mixMtxInterp, int numObj,
                        std::complex<float>* z);
}
```

### 3.7 R：`object_renderer.h`

```cpp
#pragma once
#include <string>
#include <vector>
#include "lpjoc/oamd_decoder.h"
namespace lpjoc {

struct RenderSpeaker { std::string name; float azimuthDeg = 0.f; float elevationDeg = 0.f; bool isLfe = false; };
struct RenderTarget { std::string name; std::vector<RenderSpeaker> speakers; };

// 7.1.4 输出（声道顺序对齐 openjoc render-joc：FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR；
// 角度沿用仓库 libs/immersive-core/src/layout.cpp 的 7.1.4 约定）。
RenderTarget makeDefault714();

class ObjectRenderer {
 public:
  explicit ObjectRenderer(const RenderTarget& target = makeDefault714());
  // 把 numObjects 个对象 PCM（objectPcm[obj] 指向 numFrames 样本，可为 nullptr=静音）
  // 按 OAMD 位置（meta[obj]）渲染叠加到 outPlanar[ch][0..numFrames)（先清零；LFE 通道不参与对象声像）。
  // 说明：TS 103 420 不规定 panning law；本实现自定（建议：最近扬声器/三角剖分或简化 VBAP，
  // 在汇报中写清规则、是否做能量/幅度归一化、结果与 OpenJOC compatibility renderer 的差异来源）。
  void render(const std::vector<const float*>& objectPcm, int numFrames,
              const std::vector<OamdObject>& meta,
              float* const* outPlanar) const;
  const RenderTarget& target() const;
};
}
```
- 注：Bed 对象（`OamdObjectKind::Bed` / `inBedOrIsf`）或位置缺失的对象：若无位置信息，R 可在 `lp_joc_decoder` 内兜底处理（例如按对象序号/解码对象索引直连），并在汇报写明假设；**不要假装与 OpenJOC 声像完全一致**。

### 3.8 R：`lp_joc_decoder.h` + 工具

```cpp
#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include "lpjoc/types.h"
#include "lpjoc/es_au_demuxer.h"
#include "lpjoc/oamd_decoder.h"
#include "lpjoc/joc_side_info.h"
#include "lpjoc/qmf_bank.h"
#include "lpjoc/reconstructor.h"
#include "lpjoc/object_renderer.h"
namespace lpjoc {

struct LpJocDiagnostics {
  int ausParsed = 0, ausDecoded = 0, ausSkipped = 0;
  int numObjects = 0, numCarriers = 0, numOamdObjects = 0;
  int profileIndex = -1; int complexityIndex = -1;
  std::string lastError;
};

// 离线/逐帧编排器：
//   open(): 接收整段 ES + 已解码床 PCM（planar：bedPcm[ch][0..bedFrames)，5.1 顺序 L R C LFE Ls Rs），
//           按 sampleRate/派生 7.1.4 目标；逐 AU 解码。
//   render(): 输出下一个 chunk 的 7.1.4 planar float（target.channelCount() 通道）到 outPlanar（写 maxFrames 帧）。
//           返回写入帧数（0=EOF，<0=错误）。
class LpJocDecoder {
 public:
  LpJocDecoder();
  ~LpJocDecoder();
  void setTarget(const RenderTarget& target);
  void setUiObjectIndex(int idx);   // 可选：诊断用，只保留某个对象的贡献（默认 -1=全部）
  bool open(const uint8_t* es, size_t esSize, const std::vector<const float*>& bedPlanar,
            int bedChannels, int bedFrames, int sampleRate, std::string* error = nullptr);
  int render(float* const* outPlanar, int maxFrames);
  const LpJocDiagnostics& diagnostics() const;
  void reset();
 private: struct Impl; std::unique_ptr<Impl> impl_;
};
}
```
- `tools/lpjoc/lpjoc-render/main.cpp`：`lpjoc-render --es <file.es> --bed <bed.f32> [--bed-channels 6] [--target 7.1.4] --out <out.wav> [--objects-dir DIR] [--max-frames N] [--ffmpeg <path>]`。读 raw f32le planar 床（`bedFrames = fileBytes/(4*bedChannels)`），写 32-bit float WAV（12ch），`--objects-dir` 可选：把每个对象 PCM（综合后）写成 wav 供对照。**不要用 ffmpeg 生成 WAV 也可：自己写标准 WAV 头。**
- `tools/lpjoc/lpjoc-compare/main.cpp`：`lpjoc-compare --ref <a.wav|a.f32> --test <b.wav|b.f32> [--channels N] [--json out.json] [--lag-search N]`：逐声道 RMS dBFS、相对差 dB、Pearson（最佳 lag 对齐后）、最佳 lag、MSC/相干近似、声道间串扰隔离矩阵（单声道段主/非主电平差）、SNR。输出 JSON + 文本表。
- `lp_joc_ic_decoder.{h,cpp}`（`lpjoc_ic` 目标，可选）：实现 `ic::IDecoder`（include `ic/probe.h`；**不链接 ic 库存实现**，自己构造 `ic::LayoutTarget`/speaker 列表，不调用 `makeBuiltinLayout`）。数据来源约定：`open()` 时用 `MediaInfo.path` 指向一个 sidecar 目录约定（如 `<path>.lpjoc/es.ec3` + `<path>.lpjoc/bed.f32`，或环境变量 `LPJOC_IC_BUNDLE`）读入整段后由 `readFrames` 吐出；`seek` 支持按样本重置到 AU 边界（可简化：线性重解）。若时间不够，可先给出能编译的最小实现并在汇报里注明未实测项。**

**R 的端到端实测（必须给真实数字）**：
- 床 PCM 生成：`ffmpeg -y -v error -i <excerpt.mp4> -vn -c:a pcm_f32le -f f32le -ac 6 D:\LPWork\scratch\bed51.f32`（24/32-bit? 注意 eac3 decode 输出用 `pcm_f32le`）。验证 `bedBytes/(4*6*48000)` ≈ 30.27 s。
- `lpjoc-render` 输出 30 s TFL 摘录的 7.1.4 WAV → 与 OpenJOC 同段对照（`product_714_full.wav` 的 492–522 s 区域 或 直接对 excerpt 跑一次 `openjoc render-joc` 得参考 wav 到 D:\LPWork\scratch\ref_tfl_714.wav）。
- 报告：逐声道 RMS dBFS（自研 vs 参考）、相对差、互相关/最佳 lag、串扰隔离度、耗时/实时倍率。

## 4. 汇报要求（每个子线最终回复）
状态；改了/新增的文件绝对路径；env_id；实跑命令与原始输出摘录（编译、单测、probe/render 输出）；已验证的契约点；未验证/假设/阻塞；任何偏离契约之处。