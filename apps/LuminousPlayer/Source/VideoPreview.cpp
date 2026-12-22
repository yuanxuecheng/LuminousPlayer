#include "VideoPreview.h"
#include "VideoSyncPolicy.h"

#include "lp/executable_path.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <objbase.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <juce_graphics/juce_graphics.h>
#endif

namespace {

std::string envOrEmpty(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : std::string();
}

#ifdef _WIN32
std::wstring widenUtf8(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return {};
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

std::string narrowUtf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  if (n <= 0) return {};
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

std::wstring envWide(const wchar_t* name) {
  const DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
  if (n == 0) return {};
  std::wstring v(static_cast<size_t>(n), L'\0');
  const DWORD got = GetEnvironmentVariableW(name, v.data(), n);
  if (got == 0 || got >= n) return {};
  v.resize(got);
  return v;
}
#endif

std::filesystem::path fsPathFromUtf8(const std::string& s) {
#ifdef _WIN32
  return std::filesystem::path(widenUtf8(s));
#else
  return std::filesystem::path(s);
#endif
}

std::string fsPathToUtf8(const std::filesystem::path& p) {
#ifdef _WIN32
  return narrowUtf8(p.wstring());
#else
  return p.string();
#endif
}

// 本地缓存目录：%LOCALAPPDATA%\LuminousPlayer\VideoCache（macOS/Linux 走 ~/.cache 或 /tmp）。
std::filesystem::path videoCacheDir() {
  std::filesystem::path dir;
#ifdef _WIN32
  std::wstring base = envWide(L"LOCALAPPDATA");
  if (base.empty()) base = envWide(L"TEMP");
  if (base.empty()) base = L".";
  dir = std::filesystem::path(base) / L"LuminousPlayer" / L"VideoCache";
#else
  const char* xdg = std::getenv("XDG_CACHE_HOME");
#if defined(__APPLE__)
  // macOS 使用标准用户缓存目录：~/Library/Caches/LuminousPlayer/VideoCache
  if (const char* home = std::getenv("HOME"); home && *home) {
    dir = std::filesystem::path(home) / "Library" / "Caches" / "LuminousPlayer" / "VideoCache";
  } else {
    dir = std::filesystem::temp_directory_path() / "LuminousPlayer" / "VideoCache";
  }
  (void)xdg;
#else
  if (xdg && *xdg) {
    dir = std::filesystem::path(xdg) / "LuminousPlayer" / "VideoCache";
  } else if (const char* home = std::getenv("HOME"); home && *home) {
    dir = std::filesystem::path(home) / ".cache" / "LuminousPlayer" / "VideoCache";
  } else {
    dir = std::filesystem::temp_directory_path() / "LuminousPlayer" / "VideoCache";
  }
#endif
#endif
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

// 缓存键：源文件绝对路径 + 大小 + 修改时间 + 分辨率/帧率 + 格式版本。
// v5：MJPEG 帧序列（.mjpg）+ 偏移索引（.idx），画质从 320×180 raw 提升到 960×540（q=3）。
std::filesystem::path cacheFilePath(const std::string& utf8Path, int width, int height, int fps) {
  const auto src = fsPathFromUtf8(utf8Path);
  std::error_code ec;
  const auto sz = std::filesystem::file_size(src, ec);
  const std::uintmax_t fileSize = ec ? 0 : sz;
  ec.clear();
  const auto mt = std::filesystem::last_write_time(src, ec);
  const long long mtTicks = ec ? 0 : static_cast<long long>(mt.time_since_epoch().count());
  const std::string key = "lpvc5|" + utf8Path + "|" + std::to_string(fileSize) + "|" +
                          std::to_string(mtTicks) + "|" + std::to_string(width) + "x" +
                          std::to_string(height) + "@" + std::to_string(fps);
  const size_t h = std::hash<std::string>{}(key);
  char name[128];
  std::snprintf(name, sizeof name, "video_%016llx_%dx%d_%dfps_q3.mjpg", static_cast<unsigned long long>(h), width,
                height, fps);
  return videoCacheDir() / fsPathFromUtf8(name);
}

// 每帧在 .idx 里的索引项：JPEG 字节在 .mjpg 中的偏移 + 长度（16 字节定长，便于并发按帧号 seek 读取）。
struct CacheIdxEntry {
  std::uint64_t offset = 0;
  std::uint32_t size = 0;
  std::uint32_t reserved = 0;
};
static_assert(sizeof(CacheIdxEntry) == 16, "CacheIdxEntry must be 16 bytes");

std::filesystem::path idxPathFor(const std::filesystem::path& cachePath) {
  auto p = cachePath;
  p += fsPathFromUtf8(".idx");
  return p;
}

int cacheFramesOnIdx(const std::filesystem::path& idxPath) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(idxPath, ec) || ec) return 0;
  const auto sz = std::filesystem::file_size(idxPath, ec);
  if (ec) return 0;
  const auto frames = sz / sizeof(CacheIdxEntry);
  if (frames > static_cast<std::uintmax_t>(std::numeric_limits<int>::max() - 1)) return 0;
  return static_cast<int>(frames);
}

bool readIdxEntry(std::FILE* idxFile, int index, CacheIdxEntry& out) {
  if (!idxFile || index < 0) return false;
  const std::int64_t offset = static_cast<std::int64_t>(index) * static_cast<std::int64_t>(sizeof(CacheIdxEntry));
#ifdef _WIN32
  if (_fseeki64(idxFile, offset, SEEK_SET) != 0) return false;
#else
  if (fseeko(idxFile, static_cast<off_t>(offset), SEEK_SET) != 0) return false;
#endif
  return std::fread(&out, 1, sizeof(CacheIdxEntry), idxFile) == sizeof(CacheIdxEntry);
}

int cacheFramesOnDisk(const std::filesystem::path& cachePath) {
  const auto idxPath = idxPathFor(cachePath);
  std::error_code ec;
  if (!std::filesystem::is_regular_file(cachePath, ec) || ec) return 0;
  return cacheFramesOnIdx(idxPath);
}

std::filesystem::path doneMarkerPath(const std::filesystem::path& cachePath) {
  auto p = cachePath;
  p += fsPathFromUtf8(".done");
  return p;
}

// .done 标记：仅当整片缓存写完、ffmpeg 正常退出后写入（先写 .tmp 再原子改名）。
// 没有 .done 的 .mjpg 是“正在构建/上次崩溃残留”的半成品，下次打开会重新截断生成。
bool writeDoneMarker(const std::filesystem::path& cachePath, int frames) {
  if (frames <= 0) return false;
  auto tmp = doneMarkerPath(cachePath);
  tmp += fsPathFromUtf8(".tmp");
  std::error_code ec;
  std::filesystem::remove(tmp, ec);
  {
#ifdef _WIN32
    std::FILE* f = _wfopen(tmp.c_str(), L"wb");
#else
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
#endif
    if (!f) return false;
    std::fprintf(f, "frames=%d\n", frames);
    const bool ok = (std::ferror(f) == 0);
    std::fclose(f);
    if (!ok) {
      std::filesystem::remove(tmp, ec);
      return false;
    }
  }
  auto done = doneMarkerPath(cachePath);
  std::filesystem::remove(done, ec);
  std::filesystem::rename(tmp, done, ec);
  if (ec) {
    std::filesystem::remove(tmp, ec);
    return false;
  }
  return true;
}

// 返回 .done 标记声明且与 .idx 索引帧数一致的帧数；无标记/不一致返回 0。
int readDoneMarker(const std::filesystem::path& cachePath) {
  const auto done = doneMarkerPath(cachePath);
  std::error_code ec;
  if (!std::filesystem::is_regular_file(done, ec) || ec) return 0;
#ifdef _WIN32
  std::FILE* f = _wfopen(done.c_str(), L"rb");
#else
  std::FILE* f = std::fopen(done.c_str(), "rb");
#endif
  if (!f) return 0;
  char buf[64] = {};
  const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
  std::fclose(f);
  if (n == 0) return 0;
  int frames = 0;
  if (std::sscanf(buf, "frames=%d", &frames) != 1 || frames <= 0) return 0;
  const int idxFrames = cacheFramesOnDisk(cachePath);
  return idxFrames == frames ? frames : 0;
}

#ifdef _WIN32
// 以读写共享方式打开正在增长中的缓存文件：后台 builder 继续追加写，播放线程可同时读。
std::FILE* openCacheForReadShared(const std::filesystem::path& p) {
  HANDLE h = CreateFileW(p.c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return nullptr;
  const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_RDONLY | _O_BINARY);
  if (fd < 0) {
    CloseHandle(h);
    return nullptr;
  }
  std::FILE* f = _fdopen(fd, "rb");
  if (!f) _close(fd);
  return f;
}
#endif

std::string cacheFilter(int width, int height, int fps) {
  return "fps=" + std::to_string(fps) + ",scale=" + std::to_string(width) + ":" + std::to_string(height) +
         ":force_original_aspect_ratio=decrease:flags=lanczos,pad=" + std::to_string(width) + ":" +
         std::to_string(height) + ":(ow-iw)/2:(oh-ih)/2:color=0x0B0908";
}

// 删除旧版 320×180 raw 缓存（video_*.rgb 及其 .done/.tmp），避免残留几百 MB 占用 C 盘。
void cleanupLegacyRawCache() {
  std::error_code ec;
  const auto dir = videoCacheDir();
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    if (!entry.is_regular_file(ec)) continue;
    const std::string name = fsPathToUtf8(entry.path().filename());
    if (name.rfind("video_", 0) != 0) continue;
    const bool legacyRaw = name.size() > 4 && name.compare(name.size() - 4, 4, ".rgb") == 0;
    const bool legacyDone = name.size() > 9 && name.compare(name.size() - 9, 9, ".rgb.done") == 0;
    const bool legacyDoneTmp = name.size() > 13 && name.compare(name.size() - 13, 13, ".rgb.done.tmp") == 0;
    if (legacyRaw || legacyDone || legacyDoneTmp) std::filesystem::remove(entry.path(), ec);
  }
}

