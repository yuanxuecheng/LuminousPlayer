#version 330 core
// M22 "aurora silk": additive fragment shader for translucent gold veils.
// Each ribbon is a curved 3D sheet; broad folds, crisp catching-light edges,
// traveling shimmer packets and hot roots at the loudspeakers are shaded
// procedurally in (u, v) sheet space.
in vec2 vUv;
in vec4 vMeta;

out vec4 fragColor;

uniform float uTime;
uniform float uDiffusion;
uniform float uAuroraNorm;
uniform float uSpeakerEnergy[16];
uniform float uSpeakerFreq[16];

vec3 warmFamilyColor(int f) {
    if (f == 0) return vec3(1.00, 0.63, 0.22);
    if (f == 2) return vec3(0.96, 0.68, 0.34);
    return vec3(0.95, 0.40, 0.09);
}

void main() {
    int s = int(floor(vMeta.x + 0.5));
    if (s < 0 || s >= 16) discard;
    float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
    if (lvl < 0.012) discard;

    float u = clamp(vUv.x, 0.0, 1.0);
    float v = clamp(vUv.y, -1.0, 1.0);
    float seed = vMeta.z;
    float rk = vMeta.w;
    float diff = clamp(uDiffusion, 0.0, 1.0);
    float sf = clamp(uSpeakerFreq[s], 0.0, 1.0);
    float vis = smoothstep(0.012, 0.68, lvl);
    float gain = 0.22 + 0.78 * vis;

    // --- translucent sheet silhouette with a crisply highlighted rim ---
    float nEdge = 0.5 + 0.5 * sin(u * 6.5 + seed * 4.3 + uTime * 0.30);
    float edgeW = mix(0.88, 0.76, diff) * (0.90 + 0.10 * nEdge);
    float border = edgeW - abs(v);
    float inside = smoothstep(0.0, 0.13, border);
    float rim = exp(-pow(border / 0.042, 2.0)) * smoothstep(0.0, 0.012, border);

    // --- longitudinal envelope: bright root at the speaker, wispy far end ---
    float uHead = smoothstep(0.0, 0.035, u);
    float tailNoise = 0.045 * sin(u * 11.0 + seed * 6.0 + v * 1.6 + uTime * 0.35);
    float uTail = 1.0 - smoothstep(0.84, 1.0, u + tailNoise);
    float ends = uHead * uTail;

    // --- flowing silk folds: long clean ridges along the sheet radiating from the speaker ---
    float flow = u * (1.25 + 0.50 * sf) - uTime * (0.10 + 0.04 * sf + 0.02 * rk) + seed * 2.7;
    float foldCoord = v * (1.35 + 0.30 * sin(u * 2.0 + seed * 3.1 + uTime * 0.10))
                   + 0.10 * sin(u * 2.4 + seed * 1.7 - uTime * 0.13 + rk * 1.5);
    float fold = 0.5 + 0.5 * sin(foldCoord * 3.14159265 * 1.7 + seed * 1.3);
    float broad = pow(fold, 2.0);
    float ridge = pow(fold, 9.0);
    // fine radial rays fanning out from the loudspeaker root
    float nRay = 0.5 + 0.5 * sin(v * 34.0 + 1.2 * sin(u * 4.0 + seed * 2.0) - u * 2.5 + seed * 5.0);
    float rays = pow(nRay, 12.0) * exp(-u * 4.5);

    // slow light packet traveling along the fabric
    float packet = pow(0.5 + 0.5 * sin(flow * 6.2831853 * 0.9 + v * 1.8 + seed * 1.9), 2.5);

    // hot root at the loudspeaker + glow spilling along the sheet
    float core = exp(-u * mix(3.1, 1.85, diff));
    float headHot = exp(-u * u * 300.0);

    vec3 base = warmFamilyColor(int(floor(vMeta.y + 0.5)));
    base = mix(base, vec3(1.00, 0.78, 0.48), sf * 0.12 + 0.04);
    vec3 ivory = vec3(1.00, 0.82, 0.50);

    float body = 0.032 + 0.140 * broad + 0.045 * ridge + rays * 0.85;
    float energy = core * (0.16 + 0.30 * packet) + headHot * (0.30 + 0.45 * vis);
    float I = ends * inside * (body + rim * 1.55 + energy + ridge * core * 0.45);

    // wide / secondary sheets are intentionally softer so the room doesn't wash out
    I *= (rk > 2.5 ? 0.34 : (rk > 1.5 ? 0.55 : 0.78));

    vec3 col = base * I * gain * (0.62 + 0.38 * lvl) * 1.05;
    col += ivory * rim * ends * inside * (0.24 + 0.50 * core) * gain * 1.00;
    col *= uAuroraNorm;

    fragColor = vec4(col, 1.0);
}