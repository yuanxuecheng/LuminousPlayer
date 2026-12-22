#pragma once
// JOC（joint object coding）side information 解码。
// 规范依据：ETSI TS 103 420 V1.1.1 §6.2（位流语法）/ §6.3（语义）/ §6.5（表 39 带映射）/
//           §6.6.2 差分 / §6.6.3 Huffman / §6.6.4 反量化 / §6.6.5 时间插值。
// 对应 EMDF payload_id = 14（见 lpjoc/types.h kEmdfPayloadIdJoc）。
#include <cstdint>
#include <string>
#include <vector>

namespace lpjoc {

class BitReader;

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
  std::vector<int> mtx;                       // 非 sparse: [dp][ch][pb]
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

 private:
  struct State {
    int numObjects = 0;
    int numChannels = 0;
    std::vector<float> prev;  // [obj][ch][sb]，跨帧保留
  };
  State st;
  JocFrame lastFrame;
};

namespace detail {
// 表 39：QMF 子带 sb(0..63) → 参数带 pb。numBands ∈ {1,3,5,7,9,12,15,23}。
int sbToParameterBand(int numBands, int sb);

// Huffman 树选择（Annex A.1）：Type=MTX/VEC/IDX；mode=joc_num_quant_idx(0/1)；
// channels 仅 IDX 用（5 或 7）。返回表指针与行数（输出参数 rows）。
enum class JocHuffType { MTX, VEC, IDX };
const int (*jocHuffTable(JocHuffType type, int mode, int channels, int& rows))[2];
// 伪代码 4：node=0；do { bit=get_bit; node=table[node][bit]; } while (node>0); return -node-1。
// 越界/流结束返回 0 并通过 BitReader::ok() 报错。
int huffDecode(const int (*table)[2], int rows, BitReader& br);
}  // namespace detail

}  // namespace lpjoc
