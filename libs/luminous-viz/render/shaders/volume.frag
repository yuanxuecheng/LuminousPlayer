#version 330 core
// ============================================================================
// Luminous · 声场主 pass（HDR 输出）
//
// 与 sandbox/index.html 的 FRAG_VOLUME 是同一套视觉规则，任何改动必须两边同步，
// 否则沙盒调参与引擎表现会漂移。已知必须保持的不变量：
//
//   1. 能量守恒：核半径越大峰值越低，否则弥漫态糊成实心板。
//   2. 体积雾已整体移除：没有主体雾，也没有独立事件的小雾团；声像处只保留
//      31 颗子带的窄核。房间 / 扬声器 / 球簇都是解析绘制，不做体积步进。
//   3. 反相（corr<0）的紫色雾随主体雾一起移除；相关度现在只影响球簇融合。
//   5. 聚则成体：每颗球 = 一个子带分量，位置 / 个数 / 亮度全部来自信号
//      （31 子带 × 相邻相关性融合/分裂）。只画窄核，不叠加宽尾；
//      扩散度仅让核略微变大。
//   5a. 小球比喷射线更亮、更实：高斯核收紧，HDR 提亮，便于一颗颗分辨。
//   5b. 虚拟声像：整体声像位置用绿色三维十字标记，与频率球的彩色梯度
//      彻底区分；球回答「哪些频段、从哪来」，十字回答「整体在哪」。
//   5c. 分区色系：前置青蓝 / 环绕橙黄 / 顶置紫品红，组内 6 段明度；
//      喷射线、波形体、31 颗球与扬声器图标共用。球心不再镂空、也没有
//      亮度封顶：靠收紧的球核 + 少量柔光，重叠时仍能一颗颗分辨。
//   5d. 主体：映射层每帧比较所有球，给出 uBeadFocus / uBeadSubject。
//      最响的球核更大、更亮、柔光更宽，并在第二遍绘制中最后叠加，
//      因此听音位附近冒出来的主体不会被远处的小球盖住；频谱平坦时
//      不制造主体（subject = 0），整簇球保持原来的相对大小。
//   7. LFE 低频光池：音箱脚下的一片柔和焦散光斑，尺寸 / 亮度由真实
//      LFE 电平决定（半径封顶约 0.8 m），冲击只让光池轻轻一涨。不画向外
//      滚的同心圆，也不让地面网格折射——低频是「空气在推」，不是水波。
//   6. 房间框线与 3D 扬声器图标始终可见；只有**正在发声**的
//      扬声器才射出连线。扬声器落在房间墙面上（射线与盒子求交），不浮在半空。
//      前墙另有逐段投影的「FRONT」字样，贴在墙面上并有透视。
//
// 坐标：本 shader 内全部是渲染空间（Y-up、+Z 深入屏幕）。
// 核心空间（X右/Y前/Z上）→ 渲染空间的转换只在 C++ 的 toGlSpace() 发生。
// ============================================================================

in vec2 vUv;
out vec4 fragColor;

uniform vec2  uRes;
uniform float uTime;

// 房间半尺寸（渲染空间，米）：x 右 / y 上 / z 前
uniform vec3  uRoom;

// 主体声源 A
uniform vec3  uPosA;
uniform float uEnergyA;
uniform float uDiffusion;
uniform float uCorr;
uniform float uFreq;
uniform float uWet;

// 独立事件 B（数据保留；当前不绘制事件雾，避免中央出现橙色亮核）
uniform vec3  uPosB;
uniform float uEnergyB;

// 相机：绕房间中心的球坐标。yaw = 0 在房间正前方（-Z），pitch 向上为正。
uniform float uCamYaw;
uniform float uCamPitch;
uniform float uCamDist;

uniform int   uSpeakerCount;
uniform vec3  uSpeakers[16];
// 逐扬声器电平（0..1）：没出声的扬声器只留暗光点，不发散射线。
uniform float uSpeakerEnergy[16];

// LFE 电平（0..1）：驱动前墙低音音箱与脚下低频光池。
uniform float uLfeEnergy;

// 喷射物：0 = 关闭，1 = 粒子束，2 = 波形体。新增样式只追加数值。
uniform int   uJetStyle;
// 逐扬声器波形（每只 16 点，按扬声器槽位平铺，-1..1）。
// 打成 vec4 数组上传：macOS Apple GLSL 将每个数组元素按 vec4 计入
// MAX_FRAGMENT_UNIFORM_COMPONENTS（4096 上限），拆成 float[] 会超限导致链接失败。
uniform vec4 uSpeakerWave[16 * 4];

// 信号驱动球簇：每颗球 = 一个子带分量；个数由「活跃频段 × 分裂」决定。
//   uBeadPos  = (xyz 中心, w 半径)
//   uBeadData = (能量, 频率 0..1, 呼吸种子 0..1, 分区 0/1/2)
//   uBeadFocus = 主体显著度 0..1（映射层按当前帧能量比较得出）
// 分区：0 = 前置（青蓝），1 = 环绕（橙黄），2 = 顶置（紫品红）。
uniform int  uBeadCount;
uniform vec4 uBeadPos[64];
uniform vec4 uBeadData[64];
uniform float uBeadFocus[64];
// 全帧主体强度：0 = 频谱平坦 / 静音，1 = 有明确主体。次要球据此轻微压暗。
uniform float uBeadSubject;

// LFE 瞬态脉冲：只作为光池的平滑增亮包络，不再产生扩散波圈。
// age = 触发后秒数，amp = 触发强度。
uniform int   uLfePulseCount;
uniform float uLfePulseAge[8];
uniform float uLfePulseAmp[8];

// M20：前墙视频画面（纹理单元 1）。uVideoEnabled=0 时前墙保持原样。
// 视频纹理由调用方按 480×270 RGB24 逐帧上传；shader 对前墙平面做光线求交后采样，
// 因而天然拥有与房间一致的 3D 透视，绕相机/缩放时随墙面一起变形。
uniform int         uVideoEnabled;
uniform sampler2D   uVideoTex;
uniform float       uVideoAspect;

// M21：新可视化风格路由与数据（均为 0 / 空时等价于原 Luminous 多球）
//   0 = 体积多球（M5/M19 原样）  1 = 声波池  2 = 金丝声弦  3 = 声幕极光
uniform int   uVizStyle;
// 逐扬声器谱质心（0..1，低→高），用于新视图里的色温/脉冲速度微调。
uniform float uSpeakerFreq[16];
// 声波池：逐扬声器历史电平（每槽 32 点，0 最旧 → 31 最新，12 Hz 重采样）。
// 同样以 vec4 打包（每槽 8 个 vec4），规避 macOS 4096 uniform 组件的链接上限。
uniform vec4 uSpeakerHist[16 * 8];
uniform float uHistWindow;
// 金丝声弦的线段由独立的 strings.vert/frag 几何 pass 叠加（避免逐像素 96 段循环），
// 这里只画声弦视图的池面/听音珠/声像珠等解析部分。

const int MAX_SPEAKERS = 16;
const int MAX_BEADS = 64;
const int MAX_LFE_PULSES = 8;
const int WAVE_POINTS = 16;
const int HIST_SAMPLES = 32;

// ---------------------------------------------------------------- 分区色系
// 前置 / 环绕 / 顶置各用一套色系，组内仍保留 6 段由深到浅的离散色阶：
//   前置 = 青蓝，环绕 = 暖橙黄，顶置 = 紫品红。
// 色系只决定色相，频率顺序仍由同一色系内「深 → 浅」单调表达。
// 分区判定：顶置优先看仰角（高度声道的方向明显离地），其余按 +Z 前后分。
int familyOf(vec3 dir) {
    vec3 d = normalize(dir + vec3(0.0, 0.0, 1e-6));
    if (d.y > 0.30) return 2;          // 顶置
    return d.z > 0.20 ? 0 : 1;         // 前置 / 环绕（±90° 侧环绕归环绕）
}

// 每个分区取中段色作为喷射线、波形体、扬声器图标的主色。
vec3 familyColor(int family) {
    if (family == 0) return vec3(0.10, 0.55, 1.00);  // 青蓝
    if (family == 2) return vec3(0.72, 0.30, 1.00);  // 紫品红
    return vec3(1.00, 0.62, 0.12);                   // 暖橙黄
}

// M21 新视图专用暖黑金分区色（只在 uVizStyle 1/2/3 下使用；原体积多球保持上面三色）。
// 前置=香槟金，环绕=琥珀铜，顶置=浅象牙；同样保留分区归属，但统一在暖金体系里。
vec3 vizFamilyColor(int family) {
    if (family == 0) return vec3(1.00, 0.70, 0.32);
    if (family == 2) return vec3(0.82, 0.72, 0.50);
    return vec3(0.98, 0.46, 0.13);
}

vec3 vizWarmWhite() {
    return vec3(1.00, 0.91, 0.74);
}

// 频率色带：同一分区内 6 段离散色阶（低 → 高 = 深 → 浅）。
vec3 colorByFreq(float f, int family) {
    f = clamp(f, 0.0, 0.9999);
    int band = int(floor(f * 6.0));

    if (family == 0) {
        if (band == 0) return vec3(0.02, 0.18, 0.62); // 前置 深蓝
        if (band == 1) return vec3(0.03, 0.32, 0.84);
        if (band == 2) return vec3(0.05, 0.50, 0.98);
        if (band == 3) return vec3(0.12, 0.68, 1.00);
        if (band == 4) return vec3(0.36, 0.86, 1.00);
        return vec3(0.76, 0.97, 1.00);                // 前置 冰蓝白
    }
    if (family == 2) {
        if (band == 0) return vec3(0.30, 0.02, 0.52); // 顶置 深紫
        if (band == 1) return vec3(0.46, 0.05, 0.74);
        if (band == 2) return vec3(0.62, 0.10, 0.92);
        if (band == 3) return vec3(0.80, 0.24, 1.00);
        if (band == 4) return vec3(0.93, 0.50, 1.00);
        return vec3(1.00, 0.80, 1.00);                // 顶置 粉白
    }
    if (band == 0) return vec3(0.78, 0.16, 0.03); // 环绕 深余烬
    if (band == 1) return vec3(0.92, 0.30, 0.05);
    if (band == 2) return vec3(1.00, 0.47, 0.08);
    if (band == 3) return vec3(1.00, 0.65, 0.14);
    if (band == 4) return vec3(1.00, 0.82, 0.34);
    return vec3(1.00, 0.96, 0.78);                // 环绕 暖白
}

// ---------------------------------------------------------------- 主体密度场
// 房间容器：真实房间是个盒子，雾本来就该填满它，只在离墙 fade 米内平滑变淡。
// 宽衰减（0.7m）保证不会在画面上留下盒状硬边。
float softContainer(vec3 p, float fade) {
    vec3 edge = uRoom - abs(p);
    return smoothstep(0.0, fade, min(min(edge.x, edge.y), edge.z));
}

// 主体体积雾 densityA / colorA 已移除：声像处不再铺一层随扩散度膨胀的
// 橙色雾，只保留每颗子带的窄核（见 beadLayer）。

// ---------------------------------------------------------------- 场景叠加层
// 房间轮廓与扬声器标记直接投影到屏幕空间画线，不参与体积步进：
// 体积步进画线的线宽随 dt 变化，拉远镜头时会被打散成虚线；投影画线
// 在任何距离都是 1px。
const int EDGE_INDEX[24] = int[24](
    0, 1, 1, 3, 3, 2, 2, 0,
    4, 5, 5, 7, 7, 6, 6, 4,
    0, 4, 1, 5, 2, 6, 3, 7);

