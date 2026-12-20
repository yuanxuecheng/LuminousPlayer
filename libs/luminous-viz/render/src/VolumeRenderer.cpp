#include "VolumeRenderer.h"

#include "GlBackend.h"
#include "GlProgram.h"
#include "LuminousShaders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

// JUCE 9 把所有 GL 枚举与函数指针放进 juce::gl 命名空间。
using namespace juce::gl;

namespace luminous::render {
namespace {

constexpr const char* kVertexFile = "fullscreen.vert";
constexpr const char* kVolumeFile = "volume.frag";
constexpr const char* kTonemapFile = "tonemap.frag";
constexpr const char* kStringsVertFile = "strings.vert";
constexpr const char* kStringsFragFile = "strings.frag";

/// 找出可热重载的 shader 目录；返回空 File 表示使用内嵌资源。
juce::File resolveShaderDirectory() {
    // 1) 环境变量优先，便于指向任意工作副本。
    const auto fromEnv =
        juce::SystemStats::getEnvironmentVariable("LUMINOUS_SHADER_DIR", {});
    if (fromEnv.isNotEmpty()) {
        const juce::File dir(fromEnv);
        if (dir.isDirectory()) return dir;
    }

    // 2) 构建时写入的源码目录。发布机器上没有这个路径，自动跳过。
#ifdef LUMINOUS_SHADER_SOURCE_DIR
    const juce::File dir(juce::String::fromUTF8(LUMINOUS_SHADER_SOURCE_DIR));
    if (dir.isDirectory()) return dir;
#endif

    return {};
}

/// 磁盘优先、内嵌兜底。读不到或为空时回落，保证发布版永不因缺文件失败。
juce::String readShaderFile(const juce::File& dir, const char* fileName,
                            const char* embedded, int embeddedSize) {
    if (dir != juce::File()) {
        const auto file = dir.getChildFile(fileName);
        if (file.existsAsFile()) {
            const auto text = file.loadFileAsString();
            if (text.isNotEmpty()) return text;
        }
    }
    return juce::String::fromUTF8(embedded, embeddedSize);
}

juce::int64 modificationTime(const juce::File& dir, const char* fileName) {
    if (dir == juce::File()) return 0;
    return dir.getChildFile(fileName).getLastModificationTime().toMilliseconds();
}

} // namespace

VolumeRenderer::VolumeRenderer() = default;

VolumeRenderer::~VolumeRenderer() {
    // 正常路径下 release() 已在上下文销毁前调用；
    // 这里不再触碰 GL（上下文可能已经不存在）。
}

bool VolumeRenderer::buildPrograms() {
    const juce::String vertexSource =
        readShaderFile(shaderDir_, kVertexFile, luminous_shaders::fullscreen_vert,
                       luminous_shaders::fullscreen_vertSize);
    const juce::String volumeSource =
        readShaderFile(shaderDir_, kVolumeFile, luminous_shaders::volume_frag,
                       luminous_shaders::volume_fragSize);
    const juce::String tonemapSource =
        readShaderFile(shaderDir_, kTonemapFile, luminous_shaders::tonemap_frag,
                       luminous_shaders::tonemap_fragSize);

    // 先在临时对象上编译，全部成功才替换，避免热重载失败时丢掉可用的程序。
    auto volume = std::make_unique<GlProgram>();
    std::string error;
    if (!volume->build(vertexSource.toRawUTF8(), volumeSource.toRawUTF8(), error)) {
        lastError_ = juce::String("volume program: ") + juce::String(error);
        return false;
    }

    auto tonemap = std::make_unique<GlProgram>();
    if (!tonemap->build(vertexSource.toRawUTF8(), tonemapSource.toRawUTF8(), error)) {
        lastError_ = juce::String("tonemap program: ") + juce::String(error);
        return false;
    }

    const juce::String stringsVertSource =
        readShaderFile(shaderDir_, kStringsVertFile, luminous_shaders::strings_vert,
                       luminous_shaders::strings_vertSize);
    const juce::String stringsFragSource =
        readShaderFile(shaderDir_, kStringsFragFile, luminous_shaders::strings_frag,
                       luminous_shaders::strings_fragSize);
    auto strings = std::make_unique<GlProgram>();
    if (!strings->build(stringsVertSource.toRawUTF8(), stringsFragSource.toRawUTF8(), error)) {
        lastError_ = juce::String("strings program: ") + juce::String(error);
        return false;
    }

    volumeProgram_ = std::move(volume);
    tonemapProgram_ = std::move(tonemap);
    stringsProgram_ = std::move(strings);
    lastError_.clear();
    return true;
}

void VolumeRenderer::pollShaderReload(double nowSeconds) {
    if (!hotReload_ || shaderDir_ == juce::File() || !ready_) return;

    // 每 0.4s 查一次修改时间即可；改文件后 1 秒内必然生效。
    if (lastReloadCheck_ >= 0.0 && nowSeconds - lastReloadCheck_ < 0.4) return;
    lastReloadCheck_ = nowSeconds;

    const juce::int64 times[5] = {
        modificationTime(shaderDir_, kVertexFile),
        modificationTime(shaderDir_, kVolumeFile),
        modificationTime(shaderDir_, kTonemapFile),
        modificationTime(shaderDir_, kStringsVertFile),
        modificationTime(shaderDir_, kStringsFragFile),
    };

    // 第一次只建立基准，不触发重编译。
    if (shaderMtimes_[0] == 0 && shaderMtimes_[1] == 0 && shaderMtimes_[2] == 0 &&
        shaderMtimes_[3] == 0 && shaderMtimes_[4] == 0) {
        for (int i = 0; i < 5; ++i) shaderMtimes_[i] = times[i];
        return;
    }

    bool changed = false;
    for (int i = 0; i < 5; ++i) changed = changed || (times[i] != shaderMtimes_[i]);
    if (!changed) return;

    juce::Logger::writeToLog("shader: change detected, rebuilding");

    // 失败时保留旧程序继续渲染；不更新基准，下次轮询会再试。
    if (!buildPrograms()) {
        juce::Logger::writeToLog("shader: rebuild FAILED, keeping previous program — " +
                                 lastError_);
        return;
    }

    for (int i = 0; i < 5; ++i) shaderMtimes_[i] = times[i];
    ++reloadCount_;
    juce::Logger::writeToLog("shader: rebuild ok (" + juce::String(reloadCount_) + ')');
}

bool VolumeRenderer::initialise() {
    release();
    lastError_.clear();

    if (!ensureGlFunctions()) {
        lastError_ = "no active GL context (call initialise() with one bound)";
        return false;
    }

    shaderDir_ = resolveShaderDirectory();

    if (shaderDirOverride_.isNotEmpty()) {
        const juce::File overrideDir(juce::String::fromUTF8(shaderDirOverride_.toRawUTF8()));
        if (overrideDir.isDirectory()) shaderDir_ = overrideDir;
    }

    if (!buildPrograms()) {
        shaderDir_ = juce::File();
        return false;
    }

    // core profile 下必须绑定 VAO 才能 drawArrays；顶点由 gl_VertexID 生成，
    // VAO 里不需要任何属性或缓冲。
    glGenVertexArrays(1, &vao_);
    glBindVertexArray(vao_);
    glBindVertexArray(0);

    // M21 声弦几何 pass 的 VAO/VBO（属性在每次绘制时绑定）
    glGenVertexArrays(1, &stringsVao_);
    glGenBuffers(1, &stringsVbo_);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    ready_ = true;
    return true;
}

void VolumeRenderer::release() {
    destroyTarget();

    if (vao_ != 0) {
        glDeleteVertexArrays(1, &vao_);
        vao_ = 0;
    }
    if (stringsVao_ != 0) {
        glDeleteVertexArrays(1, &stringsVao_);
        stringsVao_ = 0;
    }
    if (stringsVbo_ != 0) {
        glDeleteBuffers(1, &stringsVbo_);
        stringsVbo_ = 0;
    }

    if (volumeProgram_) volumeProgram_->release();
    if (tonemapProgram_) tonemapProgram_->release();
    if (stringsProgram_) stringsProgram_->release();
    volumeProgram_.reset();
    tonemapProgram_.reset();
    stringsProgram_.reset();

    ready_ = false;
    targetWidth_ = 0;
    targetHeight_ = 0;

    shaderDir_ = juce::File();
    for (auto& t : shaderMtimes_) t = 0;
    lastReloadCheck_ = -1.0;
}

void VolumeRenderer::destroyTarget() {
    if (fbo_ != 0) {
        glDeleteFramebuffers(1, &fbo_);
        fbo_ = 0;
    }
    if (sceneTexture_ != 0) {
        glDeleteTextures(1, &sceneTexture_);
        sceneTexture_ = 0;
    }
    targetWidth_ = 0;
    targetHeight_ = 0;
}

bool VolumeRenderer::createTarget(int width, int height) {
    if (width <= 0 || height <= 0) return false;

    destroyTarget();

    // 先尝试 RGBA16F；失败则降级到 RGBA8（HDR 余量变小，但画面仍可用）。
    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool wantHdr = (attempt == 0) && hdr_;

        glGenTextures(1, &sceneTexture_);
        glBindTexture(GL_TEXTURE_2D, sceneTexture_);
        glTexImage2D(GL_TEXTURE_2D, 0, wantHdr ? GL_RGBA16F : GL_RGBA8, width, height, 0,
                     GL_RGBA, wantHdr ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glGenFramebuffers(1, &fbo_);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               sceneTexture_, 0);

        const GLenum drawBuffer = GL_COLOR_ATTACHMENT0;
        glDrawBuffers(1, &drawBuffer);

        const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);

