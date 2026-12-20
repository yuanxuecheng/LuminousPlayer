#version 330 core
// M21 "golden strings": additive fragment for thin glowing lines with traveling pulses.
in vec2 vPx;
in vec4 vSegPx;
in float vSlot;
in float vFamily;
in float vU;
in float vSide;

out vec4 fragColor;

uniform float uTime;
uniform float uSpeakerEnergy[16];
uniform float uSpeakerFreq[16];

float segDistPx(vec2 p, vec2 a, vec2 b) {
    vec2 ab = b - a;
    float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
    return length(p - (a + ab * t));
}

vec3 warmFamilyColor(int f) {
    if (f == 0) return vec3(1.00, 0.70, 0.32);
    if (f == 2) return vec3(0.82, 0.72, 0.50);
    return vec3(0.98, 0.46, 0.13);
}

void main() {
    int s = int(floor(vSlot + 0.5));
    if (s < 0 || s >= 16) discard;
    float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
    if (lvl < 0.012) discard;

    float d = segDistPx(vPx, vSegPx.xy, vSegPx.zw);
    vec3 sc = warmFamilyColor(int(floor(vFamily + 0.5)));
    float sf = clamp(uSpeakerFreq[s], 0.0, 1.0);
    sc = mix(sc, vec3(0.98, 0.90, 0.76), sf * 0.28);

    float travel = 1.15 + 0.65 * sf;
    float pulsePhase = fract(vU * 1.35 - uTime * travel + float(s) * 0.173);
    float pulse = pow(max(0.0, 1.0 - abs(pulsePhase - 0.5) * 2.3), 3.0);
    float vis = smoothstep(0.012, 0.75, lvl);
    float w = mix(0.55, 1.45, vis) + pulse * 1.05 * vis;
    float core = exp(-pow(d / max(w, 0.3), 2.0));
    float halo = exp(-d / max(4.5 + 7.5 * vis, 1.0)) * 0.15;
    float gain = 0.12 + 0.88 * vis;
    float edgeFade = 1.0 - smoothstep(0.62, 1.0, abs(vSide));
    vec3 col = sc * (core * (0.72 + 0.85 * pulse) + halo * (0.45 + 0.55 * pulse)) * gain * 0.95 * edgeFade;
    fragColor = vec4(col, 1.0);
}