float segDistPx(vec2 p, vec2 a, vec2 b) {
    vec2 ab = b - a;
    float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
    return length(p - (a + ab * t));
}

// 扬声器 → 声像的「粒子流」：沿线段铺一串极小的粒子，粒子数（密度）
// 随该声道电平增加，粒子缓慢向声像方向流动。返回 0..1 的覆盖度。
// 与沙盒 particleStream() 必须保持同一套规则。
float particleStream(vec2 px, vec2 a, vec2 b, float level, float time) {
    vec2 ab = b - a;
    float segLen = max(length(ab), 1.0);
    float along = clamp(dot(px - a, ab) / (segLen * segLen), 0.0, 1.0);
    float d = length(px - (a + ab * along));
    if (d > 1.4) return 0.0; // 粒子束垂直半宽上限 1.33 px，远处直接剔除

    // level 是 dBFS 的线性映射：(dBFS + 60) / 60。
    // 密度按振幅 10^(dBFS/20) 变化，也就是随电平的**对数**变化：
    // -40dB 只有几颗点，-20dB 已经能数清，0dB 时粒子间距小于 1px，
    // 连成一条实线。这样中间电平不会和满电平长得一样。
    float amplitude = pow(10.0, (clamp(level, 0.0, 1.0) - 1.0) * 3.0);
    float maxCount = max(2.0, segLen / 0.55);
    float count = max(2.0, mix(2.0, maxCount, amplitude));
    float spacing = segLen / count;

    float activity = smoothstep(0.03, 0.95, clamp(level, 0.0, 1.0));
    // 相位随时间移动，粒子沿扬声器 → 声像方向流动。
    float phase = along * count - time * mix(0.8, 5.0, amplitude);
    float cell = fract(phase);

    // 纵向粒子长度随密度增加：低声平时是极小的点，满电平时覆盖整个
    // 采样单元，与相邻粒子重叠成直线。
    float lonFrac = clamp(0.9 / spacing, 0.05, 1.45);
    float lon = 1.0 - smoothstep(0.0, lonFrac, min(cell, 1.0 - cell));
    float pr = mix(0.45, 0.78, activity);
    float perp = 1.0 - smoothstep(pr, pr + 0.55, d);
    return lon * perp;
}

float packedComponent(vec4 v, int c) {
    if (c == 0) return v.x;
    if (c == 1) return v.y;
    if (c == 2) return v.z;
    return v.w;
}

// 逐扬声器波形：16 点线性插值。u 在 0..1 上循环。
float sampleSpeakerWave(int speaker, float u) {
    float x = clamp(u, 0.0, 1.0) * float(WAVE_POINTS - 1);
    int i0 = int(floor(x));
    int i1 = min(i0 + 1, WAVE_POINTS - 1);
    float f = x - float(i0);
    int base = speaker * WAVE_POINTS;
    int a = base + i0;
    int b = base + i1;
    float va = packedComponent(uSpeakerWave[a >> 2], a & 3);
    float vb = packedComponent(uSpeakerWave[b >> 2], b & 3);
    return mix(va, vb, f);
}

// 扬声器 → 声像的「波形体」：同一条连线，由最近约 20ms 的真实 PCM
// 波形撑开成半透明带。带子的上下轮廓就是波形，边缘更亮、内部更淡，
// 因此既像一条波形曲线，也像一个有厚度的能量体。
float waveformJet(vec2 px, vec2 a, vec2 b, int speaker, float level, float time) {
    vec2 ab = b - a;
    float segLen = max(length(ab), 1.0);
    vec2 dir = ab / segLen;
    vec2 nrm = vec2(-dir.y, dir.x);
    float along = clamp(dot(px - a, dir) / segLen, 0.0, 1.0);
    float signedPerp = dot(px - a, nrm);
    if (abs(signedPerp) > 18.0) return 0.0; // 波形带半宽上限约 17 px

    float activity = smoothstep(0.03, 0.95, clamp(level, 0.0, 1.0));
    // 波形从扬声器向声像滚动；满电平快一点。
    float scroll = time * mix(0.08, 0.45, activity);
    float wave = sampleSpeakerWave(speaker, fract(along - scroll));

    // 半宽：低电平只有一根 1px 细线，满电平峰值能到 16px 以上。
    // abs(wave) 再做 0.8 次方，把中等摆幅也拉粗，于是「有/无、大/小」
    // 在粗细上非常直观；0 摆幅处始终保留一条细线，不会整段消失。
    float amp = mix(0.8, 16.0, activity);
    float swing = pow(abs(wave), 0.80);
    float halfWidth = max(0.35 + 0.9 * activity, amp * swing);

    float d = abs(signedPerp);
    float body = 1.0 - smoothstep(halfWidth, halfWidth + 1.1, d);
    float edge = 1.0 - smoothstep(0.0, 1.0, abs(d - halfWidth));
    // 摆幅大的位置边缘更亮，0 附近只剩细线；对比因此更硬朗。
    float peak = smoothstep(0.05, 0.95, abs(wave));
    // 两端淡出，避免出现硬切的矩形帽。
    float ends = smoothstep(0.0, 0.05, along) * (1.0 - smoothstep(0.86, 1.0, along));
    return (body * 0.16 + edge * (0.28 + 0.72 * peak)) * ends *
           mix(0.55, 1.12, activity);
}

// 世界点 -> 像素坐标；在相机背后返回 false。相机基与 main() 完全一致。
bool projectPx(vec3 p, vec3 ro, vec3 fwd, vec3 right, vec3 up, out vec2 outPx) {
    vec3 v = p - ro;
    float z = dot(v, fwd);
    if (z <= 0.02) return false;
    float aspect = uRes.x / uRes.y;
    vec2 uv = vec2(dot(v, right), dot(v, up)) / (z * 0.55);
    outPx = (vec2(uv.x / aspect, uv.y) * 0.5 + 0.5) * uRes;
    return true;
}

float iconEdge(vec2 px, vec2 a, vec2 b) {
    return 1.0 - smoothstep(0.35, 1.45, segDistPx(px, a, b));
}

// 小 3D 扬声器图标：箱体的正面法线指向监听位（房间中心，也是 rE 球心），
// 再按相机投影 8 个角。这样转动相机时看到的是箱体的侧面 / 背面，而不是
// 一张永远正对观察者的屏幕贴片。低音单元 / 高音点也贴在正面平面上，
// 用投影后的两个轴还原成椭圆。
vec2 speakerIcon(vec2 px, vec3 sp, vec3 ro, vec3 fwd, vec3 camRight, vec3 camUp,
                 float sPx) {
    // 正面朝向房间中心（监听位 / 监听半径的球心）。
    vec3 toListener = -sp;
    float listenLen = length(toListener);
    vec3 n = listenLen > 1e-4 ? toListener / listenLen : vec3(0.0, 0.0, 1.0);
    vec3 axisRight = cross(vec3(0.0, 1.0, 0.0), n);
    float rl = length(axisRight);
    axisRight = rl > 1e-4 ? axisRight / rl : vec3(1.0, 0.0, 0.0);
    vec3 axisUp = normalize(cross(n, axisRight));

    // sPx 是屏幕像素尺寸；换算回世界尺寸后按透视自然缩放。
    float z = max(dot(sp - ro, fwd), 0.05);
    float pxPerMeter = 0.5 * uRes.y / (z * 0.55);
    float s = sPx / max(pxPerMeter, 1e-3);

    float hw = 0.62 * s;
    float hh = 1.05 * s;
    float hd = 0.46 * s;

    vec3 backC = sp;                       // 背面贴墙
    vec3 frontC = sp + n * (2.0 * hd);     // 正面朝房间内

    vec3 f0 = frontC + axisRight * hw + axisUp * hh;
    vec3 f1 = frontC - axisRight * hw + axisUp * hh;
    vec3 f2 = frontC - axisRight * hw - axisUp * hh;
    vec3 f3 = frontC + axisRight * hw - axisUp * hh;
    vec3 b0 = backC + axisRight * hw + axisUp * hh;
    vec3 b1 = backC - axisRight * hw + axisUp * hh;
    vec3 b2 = backC - axisRight * hw - axisUp * hh;
    vec3 b3 = backC + axisRight * hw - axisUp * hh;

    vec2 f0p, f1p, f2p, f3p, b0p, b1p, b2p, b3p;
    bool of0 = projectPx(f0, ro, fwd, camRight, camUp, f0p);
    bool of1 = projectPx(f1, ro, fwd, camRight, camUp, f1p);
    bool of2 = projectPx(f2, ro, fwd, camRight, camUp, f2p);
    bool of3 = projectPx(f3, ro, fwd, camRight, camUp, f3p);
    bool ob0 = projectPx(b0, ro, fwd, camRight, camUp, b0p);
    bool ob1 = projectPx(b1, ro, fwd, camRight, camUp, b1p);
    bool ob2 = projectPx(b2, ro, fwd, camRight, camUp, b2p);
    bool ob3 = projectPx(b3, ro, fwd, camRight, camUp, b3p);

    float body = 0.0;
    if (of0 && of1) body = max(body, iconEdge(px, f0p, f1p));
    if (of1 && of2) body = max(body, iconEdge(px, f1p, f2p));
    if (of2 && of3) body = max(body, iconEdge(px, f2p, f3p));
    if (of3 && of0) body = max(body, iconEdge(px, f3p, f0p));
    // 正面四角连到背面，再补齐背面四条边：任意进深方向都像一个箱子。
    if (of0 && ob0) body = max(body, iconEdge(px, f0p, b0p));
    if (of1 && ob1) body = max(body, iconEdge(px, f1p, b1p));
    if (of2 && ob2) body = max(body, iconEdge(px, f2p, b2p));
    if (of3 && ob3) body = max(body, iconEdge(px, f3p, b3p));
    if (ob0 && ob1) body = max(body, iconEdge(px, b0p, b1p));
    if (ob1 && ob2) body = max(body, iconEdge(px, b1p, b2p));
    if (ob2 && ob3) body = max(body, iconEdge(px, b2p, b3p));
    if (ob3 && ob0) body = max(body, iconEdge(px, b3p, b0p));

    // 低音单元：正面下半部的椭圆环 + 中心相位锥。
    vec3 wc3 = frontC + axisUp * (-0.42 * s);
    vec2 wcp, wrp, wup;
    float woofer = 0.0;
    if (projectPx(wc3, ro, fwd, camRight, camUp, wcp) &&
        projectPx(wc3 + axisRight * (0.34 * s), ro, fwd, camRight, camUp, wrp) &&
        projectPx(wc3 + axisUp * (0.34 * s), ro, fwd, camRight, camUp, wup)) {
        vec2 er = wrp - wcp;
        vec2 eu = wup - wcp;
        float det = er.x * eu.y - er.y * eu.x;
        if (abs(det) > 1e-8) {
            vec2 q = px - wcp;
            vec2 local = vec2((q.x * eu.y - q.y * eu.x) / det,
                              (-q.x * er.y + q.y * er.x) / det);
            float rwPx = 0.5 * (length(er) + length(eu));
            float rr = length(local) * rwPx;
            woofer = 1.0 - smoothstep(0.30, 1.25, abs(rr - rwPx));
            woofer = max(woofer, 1.0 - smoothstep(0.10 * sPx, 0.24 * sPx, rr));
        }
    }

    // 高音点：正面上半部的小椭圆。
    vec3 tc3 = frontC + axisUp * (0.45 * s);
    vec2 tcp, trp, tup;
    float tweeter = 0.0;
    if (projectPx(tc3, ro, fwd, camRight, camUp, tcp) &&
        projectPx(tc3 + axisRight * (0.16 * s), ro, fwd, camRight, camUp, trp) &&
        projectPx(tc3 + axisUp * (0.16 * s), ro, fwd, camRight, camUp, tup)) {
        vec2 er = trp - tcp;
        vec2 eu = tup - tcp;
        float det = er.x * eu.y - er.y * eu.x;
        if (abs(det) > 1e-8) {
            vec2 q = px - tcp;
            vec2 local = vec2((q.x * eu.y - q.y * eu.x) / det,
                              (-q.x * er.y + q.y * er.x) / det);
            float trPx = max(0.8, 0.16 * sPx);
            float rr = length(local) * 0.5 * (length(er) + length(eu));
            tweeter = 1.0 - smoothstep(trPx * 0.6, trPx * 1.5, rr);
        }
    }

    return vec2(body, max(woofer, tweeter));
}

