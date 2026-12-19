#pragma once
// ============================================================================
// Luminous/Render/RenderCoreGl.h — 渲染核心的空间约定（不含任何 GL/JUCE 类型）
//
// 职责：把核心层的 Louduck 口径（X右/Y前/Z上）转换到渲染空间
//       （Y-up、+Z 深入屏幕）。
//
// 该转换是全工程唯一允许出现的口径转换点，见 WORKPLAN.md 2.2。
// 与 GL 上下文相关的工具放在 GlBackend.h，保持本文件可在无 JUCE 环境编译。
// ============================================================================

#include <luminous/Geometry.h>

#include <algorithm>

namespace luminous::render {

/// 渲染空间（GL 相机空间口径）中的三维点/向量。
struct GlVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

/// 核心空间 → 渲染空间。纯轴重排，**不取负号**。
///
///   核心 +X（右）→ 渲染 +X（屏幕右）
///   核心 +Z（上）→ 渲染 +Y（上）
///   核心 +Y（前）→ 渲染 +Z（深入屏幕）
///
/// 该映射行列式为 -1：渲染空间本身是左手系（Z 指向屏幕内），
/// 纯体积渲染不受影响；若将来引入法线光照需重新审视。
constexpr GlVec3 toGlSpace(const Vec3& p) {
    return {static_cast<float>(p.x),
            static_cast<float>(p.z),
            static_cast<float>(p.y)};
}

/// 渲染空间 → 核心空间（toGlSpace 的逆）。
constexpr Vec3 fromGlSpace(const GlVec3& p) {
    return {static_cast<double>(p.x),
            static_cast<double>(p.z),
            static_cast<double>(p.y)};
}

/// 应用主题常量（与沙盒 sandbox/index.html 保持一致，避免两处硬编码漂移）。
struct Theme {
    // 与 LuminousPlayer 暖黑金 UI（Theme.h 的 bgDeep #050403）对齐；
    // 原 Luminous 沙盒的冷蓝底色不再用于播放器。
    static constexpr float bgR = 0.0196f;  // #050403
    static constexpr float bgG = 0.0157f;
    static constexpr float bgB = 0.0118f;

    // 房间半尺寸（米），按核心空间轴命名：X 右 / Y 前 / Z 上。
    // 即 5.0(宽) × 5.0(深) × 3.0(高)。
    static constexpr double roomHalfRight = 2.5;  // X
    static constexpr double roomHalfFront = 2.5;  // Y
    static constexpr double roomHalfUp    = 1.5;  // Z
};

/// 帧率统计：一阶低通平滑，约 0.5s 时间常数。
class FrameTimer {
public:
    /// 每帧调用一次（传入单调时钟秒数），返回平滑后的帧率。
    double tick(double nowSeconds) {
        if (last_ < 0.0) {
            last_ = nowSeconds;
            return fps_;
        }
        const double dt = nowSeconds - last_;
        last_ = nowSeconds;
        if (dt <= 0.0) return fps_;
        const double alpha = std::clamp(dt / 0.5, 0.0, 1.0);
        fps_ = (1.0 - alpha) * fps_ + alpha * (1.0 / dt);
        ++frames_;
        return fps_;
    }

    double fps() const { return fps_; }
    long long frames() const { return frames_; }
    void reset() { last_ = -1.0; fps_ = 0.0; frames_ = 0; }

private:
    double last_ = -1.0;
    double fps_ = 0.0;
    long long frames_ = 0;
};

} // namespace luminous::render
