#version 330 core
// ============================================================================
// Luminous · 全屏三角形顶点着色器
//
// 用 gl_VertexID 生成覆盖整个视口的三角形，**不依赖任何顶点属性**。
// 这样 volume 与 tonemap 两个 program 不需要共享 attribute location，
// 也不会因为某个 program 没启用属性而画出退化三角形（会表现为整屏空白）。
//
// 仍需在 core profile 下绑定一个 VAO（内容为空即可）。
// ============================================================================

out vec2 vUv;

void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
