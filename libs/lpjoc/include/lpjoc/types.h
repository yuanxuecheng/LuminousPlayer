#pragma once
// lp-joc 内核公共常量与类型（纯 C++20，无 JUCE / 无 ic 依赖）。
#include <cstdint>
#include <string>
#include <vector>

namespace lpjoc {

// QMF（ETSI TS 103 420 §7.4）：64 子带、滤波长度 640。
constexpr int kQmfSubbands = 64;
constexpr int kQmfLength = 640;
// E-AC-3 音频块：每个 block 256 样本 → 4 个 QMF 时隙（256/64）。
constexpr int kSamplesPerBlock = 256;
constexpr int kQmfTimeslotsPerBlock = kSamplesPerBlock / kQmfSubbands;  // 4
// 每帧最多 6 个 block（numblkscod==3）→ 24 个时隙、1536 样本。
constexpr int kMaxBlocksPerFrame = 6;
constexpr int kMaxQmfTimeslotsPerFrame = kMaxBlocksPerFrame * kQmfTimeslotsPerBlock;  // 24

// EMDF payload_id（ETSI TS 103 420 §8.2 表 40）。
constexpr int kEmdfPayloadIdOamd = 11;
constexpr int kEmdfPayloadIdJoc = 14;

// JOC 规模上限（TS 103 420 §6.1 / §6.3.2）。
constexpr int kMaxJocObjects = 16;
constexpr int kMaxJocChannels = 7;
constexpr int kMaxJocBands = 23;
constexpr int kMaxJocDataPoints = 2;

// E-AC-3 5.1 床通道顺序（acmod=7 + lfeon；与 FS 索引一致）：L R C Ls Rs LFE。
// 注意：QMF/JOC 载波顺序按 TS 103 420 表 32 idx0/idx3：L R C Ls Rs（LFE 旁路）。
constexpr int kBedChannels51 = 6;
constexpr int kBedLfeIndex = 5;

}  // namespace lpjoc