// 前墙低音音箱：固定坐在左侧 1/3 的地面上，正面朝房间内（-Z）。
// 它没有方位角，不参与任何声像计算；亮度只由 LFE 电平驱动。
// anchor = 音箱与墙面 / 地面的接触点（世界坐标）。
vec2 subwooferIcon(vec2 px, vec3 anchor, vec3 ro, vec3 fwd, vec3 camRight, vec3 camUp) {
    float z = max(dot(anchor - ro, fwd), 0.05);
    float pxPerMeter = 0.5 * uRes.y / (z * 0.55);
    float sPx = clamp(0.155 * 0.5 * uRes.y / (z * 0.55), 5.0, 26.0);
    float s = sPx / max(pxPerMeter, 1e-3);

    vec3 n = vec3(0.0, 0.0, -1.0);  // 正面朝房间内
    vec3 axisRight = vec3(1.0, 0.0, 0.0);
    vec3 axisUp = vec3(0.0, 1.0, 0.0);

    float hw = 0.80 * s;
    float hh = 0.70 * s;
    float hd = 0.55 * s;

    vec3 center = anchor + vec3(0.0, hh, -hd);
    vec3 frontC = center + n * hd;
    vec3 backC = center - n * hd;

    vec3 f0 = frontC + axisRight * hw + axisUp * hh;
    vec3 f1 = frontC - axisRight * hw + axisUp * hh;
    vec3 f2 = frontC - axisRight * hw - axisUp * hh;
    vec3 f3 = frontC + axisRight * hw - axisUp * hh;
    vec3 b0 = backC + axisRight * hw + axisUp * hh;
    vec3 b1 = backC - axisRight * hw + axisUp * hh;
    vec3 b2 = backC - axisRight * hw - axisUp * hh;
    vec3 b3 = backC + axisRight * hw - axisUp * hh;

    vec2 f0p, f1p, f2p, f3p, b0p, b1p, b2p, b3p;
    bool of0 = projectPx(f0, ro, fwd, camRight, camUp, f0p);
    bool of1 = projectPx(f1, ro, fwd, camRight, camUp, f1p);
    bool of2 = projectPx(f2, ro, fwd, camRight, camUp, f2p);
    bool of3 = projectPx(f3, ro, fwd, camRight, camUp, f3p);
    bool ob0 = projectPx(b0, ro, fwd, camRight, camUp, b0p);
    bool ob1 = projectPx(b1, ro, fwd, camRight, camUp, b1p);
    bool ob2 = projectPx(b2, ro, fwd, camRight, camUp, b2p);
    bool ob3 = projectPx(b3, ro, fwd, camRight, camUp, b3p);

    float body = 0.0;
    if (of0 && of1) body = max(body, iconEdge(px, f0p, f1p));
    if (of1 && of2) body = max(body, iconEdge(px, f1p, f2p));
    if (of2 && of3) body = max(body, iconEdge(px, f2p, f3p));
    if (of3 && of0) body = max(body, iconEdge(px, f3p, f0p));
    if (of0 && ob0) body = max(body, iconEdge(px, f0p, b0p));
    if (of1 && ob1) body = max(body, iconEdge(px, f1p, b1p));
    if (of2 && ob2) body = max(body, iconEdge(px, f2p, b2p));
    if (of3 && ob3) body = max(body, iconEdge(px, f3p, b3p));
    if (ob0 && ob1) body = max(body, iconEdge(px, b0p, b1p));
    if (ob1 && ob2) body = max(body, iconEdge(px, b1p, b2p));
    if (ob2 && ob3) body = max(body, iconEdge(px, b2p, b3p));
    if (ob3 && ob0) body = max(body, iconEdge(px, b3p, b0p));

    // 正面一个大低音单元：椭圆环 + 中心相位锥。
    vec3 wc3 = frontC + axisUp * (-0.02 * s);
    vec2 wcp, wrp, wup;
    float woofer = 0.0;
    if (projectPx(wc3, ro, fwd, camRight, camUp, wcp) &&
        projectPx(wc3 + axisRight * (0.40 * s), ro, fwd, camRight, camUp, wrp) &&
        projectPx(wc3 + axisUp * (0.40 * s), ro, fwd, camRight, camUp, wup)) {
        vec2 er = wrp - wcp;
        vec2 eu = wup - wcp;
        float det = er.x * eu.y - er.y * eu.x;
        if (abs(det) > 1e-8) {
            vec2 q = px - wcp;
            vec2 local = vec2((q.x * eu.y - q.y * eu.x) / det,
                              (-q.x * er.y + q.y * er.x) / det);
            float rwPx = 0.5 * (length(er) + length(eu));
            float rr = length(local) * rwPx;
            woofer = 1.0 - smoothstep(0.26, 1.20, abs(rr - rwPx));
            woofer = max(woofer, 1.0 - smoothstep(0.08 * sPx, 0.20 * sPx, rr));
        }
    }

    return vec2(body, woofer);
}

// 前墙「FRONT」字样：每条线段存字母局部坐标 (x0,y0,x1,y1)，
// 映射到 z = +uRoom.z 的墙面后逐段投影，透视与贴墙感都是天然产生的。
const vec4 FRONT_SEG[21] = vec4[21](
    vec4(0.00, 0.00, 0.00, 1.00), vec4(0.00, 1.00, 0.62, 1.00),
    vec4(0.00, 0.52, 0.50, 0.52),
    vec4(0.00, 0.00, 0.00, 1.00), vec4(0.00, 1.00, 0.54, 1.00),
    vec4(0.54, 1.00, 0.54, 0.54), vec4(0.00, 0.54, 0.54, 0.54),
    vec4(0.28, 0.54, 0.62, 0.00),
    vec4(0.18, 0.00, 0.48, 0.00), vec4(0.48, 0.00, 0.66, 0.20),
    vec4(0.66, 0.20, 0.66, 0.80), vec4(0.66, 0.80, 0.48, 1.00),
    vec4(0.48, 1.00, 0.18, 1.00), vec4(0.18, 1.00, 0.00, 0.80),
    vec4(0.00, 0.80, 0.00, 0.20), vec4(0.00, 0.20, 0.18, 0.00),
    vec4(0.00, 0.00, 0.00, 1.00), vec4(0.00, 1.00, 0.62, 0.00),
    vec4(0.62, 0.00, 0.62, 1.00),
    vec4(0.00, 1.00, 0.72, 1.00), vec4(0.36, 1.00, 0.36, 0.00));
const int FRONT_LETTER[21] = int[21](
    0, 0, 0,
    1, 1, 1, 1, 1,
    2, 2, 2, 2, 2, 2, 2, 2,
    3, 3, 3,
    4, 4);

float frontLabel(vec2 px, vec3 ro, vec3 fwd, vec3 right, vec3 up) {
    // 只有从墙面内侧（听音室内一侧）看过去才显示，避免绕到墙背后看到反字。
    if (ro.z > uRoom.z - 0.05) return 0.0;
    // M20：前墙有视频画面时，FRONT 字样缩小并让位到屏幕下方的墙脚处（仍在同一前墙上，同样有透视）。
    bool videoOn = uVideoEnabled != 0;
    float k = videoOn ? 0.68 : 1.0;
    float LH = 0.50 * k;    // 字高（米）
    float LW = 0.44 * k;    // 字宽（米）
    float STEP = 0.55 * k;  // 字距（米）
    float BASE_Y = videoOn ? -1.32 : 0.55;
    float WALL_Z = uRoom.z - 0.02;
    vec3 p00 = vec3(-2.0 * STEP, BASE_Y, WALL_Z);
    vec3 p10 = vec3(2.0 * STEP + 0.74 * LW, BASE_Y, WALL_Z);
    vec3 p01 = vec3(-2.0 * STEP, BASE_Y + LH, WALL_Z);
    vec3 p11 = vec3(2.0 * STEP + 0.74 * LW, BASE_Y + LH, WALL_Z);
    vec2 s00, s10, s01, s11;
    if (!projectPx(p00, ro, fwd, right, up, s00) || !projectPx(p10, ro, fwd, right, up, s10) ||
        !projectPx(p01, ro, fwd, right, up, s01) || !projectPx(p11, ro, fwd, right, up, s11))
        return 0.0;
    float bMinX = min(min(s00.x, s10.x), min(s01.x, s11.x)) - 3.0;
    float bMaxX = max(max(s00.x, s10.x), max(s01.x, s11.x)) + 3.0;
    float bMinY = min(min(s00.y, s10.y), min(s01.y, s11.y)) - 3.0;
    float bMaxY = max(max(s00.y, s10.y), max(s01.y, s11.y)) + 3.0;
    if (px.x < bMinX || px.x > bMaxX || px.y < bMinY || px.y > bMaxY) return 0.0;
    float acc = 0.0;

    for (int i = 0; i < 21; ++i) {
        vec4 seg = FRONT_SEG[i];
        float ox = (float(FRONT_LETTER[i]) - 2.0) * STEP;
        vec3 a = vec3(ox + seg.x * LW, BASE_Y + seg.y * LH, WALL_Z);
        vec3 b = vec3(ox + seg.z * LW, BASE_Y + seg.w * LH, WALL_Z);
        vec2 p0, p1;
        if (!projectPx(a, ro, fwd, right, up, p0)) continue;
        if (!projectPx(b, ro, fwd, right, up, p1)) continue;
        acc += 1.0 - smoothstep(0.7, 2.0, segDistPx(px, p0, p1));
    }
    return clamp(acc, 0.0, 1.0);
}