        if (complete) {
            hdr_ = wantHdr;
            targetWidth_ = width;
            targetHeight_ = height;
            // 之前若有一次建目标失败，成功之后必须清掉错误，否则
            // lum_render() 会一直把陈旧错误当成当前失败。
            lastError_.clear();
            return true;
        }

        destroyTarget();
    }

    lastError_ = "framebuffer incomplete (RGBA16F 与 RGBA8 均失败)";
    return false;
}

// M21 金丝声弦：只覆盖线段周围的细长四边形，fragment 按像素到线段距离算高斯线核 + 光晕。
// 这样 96 段光弦的开销与覆盖像素成正比，而不是每像素循环 96 段（Intel 核显也能实时）。
void VolumeRenderer::drawStringsPass(double timeSeconds, const VolumeParams& params,
                                     int targetWidth, int targetHeight) {
    if (!stringsProgram_ || !stringsProgram_->isValid()) return;
    if (params.vizStyle != VizStyle::Strings) return;
    const int segCount = std::clamp(params.stringSegCount, 0, kMaxStringSegments);
    if (segCount <= 0) return;

    struct StringVertex {
        float seg[4];
        float corner[2];
        float meta[4];  // slot, family, u0, u1
    };
    static constexpr float kCorners[6][2] = {
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f},
        {0.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
    };
    std::vector<StringVertex> verts;
    verts.reserve(static_cast<std::size_t>(segCount) * 6);
    for (int i = 0; i < segCount; ++i) {
        const auto& sg = params.stringSegments[static_cast<std::size_t>(i)];
        for (const auto& c : kCorners) {
            StringVertex v{};
            v.seg[0] = sg.x0; v.seg[1] = sg.y0; v.seg[2] = sg.x1; v.seg[3] = sg.y1;
            v.corner[0] = c[0]; v.corner[1] = c[1];
            v.meta[0] = sg.speaker; v.meta[1] = sg.family; v.meta[2] = sg.u0; v.meta[3] = sg.u1;
            verts.push_back(v);
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, targetWidth, targetHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);

    stringsProgram_->use();
    stringsProgram_->set2f("uRes", static_cast<float>(targetWidth), static_cast<float>(targetHeight));
    stringsProgram_->set1f("uTime", static_cast<float>(timeSeconds));
    stringsProgram_->set1fv("uSpeakerEnergy", kMaxSpeakers, params.speakerEnergy.data());
    stringsProgram_->set1fv("uSpeakerFreq", kMaxSpeakers, params.speakerFreq.data());

    glBindVertexArray(stringsVao_);
    glBindBuffer(GL_ARRAY_BUFFER, stringsVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(StringVertex)),
                 verts.data(), GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(StringVertex),
                          reinterpret_cast<const void*>(offsetof(StringVertex, seg)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(StringVertex),
                          reinterpret_cast<const void*>(offsetof(StringVertex, corner)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(StringVertex),
                          reinterpret_cast<const void*>(offsetof(StringVertex, meta)));
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts.size()));
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
    glBindVertexArray(vao_);  // 恢复全屏三角形 VAO，供 pass 2 tonemap 使用
}

