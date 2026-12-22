// lp-joc 编排解码器实现（ES + 床 PCM → 7.1.4 planar PCM）。
// 流程对照 TS 103 420 §4.3：① 床解码（外部 ffmpeg）② 床 → QMF 域（§7.2）
// ③ JOC 矩阵重建对象（§6.6.6）④ 对象 QMF → 时域（§7.3）⑤ OAMD 位置解出（§5）
// ⑥ 对象渲染到目标布局。LFE 旁路直通；异常 AU 跳过并计数（上限 64 后继续降级）。
#include "lpjoc/lp_joc_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace lpjoc {

namespace {
// 每 AU 样本数：6 blocks × 256 = 1536；时隙 24（§7.1 / types.h）。
constexpr int kAuSamples = kMaxBlocksPerFrame * kSamplesPerBlock;  // 1536
// QMF 分析+综合固有往返延迟（样本）。目标值 640−63=577；实测以 QMF 往返单测为准。
constexpr int kQmfRoundtripDelay = 577;
// 输出 7.1.4 声道序：FL FR FC LFE Lb Rb Ls Rs TFL TFR TBL TBR。
constexpr int kOutFl = 0, kOutFr = 1, kOutFc = 2, kOutLfe = 3;
constexpr int kOutLb = 4, kOutRb = 5, kOutLs = 6, kOutRs = 7;
constexpr int kOutTfl = 8, kOutTfr = 9, kOutTbl = 10, kOutTbr = 11;
constexpr int kOutCh = 12;
}  // namespace

JocPassthroughPolicy jocPassthroughPolicy(bool /*dynObjectOnlyProgram*/, bool lfePresent) {
  // 5.1 核心是 channel-based downmix（TS 103 420 §8.1），不是可直通的干净床；§4.3 的全部音频都来自
  // JOC 重建对象 essence + LFE 旁路。只有 dyn-only 有实测（16 个样片全 dynOnly=1，成品 FL 泄漏 −1.59 dB
  // 来自直通），带 bed 程序按同一通路处理：JOC 行覆盖 bed 非 LFE 对象，禁止载波直通。
  JocPassthroughPolicy p;
  p.carrierPass = false;
  p.lfePass = lfePresent;
  return p;
}

bool jocRowObjectMapping(const OamdPayload& oamd, int numJocRows, std::vector<int>& rowToObject) {
  rowToObject.clear();
  if (numJocRows <= 0) return false;
  for (int j = 0; j < static_cast<int>(oamd.objects.size()); ++j) {
    const OamdObject& ob = oamd.objects[j];
    if (ob.kind == OamdObjectKind::Bed && ob.speakerLabel == kSpkLfe) continue;  // LFE 旁路
    rowToObject.push_back(j);
  }
  return static_cast<int>(rowToObject.size()) == numJocRows;
}

struct LpJocDecoder::Impl {
  RenderTarget target = makeDefault714();
  ObjectRenderer renderer{target};

  std::vector<AuRecord> records;
  DemuxStats stats;
  const std::vector<const float*>* bed = nullptr;
  int bedChannels = 0;
  int bedFrames = 0;
  int sampleRate = 48000;

  // FFmpeg 5.1 床序：FL FR FC LFE SL SR → JOC 载波 L R C Ls Rs。
  int carrierBedIdx[5] = {0, 1, 2, 4, 5};
  int lfeBedIdx = 3;

  std::vector<QmfAnalysis> ana;
  std::vector<QmfSynthesis> syn;
  JocSideInfoDecoder joc;

  LpJocDiagnostics diag;
  int auIndex = 0;
  int uiObjectIndex = -1;
  bool eof = false;
  // 可选逐对象导出回调（默认空：不复制 essence、不影响解码/渲染数值）。
  ObjectExporterCb objectExporter;

  std::vector<std::vector<float>> outRing;
  int ringFrames = 0;
  // 床/LFE 直通路径延迟线（环形缓冲），对齐对象路径 QMF 固有延迟。
  std::vector<std::vector<float>> bedDelay;
  std::vector<int> bedDelayPos;

  void reset();
  bool processNextAu();
  void appendToRing(const std::vector<float>* objOut, int frames);
  bool skipAu(const char* reason);  // 计跳过 AU；超上限 64 置 eof
};

