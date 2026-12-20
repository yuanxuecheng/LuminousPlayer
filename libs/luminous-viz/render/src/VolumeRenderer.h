#pragma once
// ============================================================================
// Luminous/Render/VolumeRenderer.h — 体积雾渲染器（桌面 GL 3.3 core）
//
// 生命周期必须严格绑定 GL 上下文：
//   上下文激活后           → initialise()
//   每次绘制               → render()
//   上下文销毁之前         → release()
//
// 所有方法都要求在 GL 上下文已激活的线程上调用。渲染器本身**不持有**
// juce::OpenGLContext：插件壳 / standalone 用 JUCE 的上下文，M7 的嵌入 SDK
// 用宿主自己的上下文，两者共用同一份实现（没有第二套渲染路径）。
// ============================================================================

#include "VolumeParams.h"

#include <juce_opengl/juce_opengl.h>

#include <memory>
#include <string>

namespace luminous::render {

class GlProgram;

class VolumeRenderer {
public:
    VolumeRenderer();
    ~VolumeRenderer();

    /// 编译 shader、创建 VAO/VBO。要求当前线程已有激活的 GL 3.3 上下文。
    /// 失败时 lastError() 给出可读原因。
    bool initialise();

    /// 释放全部 GL 资源。要求当前有 GL 上下文；可重复调用。
    void release();

    bool isReady() const noexcept { return ready_; }
    const juce::String& lastError() const noexcept { return lastError_; }

    /// 当前 HDR 渲染目标是否真的拿到了浮点格式（否则已降级为 RGBA8）。
    bool isHdr() const noexcept { return hdr_; }

    /// 开发期热重载开关（默认开启）。关闭后只用内嵌 shader。
    void setShaderHotReload(bool enabled) noexcept { hotReload_ = enabled; }

    /// 成功重编译的次数（HUD 用来确认热重载生效）。
    int reloadCount() const noexcept { return reloadCount_; }

    /// 当前正在使用的 shader 目录；为空表示用内嵌资源。
    const juce::File& shaderDirectory() const noexcept { return shaderDir_; }

    /// 显式指定 shader 目录（SDK 用）。空字符串 = 按默认规则解析。
    /// 目录不存在时回落到默认规则；下一次 initialise() 生效。
    void setShaderDirectory(const juce::String& path) { shaderDirOverride_ = path; }

    /// 渲染一帧到**当前绑定的帧缓冲**。调用方负责在渲染后交换缓冲。
    /// width/height 是输出像素尺寸（已含 DPI 缩放）。
    void render(int width, int height, double timeSeconds, const VolumeParams& params);

    /// 渲染目标分辨率上限（像素总数）。超过时内部降采样，
    /// 因为 112 步 raymarching 在 4K 上会明显掉帧。
    static constexpr double kMaxRenderPixels = 2.2e6;

private:
    bool buildPrograms();
    void pollShaderReload(double nowSeconds);
    void drawStringsPass(double timeSeconds, const VolumeParams& params,
                         int targetWidth, int targetHeight);
    void drawAuroraPass(double timeSeconds, const VolumeParams& params,
                        int targetWidth, int targetHeight);
    bool createTarget(int width, int height);
    void destroyTarget();

    std::unique_ptr<GlProgram> volumeProgram_;
    std::unique_ptr<GlProgram> tonemapProgram_;
    std::unique_ptr<GlProgram> stringsProgram_;
    std::unique_ptr<GlProgram> auroraProgram_;

    /// core profile 要求必须绑定 VAO 才能 drawArrays；内容为空即可
    /// （顶点由 gl_VertexID 生成，不需要任何顶点缓冲）。
    unsigned int vao_ = 0;
    unsigned int stringsVao_ = 0;
    unsigned int stringsVbo_ = 0;
    unsigned int auroraVao_ = 0;
    unsigned int auroraVbo_ = 0;
    unsigned int fbo_ = 0;
    unsigned int sceneTexture_ = 0;

    int targetWidth_ = 0;
    int targetHeight_ = 0;

    bool hdr_ = true;
    bool ready_ = false;
    juce::String lastError_;

    // ---- 开发期热重载 ----
    juce::File shaderDir_;                       ///< 空 = 用内嵌资源
    juce::String shaderDirOverride_;             ///< SDK 显式指定；空 = 默认规则
    juce::int64 shaderMtimes_[7] = {0, 0, 0, 0, 0, 0, 0}; ///< vert / volume / tonemap / strings.vert / strings.frag / aurora.vert / aurora.frag
    double lastReloadCheck_ = -1.0;
    bool hotReload_ = true;
    int reloadCount_ = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VolumeRenderer)
};

} // namespace luminous::render