void VolumeRenderer::render(int width, int height, double timeSeconds,
                            const VolumeParams& params) {
    if (!ready_ || width <= 0 || height <= 0) return;

    // 开发期热重载：必须在 GL 线程、且在 use() 之前完成。
    pollShaderReload(timeSeconds);

    // 渲染目标上限：112 步在 4K 上太慢，超过阈值就降采样。
    const double pixels = static_cast<double>(width) * static_cast<double>(height);
    double scale =
        pixels > kMaxRenderPixels ? std::sqrt(kMaxRenderPixels / pixels) : 1.0;
    const int rw = std::max(1, static_cast<int>(static_cast<double>(width) * scale));
    const int rh = std::max(1, static_cast<int>(static_cast<double>(height) * scale));

    if (rw != targetWidth_ || rh != targetHeight_) {
        if (!createTarget(rw, rh)) return;
    }

    // 保存调用方状态：JUCE 可能正渲染到自己的 FBO，SDK 的宿主也可能绑定了 FBO。
    GLint previousFbo = 0;
    GLint previousViewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, previousViewport);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(vao_);

    // ---- pass 1: 体积（HDR）----
    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, targetWidth_, targetHeight_);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    volumeProgram_->use();

    volumeProgram_->set2f("uRes", static_cast<float>(targetWidth_),
                          static_cast<float>(targetHeight_));
    volumeProgram_->set1f("uTime", static_cast<float>(timeSeconds));
    volumeProgram_->set3f("uRoom", static_cast<float>(Theme::roomHalfRight),
                          static_cast<float>(Theme::roomHalfUp),
                          static_cast<float>(Theme::roomHalfFront));

    volumeProgram_->set1f("uCamYaw", params.cameraYaw);
    volumeProgram_->set1f("uCamPitch", params.cameraPitch);
    volumeProgram_->set1f("uCamDist", params.cameraDistance);

    volumeProgram_->set3f("uPosA", params.posA.x, params.posA.y, params.posA.z);
    volumeProgram_->set1f("uEnergyA", params.energyA);
    volumeProgram_->set1f("uDiffusion", params.diffusion);
    volumeProgram_->set1f("uCorr", params.correlation);
    volumeProgram_->set1f("uFreq", params.freq);
    volumeProgram_->set1f("uWet", params.wet);

    volumeProgram_->set3f("uPosB", params.posB.x, params.posB.y, params.posB.z);
    volumeProgram_->set1f("uEnergyB", params.energyB);

    const int speakerCount = std::clamp(params.speakerCount, 0, kMaxSpeakers);
    volumeProgram_->set1i("uSpeakerCount", speakerCount);

    // vec3[16] 必须用 glUniform3fv。
    std::vector<GLfloat> speakerData(static_cast<std::size_t>(kMaxSpeakers) * 3, 0.0f);
    for (int i = 0; i < speakerCount; ++i) {
        const auto& s = params.speakers[static_cast<std::size_t>(i)];
        speakerData[static_cast<std::size_t>(i) * 3 + 0] = s.x;
        speakerData[static_cast<std::size_t>(i) * 3 + 1] = s.y;
        speakerData[static_cast<std::size_t>(i) * 3 + 2] = s.z;
    }
    volumeProgram_->set3fv("uSpeakers", kMaxSpeakers, speakerData.data());

    // 逐扬声器活动度：0 = 没出声（只留暗光点，不画射线），1 = 全亮。
    volumeProgram_->set1fv("uSpeakerEnergy", kMaxSpeakers, params.speakerEnergy.data());
    volumeProgram_->set1f("uLfeEnergy", params.lfeEnergy);

    // LFE 瞬态：每个脉冲的年龄与强度，shader 据此画一圈独立的扩散波。
    const int lfePulseCount =
        std::clamp(params.lfePulseCount, 0, static_cast<int>(luminous::kMaxLfePulses));
    std::array<GLfloat, luminous::kMaxLfePulses> lfePulseAge{};
    std::array<GLfloat, luminous::kMaxLfePulses> lfePulseAmp{};
    for (int i = 0; i < lfePulseCount; ++i) {
        lfePulseAge[static_cast<std::size_t>(i)] =
            params.lfePulses[static_cast<std::size_t>(i)].ageSeconds;
        lfePulseAmp[static_cast<std::size_t>(i)] =
            params.lfePulses[static_cast<std::size_t>(i)].strength;
    }
    volumeProgram_->set1i("uLfePulseCount", lfePulseCount);
    volumeProgram_->set1fv("uLfePulseAge", luminous::kMaxLfePulses, lfePulseAge.data());
    volumeProgram_->set1fv("uLfePulseAmp", luminous::kMaxLfePulses, lfePulseAmp.data());

    // 喷射物：0 = 关闭，1 = 粒子束，2 = 波形体。波形按扬声器槽位平铺，每只 16 点。
    volumeProgram_->set1i("uJetStyle", static_cast<int>(params.jetStyle));
    std::array<GLfloat, kMaxSpeakers * kWaveformPoints> waveData{};
    for (int i = 0; i < kMaxSpeakers; ++i) {
        for (int p = 0; p < kWaveformPoints; ++p) {
            waveData[static_cast<std::size_t>(i * kWaveformPoints + p)] =
                params.speakerWaveform[static_cast<std::size_t>(i)]
                                      [static_cast<std::size_t>(p)];
        }
    }
    volumeProgram_->set1fv("uSpeakerWave", kMaxSpeakers * kWaveformPoints, waveData.data());

    // 信号驱动球簇：pos = (xyz, 半径)，data = (能量, 频率, 种子, 分区)。
    const int beadCount = std::clamp(params.beadCount, 0, kMaxBeads);
    volumeProgram_->set1i("uBeadCount", beadCount);
    std::array<GLfloat, kMaxBeads * 4> beadPos{};
    std::array<GLfloat, kMaxBeads * 4> beadData{};
    std::array<GLfloat, kMaxBeads> beadFocus{};
    for (int i = 0; i < beadCount; ++i) {
        const auto& bead = params.beads[static_cast<std::size_t>(i)];
        const auto o = static_cast<std::size_t>(i) * 4;
        beadPos[o + 0] = bead.pos.x;
        beadPos[o + 1] = bead.pos.y;
        beadPos[o + 2] = bead.pos.z;
        beadPos[o + 3] = bead.radius;
        beadData[o + 0] = bead.energy;
        beadData[o + 1] = bead.freq;
        beadData[o + 2] = bead.seed;
        beadData[o + 3] = bead.family;
        beadFocus[static_cast<std::size_t>(i)] = bead.focus;
    }
    volumeProgram_->set4fv("uBeadPos", kMaxBeads, beadPos.data());
    volumeProgram_->set4fv("uBeadData", kMaxBeads, beadData.data());
    volumeProgram_->set1fv("uBeadFocus", kMaxBeads, beadFocus.data());
    volumeProgram_->set1f("uBeadSubject", params.subjectFocus);

    // M20 前墙视频：绑定到纹理单元 1（单元 0 留给 pass 2 的场景纹理）。
    const bool videoOn = params.videoWallEnabled && params.videoTexture != 0 && params.videoWidth > 0 &&
                         params.videoHeight > 0;
    volumeProgram_->set1i("uVideoEnabled", videoOn ? 1 : 0);
    volumeProgram_->set1f("uVideoAspect", videoOn ? static_cast<float>(params.videoWidth) /
                                                        static_cast<float>(params.videoHeight)
                                                  : 16.0f / 9.0f);
    volumeProgram_->set1i("uVideoTex", 1);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, videoOn ? static_cast<GLuint>(params.videoTexture) : 0);
    glActiveTexture(GL_TEXTURE0);

    // M21 新视图：风格路由 + 逐扬声器谱质心 + 声波池历史 + 金丝声弦线段。
    volumeProgram_->set1i("uVizStyle", static_cast<int>(params.vizStyle));
    volumeProgram_->set1fv("uSpeakerFreq", kMaxSpeakers, params.speakerFreq.data());

    std::array<GLfloat, kMaxSpeakers * kSpeakerHistorySamples> histData{};
    for (int i = 0; i < kMaxSpeakers; ++i) {
        for (int h = 0; h < kSpeakerHistorySamples; ++h) {
            histData[static_cast<std::size_t>(i * kSpeakerHistorySamples + h)] =
                params.speakerHistory[static_cast<std::size_t>(i)][static_cast<std::size_t>(h)];
        }
    }
    volumeProgram_->set1fv("uSpeakerHist", kMaxSpeakers * kSpeakerHistorySamples,
                          histData.data());
    volumeProgram_->set1f("uHistWindow", params.historyWindowSec);

    glDrawArrays(GL_TRIANGLES, 0, 3);

    // 解绑视频纹理单元，避免污染后续调用方状态
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);

    // M21 金丝声弦：叠加独立的屏幕空间几何 pass（只覆盖线段周围的细四边形）
    drawStringsPass(timeSeconds, params, targetWidth_, targetHeight_);

    // ---- pass 2: 色调映射 ----
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
    glViewport(0, 0, width, height);

    // 先铺主题底色：万一 tonemap 因驱动问题没画出来，也不会是刺眼的白屏。
    glClearColor(Theme::bgR, Theme::bgG, Theme::bgB, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    tonemapProgram_->use();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, sceneTexture_);
    tonemapProgram_->set1i("uScene", 0);
    tonemapProgram_->set1f("uExposure", params.exposure);

    glDrawArrays(GL_TRIANGLES, 0, 3);

    // ---- 还原调用方状态 ----
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2],
               previousViewport[3]);
}

} // namespace luminous::render
