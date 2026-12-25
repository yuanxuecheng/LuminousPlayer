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
constexpr const char* kAuroraVertFile = "aurora.vert";
constexpr const char* kAuroraFragFile = "aurora.frag";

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

    const juce::String auroraVertSource =
        readShaderFile(shaderDir_, kAuroraVertFile, luminous_shaders::aurora_vert,
                       luminous_shaders::aurora_vertSize);
    const juce::String auroraFragSource =
        readShaderFile(shaderDir_, kAuroraFragFile, luminous_shaders::aurora_frag,
                       luminous_shaders::aurora_fragSize);
    auto aurora = std::make_unique<GlProgram>();
    if (!aurora->build(auroraVertSource.toRawUTF8(), auroraFragSource.toRawUTF8(), error)) {
        lastError_ = juce::String("aurora program: ") + juce::String(error);
        return false;
    }

    volumeProgram_ = std::move(volume);
    tonemapProgram_ = std::move(tonemap);
    stringsProgram_ = std::move(strings);
    auroraProgram_ = std::move(aurora);
    lastError_.clear();
    return true;
}

void VolumeRenderer::pollShaderReload(double nowSeconds) {
    if (!hotReload_ || shaderDir_ == juce::File() || !ready_) return;

    // 每 0.4s 查一次修改时间即可；改文件后 1 秒内必然生效。
    if (lastReloadCheck_ >= 0.0 && nowSeconds - lastReloadCheck_ < 0.4) return;
    lastReloadCheck_ = nowSeconds;

    constexpr int kShaderFileCount = 7;
    const juce::int64 times[kShaderFileCount] = {
        modificationTime(shaderDir_, kVertexFile),
        modificationTime(shaderDir_, kVolumeFile),
        modificationTime(shaderDir_, kTonemapFile),
        modificationTime(shaderDir_, kStringsVertFile),
        modificationTime(shaderDir_, kStringsFragFile),
        modificationTime(shaderDir_, kAuroraVertFile),
        modificationTime(shaderDir_, kAuroraFragFile),
    };

    // 第一次只建立基准，不触发重编译。
    bool baselineEmpty = true;
    for (int i = 0; i < kShaderFileCount; ++i) baselineEmpty = baselineEmpty && (shaderMtimes_[i] == 0);
    if (baselineEmpty) {
        for (int i = 0; i < kShaderFileCount; ++i) shaderMtimes_[i] = times[i];
        return;
    }

    bool changed = false;
    for (int i = 0; i < kShaderFileCount; ++i) changed = changed || (times[i] != shaderMtimes_[i]);
    if (!changed) return;

    juce::Logger::writeToLog("shader: change detected, rebuilding");

    // 失败时保留旧程序继续渲染；不更新基准，下次轮询会再试。
    if (!buildPrograms()) {
        juce::Logger::writeToLog("shader: rebuild FAILED, keeping previous program — " +
                                 lastError_);
        return;
    }

    for (int i = 0; i < kShaderFileCount; ++i) shaderMtimes_[i] = times[i];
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

    if (!glContextSupportsModernPipeline()) {
        // 典型场景：Windows 只装了 "Microsoft 基本显示适配器"（GDI Generic，OpenGL 1.1），
        // glCreateShader 等入口为空；若继续编译 shader 会直接跳到地址 0 崩溃（0xc0000005）。
        lastError_ = "OpenGL 3.3+ required (need a working GPU driver); current: " + describeGlContext();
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
    // M22 极光丝幕几何 pass 的 VAO/VBO
    glGenVertexArrays(1, &auroraVao_);
    glGenBuffers(1, &auroraVbo_);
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
    if (auroraVao_ != 0) {
        glDeleteVertexArrays(1, &auroraVao_);
        auroraVao_ = 0;
    }
    if (auroraVbo_ != 0) {
        glDeleteBuffers(1, &auroraVbo_);
        auroraVbo_ = 0;
    }

    if (volumeProgram_) volumeProgram_->release();
    if (tonemapProgram_) tonemapProgram_->release();
    if (stringsProgram_) stringsProgram_->release();
    if (auroraProgram_) auroraProgram_->release();
    volumeProgram_.reset();
    tonemapProgram_.reset();
    stringsProgram_.reset();
    auroraProgram_.reset();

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

// M22 声幕极光：世界空间 3D 丝幕几何 pass。
// 每只活动音箱生成 4 条由三次贝塞尔脊线撑开的曲面纱幕：从扬声器出发，
// 向上翻卷成天花顶篷、横向扫过房间、向下垂落到池面，并沿宽度方向做褶皱
// 与轻微扭转。片元着色器在 (u,v) 幕面坐标里画丝绸褶皱/细丝/流光和碎边，
// 以加法混合写入 HDR FBO，再由 tonemap 的泛光把辉光散到墙框之外。
void VolumeRenderer::drawAuroraPass(double timeSeconds, const VolumeParams& params,
                                    int targetWidth, int targetHeight) {
    if (!auroraProgram_ || !auroraProgram_->isValid()) return;
    if (params.vizStyle != VizStyle::Aurora) return;
    const int speakerCount = std::clamp(params.speakerCount, 0, kMaxSpeakers);
    if (speakerCount <= 0) return;

    int activeCount = 0;
    for (int s = 0; s < speakerCount; ++s) {
        if (params.speakerEnergy[static_cast<std::size_t>(s)] > 0.012f) ++activeCount;
    }
    if (activeCount <= 0) return;

    struct AuroraVertex {
        float pos[3];
        float uv[2];
        float meta[4]; // slot, family, seed, ribbonIndex
    };
    struct V3 {
        float x, y, z;
    };
    const auto add = [](V3 a, V3 b) { return V3{a.x + b.x, a.y + b.y, a.z + b.z}; };
    const auto sub = [](V3 a, V3 b) { return V3{a.x - b.x, a.y - b.y, a.z - b.z}; };
    const auto mul = [](V3 a, float k) { return V3{a.x * k, a.y * k, a.z * k}; };
    const auto dot3 = [](V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const auto cross3 = [](V3 a, V3 b) {
        return V3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const auto len3 = [](V3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); };
    const auto norm3 = [&](V3 a) {
        const float l = len3(a);
        return l > 1e-5f ? mul(a, 1.0f / l) : V3{0.0f, 1.0f, 0.0f};
    };
    const auto clampf = [](float x, float lo, float hi) { return std::max(lo, std::min(hi, x)); };
    const auto bez = [](V3 p0, V3 p1, V3 p2, V3 p3, float t) {
        const float it = 1.0f - t;
        const float b0 = it * it * it;
        const float b1 = 3.0f * it * it * t;
        const float b2 = 3.0f * it * t * t;
        const float b3 = t * t * t;
        return V3{p0.x * b0 + p1.x * b1 + p2.x * b2 + p3.x * b3,
                  p0.y * b0 + p1.y * b1 + p2.y * b2 + p3.y * b3,
                  p0.z * b0 + p1.z * b1 + p2.z * b2 + p3.z * b3};
    };
    const auto bezTan = [](V3 p0, V3 p1, V3 p2, V3 p3, float t) {
        const float it = 1.0f - t;
        const float c0 = 3.0f * it * it;
        const float c1 = 6.0f * it * t;
        const float c2 = 3.0f * t * t;
        return V3{(p1.x - p0.x) * c0 + (p2.x - p1.x) * c1 + (p3.x - p2.x) * c2,
                  (p1.y - p0.y) * c0 + (p2.y - p1.y) * c1 + (p3.y - p2.y) * c2,
                  (p1.z - p0.z) * c0 + (p2.z - p1.z) * c1 + (p3.z - p2.z) * c2};
    };
    auto hash01 = [](float n) {
        const float v = std::sin(n * 12.9898f + 4.1414f) * 43758.5453f;
        return v - std::floor(v);
    };

    const float Rx = static_cast<float>(Theme::roomHalfRight);
    const float Ry = static_cast<float>(Theme::roomHalfUp);
    const float Rz = static_cast<float>(Theme::roomHalfFront);
    const float tm = static_cast<float>(timeSeconds);
    constexpr float kPi = 3.14159265f;
    constexpr float kUpX = 0.0f, kUpY = 1.0f, kUpZ = 0.0f;
    const V3 up{kUpX, kUpY, kUpZ};
    const int kSeg = 20;
    const auto clampV = [&](V3 p) {
        return V3{clampf(p.x, -Rx * 0.86f, Rx * 0.86f),
                  clampf(p.y, -Ry + 0.04f, Ry - 0.06f),
                  clampf(p.z, -Rz * 0.86f, Rz * 0.86f)};
    };
    const auto lerp3 = [](V3 a, V3 b, float t) {
        return V3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    };
    // 声道越多越克制：单/双声道给 4 片大扇面铺满房间，多声道全开时每只只留
    // “主帆 + 下落幕”两片，避免丝幕挤在中央糊成一片。
    const int ribbonLimit = activeCount <= 2 ? 4 : (activeCount <= 6 ? 3 : 2);

    std::vector<AuroraVertex> verts;
    verts.reserve(static_cast<std::size_t>(activeCount) * 4u * kSeg * 12u);

    for (int s = 0; s < speakerCount; ++s) {
        const float lvl = clampf(params.speakerEnergy[static_cast<std::size_t>(s)], 0.0f, 1.0f);
        if (lvl < 0.012f) continue;
        const auto& g = params.speakers[static_cast<std::size_t>(s)];
        const V3 sp{g.x, g.y, g.z};
        const float sf = clampf(params.speakerFreq[static_cast<std::size_t>(s)], 0.0f, 1.0f);
        const bool top = g.y > 0.55f;
        const int family = top ? 2 : (g.z > 0.30f ? 0 : 1);
        const float seed = hash01(static_cast<float>(s) * 1.73f + 0.37f);
        const float sgn = ((s & 1) == 0) ? 1.0f : -1.0f;

        V3 inward{-g.x, 0.0f, -g.z};
        float hl = len3(inward);
        if (hl < 0.12f) {
            inward = V3{0.0f, 0.0f, -1.0f};
            hl = 1.0f;
        }
        inward = mul(inward, 1.0f / hl);
        const V3 side = norm3(cross3(inward, up));

        for (int k = 0; k < ribbonLimit; ++k) {
            const float a1 = hash01(static_cast<float>(s) * 3.7f + static_cast<float>(k) * 7.1f + 0.5f) * 2.0f - 1.0f;
            const float a2 = hash01(static_cast<float>(s) * 5.3f + static_cast<float>(k) * 2.9f + 1.7f) * 2.0f - 1.0f;
            const float a3 = hash01(static_cast<float>(s) * 9.1f + static_cast<float>(k) * 4.3f + 2.9f) * 2.0f - 1.0f;

            // 每片丝幕是一张从扬声器根部展开的 3D 扇面：A 边与 B 边分别沿两条三次贝塞尔曲线
            // 伸向房间里的远端目标（天花/对面/地面），中间平滑过渡，因此整片丝绸像锥形
            // 纱幔一样从音箱扇形撑开，而不是一根等宽飘带。
            V3 p0{}, A1{}, A2{}, A3{}, B1{}, B2{}, B3{};
            if (!top) {
                if (k == 0) {
                    // 主帆：上缘翻上天花，下缘垂向池面，整片纱幕从墙面音箱向房间中间撑开
                    p0 = add(sp, add(mul(inward, 0.04f), mul(up, 0.02f)));
                    A3 = clampV(V3{g.x * 0.22f + inward.x * 1.35f + side.x * (0.55f * sgn + 0.55f * a1)
                                       + 0.15f * std::sin(tm * 0.28f + s),
                                   Ry - 0.08f,
                                   g.z * 0.22f + inward.z * 1.35f + side.z * (0.55f * sgn + 0.55f * a1)
                                       + 0.15f * std::cos(tm * 0.26f + s)});
                    B3 = clampV(V3{g.x * 0.28f + inward.x * 1.00f + side.x * (0.35f * sgn + 0.45f * a2),
                                   -Ry + 0.05f,
                                   g.z * 0.28f + inward.z * 1.00f + side.z * (0.35f * sgn + 0.45f * a2)});
                    A1 = clampV(add(add(sp, mul(inward, 0.55f)), add(mul(up, 0.60f), mul(side, 0.30f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.58f), add(mul(inward, 0.22f), mul(side, 0.35f * a3))));
                    B1 = clampV(add(add(sp, mul(inward, 0.48f)), add(mul(up, -0.38f), mul(side, 0.24f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.62f), mul(inward, 0.18f)));
                } else if (k == 1) {
                    // 天花顶篷：两条边都向上翻上房间远侧天花，形成横跨头顶的宽幅纱棚
                    p0 = add(sp, add(mul(inward, 0.05f), mul(up, 0.06f)));
                    A3 = clampV(V3{-g.x * 0.18f + inward.x * 1.55f + side.x * (0.85f * sgn + 0.45f * a1),
                                   Ry - 0.08f,
                                   g.z * 0.10f + inward.z * 1.55f + side.z * (0.85f * sgn + 0.45f * a1)});
                    B3 = clampV(V3{g.x * 0.10f + inward.x * 1.25f - side.x * (0.35f * sgn) + 0.55f * a2,
                                   Ry - 0.14f,
                                   g.z * 0.10f + inward.z * 1.25f - side.z * (0.35f * sgn) + 0.55f * a3});
                    A1 = clampV(add(add(sp, mul(inward, 0.55f)), add(mul(up, 0.62f), mul(side, 0.45f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.55f), add(mul(up, 0.06f), mul(side, 0.30f * a3))));
                    B1 = clampV(add(add(sp, mul(inward, 0.50f)), add(mul(up, 0.38f), mul(side, -0.35f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.58f), mul(up, 0.05f)));
                } else if (k == 2) {
                    // 对角纱幕：一边铺向地面中央，另一边绕向侧上方，形成斜向层叠
                    p0 = add(sp, mul(inward, 0.04f));
                    A3 = clampV(V3{g.x * 0.25f + inward.x * 1.20f + side.x * (0.70f * sgn + 0.40f * a1),
                                   -Ry + 0.05f,
                                   g.z * 0.25f + inward.z * 1.20f + side.z * (0.70f * sgn + 0.40f * a1)});
                    B3 = clampV(V3{g.x * 0.50f + side.x * (1.15f * sgn + 0.35f * a2) + inward.x * 0.45f,
                                   0.40f + 0.12f * std::sin(tm * 0.31f + s),
                                   g.z * 0.50f + side.z * (1.15f * sgn + 0.35f * a2) + inward.z * 0.45f});
                    A1 = clampV(add(add(sp, mul(inward, 0.55f)), add(mul(up, 0.25f), mul(side, 0.25f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.58f), add(mul(up, 0.20f), mul(inward, 0.15f))));
                    B1 = clampV(add(add(sp, mul(inward, 0.40f)), add(mul(up, 0.25f), mul(side, 0.85f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.56f), add(mul(side, 0.35f * sgn), mul(up, 0.15f))));
                } else {
                    // 环绕薄纱：从音箱沿房间侧面向外张开的宽幅扇面
                    p0 = add(sp, mul(inward, 0.03f));
                    A3 = clampV(V3{g.x * 0.45f + side.x * (1.35f * sgn + 0.30f * a1) + inward.x * 0.55f,
                                   0.95f + 0.12f * std::sin(tm * 0.27f + s),
                                   g.z * 0.45f + side.z * (1.35f * sgn + 0.30f * a1) + inward.z * 0.55f});
                    B3 = clampV(V3{g.x * 0.18f + inward.x * 1.55f - side.x * (0.55f * sgn) + 0.45f * a2,
                                   -0.35f + 0.10f * std::cos(tm * 0.24f + s),
                                   g.z * 0.18f + inward.z * 1.55f - side.z * (0.55f * sgn) + 0.45f * a2});
                    A1 = clampV(add(add(sp, mul(inward, 0.45f)), add(mul(up, 0.35f), mul(side, 0.80f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.55f), add(mul(up, 0.25f), mul(side, 0.25f * sgn))));
                    B1 = clampV(add(add(sp, mul(inward, 0.55f)), add(mul(up, -0.10f), mul(side, 0.45f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.60f), mul(inward, 0.20f)));
                }
            } else {
                if (k == 0) {
                    // 顶置主幕：从天花的顶置音箱向下倾泻成两米宽的垂帘，落到室内地面
                    p0 = add(sp, add(mul(inward, 0.03f), mul(up, -0.04f)));
                    A3 = clampV(V3{g.x * 0.20f + inward.x * 0.95f + side.x * (0.95f * sgn + 0.50f * a1),
                                   -Ry + 0.05f,
                                   g.z * 0.20f + inward.z * 0.95f + side.z * (0.95f * sgn + 0.50f * a1)});
                    B3 = clampV(V3{g.x * 0.05f + inward.x * 1.55f - side.x * (0.40f * sgn) + 0.55f * a2,
                                   -Ry + 0.05f,
                                   g.z * 0.05f + inward.z * 1.55f - side.z * (0.40f * sgn) + 0.55f * a2});
                    A1 = clampV(add(add(sp, mul(inward, 0.55f)), add(mul(up, -0.10f), mul(side, 0.40f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.56f), add(mul(inward, 0.32f), mul(up, -0.05f))));
                    B1 = clampV(add(add(sp, mul(inward, 0.75f)), add(mul(up, -0.22f), mul(side, -0.25f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.60f), add(mul(inward, 0.32f), mul(up, -0.05f))));
                } else if (k == 1) {
                    // 天花顶篷：从顶置音箱沿天花铺向对面和中心，像悬在头顶的大幅纱幔
                    p0 = add(sp, add(mul(inward, 0.04f), mul(up, -0.03f)));
                    A3 = clampV(V3{-g.x * 0.35f + a1 * 0.95f + inward.x * 0.35f,
                                   Ry - 0.08f,
                                   g.z * 0.15f + inward.z * 0.60f + a2 * 0.85f});
                    B3 = clampV(V3{g.x * 0.10f + inward.x * 1.75f + side.x * 0.80f * sgn + 0.35f * a3,
                                   Ry - 0.14f,
                                   g.z * 0.10f + inward.z * 1.75f + side.z * 0.80f * sgn + 0.35f * a3});
                    A1 = clampV(add(add(sp, mul(inward, 0.85f)), add(mul(up, -0.02f), mul(side, 0.40f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.58f), add(mul(up, 0.02f), mul(side, 0.25f * a1))));
                    B1 = clampV(add(add(sp, mul(inward, 0.55f)), add(mul(up, -0.02f), mul(side, 0.75f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.58f), add(mul(inward, 0.25f), mul(up, 0.02f))));
                } else if (k == 2) {
                    // 对角下落幕：一边落到远处地面，一边扫向房间另一侧中部
                    p0 = sp;
                    A3 = clampV(V3{g.x * 0.15f + inward.x * 1.25f + side.x * (0.75f * sgn + 0.45f * a1),
                                   -Ry + 0.05f,
                                   g.z * 0.15f + inward.z * 1.25f + side.z * (0.75f * sgn + 0.45f * a1)});
                    B3 = clampV(V3{-g.x * 0.20f + side.x * (1.00f * sgn + 0.40f * a2) + inward.x * 0.40f,
                                   0.35f + 0.10f * std::sin(tm * 0.30f + s),
                                   -g.z * 0.20f + side.z * (1.00f * sgn + 0.40f * a2) + inward.z * 0.40f});
                    A1 = clampV(add(add(sp, mul(inward, 0.60f)), add(mul(up, -0.15f), mul(side, 0.35f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.58f), add(mul(inward, 0.25f), mul(side, 0.25f * a3))));
                    B1 = clampV(add(add(sp, mul(inward, 0.50f)), add(mul(up, -0.10f), mul(side, 0.80f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.56f), add(mul(up, 0.15f), mul(side, 0.30f * sgn))));
                } else {
                    // 宽幅大幕：从顶置音箱斜铺到侧方与对面地面，单声道时也能撑满整个房间
                    p0 = sp;
                    A3 = clampV(V3{g.x * 0.25f + side.x * (1.15f * sgn + 0.40f * a1) + inward.x * 0.75f,
                                   0.55f + 0.12f * std::sin(tm * 0.25f + s),
                                   g.z * 0.25f + side.z * (1.15f * sgn + 0.40f * a1) + inward.z * 0.75f});
                    B3 = clampV(V3{-g.x * 0.35f + inward.x * 1.10f - side.x * (0.40f * sgn) + 0.55f * a2,
                                   -Ry + 0.08f,
                                   -g.z * 0.35f + inward.z * 1.10f - side.z * (0.40f * sgn) + 0.55f * a2});
                    A1 = clampV(add(add(sp, mul(inward, 0.65f)), add(mul(up, -0.08f), mul(side, 0.70f * sgn))));
                    A2 = clampV(add(lerp3(sp, A3, 0.55f), add(mul(up, 0.10f), mul(side, 0.25f * sgn))));
                    B1 = clampV(add(add(sp, mul(inward, 0.85f)), add(mul(up, -0.18f), mul(side, -0.25f * sgn))));
                    B2 = clampV(add(lerp3(sp, B3, 0.58f), add(mul(inward, 0.30f), mul(up, -0.05f))));
                }
            }

            // 采样扇面：cA 为 A 边、cB 为 B 边，v ∈ [-1, 1] 在两条边之间插值，
            // 整片纱幕在扬声器根部汇聚成一点、向远端展开成宽阔的丝绸曲面。
            std::vector<std::array<AuroraVertex, 3>> rows(static_cast<std::size_t>(kSeg + 1));
            for (int i = 0; i <= kSeg; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(kSeg);
                const V3 cA = bez(p0, A1, A2, A3, u);
                const V3 cB = bez(p0, B1, B2, B3, u);
                const V3 center = mul(add(cA, cB), 0.5f);
                const V3 span = sub(cA, cB);
                const V3 tanA = bezTan(p0, A1, A2, A3, u);
                const V3 tanB = bezTan(p0, B1, B2, B3, u);
                const V3 T = norm3(add(tanA, tanB));
                V3 across = span;
                if (len3(across) < 1e-4f) across = cross3(T, inward);
                across = norm3(across);
                V3 N = cross3(T, across);
                if (len3(N) < 0.06f) N = cross3(T, up);
                if (len3(N) < 0.06f) N = cross3(T, side);
                N = norm3(N);

                const float head = clampf(u / 0.16f, 0.0f, 1.0f);
                const float headSmooth = head * head * (3.0f - 2.0f * head);
                const float foldAmp = (0.10f + 0.10f * lvl) * headSmooth * std::sin(clampf(u, 0.0f, 1.0f) * kPi * 0.85f);
                const float foldPhase = u * (5.5f + 2.0f * sf) + seed * 5.0f - tm * (0.8f + 0.4f * sf);
                const V3 flutter = mul(N, 0.10f * u * std::sin(u * 4.2f - tm * 0.62f + seed * 3.0f + float(k) * 1.7f)
                                            * (0.3f + 0.7f * lvl));

                for (int j = 0; j < 3; ++j) {
                    const float v = static_cast<float>(j) - 1.0f;
                    const V3 basePos = add(center, mul(span, v * 0.5f));
                    const V3 pos = add(add(basePos, flutter),
                                       mul(N, foldAmp * std::sin(foldPhase + v * 1.3f) * (0.4f + 0.6f * headSmooth)));
                    AuroraVertex av{};
                    av.pos[0] = pos.x; av.pos[1] = pos.y; av.pos[2] = pos.z;
                    av.uv[0] = u; av.uv[1] = v;
                    av.meta[0] = static_cast<float>(s);
                    av.meta[1] = static_cast<float>(family);
                    av.meta[2] = seed;
                    av.meta[3] = static_cast<float>(k);
                    rows[static_cast<std::size_t>(i)][static_cast<std::size_t>(j)] = av;
                }
            }
            auto emit = [&verts](const AuroraVertex& v) { verts.push_back(v); };
            for (int i = 0; i < kSeg; ++i) {
                const auto& r0 = rows[static_cast<std::size_t>(i)];
                const auto& r1 = rows[static_cast<std::size_t>(i + 1)];
                for (int j = 0; j < 2; ++j) {
                    const auto& v00 = r0[static_cast<std::size_t>(j)];
                    const auto& v01 = r0[static_cast<std::size_t>(j + 1)];
                    const auto& v10 = r1[static_cast<std::size_t>(j)];
                    const auto& v11 = r1[static_cast<std::size_t>(j + 1)];
                    emit(v00); emit(v10); emit(v01);
                    emit(v01); emit(v10); emit(v11);
                }
            }
        }
    }
    if (verts.empty()) return;

    const float norm = 1.0f / (1.0f + 0.10f * static_cast<float>(std::max(0, activeCount - 1)));

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, targetWidth, targetHeight);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);

    auroraProgram_->use();
    auroraProgram_->set2f("uRes", static_cast<float>(targetWidth), static_cast<float>(targetHeight));
    auroraProgram_->set1f("uCamYaw", params.cameraYaw);
    auroraProgram_->set1f("uCamPitch", params.cameraPitch);
    auroraProgram_->set1f("uCamDist", params.cameraDistance);
    auroraProgram_->set1f("uTime", static_cast<float>(timeSeconds));
    auroraProgram_->set1f("uDiffusion", params.diffusion);
    auroraProgram_->set1f("uAuroraNorm", norm);
    auroraProgram_->set1fv("uSpeakerEnergy", kMaxSpeakers, params.speakerEnergy.data());
    auroraProgram_->set1fv("uSpeakerFreq", kMaxSpeakers, params.speakerFreq.data());

    glBindVertexArray(auroraVao_);
    glBindBuffer(GL_ARRAY_BUFFER, auroraVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(AuroraVertex)),
                 verts.data(), GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(AuroraVertex),
                          reinterpret_cast<const void*>(offsetof(AuroraVertex, pos)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(AuroraVertex),
                          reinterpret_cast<const void*>(offsetof(AuroraVertex, uv)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(AuroraVertex),
                          reinterpret_cast<const void*>(offsetof(AuroraVertex, meta)));
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts.size()));
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    glDisableVertexAttribArray(2);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
    glBindVertexArray(vao_);
}

void VolumeRenderer::render(int width, int height, double timeSeconds,
                            const VolumeParams& params) {
    if (!ready_ || width <= 0 || height <= 0) return;

    // 开发期热重载：必须在 GL 线程、且在 use() 之前完成。
    pollShaderReload(timeSeconds);

    // 渲染目标上限：112 步在 4K 上太慢，超过阈值就降采样；另支持调用方按设备能力
    // 主动设置 renderScale（播放期核显降分辨率渲染，tonemap 再放大到全视口）。
    const double pixels = static_cast<double>(width) * static_cast<double>(height);
    const double capScale =
        pixels > kMaxRenderPixels ? std::sqrt(kMaxRenderPixels / pixels) : 1.0;
    const double requestedScale =
        std::clamp(static_cast<double>(params.renderScale), 0.25, 1.0);
    const double scale = std::min(capScale, requestedScale);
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
    // 着色器以 vec4 打包存储（Apple GLSL 每数组元素按 vec4 占 4 个 uniform 组件），
    // 内存布局仍是连续的 4 个 float，直接按 vec4 数量上传即可。
    volumeProgram_->set4fv("uSpeakerWave", (kMaxSpeakers * kWaveformPoints) / 4, waveData.data());

    // 信号驱动球簇：pos = (xyz, 半径)，data = (能量, 频率, 种子, 分区)。
    const int beadCount = std::clamp(params.beadCount, 0, kMaxBeads);
    volumeProgram_->set1i("uBeadCount", beadCount);
    std::array<GLfloat, kMaxBeads * 4> beadPos{};
    std::array<GLfloat, kMaxBeads * 4> beadData{};
    std::array<GLfloat, kMaxBeads> beadFocus{};
    // 着色器单遍绘制：先输出次要球，再输出主体球（focus >= 0.35），
    // 既保持“主体最后叠在最上层”的原有语义，又把每像素球循环次数从 2× 降到 1×。
    int outIdx = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < beadCount; ++i) {
            const auto& bead = params.beads[static_cast<std::size_t>(i)];
            const bool subject = std::clamp(bead.focus, 0.0f, 1.0f) >= 0.35f;
            if ((pass == 1) != subject) continue;
            const auto o = static_cast<std::size_t>(outIdx) * 4;
            beadPos[o + 0] = bead.pos.x;
            beadPos[o + 1] = bead.pos.y;
            beadPos[o + 2] = bead.pos.z;
            beadPos[o + 3] = bead.radius;
            beadData[o + 0] = bead.energy;
            beadData[o + 1] = bead.freq;
            beadData[o + 2] = bead.seed;
            beadData[o + 3] = bead.family;
            beadFocus[static_cast<std::size_t>(outIdx)] = bead.focus;
            ++outIdx;
        }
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
    volumeProgram_->set4fv("uSpeakerHist", (kMaxSpeakers * kSpeakerHistorySamples) / 4,
                           histData.data());
    volumeProgram_->set1f("uHistWindow", params.historyWindowSec);

    glDrawArrays(GL_TRIANGLES, 0, 3);

    // 解绑视频纹理单元，避免污染后续调用方状态
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);

    // 仅体积多球走 3D 渲染；声场分析由 2D 仪表盘叠加层绘制。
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
    // 旧三套艺术化视图已移除，体积多球保持不泛光。
    const float bloom = 0.0f;
    tonemapProgram_->set1f("uBloom", bloom);
    tonemapProgram_->set2f("uTexel", 1.0f / static_cast<float>(targetWidth_),
                          1.0f / static_cast<float>(targetHeight_));

    glDrawArrays(GL_TRIANGLES, 0, 3);

    // ---- 还原调用方状态 ----
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2],
               previousViewport[3]);
}

} // namespace luminous::render