// 把 ffmpeg `-f mjpeg` 的连续字节流切成独立 JPEG 帧（校验 SOI/SOS/EOI 边界，
// 不依赖定长帧字节数，也不受管道分块边界影响）。
class JpegStreamParser {
 public:
  void append(const std::uint8_t* data, size_t n) {
    if (data && n > 0) pending_.insert(pending_.end(), data, data + n);
  }

  bool next(std::vector<std::uint8_t>& out) {
    if (parsePos_ > (1u << 20)) {
      pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(parsePos_));
      parsePos_ = 0;
    }
    const size_t n = pending_.size();
    size_t p = parsePos_;
    while (p + 1 < n && !(pending_[p] == 0xFF && pending_[p + 1] == 0xD8)) ++p;
    if (p + 1 >= n) {
      parsePos_ = n > 0 ? n - 1 : 0;
      return false;
    }
    size_t q = p + 2;
    bool haveEoi = false;
    size_t eoiEnd = 0;
    while (q < n) {
      if (pending_[q] != 0xFF) { ++q; continue; }
      size_t m = q + 1;
      while (m < n && pending_[m] == 0xFF) ++m;
      if (m >= n) { parsePos_ = p; return false; }
      const std::uint8_t code = pending_[m];
      if (code == 0xD9) { eoiEnd = m + 1; haveEoi = true; break; }
      if (code == 0xD8 || code == 0x01 || (code >= 0xD0 && code <= 0xD7)) { q = m + 1; continue; }
      if (m + 2 >= n) { parsePos_ = p; return false; }
      const size_t segLen = (static_cast<size_t>(pending_[m + 1]) << 8) | static_cast<size_t>(pending_[m + 2]);
      if (segLen < 2 || m + 1 + segLen > n) { parsePos_ = p; return false; }
      if (code == 0xDA) {
        // SOS 之后是熵编码数据：FF 00 为字节填充，FF D0..D7 为重启标记，FF D9 为帧结束。
        size_t e = m + 1 + segLen;
        bool found = false;
        while (e + 1 < n) {
          if (pending_[e] != 0xFF) { ++e; continue; }
          const std::uint8_t c2 = pending_[e + 1];
          if (c2 == 0x00 || (c2 >= 0xD0 && c2 <= 0xD7)) { e += 2; continue; }
          if (c2 == 0xFF) { ++e; continue; }
          if (c2 == 0xD9) { eoiEnd = e + 2; found = true; break; }
          // 其它标记（如渐进式 JPEG 的下一段 SOS）：跳出交给外层标记解析
          break;
        }
        if (!found) { parsePos_ = p; return false; }
        haveEoi = true;
        break;
      }
      q = m + 1 + segLen;
    }
    if (!haveEoi) { parsePos_ = p; return false; }
    out.assign(pending_.begin() + static_cast<std::ptrdiff_t>(p),
               pending_.begin() + static_cast<std::ptrdiff_t>(eoiEnd));
    parsePos_ = eoiEnd;
    return true;
  }

 private:
  std::vector<std::uint8_t> pending_;
  size_t parsePos_ = 0;
};

// ---------------------------------------------------------------- JPEG 帧解码器
// 缓存帧以 MJPEG（每帧独立 JPEG）落盘，播放期在 lp-video 线程逐帧解成 RGB24 发布到共享 mailbox。
// Windows 用系统 WIC（带 SIMD 优化的 JPEG 解码）；其它平台用 JUCE 自带 libjpeg。
#ifdef _WIN32
template <typename T>
class ComRef {
 public:
  ComRef() = default;
  ~ComRef() { reset(); }
  ComRef(const ComRef&) = delete;
  ComRef& operator=(const ComRef&) = delete;
  T* get() const { return p_; }
  T* operator->() const { return p_; }
  T** put() {
    reset();
    return &p_;
  }
  void reset(T* q = nullptr) {
    if (p_) p_->Release();
    p_ = q;
  }

 private:
  T* p_ = nullptr;
};

class JpegFrameDecoder {
 public:
  bool init() {
    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hrCo)) comInit_ = true;
    else if (hrCo != RPC_E_CHANGED_MODE) return false;
    const HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(factory_.put()));
    return SUCCEEDED(hr) && factory_.get() != nullptr;
  }

  bool decode(const std::uint8_t* jpeg, size_t size, int wantW, int wantH, std::vector<std::uint8_t>& rgb) {
    if (!factory_.get() || !jpeg || size == 0) return false;
    ComRef<IStream> stream;
    stream.reset(SHCreateMemStream(jpeg, static_cast<UINT>(size)));
    if (!stream.get()) return false;
    ComRef<IWICBitmapDecoder> decoder;
    if (FAILED(factory_->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                 decoder.put())))
      return false;
    ComRef<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.put()))) return false;
    UINT srcW = 0, srcH = 0;
    if (FAILED(frame->GetSize(&srcW, &srcH))) return false;
    if (static_cast<int>(srcW) != wantW || static_cast<int>(srcH) != wantH) return false;
    ComRef<IWICFormatConverter> conv;
    if (FAILED(factory_->CreateFormatConverter(conv.put()))) return false;
    if (FAILED(conv->Initialize(frame.get(), GUID_WICPixelFormat24bppRGB, WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom)))
      return false;
    const UINT stride = static_cast<UINT>(wantW) * 3u;
    const UINT bytes = stride * static_cast<UINT>(wantH);
    rgb.resize(bytes);
    return SUCCEEDED(conv->CopyPixels(nullptr, stride, bytes, rgb.data()));
  }

  ~JpegFrameDecoder() {
    factory_.reset();
    if (comInit_) CoUninitialize();
  }

 private:
  ComRef<IWICImagingFactory> factory_;
  bool comInit_ = false;
};
#else
class JpegFrameDecoder {
 public:
  bool init() { return true; }
  bool decode(const std::uint8_t* jpeg, size_t size, int wantW, int wantH, std::vector<std::uint8_t>& rgb) {
    juce::MemoryInputStream in(jpeg, size, false);
    const juce::Image img = juce::ImageFileFormat::loadFrom(in);
    if (!img.isValid() || img.getWidth() != wantW || img.getHeight() != wantH) return false;
    const juce::Image::BitmapData bd(img, juce::Image::BitmapData::readOnly);
    rgb.resize(static_cast<size_t>(wantW) * static_cast<size_t>(wantH) * 3u);
    for (int y = 0; y < wantH; ++y) {
      const auto* src = reinterpret_cast<const juce::PixelARGB*>(bd.getLinePointer(y));
      auto* dst = rgb.data() + static_cast<size_t>(y) * static_cast<size_t>(wantW) * 3u;
      for (int x = 0; x < wantW; ++x) {
        const juce::PixelARGB px = src[x];
        dst[x * 3 + 0] = px.getRed();
        dst[x * 3 + 1] = px.getGreen();
        dst[x * 3 + 2] = px.getBlue();
      }
    }
    return true;
  }
};
#endif

std::string formatSec(double sec) {
  if (!(sec > 0.0)) sec = 0.0;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.3f", sec);
  return buf;
}

std::int64_t steadyNowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// 隐藏诊断：设 LP_VIDEO_DEBUG=1 时把预览线程关键事件追加到临时目录 lp_video_debug.log（默认不写任何文件）。
void vdbg(const char* fmt, ...) {
  static std::mutex m;
  static std::FILE* f = nullptr;
  static bool init = false;
  std::lock_guard<std::mutex> g(m);
  if (!init) {
    init = true;
    if (std::getenv("LP_VIDEO_DEBUG")) {
#ifdef _WIN32
      std::string p = envOrEmpty("TEMP");
      if (p.empty()) p = ".";
      f = std::fopen((p + "\\lp_video_debug.log").c_str(), "a");
#else
      std::string p = envOrEmpty("TMPDIR");
      if (p.empty()) p = "/tmp";
      f = std::fopen((p + "/lp_video_debug.log").c_str(), "a");
#endif
    }
  }
  if (!f) return;
  va_list ap;
  va_start(ap, fmt);
  std::vfprintf(f, fmt, ap);
  va_end(ap);
  std::fputc('\n', f);
  std::fflush(f);
}

