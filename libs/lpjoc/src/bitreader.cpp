#include "lpjoc/bitreader.h"

namespace lpjoc {

void BitReader::reset(const std::uint8_t* data, std::size_t sizeBytes) {
  data_ = data;
  sizeBytes_ = sizeBytes;
  totalBits_ = sizeBytes * 8u;
  bitPos_ = 0;
  ok_ = (data != nullptr) || (sizeBytes == 0);
}

void BitReader::resetBits(const std::uint8_t* data, std::size_t totalBits) {
  data_ = data;
  totalBits_ = totalBits;
  sizeBytes_ = (totalBits + 7u) / 8u;
  bitPos_ = 0;
  ok_ = (data != nullptr) || (totalBits == 0);
}

bool BitReader::seek(std::size_t bitOffset) {
  if (bitOffset > totalBits_) {
    bitPos_ = totalBits_;
    ok_ = false;
    return false;
  }
  bitPos_ = bitOffset;
  return true;
}

std::uint32_t BitReader::readBits(int n) {
  if (n <= 0) return 0;
  if (n > 32) {
    ok_ = false;
    return 0;
  }
  if (bitPos_ + static_cast<std::size_t>(n) > totalBits_ || data_ == nullptr) {
    bitPos_ = totalBits_;
    ok_ = false;
    return 0;
  }
  std::uint32_t v = 0;
  std::size_t pos = bitPos_;
  for (int i = 0; i < n; ++i) {
    const std::uint8_t byte = data_[pos >> 3];
    const int bit = (byte >> (7 - (pos & 7u))) & 1;
    v = (v << 1) | static_cast<std::uint32_t>(bit);
    ++pos;
  }
  bitPos_ = pos;
  return v;
}

std::uint32_t BitReader::peekBits(int n) const {
  if (n <= 0 || n > 32) return 0;
  if (bitPos_ + static_cast<std::size_t>(n) > totalBits_ || data_ == nullptr) return 0;
  std::uint32_t v = 0;
  std::size_t pos = bitPos_;
  for (int i = 0; i < n; ++i) {
    const std::uint8_t byte = data_[pos >> 3];
    const int bit = (byte >> (7 - (pos & 7u))) & 1;
    v = (v << 1) | static_cast<std::uint32_t>(bit);
    ++pos;
  }
  return v;
}

std::int32_t BitReader::readSigned(int n) {
  if (n <= 0 || n > 32) {
    ok_ = false;
    return 0;
  }
  const std::uint32_t raw = readBits(n);
  if (n == 32) return static_cast<std::int32_t>(raw);
  const std::uint32_t sign = 1u << (n - 1);
  if (raw & sign) {
    return static_cast<std::int32_t>(raw | ~((1u << n) - 1u));
  }
  return static_cast<std::int32_t>(raw);
}

void BitReader::skipBits(std::size_t n) {
  if (bitPos_ + n > totalBits_) {
    bitPos_ = totalBits_;
    ok_ = false;
    return;
  }
  bitPos_ += n;
}

void BitReader::alignToByte() {
  const std::size_t rem = bitPos_ & 7u;
  if (rem != 0) skipBits(8u - rem);
}

std::uint32_t BitReader::readVariableBits(int n) {
  // TS 102 366 H.2.1.2.1：
  //   value = 0; do { value += read(n); read_more = read(1);
  //                   if (read_more) { value <<= n; value += (1<<n); } } while (read_more)
  if (n <= 0 || n > 16) {
    ok_ = false;
    return 0;
  }
  std::uint32_t value = 0;
  int groups = 0;
  for (;;) {
    const std::uint32_t part = readBits(n);
    if (!ok_) return 0;
    value += part;
    const bool more = readFlag();
    if (!ok_) return 0;
    if (!more) break;
    value <<= n;
    value += (1u << n);
    if (++groups > 6) {  // 防御：异常流最多允许 7 组
      ok_ = false;
      return 0;
    }
  }
  return value;
}

}  // namespace lpjoc