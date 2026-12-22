#pragma once
// MSB-first 位读取器（供 E-AC-3 / EMDF / OAMD / JOC 解析共用）。
// 约定：所有读取越界时把 ok() 置 false 并返回 0，绝不抛异常 / 不越界访问。
#include <cstddef>
#include <cstdint>

namespace lpjoc {

class BitReader {
 public:
  BitReader() = default;
  BitReader(const std::uint8_t* data, std::size_t sizeBytes) { reset(data, sizeBytes); }

  void reset(const std::uint8_t* data, std::size_t sizeBytes);
  // 以「总位数」直接构造（用于 EMDF container 等非字节边界切片）。
  void resetBits(const std::uint8_t* data, std::size_t totalBits);

  bool ok() const { return ok_; }
  std::size_t bitPos() const { return bitPos_; }
  std::size_t totalBits() const { return totalBits_; }
  std::size_t bitsLeft() const { return bitPos_ <= totalBits_ ? totalBits_ - bitPos_ : 0; }

  // 绝对定位；越界则 ok=false。
  bool seek(std::size_t bitOffset);

  // 读 n 位（0 <= n <= 32），MSB-first。
  std::uint32_t readBits(int n);
  // 预读 n 位但不前进（不改变 ok_；越界返回 0）。
  std::uint32_t peekBits(int n) const;
  bool readFlag() { return readBits(1) != 0; }
  // 读 n 位二进制补码有符号数（n >= 1）。
  std::int32_t readSigned(int n);
  void skipBits(std::size_t n);
  // 对齐到下一字节边界（读掉 (8 - bitPos%8)%8 位）。
  void alignToByte();

  // EMDF variable_bits(n)（TS 102 366 H.2.2.2.1 / H.2.1.2.1 伪代码）。
  std::uint32_t readVariableBits(int n);

  const std::uint8_t* data() const { return data_; }
  std::size_t sizeBytes() const { return sizeBytes_; }

 private:
  const std::uint8_t* data_ = nullptr;
  std::size_t sizeBytes_ = 0;
  std::size_t totalBits_ = 0;
  std::size_t bitPos_ = 0;
  bool ok_ = true;
};

}  // namespace lpjoc