// 前墙与左栏缩略图共用的宽高（16:9）。ffmpeg 用 pad 把非 16:9 片源补黑边成固定尺寸，帧字节数恒定。
int gDefaultW = 480;
int gDefaultH = 270;
constexpr double kAheadToleranceSec = 0.12;
constexpr double kCatchupToleranceSec = 0.25;

}  // namespace

void VideoFrameMailbox::clear() {
  std::lock_guard<std::mutex> g(mutex);
  rgb.clear();
  argb.clear();
  width = 0;
  height = 0;
  ptsSec = 0.0;
  ++seq;
}

void VideoFrameMailbox::publish(int w, int h, const std::uint8_t* data, double pts) {
  if (!data || w <= 0 || h <= 0) return;
  const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
  const size_t bytes = pixels * 3u;
  std::lock_guard<std::mutex> g(mutex);
  if (rgb.size() != bytes) rgb.resize(bytes);
  std::memcpy(rgb.data(), data, bytes);
  // 解码线程预转换一份 BGRA 8888（字节序 B,G,R,A = PixelARGB），UI 线程绘制时只需整行拷贝。
  if (argb.size() != pixels * 4u) argb.resize(pixels * 4u);
  std::uint32_t* dst = reinterpret_cast<std::uint32_t*>(argb.data());
  const std::uint8_t* src = data;
  for (size_t i = 0; i < pixels; ++i) {
    const std::uint32_t r = src[0], gg = src[1], b = src[2];
    dst[i] = 0xFF000000u | (r << 16) | (gg << 8) | b;
    src += 3;
  }
  width = w;
  height = h;
  ptsSec = pts;
  ++seq;
}

bool VideoFrameMailbox::copyIfNew(std::uint64_t& seenSeq, int& w, int& h, std::vector<std::uint8_t>& out,
                                  double* pts) const {
  std::lock_guard<std::mutex> g(mutex);
  if (seq == seenSeq) return false;
  seenSeq = seq;
  w = width;
  h = height;
  out = rgb;
  if (pts) *pts = ptsSec;
  return true;
}

bool VideoFrameMailbox::copyARGBIfNew(std::uint64_t& seenSeq, int& w, int& h,
                                      std::vector<std::uint8_t>& out, double* pts) const {
  std::lock_guard<std::mutex> g(mutex);
  if (seq == seenSeq) return false;
  seenSeq = seq;
  w = width;
  h = height;
  out = argb;
  if (pts) *pts = ptsSec;
  return true;
}

struct VideoPreview::Impl {
  int width = 480;
  int height = 270;
  int fps = 24;
  size_t frameBytes = 0;
  std::string path;
  std::shared_ptr<VideoFrameMailbox> mailbox = std::make_shared<VideoFrameMailbox>();

  std::thread worker;
  std::atomic<bool> stop{false};
  std::atomic<bool> running{false};
  // 重启协议（M20 修复）：
  //   restartPending = 有排队/未领取的重启请求；respawning = 解码线程正在 close+spawn（可能耗时数秒）。
  //   UI 线程只要看到二者之一为真就只更新目标位置、不再判落后，避免「重启进行中又被判落后」连续排请求。
  std::atomic<bool> restartPending{false};
  std::atomic<bool> respawning{false};
  std::atomic<double> restartStartSec{0.0};

  // 音频主时钟（UI 线程写，解码线程读）
  std::atomic<double> audioPosSec{0.0};
  std::atomic<bool> audioPlaying{false};
  std::atomic<double> lastUiPosSec{-1.0};
  double lastUiWallMs = -1.0; // 仅 UI 线程读写：用于区分真实 Seek 与 UI 卡顿

  // 预抽取缓存播放（首选路径）：播放期由 lp-video 线程按音频位置读取 .idx 索引里的 MJPEG 帧，
  // 用 WIC 解成 RGB24 后发布到 mailbox（无 ffmpeg 子进程，UI 线程零文件 IO / 零解码）。
  // cacheComplete=false 表示缓存仍在后台补齐，按 .idx 已落盘帧数推进；
  // 播放位置暂时超过已落盘帧时只等待，不把旧帧当新帧发布（避免声画错位）。
  bool cacheMode = false;
  bool cacheComplete = false;
  std::filesystem::path cachePathOnDisk;
  std::FILE* cacheFile = nullptr;     // 仅 lp-video 解码线程使用（start 打开、stop 关闭）
  std::FILE* cacheIdxFile = nullptr;  // 同上
  int cacheFrames = 0;                // 仅 UI 线程读写
  std::atomic<int> cacheTargetIndex{-1}; // UI 写目标帧号，lp-video 线程读
  double cacheLastCompleteCheckMs = 0.0;
  std::int64_t cacheWaitCount = 0;
  std::int64_t cacheLastWaitLogMs = 0;

  void closeCache() {
    if (cacheFile) {
      std::fclose(cacheFile);
      cacheFile = nullptr;
    }
    if (cacheIdxFile) {
      std::fclose(cacheIdxFile);
      cacheIdxFile = nullptr;
    }
    cacheFrames = 0;
    cacheTargetIndex.store(-1, std::memory_order_release);
    cacheComplete = false;
    cacheWaitCount = 0;
    cacheLastWaitLogMs = 0;
    cacheLastCompleteCheckMs = 0.0;
    cachePathOnDisk.clear();
  }

