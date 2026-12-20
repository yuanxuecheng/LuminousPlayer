#version 330 core
// M21 "golden strings" geometry pass: expand each projected segment to a screen-space quad.
layout(location = 0) in vec4 aSeg;    // x0,y0,x1,y1 in normalized vUv (bottom-up)
layout(location = 1) in vec2 aCorner; // x = 0/1 along segment, y = side (-1/+1)
layout(location = 2) in vec4 aMeta;   // x=slot, y=family, z=u0, w=u1

uniform vec2 uRes;

out vec2 vPx;
out vec4 vSegPx;
out float vSlot;
out float vFamily;
out float vU;
out float vSide;

void main() {
    vec2 p0 = aSeg.xy * uRes;
    vec2 p1 = aSeg.zw * uRes;
    vec2 d = p1 - p0;
    float len = max(length(d), 1e-4);
    vec2 dir = d / len;
    vec2 nrm = vec2(-dir.y, dir.x);
    const float ext = 30.0; // max halo half-width in pixels
    vec2 base = mix(p0, p1, aCorner.x);
    vec2 px = base + nrm * (aCorner.y * ext);
    vPx = px;
    vSegPx = vec4(p0, p1);
    vSlot = aMeta.x;
    vFamily = aMeta.y;
    vU = mix(aMeta.z, aMeta.w, aCorner.x);
    vSide = aCorner.y;
    gl_Position = vec4((px / uRes) * 2.0 - 1.0, 0.0, 1.0);
}