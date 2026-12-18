#version 330 core
// ============================================================================
// Luminous · 色调映射 pass
//
// 体积 pass 输出的是 HDR（可能远大于 1），必须经 ACES 压缩后再 gamma 编码，
// 否则高亮区域直接裁切成死白，雾的层次全部丢失。
// ============================================================================

in vec2 vUv;
out vec4 fragColor;

uniform sampler2D uScene;
uniform float uExposure;

// ACES 近似（Narkowicz 2015）
vec3 aces(vec3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

void main() {
    vec3 hdr = texture(uScene, vUv).rgb * uExposure;
    vec3 ldr = aces(hdr);
    ldr = pow(ldr, vec3(1.0 / 2.2));

    // 轻微暗角
    vec2 q = vUv - 0.5;
    ldr *= 1.0 - 0.28 * dot(q, q);

    fragColor = vec4(ldr, 1.0);
}