  // 缓存帧解码线程：按 UI 给出的目标帧号读取索引 + JPEG 字节，WIC 解码为 RGB24 发布。
  // 解码期间若目标帧已被更新的目标取代（正常 24 fps 推进或 Seek），直接丢弃旧帧解最新帧，保证声画对齐。
  void runCache() {
#ifdef _WIN32
    using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
    static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-video");
    if (std::getenv("LP_THREAD_LOG")) {
      if (const char* tmp = std::getenv("TEMP")) {
        std::string p = std::string(tmp) + "\\lp_thread_ids.log";
        if (FILE* f = std::fopen(p.c_str(), "a")) {
          std::fprintf(f, "lp-video %lu\n", static_cast<unsigned long>(GetCurrentThreadId()));
          std::fclose(f);
        }
      }
    }
    // 视频缓存读帧/JPEG 解码需紧跟 24 fps 音频时钟；优先级过低了会在满载机器上积压，
    // 表现为前墙画面/独立窗更新卡顿。仍低于实时解码（HIGHEST），不会抢音频。
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    JpegFrameDecoder decoder;
    if (!decoder.init()) {
      vdbg("cache decode init failed");
      return;
    }
    std::vector<std::uint8_t> jpeg;
    std::vector<std::uint8_t> rgb;
    int lastDecoded = -1;
    while (!stop.load(std::memory_order_acquire)) {
      const int target = cacheTargetIndex.load(std::memory_order_acquire);
      if (target < 0 || target == lastDecoded) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      CacheIdxEntry entry{};
      if (!readIdxEntry(cacheIdxFile, target, entry) || entry.size == 0 || entry.size > 16u * 1024u * 1024u) {
        if (cacheIdxFile) std::clearerr(cacheIdxFile);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      jpeg.resize(entry.size);
      bool readOk = false;
#ifdef _WIN32
      if (_fseeki64(cacheFile, static_cast<std::int64_t>(entry.offset), SEEK_SET) == 0)
#else
      if (fseeko(cacheFile, static_cast<off_t>(entry.offset), SEEK_SET) == 0)
#endif
      {
        readOk = std::fread(jpeg.data(), 1, entry.size, cacheFile) == entry.size;
      }
      if (!readOk) {
        if (cacheFile) std::clearerr(cacheFile);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        continue;
      }
      if (!decoder.decode(jpeg.data(), jpeg.size(), width, height, rgb)) {
        vdbg("cache decode fail idx=%d size=%u", target, entry.size);
        lastDecoded = target;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        continue;
      }
      lastDecoded = target;
      const int newest = cacheTargetIndex.load(std::memory_order_acquire);
      if (newest >= 0 && newest != target) continue; // 解码期间目标已前进：本帧已过期，直接解最新
      const double framePts = static_cast<double>(target) / static_cast<double>(fps);
      mailbox->publish(width, height, rgb.data(), framePts);
      framesRead.store(static_cast<std::int64_t>(target) + 1, std::memory_order_relaxed);
      const auto shown = framesShown.fetch_add(1, std::memory_order_relaxed) + 1;
      if (shown <= 2 || (shown % 24) == 1)
        vdbg("cache show idx=%d framePts=%.3f pos=%.3f shown=%lld t=%lld", target, framePts,
             audioPosSec.load(std::memory_order_relaxed), (long long)shown, (long long)steadyNowMs());
    }
  }

  // 流状态（解码线程写，UI 线程读以判断是否落后）
  std::atomic<double> streamBaseSec{0.0};
  std::atomic<std::int64_t> framesRead{0};
  std::atomic<std::int64_t> framesShown{0};
  std::atomic<std::int64_t> syncDropped{0};
  std::atomic<std::int64_t> restarts{0};
  std::atomic<bool> streamEnded{false};
  std::atomic<std::int64_t> streamResetWallMs{0};
  std::atomic<std::int64_t> frameProgressWallMs{0}; // worker 每读到帧就刷新；UI 卡顿恢复时也重置看门狗

#ifdef _WIN32
  HANDLE hRead = nullptr;
  HANDLE hChild = nullptr;
#else
  int pipeFd = -1;
  pid_t childPid = -1;
#endif

  void closeProcess() {
#ifdef _WIN32
    if (hChild) {
      TerminateProcess(hChild, 0);
      WaitForSingleObject(hChild, 500);
      CloseHandle(hChild);
      hChild = nullptr;
    }
    if (hRead) {
      CloseHandle(hRead);
      hRead = nullptr;
    }
#else
    if (childPid > 0) {
      kill(childPid, SIGTERM);
      int st = 0;
      waitpid(childPid, &st, 0);
      childPid = -1;
    }
    if (pipeFd >= 0) {
      close(pipeFd);
      pipeFd = -1;
    }
#endif
  }

  // 统一的滤镜链：源帧率归一化 + 等比缩放到 width×height 内 + 居中补黑边到固定 16:9 帧。
  std::string videoFilter() const {
    return "fps=" + std::to_string(fps) + ",scale=" + std::to_string(width) + ":" + std::to_string(height) +
           ":force_original_aspect_ratio=decrease:flags=fast_bilinear,pad=" + std::to_string(width) + ":" +
           std::to_string(height) + ":(ow-iw)/2:(oh-ih)/2:color=0x0B0908";
  }

  bool spawnProcess(double startSec) {
#ifdef _WIN32
    std::string exe = envOrEmpty("LP_FFMPEG");
    if (exe.empty()) exe = lp::findAdjacentExecutable("ffmpeg.exe");
    if (exe.empty()) exe = "ffmpeg";
    std::wstring wcmd = L"\"" + widenUtf8(exe) + L"\" -v error -nostdin -ss " + widenUtf8(formatSec(startSec)) +
                        L" -i \"" + widenUtf8(path) + L"\" -map 0:v:0 -an -sn -vf \"" + widenUtf8(videoFilter()) +
                        L"\" -f rawvideo -pix_fmt rgb24 pipe:1";
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 20)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    // LP_VIDEO_DEBUG=1 时把 stderr 追加到临时目录便于排查；默认丢弃。
    HANDLE errFile = INVALID_HANDLE_VALUE;
    si.hStdError = nul;
    if (std::getenv("LP_VIDEO_DEBUG")) {
      wchar_t tmp[MAX_PATH] = {};
      const DWORD n = GetEnvironmentVariableW(L"TEMP", tmp, MAX_PATH);
      std::wstring p = (n > 0 ? std::wstring(tmp, n) : std::wstring(L".")) + L"\\lp_preview_stderr.log";
      errFile = CreateFileW(p.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
      if (errFile != INVALID_HANDLE_VALUE) si.hStdError = errFile;
    }
    si.hStdInput = nul;
    PROCESS_INFORMATION pi{};
    std::wstring cmdCopy = wcmd;
    const BOOL ok = CreateProcessW(nullptr, cmdCopy.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si, &pi);
    CloseHandle(wr);
    if (errFile != INVALID_HANDLE_VALUE) CloseHandle(errFile);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
      CloseHandle(rd);
      return false;
    }
    // 实时解码仅作为缓存不可用时的回退路径：以 BELOW_NORMAL 运行，绝不压过
    // 主界面/截图工具/GL 线程；播放期正常情况下根本不会启动 ffmpeg（走预抽取缓存）。
    SetPriorityClass(pi.hProcess, BELOW_NORMAL_PRIORITY_CLASS);
    CloseHandle(pi.hThread);
    hRead = rd;
    hChild = pi.hProcess;
    return true;
#else
    std::string exe = envOrEmpty("LP_FFMPEG");
    if (exe.empty()) exe = lp::findAdjacentExecutable("ffmpeg");
    if (exe.empty()) exe = "ffmpeg";
    int fds[2];
    if (pipe(fds) != 0) return false;
    pid_t pid = fork();
    if (pid < 0) {
      close(fds[0]);
      close(fds[1]);
      return false;
    }
    if (pid == 0) {
      dup2(fds[1], STDOUT_FILENO);
      close(fds[0]);
      close(fds[1]);
      int devnull = open("/dev/null", O_RDONLY);
      if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        if (devnull > 2) close(devnull);
      }
      const std::string start = formatSec(startSec);
      const std::string vf = videoFilter();
      execlp(exe.c_str(), exe.c_str(), "-v", "error", "-nostdin", "-ss", start.c_str(), "-i", path.c_str(), "-map",
             "0:v:0", "-an", "-sn", "-vf", vf.c_str(), "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1",
             static_cast<char*>(nullptr));
      _exit(127);
    }
    close(fds[1]);
    pipeFd = fds[0];
    childPid = pid;
    return true;
#endif
  }

  // 可中断读取：以 3~20 ms 粒度轮询管道，收到 stop / restartPending 立即返回 false。
  // （旧实现阻塞在 ReadFile，ffmpeg 正卡在启动/seek 时无法响应重启请求，会把旧请求拖 2~6 s，
  //   期间缩略图与前墙纹理一直停在上一个画面。）
  // 返回 false 有两种含义：被 stop/restart 取消，或管道 EOF/出错；调用方据标志位区分。
  bool readExact(std::uint8_t* dst, size_t want) {
    size_t got = 0;
#ifdef _WIN32
    const std::int64_t waitStart = steadyNowMs();
    bool waitLogged = false;
    while (got < want) {
      if (stop.load(std::memory_order_acquire) || restartPending.load(std::memory_order_acquire)) return false;
      DWORD avail = 0;
      if (!PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr)) return false;
      if (avail == 0) {
        if (!waitLogged && steadyNowMs() - waitStart > 1500) {
          waitLogged = true;
          vdbg("readWait got=%zu/%zu pos=%.3f t=%lld", got, want, audioPosSec.load(), (long long)steadyNowMs());
        }
        Sleep(3);
        continue;
      }
      const DWORD chunk = static_cast<DWORD>(std::min<size_t>(want - got, static_cast<size_t>(avail)));
      DWORD n = 0;
      if (!ReadFile(hRead, dst + got, chunk, &n, nullptr) || n == 0) return false;
      got += static_cast<size_t>(n);
    }
#else
    while (got < want) {
      if (stop.load(std::memory_order_acquire) || restartPending.load(std::memory_order_acquire)) return false;
      pollfd p{};
      p.fd = pipeFd;
      p.events = POLLIN;
      const int pr = ::poll(&p, 1, 20);
      if (pr < 0) {
        if (errno == EINTR) continue;
        return false;
      }
      if (pr == 0) continue;
      const ssize_t n = read(pipeFd, dst + got, want - got);
      if (n > 0) {
        got += static_cast<size_t>(n);
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        break;
      }
    }
