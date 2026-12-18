# 测试样片（test-media）

本目录存放从公开测试站点下载的**真实 MP4 / MKV / MKA 样片**，用于探针（`lp-cli probe`）、解码、通道映射、工程模式与回归验证。
媒体文件体积较大，**不纳入 Git**（只提交本 README）；已下载文件保留在本机此目录，目录结构化便于以后继续补充。

下载日期：2026-12-19。来源均为公开测试页/公开样本目录（FFmpeg samples、test-videos.co.uk、Jellyfin test-videos、samplelib），仅用于技术测试与评估；版权归原作者/站点所有，请勿再分发。

## 目录与文件

### `atmos/` — 沉浸式 / 对象音频与 E-AC-3 / TrueHD

| 文件 | 大小 | 实际探测结果（`lp-cli probe`） | 用途 |
|---|---|---|---|
| `channelcheck-ddplus_480.mp4` | 13.84 MB | MP4；78.69 s；H.264 视频 + **EAC3 5.1(side) 48 kHz**；JOC 码流级/容器级均解析：无 JOC 扩展，`dec3` 存在且一致=否（无扩展），`complexity_index=-1` | 真实 MP4 + E-AC-3 5.1 容器级 `dec3` 与码流级 `addbsi` 解析回归 |
| `sample-eac3.mkv` | 6.06 MB | MKV；H.264 + **EAC3 5.1(side) 48 kHz**；码流级解析成功无 JOC；容器级 `dec3` 缺失（MKV EAC3 常见） | 真实 MKV + E-AC-3；验证 MKV 无 CodecPrivate 时的“容器级缺失”如实标注 |
| `Dolby_Atmos_Music_Demo.mka` | 31.82 MB | MKV(Matroska audio, .mka)；29.995 s；**Dolby TrueHD + Dolby Atmos**，48 kHz 8ch 7.1；探针 `hasMAT=MAYBE`，输出 `WARN_MAT_MAYBE`（未确认，不写成 yes） | 真实 TrueHD-Atmos 样片：验证 TrueHD/Atmos 三态（MAYBE）与告警；后续 M1 TrueHD major sync/EMDF 深度解析可用 |

### `surround/` — 多声道视频

| 文件 | 大小 | 实际探测结果 | 用途 |
|---|---|---|---|
| `H264_EAC3.mkv` | 30.80 MB | MKV；52.18 s；H.264 High + EAC3 5.1(side) 48 kHz；码流级无 JOC，容器级 dec3 缺失 | 真实 MKV 多声道端到端播放/工程模式/通道映射测试 |

### `general/` — 通用 MP4 / MKV（视频/音频轨识别与基础播放）

| 文件 | 大小 | 实际探测结果 | 用途 |
|---|---|---|---|
| `samplelib_5s.mp4` | 2.72 MB | MP4；5.759 s；H.264 High + **AAC LC stereo 44.1 kHz** | 通用 MP4 带音轨：播放/seek/探针基础回归 |
| `Mushishi24-head.mkv` | 1.72 MB | MKV；AAC LC stereo 48 kHz + mpeg4 视频（头部样片，容器声明时长异常约 1462 s） | 真实 MKV 带 AAC；验证异常容器时长不崩溃 |
| `Big_Buck_Bunny_1080_10s_1MB.mp4` | 1.00 MB | MP4；10 s；H.264 **仅视频轨（无音轨）** | 无音轨容器识别（不应误判音频轨） |
| `Test_Jellyfin_1080p_AVC_3M.mp4` | 10.78 MB | MP4；29.95 s；H.264 **仅视频轨（无音轨）** | 同上（3 Mbps 1080p 视频流） |

> 说明：`test-videos.co.uk` 标为 `.mkv` 的 Big Buck Bunny 文件经文件头校验（`00 00 00 20 66 74 79 70` = `ftyp`）实际是 MP4 封装，已删除，避免误导；真实 MKV 使用 `Mushishi24-head.mkv` / `H264_EAC3.mkv`。

## 已知缺口（如实记录）

- **真实 EAC3-JOC（Dolby Atmos over DD+）样片**：公开来源（Kodi Samples 列表）指向 Google Drive / MEGA，在当前网络无法下载（Google Drive 超时/被阻断）。目前 JOC 码流级路径由单测 `tests/unit/test_eac3_bitstream.cpp` 用 FFmpeg 生成真实 EAC3 帧并位级注入 `addbsi` 扩展端到端验证；后续网络可访问时可补：
  - Kodi Samples 的 “EAC3-JOC ATMOS Quick Channel Check” / “Portals EAC3-JOC Channel Check”（Google Drive 文件夹 `1s-Tyh0Ozbz03JdHuW1om4GifVskyogza`）
  - Kodi Samples 的 “Enhanced AC3 with Joint Object Coding (EAC3-JOC) ATMOS Sample (MKV 4K HDR10)”（Google Drive 文件 `1_Gc0v7glw5hGJ6l37En5YKDPnPSLR6HM`）
- 所有样片为公开测试/演示用途，版权归原权利人；仅本机测试，不再分发。

## 来源 URL

- `https://samples.ffmpeg.org/A-codecs/AC3/eac3/channelcheck-ddplus_480.mp4`
- `https://samples.ffmpeg.org/A-codecs/AC3/eac3/sample-eac3.mkv`
- `https://samples.ffmpeg.org/ffmpeg-bugs/trac/ticket7988/Dolby%20Atmos%20Music%20Demo.mka`
- `https://samples.ffmpeg.org/Matroska/H264+EAC3.mkv`
- `https://samples.ffmpeg.org/Matroska/Mushishi24-head.mkv`
- `https://test-videos.co.uk/vids/bigbuckbunny/mp4/h264/1080/Big_Buck_Bunny_1080_10s_1MB.mp4`
- `https://repo.jellyfin.org/test-videos/SDR/AVC/Test%20Jellyfin%201080p%20AVC%203M.mp4`
- `https://download.samplelib.com/mp4/sample-5s.mp4`

## SHA-256（下载时校验）

```
2fb1f862a48dc764cd27293ac339ca598b17630a70db1853652b9aac6daf9124  atmos/channelcheck-ddplus_480.mp4
7ea8447cba9d4304b37b72e98101465aa133751b5331d647f69279f6e3506a63  atmos/Dolby_Atmos_Music_Demo.mka
d628e961251d36e7332b26d3495ef66f3f5e219e68f73a7c4b394b60826b37a7  atmos/sample-eac3.mkv
38d763af0161e28145e6300d9a5b3b1e4a387ed8f6c4ba7ac1a5f2948d8fac51  general/Big_Buck_Bunny_1080_10s_1MB.mp4
722b54fb8206199906e563cad6bbc0aa69c75da8e9b7b46ec0b06f14ff69bd24  general/Mushishi24-head.mkv
05bd857af7f70bf51b6aac1144046973bf3325c9101a554bc27dc9607dbbd8f5  general/samplelib_5s.mp4
30f19d65b19f606f5352deb956843692cb6cee9a5bcfb43fce549f94e3bd29ce  general/Test_Jellyfin_1080p_AVC_3M.mp4
cfc6e11192ac54682481937b1f31a4eb9003bcec634f0e6379414e356cbbbd09  surround/H264_EAC3.mkv
```

## 使用

```powershell
# 探针
build\windows\apps\lp-cli\Debug\lp-cli.exe probe "test-media\atmos\channelcheck-ddplus_480.mp4"

# 播放器（文件模式）
build\windows-gui\apps\LuminousPlayer\LuminousPlayer_artefacts\Debug\Luminous\ Player.exe "test-media\atmos\channelcheck-ddplus_480.mp4"
```