// M20：前墙视频“屏幕”。把视频帧当作挂在前墙内侧（z = +uRoom.z 略向内）的 16:9 画面：
// 从相机发出一条主光线与墙面求交，命中屏幕矩形后按墙面局部坐标采样视频纹理。
// 因此画面随相机 yaw/pitch/dist 与房间墙面保持完全一致的透视；绕到前墙背后时不显示。
vec3 videoWallColor(vec3 ro, vec3 rd) {
    if (uVideoEnabled == 0) return vec3(0.0);
    if (ro.z >= uRoom.z - 0.05) return vec3(0.0); // 只从房间内侧看
    if (abs(rd.z) < 1e-4) return vec3(0.0);
    float wallZ = uRoom.z - 0.028;
    float t = (wallZ - ro.z) / rd.z;
    if (t <= 0.0) return vec3(0.0);
    vec3 p = ro + rd * t;
    if (abs(p.x) > uRoom.x || abs(p.y) > uRoom.y) return vec3(0.0);

    // 屏幕尺寸：宽 3.2 m 的 16:9 画面（约 64% 墙宽，像前墙上的投影幕），居中略偏上；
    // 若片源更窄（竖屏/4:3）则按墙高收缩宽度；4.4 m 上限保证左右各留 ≥0.3 m 墙面。
    float sw = 3.20;
    float sh = sw / max(uVideoAspect, 0.25);
    if (sh > 1.80) { sh = 1.80; sw = sh * uVideoAspect; }
    if (sw > 4.4) { sw = 4.4; sh = sw / max(uVideoAspect, 0.25); }
    vec2 center = vec2(0.0, 0.07);
    vec2 halfSize = vec2(0.5 * sw, 0.5 * sh);
    vec2 q = p.xy - center;
    vec2 dq = abs(q) - halfSize;      // >0 在屏幕外，<=0 在屏幕内
    float outside = max(dq.x, dq.y);

    vec3 acc = vec3(0.0);
    // 细金铜色边框：紧贴屏幕边缘内外约 1.5 cm 的柔光描边，像挂在墙上的暖金属画框。
    float edgeD = abs(outside);
    float frame = 1.0 - smoothstep(0.008, 0.022, edgeD);
    acc += vec3(0.60, 0.44, 0.22) * 0.85 * frame;

    if (outside <= 0.0) {
        // 墙面局部坐标 → 纹理坐标（OpenGL 纹理 v=0 在底部，而视频帧首行在顶部，故翻转 v）
        vec2 uv = q / (2.0 * halfSize) + 0.5;
        vec2 uvFlip = vec2(uv.x, 1.0 - uv.y);
        vec3 srgb = texture(uVideoTex, clamp(uvFlip, 0.0, 1.0)).rgb;
        // 视频帧是 sRGB，本 pass 输出线性 HDR，再交给 tonemap 做 ACES + gamma 2.2。
        vec3 lin = pow(max(srgb, vec3(0.0)), vec3(2.2));
        // 轻微玻璃/屏幕自发光，让白底测试画面的高光在暖黑金环境里也清晰可读。
        acc += lin * 1.10;
    }
    return acc;
}

// T 是 marched 之后的剩余透过率，用来让雾正确遮挡背后的轮廓线。
// 房间框线与扬声器图标始终可见；扬声器 → 能量体的连线按 uSpeakerEnergy
// 逐只开关（没出声的不连线），并可用 uJetStyle = 0 整体关闭（十字仍保留）。
vec3 sceneOverlay(vec3 ro, vec3 fwd, vec3 right, vec3 up, vec2 px, float T) {
    vec3 acc = vec3(0.0);

    vec3 c[8];
    c[0] = vec3(-uRoom.x, -uRoom.y, -uRoom.z);
    c[1] = vec3( uRoom.x, -uRoom.y, -uRoom.z);
    c[2] = vec3(-uRoom.x, -uRoom.y,  uRoom.z);
    c[3] = vec3( uRoom.x, -uRoom.y,  uRoom.z);
    c[4] = vec3(-uRoom.x,  uRoom.y, -uRoom.z);
    c[5] = vec3( uRoom.x,  uRoom.y, -uRoom.z);
    c[6] = vec3(-uRoom.x,  uRoom.y,  uRoom.z);
    c[7] = vec3( uRoom.x,  uRoom.y,  uRoom.z);

    // 8 个房间顶点每像素只投影一次（原来 12 条边各投影两端，共 24 次投影/像素）。
    vec2 cp[8];
    bool ok[8];
    for (int i = 0; i < 8; i++) ok[i] = projectPx(c[i], ro, fwd, right, up, cp[i]);

    const float edgeGain = 0.55;
    for (int i = 0; i < 12; i++) {
        int ia = EDGE_INDEX[i * 2];
        int ib = EDGE_INDEX[i * 2 + 1];
        if (!ok[ia] || !ok[ib]) continue;
        float m = 1.0 - smoothstep(0.8, 1.8, segDistPx(px, cp[ia], cp[ib]));
        // LuminousPlayer 暖黑金 UI：房间框线由冷青蓝改为暗铜金发丝线
        acc += vec3(0.40, 0.27, 0.13) * edgeGain * m;
    }

    vec2 src;
    bool hasSrc = projectPx(uPosA, ro, fwd, right, up, src);

    for (int s = 0; s < MAX_SPEAKERS; s++) {
        if (s >= uSpeakerCount) break;

        vec2 sp;
        if (!projectPx(uSpeakers[s], ro, fwd, right, up, sp)) continue;

        float z = dot(uSpeakers[s] - ro, fwd);
        float level = clamp(uSpeakerEnergy[s], 0.0, 1.0);
        float activity = smoothstep(0.03, 0.95, level);

        // 小 3D 扬声器图标：尺寸按透视缩放，发声音量只让它略大。
        float sPx = clamp(0.055 * 0.5 * uRes.y / (z * 0.55), 2.2, 13.0);
        sPx *= mix(0.90, 1.15, activity);

        int fam = familyOf(uSpeakers[s]);
        vec3 famCol = (uVizStyle == 0) ? familyColor(fam) : vizFamilyColor(fam);
        // 像素级包围盒剔除：图标 8 个角投影 + 12 条边 SDF 每像素非常贵，
        // 仅对落在图标屏幕包围圆内的像素计算（绝大多数像素直接跳过）。
        if (length(px - sp) <= sPx * 2.6 + 4.0) {
            // 箱体正面朝向房间中心（监听位 / rE 球心），而不是面向相机。
            vec2 icon = speakerIcon(px, uSpeakers[s], ro, fwd, right, up, sPx);
            float lit = mix(0.30, 1.0, activity);
            acc += famCol * lit * (icon.x * 0.80 + icon.y * 0.85);
        }

        if (uVizStyle == 0 && uJetStyle != 0 && hasSrc && level > 0.01) {
            // 喷射物由用户选择：关闭 / 粒子束 / 波形体。后两者共用同一条
            // 扬声器 → 声像连线，颜色跟随该扬声器所属分区。
            float jet = (uJetStyle == 2)
                            ? waveformJet(px, sp, src, s, level, uTime)
                            : particleStream(px, sp, src, level, uTime);
            float gain = mix(0.55, 1.35, activity);
            acc += famCol * gain * jet;
        }
    }

    // 前墙 FRONT：低亮度贴在墙上，不喧宾夺主。
    float label = frontLabel(px, ro, fwd, right, up);
    acc += vec3(0.50, 0.40, 0.26) * 0.85 * label;

    // 低音音箱：固定在左侧 1/3，亮度随 LFE 电平变化。
    vec3 subAnchor = vec3(-uRoom.x / 3.0, -uRoom.y, uRoom.z);
    vec2 subIcon = subwooferIcon(px, subAnchor, ro, fwd, right, up);
    float lfe = smoothstep(0.02, 0.85, clamp(uLfeEnergy, 0.0, 1.0));
    vec3 subCol = mix(vec3(0.30, 0.25, 0.19), vec3(0.95, 0.78, 0.48), lfe);
    acc += subCol * (subIcon.x * 0.80 + subIcon.y * 0.90);

    return acc * T;
}

// ---------------------------------------------------------------- 虚拟声像十字
// 整体声场的虚拟声像位置：三条互相垂直的短杆组成一个绿色立体十字。
// 它和频率球是两套语义——十字只标「整体声像在哪」，颜色 / 大小不随频段变化；
// 频率球负责「哪些频段、从哪个方向来」。用屏幕空间线段绘制，透视投影会
// 自然给出三根杆的长度差和近粗远细，不需要真的做体积求交。
vec4 imageCross(vec3 ro, vec3 fwd, vec3 right, vec3 up, vec2 px) {
    // 静音时没有虚拟声像，不保留旧位置。
    if (uEnergyA < 0.02) return vec4(0.0);

    vec2 center;
    if (!projectPx(uPosA, ro, fwd, right, up, center)) return vec4(0.0);

    const float halfArm = 0.080;  // 半臂长（米）
    const float rWorld = 0.0085;  // 杆半径（米）
    const float gain = 1.0;

    vec3 axes[3];
    axes[0] = vec3(1.0, 0.0, 0.0);
    axes[1] = vec3(0.0, 1.0, 0.0);
    axes[2] = vec3(0.0, 0.0, 1.0);

    // 预乘 alpha：十字要「盖住」底下的暖色球，而不是把绿色加在橙色上
    // 变成黄白。这样无论球簇多亮，十字都保持饱和的绿。
    vec3 acc = vec3(0.0);
    float aAcc = 0.0;

    for (int i = 0; i < 3; i++) {
        vec3 p0 = uPosA - axes[i] * halfArm;
        vec3 p1 = uPosA + axes[i] * halfArm;
        vec2 s0, s1;
        if (!projectPx(p0, ro, fwd, right, up, s0)) continue;
        if (!projectPx(p1, ro, fwd, right, up, s1)) continue;

        float z0 = max(dot(p0 - ro, fwd), 0.05);
        float z1 = max(dot(p1 - ro, fwd), 0.05);
        float w0 = clamp(rWorld * 0.5 * uRes.y / (z0 * 0.55), 1.0, 9.0);
        float w1 = clamp(rWorld * 0.5 * uRes.y / (z1 * 0.55), 1.0, 9.0);

        float d = segDistPx(px, s0, s1);
        float along = clamp(dot(px - s0, s1 - s0) / max(dot(s1 - s0, s1 - s0), 1e-4), 0.0, 1.0);
        float w = mix(w0, w1, along);
        float m = 1.0 - smoothstep(w * 0.55, w * 1.55, d);

        // 朝向相机的一端更亮，背离的一端稍暗，强化「这是一个立体标记」。
        float nearEnd = z0 <= z1 ? 0.0 : 1.0;
        float shade = mix(mix(1.0, 0.55, nearEnd), mix(0.55, 1.0, nearEnd), along);

        float a = m * 0.92 * gain * shade;
        acc += vec3(0.12, 0.92, 0.30) * a * (1.0 - aAcc);
        aAcc += a * (1.0 - aAcc);
    }

    // 中心核：一小点更亮的绿白，让三条杆有共同的视觉重心。
    float zc = max(dot(uPosA - ro, fwd), 0.05);
    float rc = clamp(rWorld * 1.15 * 0.5 * uRes.y / (zc * 0.55), 1.2, 8.0);
    float mc = 1.0 - smoothstep(rc * 0.30, rc * 1.45, length(px - center));
    float ac = mc * 0.95;
    acc += vec3(0.45, 1.00, 0.62) * ac * (1.0 - aAcc);
    aAcc += ac * (1.0 - aAcc);

    return vec4(acc, aAcc);
}