#endif
    return got == want;
  }

  void startStreamLocked(double base, bool& haveProcess, std::int64_t& index, std::vector<std::uint8_t>& buf) {
    (void)buf;
    if (haveProcess) {
      restarts.fetch_add(1, std::memory_order_relaxed);
      const std::int64_t tc = steadyNowMs();
      closeProcess();
      haveProcess = false;
      vdbg("closedOld cost=%lldms t=%lld", (long long)(steadyNowMs() - tc), (long long)steadyNowMs());
    }
    base = std::max(0.0, base);
    index = 0;
    streamBaseSec.store(base, std::memory_order_relaxed);
    framesRead.store(0, std::memory_order_relaxed);
    streamEnded.store(false, std::memory_order_relaxed);
    if (spawnProcess(base)) {
      haveProcess = true;
      const std::int64_t tNow = steadyNowMs();
      streamResetWallMs.store(tNow, std::memory_order_relaxed); // 宽限期从 ffmpeg 真正启动后算
      frameProgressWallMs.store(tNow, std::memory_order_relaxed);
      vdbg("spawn base=%.3f pos=%.3f t=%lld", base, audioPosSec.load(), (long long)tNow);
    } else {
      const std::int64_t tNow = steadyNowMs();
      streamResetWallMs.store(tNow, std::memory_order_relaxed);
      frameProgressWallMs.store(tNow, std::memory_order_relaxed);
      streamEnded.store(true, std::memory_order_relaxed);
      vdbg("spawn failed base=%.3f", base);
    }
  }

  void run() {
    using namespace std::chrono_literals;
    double base = 0.0;
    std::int64_t index = 0;
    bool haveProcess = false;
    std::vector<std::uint8_t> buf(frameBytes);

    while (!stop.load(std::memory_order_acquire)) {
      if (restartPending.load(std::memory_order_acquire)) {
        // 先亮 respawning 再清 pending：UI 在 closeProcess+CreateProcess 的数秒里也一直视为「重启中」，
        // 期间只有真正的新 Seek 才会覆盖 restartStartSec 并重新排队，不会被旧流的 framesRead 误判。
        respawning.store(true, std::memory_order_release);
        const double uiTarget = restartStartSec.load(std::memory_order_relaxed);
        restartPending.store(false, std::memory_order_release);
        // 用真正要 spawn 这一刻的音频位置（前 30 ms）而不是 UI 决定重启那一刻的位置：
        // closeProcess + CreateProcess + 播放继续前进的 0.4~1.5 s 不再白白变成新流的起点滞后。
        const double nowPos = audioPosSec.load(std::memory_order_relaxed);
        base = std::max(0.0, (nowPos > 0.0 ? nowPos : uiTarget) - lp::video::kSeekBackoffSec);
        const std::int64_t t0 = steadyNowMs();
        vdbg("restartBegin base=%.3f pos=%.3f t=%lld", base, audioPosSec.load(), (long long)t0);
        // Seek/落后重启期间立即清空旧帧：左栏封面与前墙先隐藏视频（显示房间占位），
        // 等 ffmpeg 追到目标位置后再出新帧；不再把旧位置的画面挂在墙上误导声画对账。
        mailbox->clear();
        startStreamLocked(base, haveProcess, index, buf);
        respawning.store(false, std::memory_order_release);
        vdbg("restartDone base=%.3f pos=%.3f cost=%lldms t=%lld", base, audioPosSec.load(),
             (long long)(steadyNowMs() - t0), (long long)steadyNowMs());
        if (!haveProcess) {
          std::this_thread::sleep_for(30ms);
          continue;
        }
      }
      if (!haveProcess) {
        std::this_thread::sleep_for(20ms);
        continue;
      }

      if (!readExact(buf.data(), buf.size())) {
        if (stop.load(std::memory_order_acquire)) break;
        if (restartPending.load(std::memory_order_acquire)) continue; // 被重启请求打断：立即回顶部处理
        vdbg("readEOF base=%.3f index=%lld pos=%.3f t=%lld", base, (long long)index, audioPosSec.load(),
             (long long)steadyNowMs());
        closeProcess();
        haveProcess = false;
        streamEnded.store(true, std::memory_order_relaxed);
        std::this_thread::sleep_for(30ms);
        continue;
      }

      const double framePts = base + static_cast<double>(index) / static_cast<double>(fps);
      frameProgressWallMs.store(steadyNowMs(), std::memory_order_relaxed);
      for (;;) {
        if (stop.load(std::memory_order_acquire)) break;
        if (restartPending.load(std::memory_order_acquire)) break; // 丢弃本帧，回到循环顶部重启
        const double pos = audioPosSec.load(std::memory_order_relaxed);
        const bool playing = audioPlaying.load(std::memory_order_relaxed);
        const double lead = framePts - pos;
        if (lead > kAheadToleranceSec) {
          std::this_thread::sleep_for(5ms); // 视频超前：停在这一帧等音频追上
          continue;
        }
        if (playing && (pos - framePts) > kCatchupToleranceSec) {
          syncDropped.fetch_add(1, std::memory_order_relaxed); // 视频明显落后：丢帧追赶
          break;
        }
        mailbox->publish(width, height, buf.data(), framePts);
        const auto shown = framesShown.fetch_add(1, std::memory_order_relaxed) + 1;
        if ((shown % 24) == 1)
          vdbg("show base=%.3f framePts=%.3f pos=%.3f idx=%lld shown=%lld t=%lld", base, framePts, pos,
               (long long)index, (long long)shown, (long long)steadyNowMs());
        break;
      }
      ++index;
      framesRead.store(index, std::memory_order_relaxed);
    }
    if (haveProcess) closeProcess();
  }
};

VideoPreview::VideoPreview() : impl_(std::make_unique<Impl>()) {}
VideoPreview::~VideoPreview() { stop(); }

bool VideoPreview::start(const std::string& utf8Path, int width, int height, int fps) {
  stop();
  if (!impl_ || utf8Path.empty() || width <= 0 || height <= 0 || fps <= 0) return false;
  impl_->width = width;
  impl_->height = height;
  impl_->fps = fps;
  impl_->frameBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 3;
  impl_->path = utf8Path;
  impl_->audioPosSec.store(0.0);
  impl_->audioPlaying.store(false);
  impl_->lastUiPosSec.store(-1.0);
  impl_->streamBaseSec.store(0.0);
  impl_->framesRead.store(0);
  impl_->framesShown.store(0);
  impl_->syncDropped.store(0);
  impl_->restarts.store(0);
  impl_->streamEnded.store(false);
  impl_->streamResetWallMs.store(steadyNowMs());
  impl_->restartStartSec.store(0.0);
  impl_->mailbox->clear();
  impl_->respawning.store(false);
  impl_->restartPending.store(false);
  impl_->lastUiWallMs = -1.0;
  impl_->stop.store(false);

  // 首选：挂载渐进式/完整预抽取 MJPEG 缓存（.mjpg + .idx）。播放期零 ffmpeg、零 UI 线程解码，
  // lp-video 线程按音频主时钟解码最新目标帧；左栏与前墙共享同一 mailbox 帧序列。
  const auto cachePath = cacheFilePath(utf8Path, width, height, fps);
  const int completeFrames = readDoneMarker(cachePath);
  const int idxFrames = cacheFramesOnIdx(idxPathFor(cachePath));
  if (completeFrames > 0 || idxFrames > 0) {
    const auto idxPath = idxPathFor(cachePath);
#ifdef _WIN32
    std::FILE* f = openCacheForReadShared(cachePath);
    std::FILE* fi = f ? openCacheForReadShared(idxPath) : nullptr;
#else
    std::FILE* f = std::fopen(cachePath.c_str(), "rb");
    std::FILE* fi = f ? std::fopen(idxPath.c_str(), "rb") : nullptr;
#endif
    if (f && fi) {
      impl_->cacheMode = true;
      impl_->cacheComplete = completeFrames > 0;
      impl_->cachePathOnDisk = cachePath;
      impl_->cacheFile = f;
      impl_->cacheIdxFile = fi;
      impl_->cacheFrames = completeFrames > 0 ? completeFrames : idxFrames;
      impl_->cacheTargetIndex.store(-1, std::memory_order_release);
      impl_->running.store(true, std::memory_order_release);
      impl_->worker = std::thread([impl = impl_.get()] { impl->runCache(); });
      vdbg("cache mount frames=%d complete=%d growing=%d %dx%d@%d path=%s",
           impl_->cacheFrames, (int)impl_->cacheComplete, (int)(completeFrames == 0), width, height, fps,
           fsPathToUtf8(cachePath).c_str());
      return true;
    }
    if (f) std::fclose(f);
    if (fi) std::fclose(fi);
  }

  // 回退：实时 ffmpeg 解码线程（缓存生成失败或只读磁盘等场景）。
  impl_->cacheMode = false;
  impl_->restartPending.store(true);
  impl_->running.store(true, std::memory_order_release);
  impl_->worker = std::thread([impl = impl_.get()] {
#ifdef _WIN32
    using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
    static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-video");
#endif
    impl->run();
  });
  return true;
}

void VideoPreview::stop() {
  if (!impl_) return;
  impl_->stop.store(true, std::memory_order_release);
  if (impl_->worker.joinable()) impl_->worker.join();
  impl_->closeProcess();
  impl_->closeCache();
  impl_->cacheMode = false;
  impl_->running.store(false, std::memory_order_release);
  impl_->restartPending.store(false);
  impl_->respawning.store(false);
  impl_->mailbox->clear();
}

bool VideoPreview::active() const { return impl_ && impl_->running.load(std::memory_order_acquire); }