void LpJocDecoder::Impl::reset() {
  records.clear();
  bed = nullptr;
  bedChannels = bedFrames = sampleRate = 0;
  ana.clear();
  syn.clear();
  joc.reset();
  diag = LpJocDiagnostics{};
  auIndex = 0;
  eof = false;
  outRing.assign(kOutCh, {});
  ringFrames = 0;
  bedDelay.assign(kOutCh, std::vector<float>(kQmfRoundtripDelay, 0.f));
  bedDelayPos.assign(kOutCh, 0);
}

void LpJocDecoder::Impl::appendToRing(const std::vector<float>* objOut, int frames) {
  for (int ch = 0; ch < kOutCh; ++ch) {
    outRing[ch].insert(outRing[ch].end(), objOut[ch].begin(), objOut[ch].begin() + frames);
  }
  ringFrames += frames;
}

bool LpJocDecoder::Impl::skipAu(const char* reason) {
  diag.ausSkipped++;
  diag.lastError = reason;
  if (diag.ausSkipped >= 64) {  // 异常 AU 容忍上限 64
    eof = true;
    diag.lastError = std::string("too many skipped AUs (>=64): ") + reason;
  }
  return true;
}

bool LpJocDecoder::Impl::processNextAu() {
  if (auIndex >= static_cast<int>(records.size())) {
    eof = true;
    return false;
  }
  const AuRecord& rec = records[auIndex++];
  diag.ausParsed++;

  const EmdfPayload* p11 = nullptr;
  const EmdfPayload* p14 = nullptr;
  for (const auto& p : rec.payloads) {
    if (p.id == kEmdfPayloadIdOamd) p11 = &p;
    else if (p.id == kEmdfPayloadIdJoc) p14 = &p;
  }

  OamdPayload oamd;
  if (p11 != nullptr) {
    parseOamdPayload(p11->data.data(), p11->data.size(), oamd);
  }
  if (p14 == nullptr) return skipAu("missing JOC payload");

  JocFrame jframe;
  std::vector<float> M;
  if (!joc.decodeFrame(p14->data.data(), p14->data.size(), kMaxQmfTimeslotsPerFrame, M, &jframe)) {
    return skipAu("joc side info decode failed");
  }
  if (!oamd.ok) return skipAu("oamd decode failed");

  const int nCh = joc.numChannels();
  const int nObj = joc.numObjects();
  if (nCh <= 0 || nObj <= 0 || M.empty()) return skipAu("joc empty matrix");

  diag.numObjects = nObj;
  diag.numCarriers = nCh;
  diag.numOamdObjects = oamd.objectCount;
  diag.profileIndex = jframe.header.dmxConfigIdx;

  // ② 床载波 QMF 分析。
  ana.resize(nCh);
  const int ts = kMaxQmfTimeslotsPerFrame;
  std::vector<std::complex<float>> x(nCh * ts * 64);
  const int auStart = (auIndex - 1) * kAuSamples;
  for (int c = 0; c < nCh; ++c) {
    const int bedIdx = carrierBedIdx[c];
    const float* slice = nullptr;
    const int bedStart = std::max(0, std::min(auStart, std::max(0, bedFrames - kAuSamples)));
    if (bed != nullptr && bedIdx < bedChannels && bedStart < bedFrames) {
      slice = (*bed)[bedIdx] + bedStart;
    }
    if (slice != nullptr) {
      ana[c].process(slice, kAuSamples, &x[c * ts * 64]);
    } else {
      std::fill(x.begin() + c * ts * 64, x.begin() + (c + 1) * ts * 64,
                std::complex<float>(0.f, 0.f));
    }
  }

  // ③ 矩阵重建对象（§6.6.6）。
  std::vector<std::complex<float>> z(nObj * ts * 64);
  reconstructObjects(x.data(), nCh, ts, M.data(), nObj, z.data());

  // ④ 各对象 QMF 综合 → 时域 essence。
  syn.resize(nObj);
  std::vector<std::vector<float>> objPcm(nObj, std::vector<float>(kAuSamples, 0.f));
  for (int o = 0; o < nObj; ++o) {
    syn[o].process(&z[o * ts * 64], ts, objPcm[o].data());
  }

  // 重建域诊断：逐对象（JOC 重建行）时域能量，用于隔离度验收（其余行 ≤ 目标行 −80 dB）。
  if (static_cast<int>(diag.objectEnergy.size()) != nObj) diag.objectEnergy.assign(nObj, 0.0);
  for (int o = 0; o < nObj; ++o) {
    double e = 0.0;
    for (int n = 0; n < kAuSamples; ++n) e += double(objPcm[o][n]) * objPcm[o][n];
    diag.objectEnergy[o] += e;
  }
  diag.objectEnergyFrames += kAuSamples;

  // ⑥ 对象渲染到 7.1.4。
  // JOC 重建行 ↔ OAMD 对象按顺序一一对应（跳过 LFE 床对象；见 jocRowObjectMapping 注释）：
  //   dynOnly=1 样片：objectCount=12 = LFE + 11 动态对象 ↔ JOC rows=11；
  //   dynOnly=0 程序：rows = bed 非 LFE 对象 + ISF + 动态对象（§5.6.4.12 顺序）。
  std::vector<int> rowToObject;
  if (!jocRowObjectMapping(oamd, nObj, rowToObject)) {
    return skipAu("joc rows != non-LFE OAMD objects");
  }
  diag.jocRows = nObj;
  diag.mappedObjects = static_cast<int>(rowToObject.size());
  std::vector<OamdObject> rowMeta;
  rowMeta.reserve(nObj);
  for (int r = 0; r < nObj; ++r) {
    OamdObject m = oamd.objects[rowToObject[r]];
    if (!m.hasPosition) {
      // 床对象无 object_render_info：用表 B.10 的名义方向（扬声器锚定位）→ 球坐标。
      double az = 0.0, el = 0.0;
      if (m.kind == OamdObjectKind::Bed && oamdSpeakerPosition(m.speakerLabel, az, el)) {
        m.hasPosition = true;
        m.positionIsCartesian = false;
        m.azimuthDeg = az;
        m.elevationDeg = el;
      }
    }
    rowMeta.push_back(m);
  }
  std::vector<const float*> objPtr(nObj);
  for (int o = 0; o < nObj; ++o) {
    objPtr[o] = (uiObjectIndex < 0 || o == uiObjectIndex) ? objPcm[o].data() : nullptr;
  }

  // 可选逐对象导出：把每行 essence（单声道，声像增益渲染之前）与元数据回传回调；
  // 仅在挂接回调时拷贝 PCM，默认路径不产生额外拷贝。
  if (objectExporter) {
    std::vector<ObjectExportRow> exportRows(nObj);
    for (int o = 0; o < nObj; ++o) {
      const OamdObject& m = rowMeta[o];
      ObjectExportRow& er = exportRows[o];
      er.row = o;
      er.oamdObjectIndex = rowToObject[o];
      er.kind = m.kind;
      er.speakerLabel = m.speakerLabel;
      er.azimuthDeg = m.azimuthDeg;
      er.elevationDeg = m.elevationDeg;
      er.hasGain = m.hasGain;
      er.gainDb = m.gainDb;
      er.positionIsCartesian = m.positionIsCartesian;
      er.x = m.x;
      er.y = m.y;
      er.z = m.z;
      er.pcm = objPcm[o];
    }
    objectExporter(exportRows, auIndex - 1);
  }
  std::vector<std::vector<float>> objOut(kOutCh, std::vector<float>(kAuSamples, 0.f));
  std::vector<float*> objOutPtr(kOutCh);
  for (int ch = 0; ch < kOutCh; ++ch) objOutPtr[ch] = objOut[ch].data();
  renderer.render(objPtr, kAuSamples, rowMeta, objOutPtr.data());

  // 仅 LFE 直通（核心 LFE 通道旁路 JOC，表 32 NOTE），经延迟线对齐对象路径 QMF 延迟。
  // 5.1 其余载波一律不直通：它们是 channel-based downmix（含对象下混），直通即与 JOC 重建行双重计入。
  // 延迟线为环形缓冲（每声道独立读写下标），避免逐样本搬移 577 深度队列。
  auto routeBed = [&](int outCh, int bedIdx) {
    if (bed == nullptr || bedIdx >= bedChannels) return;
    const float* src = (*bed)[bedIdx];
    const int start = std::max(0, std::min(auStart, std::max(0, bedFrames - kAuSamples)));
    auto& delay = bedDelay[outCh];
    int& pos = bedDelayPos[outCh];
    const int len = kQmfRoundtripDelay;
    for (int n = 0; n < kAuSamples; ++n) {
      const float sample = (start + n < bedFrames) ? src[start + n] : 0.f;
      const float delayed = delay[pos];
      delay[pos] = sample;
      if (++pos >= len) pos = 0;
      objOut[outCh][n] += delayed;
    }
  };
  // 直通策略（TS 103 420 §4.3/§4.4/§8.1，见 jocPassthroughPolicy 注释）：
  //  · 载波（5.1 下混）永不直通成品声道，无论 dyn_only 真假；dynOnly=1 的实测泄漏（FL −1.59 dB）即来自直通。
  //  · LFE 对象（dynOnly=1：b_lfe_present；dynOnly=0：bed 分配中的 RC_LFE）从核心 LFE 通道直通。
  const JocPassthroughPolicy pol =
      jocPassthroughPolicy(oamd.dynObjectOnlyProgram, oamd.lfePresent);
  diag.dynObjectOnlyProgram = oamd.dynObjectOnlyProgram ? 1 : 0;
  diag.passthroughChannels = pol.lfePass ? 1 : 0;
  if (pol.lfePass) {
    routeBed(kOutLfe, lfeBedIdx);
  }

  appendToRing(objOut.data(), kAuSamples);
  diag.ausDecoded++;
  return true;
}