// ---------------------------------------------------------------- 信号驱动球簇
// “聚则成体”：每颗球 = 一个子带分量，而不是程序化撒在固定球面上的装饰。
// 个数因此与信号直接相关：
//   * 活跃频段越多 → 球越多（正弦 ≈ 2~4 颗，宽带噪声 ≈ 30+ 颗）；
//   * 某频段的能量集中在少数扬声器 → 融合成 1 颗幻像球；
//   * 能量铺开且相邻声道不相关 → 分裂成多颗，最多每频段 2 颗；
//   * 相邻声道相关（高 NCC）时，两颗球并成一颗放在两者之间（融合）。
// 每颗球按「视线到球心的垂直距离」解析积分，每像素 O(K)。
//
// 主体：映射层每帧比较所有球，给出 uBeadFocus（0..1）与 uBeadSubject。
// 高 focus 的球核更大、更亮、柔光更宽，并在第二遍绘制中最后叠加——
// 听音位附近那颗真正冒出来的主体球不会再被远处的频段颗粒盖住。
vec4 beadSample(int i, vec3 ro, vec3 rd, float t, float diffusion) {
    vec4 bp = uBeadPos[i];
    vec4 bd = uBeadData[i];
    float e = bd.x;
    if (e <= 0.002) return vec4(0.0);

    float focus = clamp(uBeadFocus[i], 0.0, 1.0);

    vec3 oc = bp.xyz - ro;
    float tc = dot(oc, rd);
    if (tc <= 0.0) return vec4(0.0);

    float perp2 = max(0.0, dot(oc, oc) - tc * tc);
    // 主体球连高斯核本身都放大一点，而不只是提亮。
    float sigma = max(0.009, bp.w * 1.15) *
                  mix(1.0, 1.32, clamp(diffusion, 0.0, 1.0)) *
                  (1.0 + 0.62 * focus);
    // PRD §6.9：与 ISA 相关系数挂钩——高相关（r > 0.8）时球体收缩，
    // 提示声场聚束 / 同相；反相由 main() 的红色脉冲告警。
    sigma *= mix(1.0, 0.78, smoothstep(0.80, 0.98, clamp(uCorr, -1.0, 1.0)));
    // 先做高斯指数阈值判断再算 exp：exp(-6.2146) = 0.002，与原 g < 0.002 早退完全等价，
    // 但屏幕上大多数远离球心的像素可省掉一次 exp 与后续全部着色计算（核显高分辨率关键优化）。
    float expArg = perp2 / (2.0 * sigma * sigma);
    if (expArg > 6.2146) return vec4(0.0);
    float g = exp(-expArg);
    if (g < 0.002) return vec4(0.0);

    // 呼吸只做极轻、极慢的整体起伏：真实的球不应该每秒自己闪几次。
    float pulse = 0.94 + 0.06 * sin(t * (0.22 + 0.26 * bd.z) + bd.z * 6.2831853);
    float e3 = pow(max(e, 0.0), 1.25) * pulse * (1.0 + 2.6 * focus);
    float wall = softContainer(bp.xyz, 0.35);

    // 清晰的球核 + 一小圈柔光：高斯取 2 次方把核心收紧，
    // 保留少量光晕维持球体的体积感；主体球的柔光明显更宽。
    float core = pow(g, 2.0);
    float halo = g * mix(0.16, 0.58, focus);
    float tauCore = (core + halo) * 0.020 * 700.0 * e3;
    // 低能量区平滑淡出：映射层把门限压到 0.025 后，衰减尾巴仍留在表里，
    // 由这里在 0.025–0.06 之间把 alpha 收到 0。没有这道渐变，球会在门限
    // 处硬切，听感上像是「啪」地消失。
    float vis = smoothstep(0.020, 0.060, e);
    float aCore = (1.0 - exp(-tauCore)) * wall * vis;

    int fam = int(bd.w + 0.5);
    vec3 col = colorByFreq(clamp(bd.y, 0.0, 1.0), fam);
    // HDR 提亮：ACES 后主体球比射线更醒目、色相不漂白；次要球在有明确
    // 主体时轻微退后，保证「主次」一眼可读。
    col *= mix(1.55, 2.05, focus);
    col *= 1.0 - 0.30 * uBeadSubject * (1.0 - focus);
    return vec4(col * aCore, aCore);
}

vec3 beadLayer(vec3 ro, vec3 rd, float T, float diffusion, float t) {
    vec3 coreAcc = vec3(0.0);
    float coreA = 0.0;

    // 主机端已把“次要球”排在前面、“主体球”(focus >= 0.35) 排在最后，
    // 单遍按顺序累积即可保证主体永远在最上层（等价于原来的两遍绘制），
    // 但每像素的球评估次数减半 —— 核显高分辨率渲染的关键优化。
    for (int i = 0; i < MAX_BEADS; i++) {
        if (i >= uBeadCount) break;
        float focus = clamp(uBeadFocus[i], 0.0, 1.0);
        bool subjectPass = focus >= 0.35;

        vec4 s = beadSample(i, ro, rd, t, diffusion);
        // 主体球只让已累积的球遮挡 55%，即使前面已经有整簇球，
        // 最响的那颗仍然能透出来。
        float occlusion = 1.0 - coreA * (subjectPass ? 0.55 : 1.0);
        coreAcc += s.rgb * max(0.0, occlusion);
        coreA += s.a * (1.0 - coreA);
    }

    return coreAcc * T;
}

// ---------------------------------------------------------------- 低频光池
// LFE 没有方向。之前的同心圆水波与地面网格折射都太像「水面特效」，
// 且扩散半径远大于真实低频能量该占的空间。现在改成音箱脚下的一片光池：
//   * 柔和径向衰减定义范围，半径由电平缓慢增长并封顶（约 0.8 m）；
//   * 慢速焦散用三组不规则波矢的干涉，完全平滑，没有环状波前；
//   * 低音冲击只让整片光池轻轻一涨，不再向外滚圈。
// 亮度低于球核、范围也小于一只音箱的辐射区，避免抢走主体。
vec2 lfePoolCenter() {
    return vec2(-uRoom.x / 3.0, uRoom.z - 0.55);
}

vec3 lfePool(vec3 ro, vec3 rd) {
    float level = clamp(uLfeEnergy, 0.0, 1.0);
    if (level <= 0.01) return vec3(0.0);
    if (rd.y > -0.001) return vec3(0.0);

    float t = -(ro.y + uRoom.y) / rd.y;
    if (t <= 0.0) return vec3(0.0);
    vec3 p = ro + rd * t;
    if (abs(p.x) > uRoom.x || abs(p.z) > uRoom.z) return vec3(0.0);

    vec2 d = p.xz - lfePoolCenter();
    float r = length(d);

    // 光池半径随电平缓慢增长，但严格封顶：再响也只覆盖音箱脚下约 0.8 m，
    // 不铺满房间。真实低频是近场空气推动，不是整块地面发光。
    float radius = 0.30 + 0.28 * sqrt(level);
    float rr = r / radius;
    float pool = exp(-rr * rr * 2.0) * (1.0 - smoothstep(0.95, 1.35, rr));

    // 慢速焦散：三组不规则波矢的干涉，纹理尺度大、变化慢，没有同心环。
    vec2 q = d * 1.5;
    float c = sin(dot(q, vec2(5.3, 4.1)) + uTime * 0.55)
            + sin(dot(q, vec2(-4.7, 5.9)) - uTime * 0.41)
            + sin(dot(q, vec2(3.1, -6.3)) + uTime * 0.33);
    float caustic = pow(clamp(0.55 + 0.26 * c, 0.0, 1.0), 2.6);

    // 冲击只让光池轻轻一涨：用脉冲年龄做平滑包络，没有空间波圈。
    float swell = 0.0;
    for (int i = 0; i < MAX_LFE_PULSES; ++i) {
        if (i >= uLfePulseCount) break;
        float age = max(uLfePulseAge[i], 0.0);
        float amp = clamp(uLfePulseAmp[i], 0.0, 1.0);
        swell += amp * exp(-age * 2.4) * smoothstep(0.0, 0.05, age);
    }
    swell = clamp(swell, 0.0, 1.0);

    float intensity = pow(level, 1.40) * (0.50 + 0.50 * caustic) *
                      (0.78 + 0.30 * swell);

    // 暖金低频光池（与播放器金铜色系一致）
    vec3 col = vec3(0.16, 0.095, 0.035) * intensity;
    col += vec3(0.42, 0.27, 0.11) * intensity * caustic;
    return col * pool * 0.72;
}

vec3 floorGrid(vec3 ro, vec3 rd) {
    if (rd.y > -0.001) return vec3(0.0);
    float t = -(ro.y + uRoom.y) / rd.y;
    if (t <= 0.0) return vec3(0.0);
    vec3 p = ro + rd * t;
    if (abs(p.x) > uRoom.x || abs(p.z) > uRoom.z) return vec3(0.0);

    vec2 q = p.xz;
    vec2 g = abs(fract(q) - 0.5);
    float line = smoothstep(0.02, 0.05, min(g.x, g.y));
    float fade = 1.0 - smoothstep(1.0, 2.6, length(p.xz));
    // 地板网格：暖铜棕（原冷蓝），像黑金 UI 的细描边一样退到背景里
    return vec3(0.20, 0.14, 0.075) * line * 0.24 * fade;
}

// 空气/背景：LuminousPlayer 暖黑底（#0A0806 量级）+ 极淡铜金径向微光 +
// 房间内一层很薄的暖雾。只改环境氛围，不触碰声像球与分区分色。
vec3 airGlow(vec3 ro, vec3 rd) {
    vec3 col = vec3(0.0037, 0.0024, 0.0014);
    float radial = exp(-2.4 * dot(rd.xy, rd.xy));
    col += vec3(0.010, 0.0065, 0.0032) * radial;

    // 解析盒求交，拿到射线在房间内的长度；薄暖雾让空气有体积感但不遮挡主体
    vec3 inv = 1.0 / (rd + vec3(1e-5));
    vec3 t0 = (-uRoom - ro) * inv;
    vec3 t1 = ( uRoom - ro) * inv;
    vec3 tmin = min(t0, t1);
    vec3 tmax = max(t0, t1);
    float tn = max(max(tmin.x, tmin.y), max(tmin.z, 0.0));
    float tf = min(min(tmax.x, tmax.y), tmax.z);
    if (tf > tn) {
        float len = tf - tn;
        col += vec3(0.0060, 0.0040, 0.0021) * (1.0 - exp(-len * 0.16));
    }
    return col;
}

// ============================================================================
// M21 新可视化（暖黑金体系；uVizStyle = 1 声波池 / 2 金丝声弦 / 3 声幕极光）
// 三者都只读真实分析数据：逐扬声器 RMS 包络（含 2.58 s 历史）、LFE 脉冲、
// 谱质心、扩散度、相关度。可视化的波前/光脉冲是“慢动作隐喻”，不是物理声速。
// ============================================================================

float speakerHistAt(int s, float ageSec) {
    float win = max(uHistWindow, 0.02);
    float x = (1.0 - clamp(ageSec / win, 0.0, 1.0)) * float(HIST_SAMPLES - 1);
    int i0 = int(floor(x));
    int i1 = min(i0 + 1, HIST_SAMPLES - 1);
    float f = x - float(i0);
    int base = s * HIST_SAMPLES;
    int a = base + i0;
    int b = base + i1;
    float va = packedComponent(uSpeakerHist[a >> 2], a & 3);
    float vb = packedComponent(uSpeakerHist[b >> 2], b & 3);
    return mix(va, vb, f);
}

