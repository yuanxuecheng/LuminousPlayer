// JOC side information 解码实现（ETSI TS 103 420 V1.1.1 §6.2/§6.3/§6.5/§6.6）。
// 见 include/lpjoc/joc_side_info.h。
#include "lpjoc/joc_side_info.h"
#include "lpjoc/bitreader.h"
#include "lpjoc/types.h"

#include <cmath>
#include <utility>

namespace lpjoc {
namespace {

// 表 33：dmx_config_idx → JOC 通道数。
int numChannelsForDmx(int idx) {
  switch (idx) {
    case 0: case 3: return 5;
    case 1: case 2: case 4: return 7;
    default: return 0;  // 5..7 reserved
  }
}

// 表 35：num_bands_idx → num_bands。
int numBandsForIdx(int idx) {
  static const int kBands[8] = {1, 3, 5, 7, 9, 12, 15, 23};
  if (idx >= 0 && idx < 8) return kBands[idx];
  return 1;
}

// 表 36：num_quant_idx → num_quant。
int numQuantForIdx(int idx) { return idx == 0 ? 96 : 192; }

}  // namespace

bool parseJocPayload(const uint8_t* data, size_t size, JocFrame& out) {
  out = JocFrame();
  BitReader br(data, size);

  const uint32_t dmx = br.readBits(3);
  const uint32_t objBits = br.readBits(6);
  const uint32_t ext = br.readBits(3);
  if (!br.ok()) { out.error = "JOC header overrun"; return false; }

  out.header.dmxConfigIdx = static_cast<int>(dmx);
  out.header.numObjects = static_cast<int>(objBits) + 1;
  out.header.extConfigIdx = static_cast<int>(ext);
  out.header.numChannels = numChannelsForDmx(out.header.dmxConfigIdx);
  if (out.header.numChannels <= 0) { out.error = "reserved dmx config"; return false; }

  out.clipGainX = static_cast<int>(br.readBits(3));
  out.clipGainY = static_cast<int>(br.readBits(5));
  out.seqCount = static_cast<int>(br.readBits(10));
  // §6.3.3.2：clipgain = (1 + y/32) · 2^x。
  out.clipGain = (1.0 + out.clipGainY / 32.0) * std::ldexp(1.0, out.clipGainX);

  out.objects.assign(out.header.numObjects, JocObjectConfig());
  const int nch = out.header.numChannels;

  // §6.2.4 joc_object_info
  for (int obj = 0; obj < out.header.numObjects; ++obj) {
    JocObjectConfig& oc = out.objects[obj];
    oc.present = br.readFlag();
    if (!oc.present) continue;
    oc.numBandsIdx = static_cast<int>(br.readBits(3));
    oc.sparse = br.readFlag();
    oc.numQuantIdx = static_cast<int>(br.readBits(1));
    oc.slopeIdx = static_cast<int>(br.readBits(1));
    const uint32_t dpBits = br.readBits(1);
    oc.numDataPoints = static_cast<int>(dpBits) + 1;
    oc.numBands = numBandsForIdx(oc.numBandsIdx);
    oc.numQuant = numQuantForIdx(oc.numQuantIdx);
    if (oc.slopeIdx == 1) {
      oc.offsetTs.resize(oc.numDataPoints);
      for (int dp = 0; dp < oc.numDataPoints; ++dp) {
        oc.offsetTs[dp] = static_cast<int>(br.readBits(5)) + 1;
      }
    }
    if (!br.ok()) break;
  }

  // §6.2.5 joc_data
  for (int obj = 0; obj < out.header.numObjects && br.ok(); ++obj) {
    JocObjectConfig& oc = out.objects[obj];
    if (!oc.present) continue;
    const int pb = oc.numBands;
    int rows = 0;
    if (oc.sparse) {
      oc.channelIdx.resize(oc.numDataPoints * pb);
      oc.vec.resize(oc.numDataPoints * pb);
      const int (*idxTree)[2] = detail::jocHuffTable(detail::JocHuffType::IDX, 0, nch, rows);
      const int (*vecTree)[2] = detail::jocHuffTable(detail::JocHuffType::VEC, oc.numQuantIdx, nch, rows);
      int vecRows = 0;
      detail::jocHuffTable(detail::JocHuffType::VEC, oc.numQuantIdx, nch, vecRows);
      for (int dp = 0; dp < oc.numDataPoints; ++dp) {
        const int base = dp * pb;
        int curCh = static_cast<int>(br.readBits(3)) % nch;
        oc.channelIdx[base + 0] = curCh;
        for (int b = 1; b < pb; ++b) {
          const int diff = detail::huffDecode(idxTree, rows, br);
          curCh = (curCh + diff) % nch;  // §6.6.2 相邻通道索引差分（mod nch）
          oc.channelIdx[base + b] = curCh;
        }
        for (int b = 0; b < pb; ++b) {
          oc.vec[base + b] = detail::huffDecode(vecTree, vecRows, br);
        }
      }
    } else {
      oc.mtx.resize(oc.numDataPoints * nch * pb);
      const int (*mtxTree)[2] = detail::jocHuffTable(detail::JocHuffType::MTX, oc.numQuantIdx, nch, rows);
      for (int dp = 0; dp < oc.numDataPoints; ++dp) {
        for (int ch = 0; ch < nch; ++ch) {
          for (int b = 0; b < pb; ++b) {
            oc.mtx[(dp * nch + ch) * pb + b] = detail::huffDecode(mtxTree, rows, br);
          }
        }
      }
    }
  }

  if (out.header.extConfigIdx > 0) {
    // 表 34：1..7 reserved；V1.1.1 无扩展数据定义，不解析、不越界。
    out.error = "ext_config reserved in V1.1.1";
  }

  out.bitsConsumed = static_cast<int>(br.bitPos());
  out.ok = br.ok() && out.header.extConfigIdx == 0;
  if (!out.ok && out.error.empty()) out.error = "JOC payload parse failed (overrun)";
  return out.ok;
}

JocSideInfoDecoder::JocSideInfoDecoder() = default;

void JocSideInfoDecoder::reset() {
  if (!st.prev.empty()) std::fill(st.prev.begin(), st.prev.end(), 0.0f);
  st.numObjects = 0;
  st.numChannels = 0;
  lastFrame = JocFrame();
}

int JocSideInfoDecoder::numChannels() const { return st.numChannels; }
int JocSideInfoDecoder::numObjects() const { return st.numObjects; }

int JocSideInfoDecoder::numBands(int obj) const {
  if (obj < 0 || obj >= (int)lastFrame.objects.size()) return 0;
  return lastFrame.objects[obj].numBands;
}

bool JocSideInfoDecoder::decodeFrame(const uint8_t* data, size_t size, int numQmfTimeslots,
                                     std::vector<float>& mixMtxInterp, JocFrame* frameOut) {
  JocFrame frame;
  if (!parseJocPayload(data, size, frame)) {
    if (frameOut) *frameOut = frame;
    return false;
  }
  const int nobj = frame.header.numObjects;
  const int nch = frame.header.numChannels;
  const int nts = numQmfTimeslots;
  if (nobj <= 0 || nch <= 0 || nts <= 0) { if (frameOut) *frameOut = frame; return false; }

  if (st.numObjects != nobj || st.numChannels != nch) {
    st.prev.assign(nobj * nch * kQmfSubbands, 0.0f);
    st.numObjects = nobj;
    st.numChannels = nch;
  }

  mixMtxInterp.assign(static_cast<std::size_t>(nobj) * nch * nts * kQmfSubbands, 0.0f);

  for (int obj = 0; obj < nobj; ++obj) {
    const JocObjectConfig& oc = frame.objects[obj];
    if (!oc.present) continue;
    const int pb = oc.numBands;
    const int nquant = oc.numQuant;
    const int qOff = oc.sparse ? (oc.numQuantIdx == 0 ? 50 : 100)
                              : (oc.numQuantIdx == 0 ? 48 : 96);

    // §6.6.2 差分 → mix_mtx_q；§6.6.4 反量化 → dq[dp][ch][pb]。
    std::vector<std::vector<std::vector<float>>> dq(
        oc.numDataPoints,
        std::vector<std::vector<float>>(nch, std::vector<float>(pb, 0.0f)));
    std::vector<std::vector<std::vector<int>>> mtxQ(
        oc.numDataPoints,
        std::vector<std::vector<int>>(nch, std::vector<int>(pb, 0)));

    for (int dp = 0; dp < oc.numDataPoints; ++dp) {
      for (int ch = 0; ch < nch; ++ch) {
        for (int b = 0; b < pb; ++b) {
          int q;
          if (oc.sparse) {
            const int chMod = oc.channelIdx[dp * pb + b];
            if (ch == chMod) {
              if (b == 0) q = (qOff + oc.vec[dp * pb + b]) % nquant;
              else q = (mtxQ[dp][ch][b - 1] + oc.vec[dp * pb + b]) % nquant;
            } else {
              q = qOff;
            }
          } else {
            const int m = oc.mtx[(dp * nch + ch) * pb + b];
            if (b == 0) q = (qOff + m) % nquant;
            else q = (mtxQ[dp][ch][b - 1] + m) % nquant;
          }
          mtxQ[dp][ch][b] = q;
          dq[dp][ch][b] = (q - nquant / 2.0f) * 820.0f /
                          (4096.0f * (1 + oc.numQuantIdx));
        }
      }
    }

    // §6.6.5 时间插值 + prev 状态。
    for (int ch = 0; ch < nch; ++ch) {
      for (int sb = 0; sb < kQmfSubbands; ++sb) {
        const int pbMap = detail::sbToParameterBand(oc.numBands, sb);
        float prev = st.prev[(obj * nch + ch) * kQmfSubbands + sb];
        for (int ts = 0; ts < nts; ++ts) {
          float v = 0.0f;
          if (oc.slopeIdx == 0) {
            if (oc.numDataPoints == 1) {
              const float delta = dq[0][ch][pbMap] - prev;
              v = prev + (ts + 1) * delta / nts;
            } else {
              const int ts2 = nts / 2;
              if (ts < ts2) {
                const float delta = dq[0][ch][pbMap] - prev;
                v = prev + (ts + 1) * delta / ts2;
              } else {
                const float delta = dq[1][ch][pbMap] - dq[0][ch][pbMap];
                v = dq[0][ch][pbMap] + (ts - ts2 + 1) * delta / (nts - ts2);
              }
            }
          } else {
            if (oc.numDataPoints == 1) {
              v = (ts < oc.offsetTs[0]) ? prev : dq[0][ch][pbMap];
            } else {
              if (ts < oc.offsetTs[0]) v = prev;
              else if (ts < oc.offsetTs[1]) v = dq[0][ch][pbMap];
              else v = dq[1][ch][pbMap];
            }
          }
          mixMtxInterp[((obj * nch + ch) * nts + ts) * kQmfSubbands + sb] = v;
        }
        st.prev[(obj * nch + ch) * kQmfSubbands + sb] =
            dq[oc.numDataPoints - 1][ch][pbMap];
      }
    }
  }

  lastFrame = frame;
  if (frameOut) *frameOut = frame;
  return true;
}

}  // namespace lpjoc