void VideoPreview::update(double posSec, bool playing) {
  if (!impl_ || !impl_->running.load(std::memory_order_acquire)) return;
  if (!(posSec >= 0.0)) posSec = 0.0;
  impl_->audioPosSec.store(posSec, std::memory_order_relaxed);
  impl_->audioPlaying.store(playing, std::memory_order_relaxed);

  if (impl_->cacheMode) {
    if (!impl_->cacheFile || impl_->cacheFrames <= 0) return;
    int idx = static_cast<int>(std::floor(posSec * static_cast<double>(impl_->fps) + 1e-4));
    const double nowCacheMs = steadyNowMs();
    if (!impl_->cacheComplete) {
      // 后台补齐中：周期性查 .done（整片完成标记）；当播放位置追上已落盘帧时立即查索引帧数。
      if (nowCacheMs - impl_->cacheLastCompleteCheckMs > 350.0) {
        impl_->cacheLastCompleteCheckMs = nowCacheMs;
        const int done = readDoneMarker(impl_->cachePathOnDisk);
        if (done > 0) {
          impl_->cacheComplete = true;
          impl_->cacheFrames = done;
          vdbg("cache complete seen frames=%d pos=%.3f waits=%lld", done, posSec,
               (long long)impl_->cacheWaitCount);
        }
      }
      if (!impl_->cacheComplete && idx >= impl_->cacheFrames) {
        const int avail = cacheFramesOnDisk(impl_->cachePathOnDisk);
        if (avail > impl_->cacheFrames) impl_->cacheFrames = avail;
      }
    }
    if (impl_->cacheComplete) {
      idx = std::clamp(idx, 0, impl_->cacheFrames - 1);
    } else if (idx >= impl_->cacheFrames) {
      // 背景补齐速度偶尔落后于播放：保持上一帧等待，绝不把旧帧当新帧发布（音频继续由主时钟推进）。
      const auto waits = ++impl_->cacheWaitCount;
      if (waits <= 2 || nowCacheMs - impl_->cacheLastWaitLogMs > 1000.0) {
        impl_->cacheLastWaitLogMs = nowCacheMs;
        vdbg("cache wait idx=%d avail=%d pos=%.3f waits=%lld", idx, impl_->cacheFrames, posSec, (long long)waits);
      }
      return;
    }
    impl_->cacheTargetIndex.store(idx, std::memory_order_release);
    return;
  }

  const double nowMs = steadyNowMs();
  const double elapsedMs = impl_->lastUiWallMs >= 0.0 ? nowMs - impl_->lastUiWallMs : 0.0;
  impl_->lastUiWallMs = nowMs;
  const double last = impl_->lastUiPosSec.exchange(posSec, std::memory_order_acq_rel);
  // UI 线程卡顿（首次采样或距上次采样 >250 ms）：worker 可能正停在「等音频追上」的
  // 帧上，framesRead 看起来一动不动。此时把进度看门狗重置为 now，给 worker 一个
  // 追赶窗口（它会立刻丢帧追平），不要用陈旧的 framesRead 把正在追赶的流杀掉。
  const bool uiStalled = last < 0.0 || elapsedMs > 250.0;
  if (uiStalled) impl_->frameProgressWallMs.store(static_cast<std::int64_t>(nowMs), std::memory_order_relaxed);
  // Seek 大跳变还必须「比墙钟快得多」：30 Hz UI 偶尔卡 0.4~0.6 s 时播放位置也会前进 0.4~0.6 s，
  // 旧判据只看位置差 >0.4 s，会把一次 UI 卡顿误判成 Seek 并重启（M20 实机日志已观察到）。
  const double delta = std::fabs(posSec - last);
  const bool bigJump = last >= 0.0 && delta > lp::video::kBigJumpSec &&
                       (elapsedMs <= 0.0 || delta > elapsedMs * 0.001 * 1.6 + 0.25);
  // 重启排队中 / ffmpeg 正在 close+spawn 时，不再判落后；只有再次发生真实 Seek 才覆盖目标并重新排队。
  const bool pending = impl_->restartPending.load() || impl_->respawning.load();
  if (pending) {
    if (bigJump) {
      impl_->restartStartSec.store(std::max(0.0, posSec - lp::video::kSeekBackoffSec), std::memory_order_relaxed);
      impl_->restartPending.store(true);
    }
    return;
  }
  const double base = impl_->streamBaseSec.load(std::memory_order_relaxed);
  const double frames = static_cast<double>(impl_->framesRead.load(std::memory_order_relaxed));
  const std::int64_t sinceResetMs = static_cast<std::int64_t>(nowMs) - impl_->streamResetWallMs.load(std::memory_order_relaxed);
  const std::int64_t progressAgeMs = static_cast<std::int64_t>(nowMs) - impl_->frameProgressWallMs.load(std::memory_order_relaxed);
  lp::video::SyncInput in;
  in.posSec = posSec;
  in.lastUiPosSec = last;
  in.streamBaseSec = base;
  in.framesRead = frames;
  in.fps = impl_->fps;
  in.sinceResetMs = sinceResetMs;
  in.elapsedMs = elapsedMs;
  in.framesProgressAgeMs = static_cast<double>(std::max<std::int64_t>(0, progressAgeMs));
  in.playing = playing;
  const lp::video::SyncDecision d = lp::video::decideRestart(in);
  if (d.restart) {
    impl_->restartStartSec.store(d.restartStartSec, std::memory_order_relaxed);
    impl_->restartPending.store(true);
    vdbg("decideRestart pos=%.3f last=%.3f dt=%.0fms base=%.3f frames=%.1f progAge=%lld big=%d behind=%d since=%lld -> start=%.3f",
         posSec, last, elapsedMs, base, frames, (long long)progressAgeMs, (int)d.bigJump, (int)d.wayBehindStream,
         (long long)sinceResetMs, d.restartStartSec);
  }
}

bool VideoPreview::copyFrameIfNew(std::uint64_t& seq, int& width, int& height, std::vector<std::uint8_t>& argb) {
  if (!impl_) return false;
  int w = 0, h = 0;
  std::uint64_t s = seq;
  std::vector<std::uint8_t> tmp;
  if (!impl_->mailbox->copyARGBIfNew(s, w, h, tmp)) return false;
  seq = s;
  width = w;
  height = h;
  argb.swap(tmp);
  return true; // 清空信箱（w=h=0）也返回 true，供调用方立即隐藏旧帧，避免 Seek 后继续显示过期画面
}

std::shared_ptr<VideoFrameMailbox> VideoPreview::mailbox() const { return impl_ ? impl_->mailbox : nullptr; }

bool VideoPreview::cacheReady(const std::string& utf8Path, int width, int height, int fps) {
  if (utf8Path.empty() || width <= 0 || height <= 0 || fps <= 0) return false;
  return readDoneMarker(cacheFilePath(utf8Path, width, height, fps)) > 0;
}

std::string VideoPreview::cachePathFor(const std::string& utf8Path, int width, int height, int fps) {
  if (utf8Path.empty() || width <= 0 || height <= 0 || fps <= 0) return {};
  return fsPathToUtf8(cacheFilePath(utf8Path, width, height, fps));
}

bool VideoPreview::usingCache() const {
  return impl_ && impl_->cacheMode && impl_->running.load(std::memory_order_acquire);
}

// ======================= 渐进式视频缓存构建器 =======================

struct VideoCacheBuilder::Impl {
  std::string srcPath;
  std::filesystem::path cachePath;
  std::filesystem::path idxPath;
  int width = 960;
  int height = 540;
  int fps = 24;
  int headFrames = 0;
  double durationSec = 0.0;
  double headSec = 12.0;

  std::atomic<bool> stop{false};
  std::atomic<bool> headReady{false};
  std::atomic<bool> playbackActive{false};
  std::atomic<bool> failed{false};
  std::atomic<bool> complete{false};
  std::atomic<bool> active{false};
  std::atomic<int> framesReady{0};
  std::atomic<int> expectedFrames{0};
  std::thread worker;

  void runWorker() {
#ifdef _WIN32
    using SetThreadDescFn = long(__stdcall*)(void*, const wchar_t*);
    static SetThreadDescFn setThreadDesc = reinterpret_cast<SetThreadDescFn>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
    if (setThreadDesc) setThreadDesc(GetCurrentThread(), L"lp-cache");
#endif
    const std::int64_t t0 = steadyNowMs();
    std::error_code ec;
    std::filesystem::create_directories(cachePath.parent_path(), ec);
    cleanupLegacyRawCache();
    auto done = doneMarkerPath(cachePath);
    std::filesystem::remove(done, ec);
    auto doneTmp = done;
    doneTmp += fsPathFromUtf8(".tmp");
    std::filesystem::remove(doneTmp, ec);
    std::filesystem::remove(idxPath, ec);

    std::string exe = envOrEmpty("LP_FFMPEG");
#ifdef _WIN32
    if (exe.empty()) exe = lp::findAdjacentExecutable("ffmpeg.exe");
#else
    if (exe.empty()) exe = lp::findAdjacentExecutable("ffmpeg");
#endif
    if (exe.empty()) exe = "ffmpeg";
    const std::string vf = cacheFilter(width, height, fps);
    vdbg("cache build start head=%.1fs (%d frames) %dx%d@%d mjpeg q=3 src=%s path=%s", headSec, headFrames, width,
         height, fps, srcPath.c_str(), fsPathToUtf8(cachePath).c_str());

    bool writeOk = true;
    bool cancelled = false;
    int frames = 0;
    int exitCodeInt = 1;
    std::int64_t paceStartMs = 0;
    std::uint64_t totalBytes = 0;
    // 整片缓存策略下 import 阶段不再需要 1.2× 节流；仍保留上限防止后台滥用。
    constexpr double kCachePaceRate = 4.0;

    auto paceBeforeFrame = [&]() -> bool {
      while (!stop.load(std::memory_order_acquire)) {
        if (paceStartMs <= 0 || frames < headFrames) return true;
        const double elapsedSec = static_cast<double>(steadyNowMs() - paceStartMs) / 1000.0;
        const double due = static_cast<double>(headFrames) + elapsedSec * static_cast<double>(fps) * kCachePaceRate;
        if (static_cast<double>(frames) < due) return true;
        const double waitMs = (static_cast<double>(frames) + 0.5 - due) / (static_cast<double>(fps) * kCachePaceRate) * 1000.0;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp<int>(static_cast<int>(waitMs), 1, 10)));
      }
      return false;
    };