// ---------------------------------------------------------------- 声波池
// M22：把房间地面做成一个略高于地板的深色水池（水面 y = -uRoom.y + 0.42），
// 深蓝黑水面上叠加多频段、被角度域扭曲的有机涟漪、天花灯带倒影、墙面焦散与
// 各扬声器投入水面的体积光束。波前仍由逐扬声器包络历史的传播延迟驱动，
// 只是每只音箱用三条不同波长/相速的波列 + 波包包络，避免机械的规则同心圆。
struct WaveSample {
    float h;
    vec3 col;
};

float waterLevel() {
    return -uRoom.y + 0.42;
}

// 便宜的双向有机扰动（不需纹理）：两层扭曲正弦，模拟水面持续的背景涌动。
float organicWaterNoise(vec2 p, float t) {
    float n = sin(p.x * 1.7 + sin(p.y * 1.3 + t * 0.21) * 1.4)
            * cos(p.y * 1.9 + sin(p.x * 1.5 - t * 0.17) * 1.3);
    n += 0.55 * sin(p.x * 3.7 - p.y * 3.1 + t * 0.43 + sin(p.y * 2.3 + t * 0.20) * 1.2);
    n += 0.30 * sin(p.x * 6.1 + p.y * 5.3 - t * 0.57 + sin(p.x * 1.9 - t * 0.15) * 1.5);
    return n / 1.85;
}

// 墙面/池面上的流动焦散光网（金线网状）。
float causticNet(vec2 q, float t) {
    float c1 = sin(q.x * 4.7 + sin(q.y * 3.1 + t) * 1.5 + t * 1.1);
    float c2 = sin(q.y * 5.3 + sin(q.x * 2.7 - t * 0.8) * 1.4 - t * 0.9);
    float c3 = sin((q.x + q.y) * 3.1 + t * 0.7 + sin(q.x * 4.0 - t) * 0.8);
    float v = clamp(0.5 + 0.22 * c1 + 0.22 * c2 + 0.14 * c3, 0.0, 1.0);
    return pow(v, 4.0);
}

WaveSample sampleWater(vec2 p, float time) {
    WaveSample w;
    w.h = 0.0;
    w.col = vec3(0.0);
    const float cViz = 1.45; // 慢动作声速：比旧版更慢，涟漪自然舒展
    float diffusion = clamp(uDiffusion, 0.0, 1.0);
    float activeNow = 0.0;

    for (int s = 0; s < MAX_SPEAKERS; ++s) {
        if (s >= uSpeakerCount) break;
        activeNow += smoothstep(0.02, 0.55, clamp(uSpeakerEnergy[s], 0.0, 1.0));
        vec3 sp = uSpeakers[s];
        // 静态微偏移：让规则同心圆有一点自然偏心
        vec2 src = sp.xz + vec2(sin(float(s) * 2.3 + 0.7), cos(float(s) * 1.7 + 0.2))
                            * (0.06 + 0.08 * diffusion);
        vec2 dv = p - src;
        float r = length(dv) + 1e-4;
        float ang = atan(dv.y, dv.x);
        float age = r / cViz;
        float env = clamp(speakerHistAt(s, age), 0.0, 1.0);
        if (env < 0.006) continue;
        float atten = 1.0 / (1.0 + 0.30 * r);
        float jitter = diffusion * (float(s) * 1.93 + 0.35 * sin(time * 0.9 + float(s) * 1.1));
        float anti = (uCorr < -0.08 && (s & 1) == 1) ? 3.14159265 : 0.0;

        // 角度域扭曲半径：波前不再是尺规圆，而是被水流轻轻揉皱的曲线
        float rw = r + 0.11 * sin(ang * 3.0 + float(s) * 1.7 + time * 0.35) * smoothstep(0.15, 1.6, r)
                     + 0.055 * sin(ang * 5.0 - time * 0.27 + float(s) * 0.9) * smoothstep(0.05, 1.0, r);

        // 三条波列：主波 + 细碎毛细波 + 长涌浪（不同波数/相速，产生自然干涉）
        float pA = rw * 8.8 - time * 9.4 + jitter + anti + float(s) * 0.719;
        float pB = rw * 14.6 - time * 12.2 + 1.2 * sin(ang * 2.0 + time * 0.30 + float(s)) + anti + float(s) * 1.37;
        float pC = rw * 5.4 - time * 6.2 + 0.6 * sin(ang * 3.0 + time * 0.22 + float(s) * 1.3) + anti * 0.7 + float(s) * 2.11;
        float waveA = sin(pA);
        float waveB = sin(pB);
        float waveC = sin(pC);
        float wave = 0.55 * waveA + 0.22 * waveB + 0.23 * waveC;

        // 波包包络：让波列一段段出现/消散，而不是一圈圈永恒规整的亮环
        float envA = 0.62 + 0.38 * sin(ang * 2.0 - rw * 1.35 + time * 0.55 + float(s) * 1.9);
        float envB = 0.68 + 0.32 * sin(ang * 3.0 + rw * 0.85 - time * 0.40 + float(s) * 0.7);
        wave *= mix(envA, envB, 0.5);

        w.h += env * atten * wave;
        // 波峰金线：用尖锐的波峰权重勾出细亮的金色涟漪环（比铺满整片波峰更接近真实水面反光）
        float crestLine = pow(clamp(waveA, 0.0, 1.0), 24.0);
        vec3 sc = mix(vizFamilyColor(familyOf(sp)), vec3(1.00, 0.42, 0.08), 0.75);
        w.col += sc * env * atten * (0.006 + 1.45 * crestLine) * 0.85;
    }
    // 多声道同时发声时软归一，单只测试音保持全亮度
    float mixNorm = 1.0 / (1.0 + 0.20 * max(activeNow - 1.0, 0.0));
    w.h *= mixNorm;
    w.col *= mixNorm;

    // 水面持续有机涌动（与具体声道无关，让静水也有自然呼吸感）
    float eGlob = clamp(uEnergyA, 0.0, 1.0);
    float n1 = organicWaterNoise(p * 1.10, time);
    float n2 = organicWaterNoise(p * 2.1 + vec2(3.7, 1.3), time * 1.3 + 4.0);
    w.h += (0.038 + 0.075 * eGlob) * n1 + 0.018 * n2;
    w.col += vec3(0.55, 0.40, 0.22) * max(n2, 0.0) * (0.02 + 0.05 * eGlob);

    // LFE：整池缓慢起伏 + 从低音音箱脚下向外扩散的有机波包（真实脉冲年龄驱动）
    vec2 lfec = lfePoolCenter();
    float rl = length(p - lfec);
    float lfe = clamp(uLfeEnergy, 0.0, 1.0);
    float slowPhase = 6.2831853 * (rl / 2.5 - time * 0.20);
    w.h += lfe * 0.38 * sin(slowPhase) * exp(-rl * 0.16);
    w.col += vec3(0.84, 0.44, 0.15) * lfe * 0.06 * exp(-rl * 0.22) * (0.6 + 0.4 * sin(slowPhase + 1.3));
    for (int i = 0; i < MAX_LFE_PULSES; ++i) {
        if (i >= uLfePulseCount) break;
        float age = max(uLfePulseAge[i], 0.0);
        float amp = clamp(uLfePulseAmp[i], 0.0, 1.0);
        float radius = age * 2.6;
        float sig = 0.24 + age * 0.06;
        float dr = (rl - radius) / sig;
        float ring = exp(-dr * dr) * exp(-age * 1.0) * smoothstep(0.0, 0.04, age);
        w.h += amp * ring * 0.75 * sin((rl - radius) * 11.0);
        w.col += vec3(1.0, 0.58, 0.22) * amp * ring * 0.36;
    }

    // 扩散度：把规则波前打碎成细碎微光（与上面的相位抖动叠加）
    if (diffusion > 0.04) {
        float n = sin(p.x * 13.0 + time * 1.3) * sin(p.y * 17.0 - time * 0.9)
                * sin((p.x + p.y) * 7.3 + time * 0.6);
        w.h += diffusion * n * 0.085;
        w.col += vec3(0.85, 0.72, 0.55) * max(n, 0.0) * diffusion * 0.14;
    }
    return w;
}

// 池壁/池沿背景：深色石材 + 铜缝 + 水线以上的流动焦散与水面线铜边。
vec3 poolWall(vec3 p, vec3 n, float waterY) {
    vec3 col = vec3(0.0072, 0.0062, 0.0052);
    float seam;
    if (abs(n.y) > 0.5) {
        vec2 d = abs(fract(p.xz / 1.25 + 0.5) - 0.5) * 1.25;
        seam = smoothstep(0.026, 0.010, min(d.x, d.y));
        col *= 0.70;
        col += vec3(0.16, 0.10, 0.042) * seam * 0.50;
        return col;
    }
    float wc = (abs(n.x) > 0.5) ? p.z : p.x;
    vec2 t = vec2(wc, p.y);
    vec2 d = abs(fract(t / vec2(1.25, 1.0) + 0.5) - 0.5) * vec2(1.25, 1.0);
    seam = smoothstep(0.024, 0.009, min(d.x, d.y));
    col += vec3(0.18, 0.11, 0.048) * seam * 0.55;

    float hAbove = p.y - waterY;
    // 水线以上由水面反光投到墙上的细密流动焦散（只贴着水线一条窄带，不再铺满整墙）
    float fade = smoothstep(0.0, 0.12, hAbove) * exp(-max(hAbove, 0.0) * 2.8);
    float cnet = causticNet(vec2(wc * 1.75, p.y * 2.20), uTime * 0.55);
    float act = 0.20 + 0.80 * clamp(uEnergyA, 0.0, 1.0);
    col += vec3(0.86, 0.63, 0.33) * cnet * fade * act * 0.085;
    // 水面线的一圈铜金反光唇边
    col += vec3(0.58, 0.40, 0.19) * exp(-abs(hAbove) * 40.0) * 0.60;

    // 邻近扬声器的柔和墙面光晕
    for (int s = 0; s < MAX_SPEAKERS; ++s) {
        if (s >= uSpeakerCount) break;
        float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
        if (lvl < 0.02) continue;
        vec3 sp = uSpeakers[s];
        float d2 = dot(p - sp, p - sp);
        col += vizFamilyColor(familyOf(sp)) * lvl * exp(-d2 / 0.30) * 0.055;
    }
    return col;
}

// boxExitPoint 定义在本函数之后（声幕极光段），这里先声明。
bool boxExitPoint(vec3 ro, vec3 rd, out vec3 p, out vec3 n, out float tExit);