// ------------------------------- 公开接口 -------------------------------

LpJocDecoder::LpJocDecoder() : impl_(std::make_unique<Impl>()) {}
LpJocDecoder::~LpJocDecoder() = default;

void LpJocDecoder::setTarget(const RenderTarget& target) {
  impl_->target = target;
  impl_->renderer = ObjectRenderer(target);
}

void LpJocDecoder::setUiObjectIndex(int idx) { impl_->uiObjectIndex = idx; }

void LpJocDecoder::setObjectExporter(ObjectExporterCb cb) {
  impl_->objectExporter = std::move(cb);
}

bool LpJocDecoder::open(const uint8_t* es, size_t esSize,
                        const std::vector<const float*>& bedPlanar, int bedChannels,
                        int bedFrames, int sampleRate, std::string* error) {
  impl_->reset();
  impl_->bed = &bedPlanar;
  impl_->bedChannels = bedChannels;
  impl_->bedFrames = bedFrames;
  impl_->sampleRate = sampleRate > 0 ? sampleRate : 48000;

  std::string parseErr;
  if (!parseEsStream(es, esSize, impl_->records, &impl_->stats, &parseErr)) {
    impl_->diag.lastError = "es demux failed: " + parseErr;
    if (error != nullptr) *error = impl_->diag.lastError;
    return false;
  }
  impl_->diag.emdfMalformed = static_cast<int>(impl_->stats.emdfMalformed);
  impl_->diag.complexityIndex = -1;
  if (!impl_->records.empty()) {
    const auto& h0 = impl_->records.front().hdr;
    if (h0.hasComplexityIndex) impl_->diag.complexityIndex = h0.complexityIndex;
  }
  return true;
}

int LpJocDecoder::render(float* const* outPlanar, int maxFrames) {
  if (maxFrames <= 0) return 0;
  int produced = 0;
  while (produced < maxFrames) {
    if (impl_->ringFrames == 0) {
      if (impl_->eof) break;
      impl_->processNextAu();
      continue;
    }
    const int take = std::min(maxFrames - produced, impl_->ringFrames);
    for (int ch = 0; ch < kOutCh; ++ch) {
      std::copy(impl_->outRing[ch].begin(), impl_->outRing[ch].begin() + take,
                outPlanar[ch] + produced);
      impl_->outRing[ch].erase(impl_->outRing[ch].begin(),
                               impl_->outRing[ch].begin() + take);
    }
    impl_->ringFrames -= take;
    produced += take;
  }
  return produced;
}

const LpJocDiagnostics& LpJocDecoder::diagnostics() const { return impl_->diag; }

void LpJocDecoder::reset() { impl_->reset(); }

}  // namespace lpjoc
