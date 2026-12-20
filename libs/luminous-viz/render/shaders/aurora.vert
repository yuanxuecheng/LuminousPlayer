#version 330 core
// M22 "aurora silk" geometry pass: 3D world-space translucent silk ribbons
// emitted from active speakers. Vertex positions are generated on the CPU
// (Bezier spine + width/fold displacement) and projected with the same
// camera basis as volume.frag so they sit in the room volume, not on a wall.
layout(location = 0) in vec3 aPos;   // world position (render space)
layout(location = 1) in vec2 aUV;    // u along ribbon 0..1, v across -1..1
layout(location = 2) in vec4 aMeta;  // slot, family, seed, ribbonIndex

uniform vec2 uRes;
uniform float uCamYaw;
uniform float uCamPitch;
uniform float uCamDist;

out vec2 vUv;
out vec4 vMeta;

void main() {
    vec3 camDir = vec3(sin(uCamYaw) * cos(uCamPitch),
                       sin(uCamPitch),
                       -cos(uCamYaw) * cos(uCamPitch));
    vec3 ro = camDir * uCamDist;
    vec3 fwd = normalize(-ro);
    vec3 right = normalize(cross(vec3(0.0, 1.0, 0.0), fwd));
    vec3 up = cross(fwd, right);

    vec3 rel = aPos - ro;
    float w = dot(rel, fwd);
    float aspect = uRes.x / max(uRes.y, 1.0);
    if (w <= 0.06) {
        // Behind / on the near plane: collapse offscreen.
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    } else {
        float xr = dot(rel, right) / w;
        float yu = dot(rel, up) / w;
        // Matches volume.frag: rd = normalize(fwd + right*(uv.x*0.55) + up*(uv.y*0.55)),
        // where uv.x already has aspect applied.
        gl_Position = vec4(xr / (0.55 * aspect), yu / 0.55, 0.0, 1.0);
    }
    vUv = aUV;
    vMeta = aMeta;
}