#ifdef _WIN32
    auto runWinAttempt = [&](bool useHw) -> bool {
      cancelled = false;
      writeOk = true;
      frames = 0;
      exitCodeInt = 1;
      totalBytes = 0;
      paceStartMs = 0;
      headReady.store(false, std::memory_order_release);
      framesReady.store(0, std::memory_order_release);
      // 输出缓存（.mjpg 帧流 + .idx 索引）由本线程持有并以 FULL 共享打开（播放线程可并发读）；ffmpeg 只写 stdout 管道。
      HANDLE hOut = CreateFileW(cachePath.c_str(), GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    HANDLE hIdx = hOut == INVALID_HANDLE_VALUE
                      ? INVALID_HANDLE_VALUE
                      : CreateFileW(idxPath.c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE || hIdx == INVALID_HANDLE_VALUE) {
      vdbg("cache open out failed err=%lu", (unsigned long)GetLastError());
      if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
      if (hIdx != INVALID_HANDLE_VALUE) CloseHandle(hIdx);
      return false;
    }
    // 高码率 4K H.264 在 2 核 CPU 上软解只有约 0.5× 实时，这是 9 秒处缓存欠载的直接原因；
    // DXVA2 硬解可到 ~1.3× 实时。硬解失败时调用方会自动回退到软件解码重试。
    const std::wstring wcmd = L"\"" + widenUtf8(exe) + L"\" -v error -nostdin -y " +
                              (useHw ? L"-hwaccel dxva2 -threads 0 " : L"-threads 2 ") + L"-i \"" +
                              widenUtf8(srcPath) + L"\" -map 0:v:0 -an -sn -vf \"" + widenUtf8(vf) +
                              L"\" -c:v mjpeg -q:v 3 -pix_fmt yuvj420p -f mjpeg pipe:1";
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 22)) {
      CloseHandle(hOut);
      CloseHandle(hIdx);
      return false;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nulIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE nulErr = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    HANDLE errOut = nulErr;
    HANDLE errFile = INVALID_HANDLE_VALUE;
    if (std::getenv("LP_VIDEO_DEBUG")) {
      std::wstring base = envWide(L"TEMP");
      if (base.empty()) base = L".";
      errFile = CreateFileW((base + L"\\lp_preview_cache_stderr.log").c_str(), FILE_APPEND_DATA,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (errFile != INVALID_HANDLE_VALUE) errOut = errFile;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = nulIn;
    si.hStdOutput = wr;
    si.hStdError = errOut;
    PROCESS_INFORMATION pi{};
    std::wstring cmdCopy = wcmd;
    const BOOL created = CreateProcessW(nullptr, cmdCopy.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        nullptr, &si, &pi);
    CloseHandle(wr);
    if (errFile != INVALID_HANDLE_VALUE) CloseHandle(errFile);
    if (nulIn != INVALID_HANDLE_VALUE) CloseHandle(nulIn);
    if (nulErr != INVALID_HANDLE_VALUE) CloseHandle(nulErr);
    if (!created) {
      vdbg("cache spawn failed exe=%s src=%s hw=%d", exe.c_str(), srcPath.c_str(), (int)useHw);
      CloseHandle(rd);
      CloseHandle(hOut);
      CloseHandle(hIdx);
      return false;
    }
    // 整片预处理期间没有播放/可视化，提升到 ABOVE_NORMAL 与浏览器等后台进程竞争 CPU，尽快完成导入；
    // 代码里的播放期降级分支保留作保险。
    SetPriorityClass(pi.hProcess, ABOVE_NORMAL_PRIORITY_CLASS);
    JpegStreamParser parser;
    std::vector<std::uint8_t> jpeg;
    std::vector<std::uint8_t> tmp(64 * 1024);
    bool eof = false;
    bool lowPrio = false;
    while (!eof) {
      if (stop.load(std::memory_order_acquire)) {
        cancelled = true;
        break;
      }
      const bool wantLow = playbackActive.load(std::memory_order_relaxed);
      if (wantLow != lowPrio) {
        lowPrio = wantLow;
        // 若此时外部仍触发播放则降到 BELOW_NORMAL，避免抢占实时音频/可视化。
        SetPriorityClass(pi.hProcess, wantLow ? BELOW_NORMAL_PRIORITY_CLASS : ABOVE_NORMAL_PRIORITY_CLASS);
      }
      if (parser.next(jpeg)) {
        if (!paceBeforeFrame()) {
          cancelled = true;
          break;
        }
        DWORD wrote = 0;
        if (!WriteFile(hOut, jpeg.data(), static_cast<DWORD>(jpeg.size()), &wrote, nullptr) ||
            wrote != static_cast<DWORD>(jpeg.size())) {
          writeOk = false;
          break;
        }
        CacheIdxEntry ent{totalBytes, static_cast<std::uint32_t>(jpeg.size()), 0};
        totalBytes += jpeg.size();
        if (!WriteFile(hIdx, &ent, sizeof(ent), &wrote, nullptr) || wrote != sizeof(ent)) {
          writeOk = false;
          break;
        }
        ++frames;
        framesReady.store(frames, std::memory_order_release);
        if (!headReady.load(std::memory_order_acquire) && frames >= headFrames) {
          paceStartMs = steadyNowMs();
          headReady.store(true, std::memory_order_release);
          vdbg("cache head ready frames=%d cost=%lldms pace=%.2fx path=%s", frames,
               (long long)(steadyNowMs() - t0), kCachePaceRate, fsPathToUtf8(cachePath).c_str());
        }
        continue;
      }
      DWORD avail = 0;
      if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr)) {
        eof = true;
        break;
      }
      if (avail == 0) {
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
          if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) {
            eof = true;
            break;
          }
        } else {
          Sleep(headReady.load(std::memory_order_acquire) ? 3 : 1);
          continue;
        }
      }
      const DWORD chunk = static_cast<DWORD>(std::min<size_t>(tmp.size(), static_cast<size_t>(avail)));
      DWORD n = 0;
      if (!ReadFile(rd, tmp.data(), chunk, &n, nullptr) || n == 0) {
        eof = true;
        break;
      }
      parser.append(tmp.data(), n);
    }
    if (cancelled || !writeOk) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 800);
    } else {
      const DWORD w = WaitForSingleObject(pi.hProcess, 8000);
      if (w != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 500);
        writeOk = false;
      }
    }
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    exitCodeInt = (exitCode == 0) ? 0 : 1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    CloseHandle(hOut);
    CloseHandle(hIdx);
    return true;
    };

    bool winOk = runWinAttempt(true);
    if (!winOk || cancelled || !writeOk || exitCodeInt != 0 || frames <= 0) {
      if (!cancelled && !stop.load(std::memory_order_acquire)) {
        vdbg("cache hw attempt failed spawnOk=%d exit=%d writeOk=%d frames=%d cost=%lldms -> retry software",
             (int)winOk, exitCodeInt, (int)writeOk, frames, (long long)(steadyNowMs() - t0));
        std::error_code ec2;
        std::filesystem::remove(cachePath, ec2);
        std::filesystem::remove(idxPath, ec2);
        std::filesystem::remove(done, ec2);
        winOk = runWinAttempt(false);
        (void)winOk;
      }
    }
#else
    // POSIX：同样走 ffmpeg stdout 管道逐帧写 MJPEG 帧流 + 索引，保证读端能并发读取。
    std::FILE* out = std::fopen(cachePath.c_str(), "wb");
    const auto idxPosix = idxPathFor(cachePath);
    std::FILE* idxOut = out ? std::fopen(idxPosix.c_str(), "wb") : nullptr;
    if (!out || !idxOut) {
      if (out) std::fclose(out);
      if (idxOut) std::fclose(idxOut);
      failed.store(true);
      active.store(false);
      return;
    }
    int fds[2];
    if (pipe(fds) != 0) {
      std::fclose(out);
      std::fclose(idxOut);
      failed.store(true);
      active.store(false);
      return;
    }
    pid_t pid = fork();
    if (pid < 0) {
      close(fds[0]);
      close(fds[1]);
      std::fclose(out);
      std::fclose(idxOut);
      failed.store(true);
      active.store(false);
      return;
    }
    if (pid == 0) {
      dup2(fds[1], STDOUT_FILENO);
      close(fds[0]);
      close(fds[1]);
      int devnull = open("/dev/null", O_RDONLY);
      if (devnull >= 0) {
        dup2(devnull, STDIN_FILENO);
        if (devnull > 2) close(devnull);
      }
      execlp(exe.c_str(), exe.c_str(), "-v", "error", "-nostdin", "-y", "-threads", "2", "-i", srcPath.c_str(),
             "-map", "0:v:0", "-an", "-sn", "-vf", vf.c_str(), "-c:v", "mjpeg", "-q:v", "3", "-pix_fmt",
             "yuvj420p", "-f", "mjpeg", "pipe:1", static_cast<char*>(nullptr));
      _exit(127);
    }
    close(fds[1]);
    JpegStreamParser parser;
    std::vector<std::uint8_t> jpeg;
    std::vector<std::uint8_t> tmp(64 * 1024);
    bool eof = false;
    while (!eof) {
      if (stop.load(std::memory_order_acquire)) {
        cancelled = true;
        break;
      }
      if (parser.next(jpeg)) {
        if (!paceBeforeFrame()) {
          cancelled = true;
          break;
        }
        if (std::fwrite(jpeg.data(), 1, jpeg.size(), out) != jpeg.size()) {
          writeOk = false;
          break;
        }
        CacheIdxEntry ent{totalBytes, static_cast<std::uint32_t>(jpeg.size()), 0};
        totalBytes += jpeg.size();
        if (std::fwrite(&ent, 1, sizeof(ent), idxOut) != sizeof(ent)) {
          writeOk = false;
          break;
        }
        std::fflush(out);
        std::fflush(idxOut);
        ++frames;
        framesReady.store(frames, std::memory_order_release);
        if (!headReady.load(std::memory_order_acquire) && frames >= headFrames) {
          paceStartMs = steadyNowMs();
          headReady.store(true, std::memory_order_release);
          vdbg("cache head ready frames=%d cost=%lldms pace=%.2fx", frames, (long long)(steadyNowMs() - t0),
               kCachePaceRate);
        }
        continue;
      }
      pollfd p{};
      p.fd = fds[0];
      p.events = POLLIN;
      const int pr = ::poll(&p, 1, 10);
      if (pr < 0) {
        if (errno == EINTR) continue;
        eof = true;
        break;
      }
      if (pr == 0) {
        if (waitpid(pid, nullptr, WNOHANG) == pid) {
          if (::poll(&p, 1, 0) <= 0) {
            eof = true;
            break;
          }
        }
        continue;
      }
      const ssize_t n = read(fds[0], tmp.data(), tmp.size());
      if (n > 0) parser.append(tmp.data(), static_cast<size_t>(n));
      else if (n < 0 && errno == EINTR) continue;
      else {
        eof = true;
        break;
      }
    }
    if (cancelled || !writeOk) kill(pid, SIGTERM);
    int st = 0;
    waitpid(pid, &st, 0);
    close(fds[0]);
    std::fclose(out);
    std::fclose(idxOut);
    exitCodeInt = (!cancelled && WIFEXITED(st) && WEXITSTATUS(st) == 0) ? 0 : 1;