vec3 wavePoolScene(vec3 ro, vec3 rd, vec3 fwd, vec3 right, vec3 up, vec2 px, float T) {
    vec3 col = vec3(0.0);
    float waterY = waterLevel();
    float eGlob = clamp(uEnergyA, 0.0, 1.0);
    float lfe = clamp(uLfeEnergy, 0.0, 1.0);

    // 水面：抬高到 y = waterLevel() 的深色水池，而非贴着地板的平纹
    bool waterHit = false;
    float tWater = 1e9;
    vec3 pw = vec3(0.0);
    if (rd.y < -0.001) {
        tWater = (waterY - ro.y) / rd.y;
        if (tWater > 0.0) {
            pw = ro + rd * tWater;
            if (abs(pw.x) <= uRoom.x && abs(pw.z) <= uRoom.z) waterHit = true;
        }
    }

    // 背景墙/天花/池壁
    vec3 pe, ne;
    float tExit = 1e9;
    bool hasExit = boxExitPoint(ro, rd, pe, ne, tExit);
    bool wallVisible = hasExit && (!waterHit || tExit < tWater - 0.001);
    if (wallVisible) {
        if (pe.y < waterY + 0.015 && ne.y < 0.5) {
            // 池壁水下部分：深色湿石 + 水线亮边
            col += vec3(0.006, 0.009, 0.011) + vec3(0.34, 0.24, 0.11) * exp(-abs(pe.y - waterY) * 30.0) * 0.55;
        } else {
            col += poolWall(pe, ne, waterY);
        }
    }

    if (waterHit) {
        WaveSample w0 = sampleWater(pw.xz, uTime);
        float eps = 0.11;
        WaveSample wx = sampleWater(pw.xz + vec2(eps, 0.0), uTime);
        WaveSample wz = sampleWater(pw.xz + vec2(0.0, eps), uTime);

        // 高度场梯度 → 水面法线（把波峰/波谷变成可见的明暗起伏；限幅避免多声道叠加后过曝）
        float gx = clamp((wx.h - w0.h) / eps, -1.9, 1.9);
        float gz = clamp((wz.h - w0.h) / eps, -1.9, 1.9);
        float slopeScale = 0.19 + 0.06 * eGlob;
        vec3 n = normalize(vec3(-gx * slopeScale, 1.0, -gz * slopeScale));

        // 极轻的高频微涟漪法线：只添加细碎闪烁，不破坏主涟漪的连贯性
        vec2 mp = pw.xz;
        vec2 micro = vec2(
            sin(mp.x * 11.7 + mp.y * 2.9 + uTime * 1.5) + 0.5 * sin(mp.x * 7.3 - mp.y * 9.7 - uTime * 1.2),
            cos(mp.y * 12.3 - mp.x * 2.5 + uTime * 1.3) + 0.5 * cos(mp.y * 8.1 + mp.x * 9.3 - uTime * 1.0));
        n = normalize(n + vec3(micro.x, 0.0, micro.y) * 0.007);

        vec3 vdir = normalize(-rd);
        float ndv = max(dot(n, vdir), 0.0);
        float fres = 0.09 + 0.91 * pow(1.0 - ndv, 5.0);

        // 水面菲涅尔倒影：把上方天花灯带/顶置音箱真实反射到水面
        vec3 refl = reflect(rd, normalize(mix(vec3(0.0, 1.0, 0.0), n, 0.40)));
        vec3 envRefl = vec3(0.004, 0.007, 0.010);
        if (refl.y > 0.02) {
            float tc = (uRoom.y - pw.y) / refl.y;
            vec3 hp = pw + refl * tc;
            float strip = 0.0;
            strip += exp(-pow((abs(hp.x) - 0.85) / 0.13, 2.0)) * smoothstep(uRoom.z + 0.1, uRoom.z - 0.4, abs(hp.z));
            strip += 0.55 * exp(-pow((abs(hp.z) - 0.7) / 0.09, 2.0)) * smoothstep(uRoom.x + 0.05, uRoom.x - 0.5, abs(hp.x));
            vec3 ceilCol = vec3(0.008, 0.007, 0.006) + vec3(1.0, 0.58, 0.22) * strip * (0.28 + 0.22 * eGlob);
            for (int s = 0; s < MAX_SPEAKERS; ++s) {
                if (s >= uSpeakerCount) break;
                float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
                if (lvl < 0.02) continue;
                vec3 sp = uSpeakers[s];
                if (sp.y < 0.55) continue;
                vec3 d3 = hp - sp;
                ceilCol += vizFamilyColor(familyOf(sp)) * exp(-dot(d3, d3) / 0.14) * lvl * 0.55;
            }
            envRefl = ceilCol;
        }
        col += envRefl * fres * 1.45;

        // 深水底色：近池沿略浅、池心深蓝黑
        float shore = smoothstep(0.0, 0.45, min(uRoom.x - abs(pw.x), uRoom.z - abs(pw.z)));
        vec3 deep = vec3(0.0035, 0.0100, 0.0190);
        vec3 shallow = vec3(0.013, 0.030, 0.040);
        vec3 water = mix(shallow, deep, shore);
        water += vec3(0.002, 0.008, 0.016) * (0.35 + 0.45 * eGlob);

        float hClamped = clamp(w0.h, -1.8, 2.4);
        float crest = smoothstep(0.04, 0.80, hClamped);
        // 波峰直接用尖峰权重点亮为饱和琥珀金，避免叠色后变浅发白
        float crestEnergy = clamp(dot(w0.col, vec3(0.60, 0.35, 0.10)), 0.0, 2.2);
        water += vec3(1.00, 0.50, 0.13) * crestEnergy * 1.05;
        vec3 waveCol = w0.col / (1.0 + 0.80 * max(w0.col.r, max(w0.col.g, w0.col.b)));
        water += waveCol * 0.045;

        // 水面上的焦散金网（随波峰增强）
        float cnet = causticNet(pw.xz * 0.95, uTime * 0.75);
        water += vec3(1.0, 0.42, 0.10) * cnet * (0.012 + 0.10 * crest) * (0.35 + 0.65 * eGlob) * 0.35;

        // 池沿一圈细铜金边
        float edge = 1.0 - smoothstep(0.0, 0.045, min(uRoom.x - abs(pw.x), uRoom.z - abs(pw.z)));
        water += vec3(0.48, 0.33, 0.15) * edge * 0.72;

        // 中央听音环：环心随总能量/周围波高轻微呼吸
        float rr = length(pw.xz);
        float ring = exp(-pow((rr - 0.78) / 0.020, 2.0));
        float ringGlow = exp(-pow((rr - 0.78) / 0.16, 2.0)) * 0.16;
        float here = clamp(0.22 + uEnergyA * 0.55 + w0.h * 0.42, 0.0, 1.0);
        water += vec3(0.96, 0.74, 0.40) * (ring * 0.95 + ringGlow) * (0.26 + 0.74 * here);

        col += water;
    }

    // 所有活动扬声器投入水面的体积光束（顶置为垂直香槟光柱，其余为向内倾斜的暖金光锥）。
    // 真实包络驱动亮度；光锥从音箱处收束、向水面展开，并带缓慢流动的雾粒纹理。
    float activeCount = 0.0;
    for (int s = 0; s < MAX_SPEAKERS; ++s) {
        if (s >= uSpeakerCount) break;
        activeCount += smoothstep(0.02, 0.55, clamp(uSpeakerEnergy[s], 0.0, 1.0));
    }
    float shaftNorm = 1.0 / (1.0 + 0.24 * max(activeCount - 1.0, 0.0));
    for (int s = 0; s < MAX_SPEAKERS; ++s) {
        if (s >= uSpeakerCount) break;
        float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
        if (lvl < 0.02) continue;
        vec3 sp = uSpeakers[s];
        bool isTop = sp.y > 0.55;
        vec3 foot;
        if (isTop) {
            foot = vec3(sp.x, waterY, sp.z);
        } else {
            vec2 in2 = normalize(vec2(-sp.x, -sp.z) + vec2(1e-4));
            foot = vec3(sp.x + in2.x * 0.55, waterY, sp.z + in2.y * 0.55);
        }
        vec2 a, b;
        if (!projectPx(sp, ro, fwd, right, up, a)) continue;
        if (!projectPx(foot, ro, fwd, right, up, b)) continue;
        vec2 ab = b - a;
        float segLen = max(length(ab), 1.0);
        float along = clamp(dot(px - a, ab) / (segLen * segLen), 0.0, 1.0);
        float d = length(px - (a + ab * along));
        float w = mix(isTop ? 2.0 : 1.4, isTop ? 16.0 : 14.0, along) * (0.82 + 0.45 * lvl);
        float beam = exp(-pow(d / w, 2.0));
        float halo = exp(-d / max(w * 1.8, 1.0)) * 0.09 * (1.0 - along * 0.4);
        float flow = 0.55 + 0.45 * sin(along * 19.0 - uTime * (2.0 + 1.4 * lvl) + float(s) * 1.7 + d * 0.03);
        float ends = smoothstep(0.0, 0.06, along) * (1.0 - smoothstep(0.80, 1.0, along) * 0.55);
        vec3 sc = mix(vec3(1.0, 0.72, 0.36), vizFamilyColor(familyOf(sp)), 0.32);
        float strength = (isTop ? 1.15 : 0.22) * lvl * shaftNorm * ends;
        col += sc * (beam * 0.56 + halo * flow) * flow * strength;

        // 光源处的暖光点
        float da = length(px - a);
        col += sc * exp(-pow(da / (4.0 + 5.0 * lvl), 2.0)) * lvl * shaftNorm * 0.24;

        // 水面落点光斑 + 向外漾开的细碎闪光环
        vec2 fp;
        if (projectPx(foot, ro, fwd, right, up, fp)) {
            float fr = length(px - fp);
            float footGlow = exp(-pow(fr / (9.0 + 15.0 * lvl), 2.0)) * (0.25 + 0.22 * sin(uTime * 2.2 + float(s)));
            col += sc * footGlow * lvl * shaftNorm * (isTop ? 0.60 : 0.36);
            float ripple = sin(fr * 0.55 - uTime * 3.2 + float(s));
            col += sc * max(ripple, 0.0) * exp(-fr / 42.0) * lvl * shaftNorm * 0.15;
        }
    }

    return col * T;
}

// ---------------------------------------------------------------- 金丝声弦
// 地板参照：暗网格 + 听音环（极轻微，不抢主体）
vec3 stringsFloor(vec3 ro, vec3 rd) {
    if (rd.y > -0.001) return vec3(0.0);
    float t = -(ro.y + uRoom.y) / rd.y;
    if (t <= 0.0) return vec3(0.0);
    vec3 p = ro + rd * t;
    if (abs(p.x) > uRoom.x || abs(p.z) > uRoom.z) return vec3(0.0);
    vec3 col = floorGrid(ro, rd) * 0.85;
    float rr = length(p.xz);
    float ring = exp(-pow((rr - 0.72) / 0.025, 2.0));
    float glow = exp(-pow((rr - 0.72) / 0.22, 2.0)) * 0.10;
    float e = clamp(uEnergyA, 0.0, 1.0);
    col += vec3(0.85, 0.62, 0.30) * (ring * 0.55 + glow) * (0.22 + 0.65 * e);
    return col;
}

