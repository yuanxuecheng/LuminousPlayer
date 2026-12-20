#version 330 core
// ============================================================================
// Luminous · 色调映射 pass（M22：带屏幕空间泛光）
//
// 体积/几何 pass 输出 HDR（可能远大于 1）。先做一轮小半径多抽样亮部模糊，
// 让极光丝幕、水波高光、光柱的辉光自然溢出房间轮廓，再 ACES 压缩 + gamma。
// uBloom = 0 时与原版完全一致（体积多球保持不动）。
// ============================================================================

in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uScene;
uniform float uExposure;
uniform float uBloom;
uniform vec2 uTexel; // 1 / 场景纹理分辨率

// ACES 近似（Narkowicz 2015）
vec3 aces(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

// 亮部提取：软膝阈值，只让高亮部分进入泛光，避免整幅画面发灰。
vec3 brightPart(vec3 c) {
    float l = max(max(c.r, c.g), c.b);
    float w = max(l - 0.98, 0.0) / max(l + 0.22, 1e-4);
    // 偏暖的亮部提取，保持暖黑金气质，避免泛光把金色洗成白雾
    vec3 tint = vec3(1.02, 0.92, 0.80);
    return c * w * tint;
}

void main() {
    vec3 scene = texture(uScene, vUv).rgb * uExposure;
    vec3 total = scene;

    if (uBloom > 0.001) {
        // 8 方向 × 2 个半径（近环 + 远环）共 17 次采样。
        // 大半径在 1366×768 下约 20px，足以让光晕越出墙框，同时控制核显开销。
        const vec2 kDirs[8] = vec2[8](
            vec2( 1.000,  0.000), vec2( 0.707,  0.707),
            vec2( 0.000,  1.000), vec2(-0.707,  0.707),
            vec2(-1.000,  0.000), vec2(-0.707, -0.707),
            vec2( 0.000, -1.000), vec2( 0.707, -0.707));
        vec3 bloom = brightPart(scene) * 0.30;
        for (int i = 0; i < 8; ++i) {
            vec2 d = kDirs[i];
            bloom += brightPart(texture(uScene, vUv + d * uTexel * vec2(7.0, 7.0)).rgb * uExposure) * 0.080;
            bloom += brightPart(texture(uScene, vUv + d * uTexel * vec2(19.0, 19.0)).rgb * uExposure) * 0.040;
        }
        bloom *= 1.0 / 1.26;
        total += bloom * uBloom;
    }

    vec3 ldr = aces(total);
    ldr = pow(ldr, vec3(1.0 / 2.2));

    // 轻微暗角
    vec2 q = vUv - 0.5;
    ldr *= 1.0 - 0.28 * dot(q, q);

    fragColor = vec4(ldr, 1.0);
}