#endif

    if (cancelled) {
      std::filesystem::remove(cachePath, ec);
      std::filesystem::remove(idxPath, ec);
      std::filesystem::remove(done, ec);
      vdbg("cache cancelled after %lldms frames=%d", (long long)(steadyNowMs() - t0), frames);
      failed.store(true);
      active.store(false);
      return;
    }
    if (!writeOk || exitCodeInt != 0 || frames <= 0) {
      std::filesystem::remove(cachePath, ec);
      std::filesystem::remove(idxPath, ec);
      std::filesystem::remove(done, ec);
      vdbg("cache failed exit=%d ok=%d frames=%d cost=%lldms", exitCodeInt, (int)writeOk, frames,
           (long long)(steadyNowMs() - t0));
      failed.store(true);
      active.store(false);
      return;
    }
    const bool markerOk = writeDoneMarker(cachePath, frames);
    framesReady.store(frames, std::memory_order_release);
    headReady.store(true, std::memory_order_release);
    complete.store(markerOk);
    if (!markerOk) failed.store(true);
    active.store(false);
    vdbg("cache built frames=%d bytes=%llu cost=%lldms complete=%d path=%s", frames,
         (unsigned long long)totalBytes, (long long)(steadyNowMs() - t0), (int)markerOk,
         fsPathToUtf8(cachePath).c_str());
  }
};

VideoCacheBuilder::VideoCacheBuilder() : impl_(std::make_unique<Impl>()) {}
VideoCacheBuilder::~VideoCacheBuilder() { cancel(); }

bool VideoCacheBuilder::start(const std::string& utf8Path, int width, int height, int fps, double durationSec,
                              double headSec) {
  if (!impl_ || utf8Path.empty() || width <= 0 || height <= 0 || fps <= 0) return false;
  cancel();
  impl_->srcPath = utf8Path;
  impl_->width = width;
  impl_->height = height;
  impl_->fps = fps;
  impl_->durationSec = durationSec;
  impl_->headSec = headSec;
  impl_->cachePath = cacheFilePath(utf8Path, width, height, fps);
  impl_->idxPath = idxPathFor(impl_->cachePath);
  impl_->stop.store(false);
  impl_->failed.store(false);
  impl_->complete.store(false);
  impl_->headReady.store(false);
  impl_->framesReady.store(0);
  const int completeFrames = readDoneMarker(impl_->cachePath);
  if (completeFrames > 0) {
    impl_->headReady.store(true);
    impl_->complete.store(true);
    impl_->framesReady.store(completeFrames);
    impl_->headFrames = completeFrames;
    impl_->active.store(false);
    vdbg("cache already ready frames=%d path=%s", completeFrames, fsPathToUtf8(impl_->cachePath).c_str());
    return true;
  }
  double head = headSec > 0.0 ? headSec : 12.0;
  if (durationSec > 0.0 && head >= durationSec) head = durationSec;
  impl_->headFrames = std::max(1, static_cast<int>(std::ceil(head * static_cast<double>(fps))));
  const int expected = durationSec > 0.0
                           ? std::max(1, static_cast<int>(std::ceil(durationSec * static_cast<double>(fps))))
                           : 0;
  impl_->expectedFrames.store(expected);
  impl_->active.store(true);
  impl_->worker = std::thread([impl = impl_.get()] { impl->runWorker(); });
  return true;
}

void VideoCacheBuilder::cancel() {
  if (!impl_) return;
  impl_->stop.store(true, std::memory_order_release);
  if (impl_->worker.joinable()) impl_->worker.join();
  impl_->active.store(false);
}

bool VideoCacheBuilder::active() const { return impl_ && impl_->active.load(std::memory_order_acquire); }
bool VideoCacheBuilder::headReady() const { return impl_ && impl_->headReady.load(std::memory_order_acquire); }
bool VideoCacheBuilder::failed() const { return impl_ && impl_->failed.load(std::memory_order_acquire); }
bool VideoCacheBuilder::complete() const { return impl_ && impl_->complete.load(std::memory_order_acquire); }
int VideoCacheBuilder::framesReady() const { return impl_ ? impl_->framesReady.load(std::memory_order_acquire) : 0; }
int VideoCacheBuilder::headFrames() const { return impl_ ? impl_->headFrames : 0; }
double VideoCacheBuilder::headProgress() const {
  if (!impl_ || impl_->headFrames <= 0) return 0.0;
  return std::clamp(static_cast<double>(impl_->framesReady.load(std::memory_order_acquire)) /
                        static_cast<double>(impl_->headFrames),
                    0.0, 1.0);
}
std::string VideoCacheBuilder::cachePath() const {
  return impl_ ? fsPathToUtf8(impl_->cachePath) : std::string();
}

void VideoCacheBuilder::setPlaybackActive(bool active) {
  if (impl_) impl_->playbackActive.store(active, std::memory_order_relaxed);
}

// 旧同步导入接口：内部复用渐进式 builder（headSec 设为一整片，等 complete 再返回）。
bool VideoPreview::prepareCache(const std::string& utf8Path, int width, int height, int fps, double durationSec,
                                const std::function<void(double)>& onProgress,
                                const std::function<bool()>& shouldCancel) {
  if (utf8Path.empty() || width <= 0 || height <= 0 || fps <= 0) return false;
  const auto finalPath = cacheFilePath(utf8Path, width, height, fps);
  if (readDoneMarker(finalPath) > 0) {
    if (onProgress) onProgress(1.0);
    return true;
  }
  VideoCacheBuilder builder;
  const double head = durationSec > 0.0 ? durationSec + 1.0 : 12.0;
  if (!builder.start(utf8Path, width, height, fps, durationSec, head)) return false;
  double lastReported = -1.0;
  for (;;) {
    if (shouldCancel && shouldCancel()) {
      builder.cancel();
      return false;
    }
    if (builder.complete()) {
      if (onProgress) onProgress(1.0);
      return true;
    }
    if (builder.failed() && !builder.active()) return false;
    if (onProgress) {
      const int exp = builder.framesReady();
      const double p = durationSec > 0.0
                           ? std::clamp(static_cast<double>(builder.framesReady()) /
                                            (durationSec * static_cast<double>(fps)),
                                        0.0, 0.99)
                           : 0.5;
      if (p - lastReported >= 0.01) {
        lastReported = p;
        onProgress(p);
      }
      (void)exp;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
  }
}

std::string VideoPreview::stats() const {
  if (!impl_) return {};
  const auto shown = impl_->framesShown.load(std::memory_order_relaxed);
  const auto dropped = impl_->syncDropped.load(std::memory_order_relaxed);
  const auto restarts = impl_->restarts.load(std::memory_order_relaxed);
  if (shown == 0 && dropped == 0 && restarts == 0) return {};
  char buf[200];
  if (impl_->cacheMode) {
    const auto waits = impl_->cacheWaitCount;
    if (impl_->cacheComplete)
      std::snprintf(buf, sizeof buf, "视频缓存 %d×%d %d fps：直接读帧 %lld 次（无 ffmpeg 子进程，等待补齐 %lld 次）",
                    impl_->width, impl_->height, impl_->fps, static_cast<long long>(shown),
                    static_cast<long long>(waits));
    else
      std::snprintf(buf, sizeof buf, "视频缓存 %d×%d %d fps：直接读帧 %lld 次（后台补齐中，当前 %d 帧，等待 %lld 次）",
                    impl_->width, impl_->height, impl_->fps, static_cast<long long>(shown), impl_->cacheFrames,
                    static_cast<long long>(waits));
  } else
    std::snprintf(buf, sizeof buf, "视频预览 %d×%d %d fps：显示 %lld 帧，同步丢帧 %lld，重开 %lld 次", impl_->width,
                  impl_->height, impl_->fps, static_cast<long long>(shown), static_cast<long long>(dropped),
                  static_cast<long long>(restarts));
  return buf;
}