vec3 stringsScene(vec3 ro, vec3 rd, vec3 fwd, vec3 right, vec3 up, vec2 px, float T) {
    vec3 col = stringsFloor(ro, rd);
    // 光弦本体由 VolumeRenderer 的 strings 几何 pass 叠加（GL_LINES 风格四边形，仅覆盖弦周围几十像素）。

    // 中央“听音珠”：声场总能量越高越亮、光晕越大；高正相关时外圈出现三股麻花光结
    vec2 pc;
    if (projectPx(vec3(0.0, 0.02, 0.0), ro, fwd, right, up, pc)) {
        float r = length(px - pc);
        float e = clamp(uEnergyA, 0.0, 1.0);
        float core = exp(-pow(r / (4.5 + 7.5 * e), 2.0));
        float glow = exp(-r / (22.0 + 24.0 * e)) * 0.30;
        col += vec3(1.0, 0.84, 0.58) * (core * (0.42 + 0.55 * e) + glow * (0.16 + 0.42 * e));

        float ang = atan(px.y - pc.y, px.x - pc.x);
        float corrPos = smoothstep(0.10, 0.80, max(uCorr, 0.0));
        float ringR = 21.0 + 5.0 * sin(uTime * 0.8);
        float braid = pow(0.5 + 0.5 * sin(ang * 3.0 + r * 0.16 - uTime * 2.0), 4.0);
        float braidMask = exp(-pow((r - ringR) / 5.0, 2.0)) * braid * corrPos * (0.25 + 0.75 * e);
        col += vec3(1.0, 0.70, 0.32) * braidMask * 0.80;

        float haze = exp(-pow((r - ringR) / 12.0, 2.0)) * clamp(uDiffusion, 0.0, 1.0)
                   * (0.20 + 0.45 * e);
        col += vec3(0.80, 0.68, 0.48) * haze * 0.32;
    }

    // 整体声像标记：暖白小珠 + 极小的翡翠色核心（与旧绿色十字语义一致，但收成一颗）
    if (uEnergyA > 0.02) {
        vec2 ip;
        if (projectPx(uPosA, ro, fwd, right, up, ip)) {
            float r = length(px - ip);
            float e = clamp(uEnergyA, 0.0, 1.0);
            float core = exp(-pow(r / (2.0 + 2.8 * e), 2.0));
            float halo = exp(-r / (7.5 + 9.0 * e)) * 0.38;
            vec3 pc2 = mix(vec3(0.35, 0.95, 0.55), vec3(1.0, 0.88, 0.66), smoothstep(0.0, 4.5, r));
            col += pc2 * (core * 0.88 + halo * 0.42) * (0.35 + 0.65 * e);
        }
    }
    return col * T;
}

// ---------------------------------------------------------------- 声幕极光
bool boxExitPoint(vec3 ro, vec3 rd, out vec3 p, out vec3 n, out float tExit) {
    vec3 inv = 1.0 / (rd + vec3(1e-5));
    vec3 t0 = (-uRoom - ro) * inv;
    vec3 t1 = ( uRoom - ro) * inv;
    vec3 tmin = min(t0, t1);
    vec3 tmax = max(t0, t1);
    float tn = max(max(tmin.x, tmin.y), max(tmin.z, 0.0));
    float tf = min(min(tmax.x, tmax.y), tmax.z);
    if (tf <= max(tn, 0.0)) return false;
    p = ro + rd * tf;
    if (tmax.x <= tmax.y && tmax.x <= tmax.z) {
        n = vec3(rd.x > 0.0 ? 1.0 : -1.0, 0.0, 0.0);
    } else if (tmax.y <= tmax.z) {
        n = vec3(0.0, rd.y > 0.0 ? 1.0 : -1.0, 0.0);
    } else {
        n = vec3(0.0, 0.0, rd.z > 0.0 ? 1.0 : -1.0);
    }
    tExit = tf;
    return true;
}

// M22：极光房间改成深色暖黑展墙 + 铜金拼缝，只留扬声器附近的柔和光晕与地面反射；
// 真正的“声幕”由 aurora 几何 pass 在世界空间画出半透明 3D 丝绸，不再把整面墙染成米金。
vec3 auroraWall(vec3 p, vec3 n) {
    float diff = clamp(uDiffusion, 0.0, 1.0);
    vec3 col = vec3(0.0085, 0.0068, 0.0050);

    float seam;
    if (abs(n.y) > 0.5) {
        vec2 d = abs(fract(p.xz / 1.25 + 0.5) - 0.5) * 1.25;
        seam = smoothstep(0.030, 0.012, min(d.x, d.y));
        col *= 0.78;
    } else {
        float wc = (abs(n.x) > 0.5) ? p.z : p.x;
        vec2 t = vec2(wc, p.y);
        vec2 d = abs(fract(t / vec2(1.25, 1.0) + 0.5) - 0.5) * vec2(1.25, 1.0);
        seam = smoothstep(0.030, 0.012, min(d.x, d.y));
    }
    col += vec3(0.105, 0.070, 0.032) * seam * 0.72;

    // 扬声器在墙面/天花上的近距离柔光（方向性光晕，不铺满整墙）
    float halo = 0.0;
    for (int s = 0; s < MAX_SPEAKERS; ++s) {
        if (s >= uSpeakerCount) break;
        float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
        if (lvl < 0.02) continue;
        vec3 sp = uSpeakers[s];
        float d2 = dot(p - sp, p - sp);
        float rad = 0.46 + 0.42 * diff;
        float g = exp(-d2 / rad) * lvl;
        col += vizFamilyColor(familyOf(sp)) * g * 0.12;
        halo += g;
    }
    col += vec3(0.032, 0.020, 0.010) * clamp(uEnergyA, 0.0, 1.0) * (0.05 + 0.16 * diff);
    // 极细金属尘粒，给暗墙一点被丝幕映亮的空气质感
    float grain = sin(p.x * 8.3 + p.y * 7.1) * sin(p.z * 6.7 - p.y * 5.3 + uTime * 0.25);
    col += vec3(0.030, 0.022, 0.012) * max(grain, 0.0) * (0.15 + 0.85 * min(halo, 1.0));
    return col;
}

vec3 auroraFloor(vec3 pf) {
    float e = clamp(uEnergyA, 0.0, 1.0);
    float lfe = clamp(uLfeEnergy, 0.0, 1.0);
    // 深色抛光地面
    vec3 col = vec3(0.0060, 0.0050, 0.0038);
    vec2 d = abs(fract(pf.xz / 1.25 + 0.5) - 0.5) * 1.25;
    float seam = smoothstep(0.035, 0.012, min(d.x, d.y));
    col += vec3(0.060, 0.040, 0.020) * seam * 0.55;

    // 丝幕在抛光地面上的长条倒影：每个活动音箱向内拉出一条柔光
    for (int s = 0; s < MAX_SPEAKERS; ++s) {
        if (s >= uSpeakerCount) break;
        float lvl = clamp(uSpeakerEnergy[s], 0.0, 1.0);
        if (lvl < 0.02) continue;
        vec3 sp = uSpeakers[s];
        vec2 inwardXZ = normalize(vec2(-sp.x, -sp.z) + vec2(1e-4));
        vec2 rel = pf.xz - sp.xz;
        float along = dot(rel, inwardXZ);
        float across = abs(dot(rel, vec2(-inwardXZ.y, inwardXZ.x)));
        float streak = exp(-along * along / 2.0 - across * across / 0.16) * exp(-max(along, 0.0) * 0.45);
        float soft = exp(-dot(rel, rel) / 0.46);
        col += vizFamilyColor(familyOf(sp)) * lvl * (streak * 0.060 + soft * 0.050);
    }

    // 中央听音环与低频呼吸光池
    float r = length(pf.xz);
    float breath = 0.45 + 0.25 * sin(uTime * 1.1);
    float ring = exp(-pow((r - 0.92) / 0.032, 2.0));
    float ringGlow = exp(-pow((r - 0.92) / 0.34, 2.0)) * 0.13;
    col += vec3(0.95, 0.69, 0.35) * (ring * 0.95 + ringGlow) * (0.28 + 0.55 * e + 0.25 * lfe);
    col += vec3(0.24, 0.14, 0.06) * exp(-r * 0.75) * (0.14 + 0.55 * lfe * breath) * 0.55;
    return col;
}

vec3 auroraScene(vec3 ro, vec3 rd, float T) {
    vec3 col = vec3(0.0);

    float floorT = 1e9;
    if (rd.y < -0.001) {
        floorT = -(ro.y + uRoom.y) / rd.y;
        if (floorT > 0.0) {
            vec3 pf = ro + rd * floorT;
            if (abs(pf.x) <= uRoom.x && abs(pf.z) <= uRoom.z) {
                col += auroraFloor(pf);
            } else {
                floorT = 1e9;
            }
        }
    }

    // 墙面 / 天花只留深色展墙与局部光晕；立体丝幕由 aurora 几何 pass 叠加
    vec3 p, n;
    float tExit;
    if (boxExitPoint(ro, rd, p, n, tExit)) {
        bool blockedByFloor = (floorT < 1e8 && floorT < tExit);
        if (!blockedByFloor) {
            if (n.y < -0.5) {
                col += auroraFloor(p);
            } else {
                col += auroraWall(p, n);
            }
        }
    }
    return col * T;
}

void main() {
    vec2 uv = (vUv - 0.5) * 2.0;
    uv.x *= uRes.x / uRes.y;

    // 相机：绕房间中心（0,0,0）的球坐标。默认值与原固定机位一致：
    // yaw = 0, pitch = asin(0.2 / 5.5036), dist = 5.5036。
    vec3 camDir = vec3(sin(uCamYaw) * cos(uCamPitch),
                       sin(uCamPitch),
                       -cos(uCamYaw) * cos(uCamPitch));
    vec3 ro = camDir * uCamDist;
    vec3 fwd = normalize(-ro);
    vec3 right = normalize(cross(vec3(0.0, 1.0, 0.0), fwd));
    vec3 up = cross(fwd, right);
    vec3 rd = normalize(fwd + right * uv.x * 0.55 + up * uv.y * 0.55);

    vec3 col = vec3(0.0);
    float T = 1.0;

    if (uVizStyle == 0) {
        vec3 bg = floorGrid(ro, rd) + lfePool(ro, rd) + airGlow(ro, rd) + videoWallColor(ro, rd);

        // 体积步进已整体移除：它此前只剩独立事件的一团橙色雾，在中央会被
        // 误读成「声像亮核」。房间、扬声器、球簇都是解析绘制，不再需要雾遮挡。

        // 房间框线与扬声器始终可见（用户需要随时看到房间和发声位置），
        // 正在发声的扬声器还会画出 → 能量体的连线。
        col += sceneOverlay(ro, fwd, right, up, vUv * uRes, T);

        // 信号驱动的球簇
        col += beadLayer(ro, rd, T, uDiffusion, uTime);

        col += bg * T;

        // 虚拟声像十字画在最上层：它是一个定位标记，必须始终可读，
        // 不能因为雾或球簇的遮挡而消失。用 alpha 合成而不是加法，
        // 绿色才会盖住底下的暖色，而不是混成黄白。
        vec4 cross = imageCross(ro, fwd, right, up, vUv * uRes);
        col = col * (1.0 - cross.a) + cross.rgb;
    } else {
        vec2 px = vUv * uRes;
        if (uVizStyle == 1) {
            col = wavePoolScene(ro, rd, fwd, right, up, px, T);
        } else if (uVizStyle == 2) {
            col = stringsScene(ro, rd, fwd, right, up, px, T);
        } else {
            col = auroraScene(ro, rd, T);
        }
        col += airGlow(ro, rd) * (uVizStyle == 1 ? 0.55 : 0.75);
        // 前墙视频始终可用；各视图已按需要为屏幕让位/压暗背景
        col += videoWallColor(ro, rd);
        // 房间框线、暖金扬声器图标、FRONT 字样与低音音箱
        col += sceneOverlay(ro, fwd, right, up, px, T);
    }

    // 反相红闪告警已按用户反馈（2026-12-20）移除：房间环境保持暖黑金，不因相关系数整间染红。
    // 相关系数仍参与上方通道压缩系数（uCorr 的平滑收缩）以及声波池的反相相位/声弦麻花，
    // 不再改变房间底色。

    fragColor = vec4(col, 1.0);
}
