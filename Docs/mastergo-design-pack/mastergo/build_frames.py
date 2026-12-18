# -*- coding: utf-8 -*-
"""Luminous Player · MasterGo 画板生成器 v1.2（Luxe 黑金版）
运行: python3 build_frames.py -> frames/*.svg + icons/*.svg
语言: 暖黑底 + 金铜描边 + 香槟字 + 大面积发光可视化
"""
import os, math

ROOT = os.path.dirname(os.path.abspath(__file__))

class _P(dict):
    def __missing__(self, k): return k

C = _P({
 # 底色（暖黑）
 "bg.deep":"#050403", "bg.base":"#0A0806", "bg.panel":"#141110",
 "bg.elevated":"#1C1714", "bg.inset":"#070605",
 # 文字（暖白 / 香槟 / 灰）
 "text.primary":"#F3EDE3", "text.secondary":"#C6B8A6", "text.muted":"#8A7D6E",
 "text.gold":"#E8C88F",
 # 金 / 铜
 "gold.1":"#F5D9A6", "gold.2":"#D9A25A", "gold.3":"#A9743A", "gold.4":"#6B4A24",
 "copper":"#B4703C",
 # 数据色（低饱和，和金色协调）
 "cool":"#6FB7C9", "sage":"#8FA98A", "rose":"#C08A86", "plum":"#9B7FA6",
 "danger":"#C9563F", "success":"#8FA98A", "warn":"#D9A25A",
 "hairline":"#33291F", "hairline.2":"#241D16",
})

CH = [
 ("L","gold.2"),("R","copper"),("C","gold.1"),("LFE","gold.4"),
 ("Ls","cool"),("Rs","cool"),("Lb","sage"),("Rb","sage"),
 ("Ltf","plum"),("Rtf","plum"),("Ltr","rose"),("Rtr","rose"),
]

def esc(t): return str(t).replace("&","&amp;").replace("<","&lt;").replace(">","&gt;")

SERIF = "Noto Serif CJK SC, Source Han Serif SC, Songti SC, serif"
SANS  = "Noto Sans CJK SC, PingFang SC, Microsoft YaHei, sans-serif"
MONO  = "DejaVu Sans Mono, JetBrains Mono, Consolas, monospace"

class SVG:
    def __init__(s,w,h,name):
        s.w,s.h,s.name=w,h,name
        s.defs=[]; s.parts=[]; s.uid=0
    # ---- defs ----
    def _id(s,p="g"):
        s.uid+=1; return f"{p}{s.uid}"
    def lgrad(s, stops, x1="0%",y1="0%",x2="100%",y2="0%"):
        i=s._id("lg")
        st="".join(f'<stop offset="{o}" stop-color="{c}"{f" stop-opacity=\"{a}\"" if a is not None else ""}/>' for o,c,a in stops)
        s.defs.append(f'<linearGradient id="{i}" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}">{st}</linearGradient>')
        return f"url(#{i})"
    def rgrad(s, stops, cx="50%",cy="50%",r="50%"):
        i=s._id("rg")
        st="".join(f'<stop offset="{o}" stop-color="{c}"{f" stop-opacity=\"{a}\"" if a is not None else ""}/>' for o,c,a in stops)
        s.defs.append(f'<radialGradient id="{i}" cx="{cx}" cy="{cy}" r="{r}">{st}</radialGradient>')
        return f"url(#{i})"
    # ---- primitives ----
    def rect(s,x,y,w,h,fill="none",stroke=None,rx=0,sw=1,op=None,name=None,stroke_op=None):
        a=f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}"'
        if stroke:
            a+=f' stroke="{stroke}" stroke-width="{sw}"'
            if stroke_op is not None: a+=f' stroke-opacity="{stroke_op}"'
        if op is not None: a+=f' opacity="{op}"'
        if name: a+=f' data-name="{esc(name)}"'
        s.parts.append(a+"/>")
    def line(s,x1,y1,x2,y2,stroke,sw=1,op=None,dash=None):
        a=f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}" stroke="{stroke}" stroke-width="{sw}"'
        if op is not None: a+=f' opacity="{op}"'
        if dash: a+=f' stroke-dasharray="{dash}"'
        s.parts.append(a+"/>")
    def circle(s,cx,cy,r,fill="none",stroke=None,sw=1,op=None,stroke_op=None):
        a=f'<circle cx="{cx}" cy="{cy}" r="{r}" fill="{fill}"'
        if stroke:
            a+=f' stroke="{stroke}" stroke-width="{sw}"'
            if stroke_op is not None: a+=f' stroke-opacity="{stroke_op}"'
        if op is not None: a+=f' opacity="{op}"'
        s.parts.append(a+"/>")
    def ellipse(s,cx,cy,rx,ry,fill="none",stroke=None,sw=1,op=None,stroke_op=None):
        a=f'<ellipse cx="{cx}" cy="{cy}" rx="{rx}" ry="{ry}" fill="{fill}"'
        if stroke:
            a+=f' stroke="{stroke}" stroke-width="{sw}"'
            if stroke_op is not None: a+=f' stroke-opacity="{stroke_op}"'
        if op is not None: a+=f' opacity="{op}"'
        s.parts.append(a+"/>")
    def path(s,d,fill="none",stroke=None,sw=1,op=None,cap="round"):
        a=f'<path d="{d}" fill="{fill}"'
        if stroke: a+=f' stroke="{stroke}" stroke-width="{sw}" stroke-linecap="{cap}" stroke-linejoin="round"'
        if op is not None: a+=f' opacity="{op}"'
        s.parts.append(a+"/>")
    def text(s,x,y,t,size=14,fill=None,weight=400,anchor="start",mono=False,serif=False,ls=None,op=None,name=None):
        if mono and any(ord(ch) > 0x2E80 for ch in str(t)):
            mono = False   # 等宽字体无中文字形，自动回退
        fam = MONO if mono else (SERIF if serif else SANS)
        a=f'<text x="{x}" y="{y}" font-family="{fam}" font-size="{size}" font-weight="{weight}" fill="{fill or C["text.primary"]}" text-anchor="{anchor}"'
        if ls is not None: a+=f' letter-spacing="{ls}"'
        if op is not None: a+=f' opacity="{op}"'
        if name: a+=f' data-name="{esc(name)}"'
        s.parts.append(a+f'>{esc(t)}</text>')
    def save(s):
        head=(f'<svg xmlns="http://www.w3.org/2000/svg" width="{s.w}" height="{s.h}" viewBox="0 0 {s.w} {s.h}" data-name="{esc(s.name)}">\n<defs>\n'+"\n".join(s.defs)+"\n</defs>")
        body="\n".join(s.parts)
        out=f'{head}\n<g data-name="{esc(s.name)}-root">\n{body}\n</g>\n</svg>\n'
        p=os.path.join(ROOT,"frames",s.name+".svg")
        open(p,"w",encoding="utf-8").write(out)
        return p

# ---------- 通用美术 ----------
def backdrop(s,W,H):
    """暖黑底 + 顶部微光 + 四角暗角"""
    s.rect(0,0,W,H,fill=C["bg.base"],name="bg-base")
    sheen=s.rgrad([("0%","#2A1F14",0.55),("60%","#141110",0.15),("100%","#0A0806",0)],cx="50%",cy="18%",r="75%")
    s.rect(0,0,W,H,fill=sheen)
    vig=s.rgrad([("55%","#000000",0),("100%","#000000",0.75)],cx="50%",cy="50%",r="72%")
    s.rect(0,0,W,H,fill=vig,name="vignette")

def hairline(s,x1,y1,x2,y2,op=.55):
    s.line(x1,y1,x2,y2,C["hairline"],1,op=op)

def card(s,x,y,w,h,rx=14,name=None,fill=None,edge=None):
    """玻璃卡：渐变底 + 金属描边 + 顶部高光"""
    f=fill or s.lgrad([("0%","#1A1512",1),("100%","#100D0B",1)],"0%","0%","0%","100%")
    s.rect(x,y,w,h,fill=f,rx=rx,name=name)
    e=edge or s.lgrad([("0%","#6B5232",0.9),("50%","#33291F",0.6),("100%","#2A2119",0.5)])
    s.rect(x+.5,y+.5,w-1,h-1,fill="none",rx=rx,stroke=e,sw=1)
    s.line(x+rx,y+1,x+w-rx,y+1,"#F5D9A6",1,op=.10)

def gold_btn(s,x,y,w,h,label,primary=True,r=8,size=12):
    if primary:
        g=s.lgrad([("0%","#F0C079",1),("55%","#D9A25A",1),("100%","#A9743A",1)],"0%","0%","0%","100%")
        s.rect(x,y,w,h,fill=g,rx=r)
        s.line(x+r,y+1,x+w-r,y+1,"#FFE9C0",1,op=.35)
        s.text(x+w/2,y+h/2+size*0.36,label,size=size,fill="#1A1208",weight=600,anchor="middle")
    else:
        s.rect(x,y,w,h,fill="none",rx=r,stroke=s.lgrad([("0%","#8A6A3E",.9),("100%","#3A2E22",.6)]),sw=1)
        s.text(x+w/2,y+h/2+size*0.36,label,size=size,fill=C["text.secondary"],anchor="middle")

def logo(s,x,y,scale=1,label=True):
    s.circle(x,y,11*scale,stroke=C["gold.2"],sw=1.3)
    s.circle(x,y,4.2*scale,fill=C["gold.1"])
    for k in range(8):
        a=math.radians(k*45)
        s.line(x+math.cos(a)*13*scale,y+math.sin(a)*13*scale,
               x+math.cos(a)*16*scale,y+math.sin(a)*16*scale,C["gold.3"],1,op=.75)
    if label:
        s.text(x+26*scale,y+5*scale,"LUMINOUS",size=13*scale,fill=C["text.primary"],weight=600,ls=2.6)

def sphere(s,cx,cy,R,n=12,show_labels=True,warm=True):
    # 外发光
    g=s.rgrad([("0%","#F0C079",.22),("45%","#B4703C",.10),("100%","#000000",0)],cx="50%",cy="50%",r="50%")
    s.circle(cx,cy,R*1.55,fill=g)
    # 线框
    s.circle(cx,cy,R,stroke=C["gold.3"],sw=1.1,stroke_op=.55)
    for k in (0.35,0.68):
        s.ellipse(cx,cy,R,R*k,stroke=C["gold.3"],sw=.8,stroke_op=.32)
        s.ellipse(cx,cy,R*k,R,stroke=C["gold.3"],sw=.8,stroke_op=.28)
    s.line(cx-R,cy,cx+R,cy,C["gold.3"],.8,op=.30)
    s.line(cx,cy-R,cx,cy+R,C["gold.3"],.8,op=.30)
    # 地面倒影
    s.ellipse(cx,cy+R*1.02,R*0.62,R*0.10,fill=s.rgrad([("0%","#B4703C",.18),("100%","#000000",0)]))
    # 核心
    core=s.rgrad([("0%","#FFF6E2",.98),("25%","#F5D9A6",.85),("55%","#D9A25A",.45),("100%","#A9743A",0)])
    s.circle(cx,cy,R*0.42,fill=core)
    s.circle(cx,cy,R*0.075,fill="#FFF8EA")
    # 12 条射线
    for i,(nm,col) in enumerate(CH):
        a=math.radians(-90+i*(360/n))
        rr=R*0.90
        x,y=cx+math.cos(a)*rr,cy+math.sin(a)*rr
        c=C[col]
        s.line(cx,cy,x,y,c,1.15,op=.62)
        s.circle(x,y,10,fill=c,op=.10)
        s.circle(x,y,3.4,fill=c,op=.95)
        if show_labels:
            lx,ly=cx+math.cos(a)*(rr+30),cy+math.sin(a)*(rr+30)+3
            s.text(lx,ly,nm,size=8,fill=C["text.muted"],anchor="middle",mono=True,ls=.6)

def topbar(s,W,title="a-cinema-scene.mp4",h=72):
    s.rect(0,0,W,h,fill=s.lgrad([("0%","#15110E",1),("100%","#0D0A08",1)],"0%","0%","0%","100%"))
    s.line(0,h,W,h,C["hairline"],1,op=.9)
    logo(s,34,h/2,1)
    # 中间：文件名，两侧细线
    tw=min(420,len(title)*7.2+40)
    s.line(W/2-tw/2-40,h/2,W/2-tw/2,h/2,C["hairline"],1)
    s.line(W/2+tw/2,h/2,W/2+tw/2+40,h/2,C["hairline"],1)
    s.text(W/2,h/2+4,title,size=11,fill=C["text.secondary"],anchor="middle",mono=True,ls=.8)
    # 右侧图标
    for i,kind in enumerate(("gear","expand")):
        x=W-40-i*36
        s.circle(x,h/2,14,fill="none",stroke=C["gold.4"],sw=1)
        if kind=="gear":
            s.circle(x,h/2,3.2,stroke=C["text.secondary"],sw=1.2)
            for k in range(6):
                a=math.radians(k*60)
                s.line(x+math.cos(a)*4.6,h/2+math.sin(a)*4.6,x+math.cos(a)*6.4,h/2+math.sin(a)*6.4,C["text.secondary"],1.2)
        else:
            for dx,dy,sx,sy in ((-4,-4,-1,-1),(-4,4,-1,1),(4,-4,1,-1),(4,4,1,1)):
                s.line(x+dx,h/2+dy,x+dx+3.2*sx,h/2+dy,C["text.secondary"],1.2)
                s.line(x+dx,h/2+dy,x+dx,h/2+dy+3.2*sy,C["text.secondary"],1.2)

def statusbar(s,W,H,left,right=""):
    s.rect(0,H-30,W,30,fill="#080706")
    s.line(0,H-30,W,H-30,C["hairline.2"],1)
    s.circle(20,H-15,3,fill=C["success"])
    s.text(30,H-11,left,size=10,fill=C["text.muted"],ls=.4)
    if right: s.text(W-20,H-11,right,size=10,fill=C["text.muted"],anchor="end",ls=.4)

def label(s,x,y,t,size=9):
    s.text(x,y,t,size=size,fill=C["text.muted"],ls=1.4,weight=500)

# ---------- A01 首页 ----------
def a01():
    W,H=1440,900
    s=SVG(W,H,"A01_Welcome")
    backdrop(s,W,H)
    # 背景巨型暗球
    g=s.rgrad([("0%","#B4703C",.13),("55%","#3A2A18",.06),("100%","#000000",0)])
    s.circle(W*0.5,H*0.46,520,fill=g)
    s.circle(W*0.5,H*0.46,330,stroke=C["gold.4"],sw=.8,stroke_op=.18)
    s.circle(W*0.5,H*0.46,430,stroke=C["gold.4"],sw=.7,stroke_op=.10)
    topbar(s,W,"未打开文件")
    # 主标题
    s.text(W/2,300,"把声音放进房间",size=44,fill=C["text.primary"],anchor="middle",serif=True,weight=500,ls=3)
    s.text(W/2,336,"MP4 · MKV · MOV · 空间音频与多声道",size=12,fill=C["text.muted"],anchor="middle",ls=2)
    # 拖放区（细金框，呼吸感）
    dx,dy,dw,dh=W/2-300,370,600,190
    s.rect(dx,dy,dw,dh,fill=s.lgrad([("0%","#171310",.9),("100%","#0C0A08",.9)],"0%","0%","0%","100%"),rx=16)
    s.rect(dx+.5,dy+.5,dw-1,dh-1,fill="none",rx=16,stroke=C["gold.3"],sw=1,stroke_op=.45)
    s.line(dx+26,dy+18,dx+120,dy+18,"#F5D9A6",2,op=.35)
    s.line(dx+dw-120,dy+dh-18,dx+dw-26,dy+dh-18,"#F5D9A6",2,op=.18)
    s.path(f"M{dx+dw/2} {dy+58} v34 M{dx+dw/2-13} {dy+72} l13 -14 l13 14",
           stroke=C["gold.1"],sw=1.6,op=.9)
    s.text(W/2,dy+128,"拖入文件，或",size=13,fill=C["text.secondary"],anchor="middle",ls=1)
    gold_btn(s,W/2-70,dy+144,140,36,"选择文件",True,8,12)
    # 最近播放三卡
    cx0=W/2-450
    for i,(t,meta,tag) in enumerate([("星河漫游 · 现场版","7.1.4 · 空间音频","04:12"),
                                    ("城市之夜","5.1 · 多声道","03:48"),
                                    ("弦乐四重奏","2.0 · 立体声","06:20")]):
        x=cx0+i*306
        card(s,x,620,286,116,name=f"recent-{i+1}")
        s.rect(x+16,636,64,64,fill=s.lgrad([("0%","#2A2118",1),("100%","#141110",1)]),rx=8)
        s.circle(x+48,668,12,stroke=C["gold.3"],sw=1,stroke_op=.6)
        s.circle(x+48,668,3,fill=C["gold.2"])
        s.text(x+96,656,t,size=13,fill=C["text.primary"],weight=500)
        s.text(x+96,678,meta,size=10,fill=C["text.muted"],ls=.6)
        s.text(x+96,700,tag,size=10,fill=C["gold.3"],mono=True)
    statusbar(s,W,H,"未加载  ·  引擎自动  ·  设备未选择","v1.2")
    return s.save()

# ---------- A02 播放中 ----------
def a02():
    W,H=1440,900
    s=SVG(W,H,"A02_Playing")
    backdrop(s,W,H)
    topbar(s,W,"a-cinema-scene.mp4")
    # 左栏
    s.rect(0,72,272,H-72-30,fill=s.lgrad([("0%","#0F0C0A",.96),("100%","#0A0806",.9)],"0%","0%","100%","0%"))
    s.line(272,72,272,H-30,C["hairline"],1,op=.7)
    card(s,20,96,232,150,name="cover")
    # 封面：细密纹样
    for k in range(9):
        s.circle(136,171,20+k*13,stroke=C["gold.4"],sw=.6,stroke_op=.35-k*0.02)
    s.circle(136,171,8,fill=s.rgrad([("0%","#FFF6E2",.9),("100%","#A9743A",0)]))
    s.text(20,278,"星河漫游 · 现场版",size=15,fill=C["text.primary"],serif=True,weight=500)
    s.text(20,298,"Stellar Drift · Live",size=10,fill=C["text.muted"],ls=.8)
    hairline(s,20,318,252,318,.5)
    for i,(k,v) in enumerate([("模式","影院 7.1.4"),("引擎","沉浸渲染"),("设备","USB 12ch / 48k"),("状态","已校准")]):
        y=344+i*40
        label(s,20,y,k,9)
        s.text(20,y+16,v,size=11,fill=C["text.secondary"],mono=(i>0),ls=.4)
    # 空间音频徽章
    s.rect(20,528,84,22,fill="none",rx=11,stroke=C["gold.3"],sw=1,op=.9)
    s.text(62,543,"空间音频",size=9,fill=C["gold.2"],anchor="middle",ls=1)
    # 细均衡装饰
    for i in range(22):
        h=6+abs(math.sin(i*1.7))*22
        s.rect(20+i*10.2,596-h/2,2.4,h,fill=C["gold.4"],rx=1,op=.55)
    # 左下角微标
    s.text(20,H-56,"SPATIAL · 12 CH",size=8,fill=C["gold.4"],ls=2)
    # 右栏
    s.rect(W-272,72,272,H-72-30,fill=s.lgrad([("0%","#0A0806",.9),("100%","#0F0C0A",.96)],"0%","0%","100%","0%"))
    s.line(W-272,72,W-272,H-30,C["hairline"],1,op=.7)
    label(s,W-248,104,"LOUDNESS  ·  LUFS",9)
    s.text(W-248,150,"-18.4",size=44,fill=C["gold.1"],mono=True,ls=-1)
    s.text(W-248,170,"M  -18.4    S  -17.9    I  -16.2",size=9,fill=C["text.muted"],mono=True)
    hairline(s,W-248,190,W-28,190,.45)
    label(s,W-248,214,"CHANNELS",9)
    for i,(nm,col) in enumerate(CH):
        y=228+i*26
        s.text(W-248,y+8,nm,size=8,fill=C["text.muted"],mono=True)
        s.rect(W-218,y+2,150,7,fill="#100D0B",rx=3.5)
        r=.30+.42*abs(math.sin(i*1.9+.4))
        s.rect(W-218,y+2,150*r,7,fill=C[col],rx=3.5,op=.9)
        s.text(W-34,y+9,f"{-16-i%6}",size=8,fill=C["text.muted"],mono=True,anchor="end")
    hairline(s,W-248,560,W-28,560,.45)
    label(s,W-248,584,"DIFFUSION",9)
    s.circle(W-200,652,34,stroke=C["hairline"],sw=6)
    _a=0.42*2*math.pi; _r=34
    _ex,_ey=W-200+_r*math.sin(_a), 652-_r*math.cos(_a)
    _large=1 if _a>math.pi else 0
    s.path(f"M{W-200} 618 A{_r} {_r} 0 {_large} 1 {_ex:.1f} {_ey:.1f}",stroke=C["gold.2"],sw=6)
    s.text(W-200,658,"0.42",size=15,fill=C["text.primary"],mono=True,anchor="middle")
    s.text(W-150,634,"能量方位",size=9,fill=C["text.muted"])
    s.text(W-150,652,"-12° / +8°",size=12,fill=C["text.secondary"],mono=True)
    s.text(W-150,672,"立体感 良好",size=9,fill=C["success"])
    # 中央
    sphere(s,W*0.5-2,398,208,12,True)
    s.text(W*0.5-2,712,"现场 · 前左对象掠过",size=11,fill=C["text.muted"],anchor="middle",ls=1.2)
    # 控制条
    s.rect(0,H-30-92,W,92,fill=s.lgrad([("0%","#141110",.97),("100%","#0B0908",.97)],"0%","0%","0%","100%"))
    s.line(0,H-122,W,H-122,C["hairline"],1)
    cy=H-122+46
    # 播放键（金环）
    s.circle(58,cy,26,fill=s.rgrad([("0%","#F5D9A6",1),("100%","#A9743A",1)]))
    s.circle(58,cy,26,stroke="#FFE9C0",sw=1,op=.5)
    s.path(f"M52 {cy-9} L52 {cy+9} L68 {cy} Z",fill="#1A1208")
    # 时间码
    s.text(104,cy-2,"01:24",size=13,fill=C["text.primary"],mono=True,ls=.5)
    s.text(104,cy+16,"/ 05:12",size=10,fill=C["text.muted"],mono=True)
    # 进度
    bx,bw=200,W-200-300
    s.rect(bx,cy-2,bw,3,fill="#2A241D",rx=2)
    pg=s.lgrad([("0%","#A9743A",1),("100%","#F5D9A6",1)])
    s.rect(bx,cy-2,bw*0.27,3,fill=pg,rx=2)
    s.circle(bx+bw*0.27,cy-0.5,5,fill="#FFF6E2")
    s.circle(bx+bw*0.27,cy-0.5,10,stroke=C["gold.2"],sw=.8,op=.35)
    # 音量
    vx=W-196
    s.path(f"M{vx} {cy-6} l7 -6 v24 l-7 -6 h-4 v-12 z",fill=C["text.secondary"])
    s.rect(vx+18,cy-1.5,84,3,fill="#2A241D",rx=2)
    s.rect(vx+18,cy-1.5,50,3,fill=C["gold.2"],rx=2)
    s.circle(W-56,cy,13,fill="none",stroke=C["gold.4"],sw=1)
    for dx,dy,sx,sy in ((-4,-4,-1,-1),(-4,4,-1,1),(4,-4,1,-1),(4,4,1,1)):
        s.line(W-56+dx,cy+dy,W-56+dx+3*sx,cy+dy,C["text.secondary"],1.2)
        s.line(W-56+dx,cy+dy,W-56+dx,cy+dy+3*sy,C["text.secondary"],1.2)
    statusbar(s,W,H,"影院模式 7.1.4  ·  沉浸渲染  ·  USB 12ch  ·  已校准","延迟 10.7 ms")
    return s.save()

# ---------- A03 演示全屏 ----------
def a03():
    W,H=2560,1440
    s=SVG(W,H,"A03_Presentation")
    s.rect(0,0,W,H,fill="#050403")
    g=s.rgrad([("0%","#B4703C",.10),("55%","#1A130D",.5),("100%","#050403",1)])
    s.rect(0,0,W,H,fill=g)
    sphere(s,W/2,H*0.50,430,12,False)
    s.text(96,150,"01:24",size=76,fill=C["text.primary"],serif=True,weight=500,ls=2)
    s.text(96,196,"／ 05:12",size=18,fill=C["text.muted"],mono=True)
    s.text(96,268,"星河漫游 · 现场版",size=26,fill=C["text.primary"],serif=True,ls=3)
    s.text(96,300,"Stellar Drift · Live in 7.1.4",size=12,fill=C["text.muted"],ls=2.4)
    s.line(96,1240,560,1240,C["gold.3"],1,op=.35)
    s.text(W-96,150,"7.1.4",size=20,fill=C["gold.2"],anchor="end",mono=True,ls=2)
    s.text(W-96,180,"沉浸渲染 · 已校准",size=11,fill=C["text.muted"],anchor="end",ls=1.6)
    # 角落极细金线
    s.path(f"M0 60 H120",stroke=C["gold.3"],sw=1,op=.25)
    s.path(f"M{W} {H-60} H{W-120}",stroke=C["gold.3"],sw=1,op=.25)
    return s.save()

# ---------- A04 播放方式 ----------
def a04():
    W,H=720,560
    s=SVG(W,H,"A04_Engine")
    s.rect(0,0,W,H,fill=s.lgrad([("0%","#171310",1),("100%","#0C0A08",1)],"0%","0%","0%","100%"))
    s.rect(.5,.5,W-1,H-1,fill="none",stroke=s.lgrad([("0%","#8A6A3E",.9),("50%","#3A2E22",.5),("100%","#8A6A3E",.5)]),sw=1)
    s.text(40,62,"播放方式",size=22,fill=C["text.primary"],serif=True,ls=2)
    s.text(40,88,"不确定就选自动，之后可随时改",size=11,fill=C["text.muted"],ls=.8)
    hairline(s,40,108,W-40,108,.5)
    items=[("自动","让播放器自己判断，通常效果最好",True,"推荐"),
           ("沉浸渲染","逐只音箱精确还原，画面最准",False,""),
           ("系统渲染","交给 macOS 播放，最省事，部分能力受限",False,"")]
    y=130
    for t,d,sel,badge in items:
        s.rect(40,y,W-80,104,fill="#151110" if not sel else s.lgrad([("0%","#241A12",1),("100%","#151110",1)]),rx=12)
        if sel:
            s.rect(40.5,y+.5,W-81,103,fill="none",rx=12,stroke=s.lgrad([("0%","#F5D9A6",.9),("100%","#8A5F30",.7)]),sw=1.2)
            s.line(56,y+1,W-56,y+1,"#FFE9C0",1,op=.16)
        else:
            s.rect(40.5,y+.5,W-81,103,fill="none",rx=12,stroke=C["hairline"],sw=1)
        s.circle(70,y+52,9,stroke=C["gold.2"] if sel else C["text.muted"],sw=1.2)
        if sel:
            s.circle(70,y+52,4,fill=C["gold.1"])
            s.circle(70,y+52,14,stroke=C["gold.2"],sw=.8,op=.25)
        s.text(96,y+44,t,size=15,fill=C["text.primary"],serif=True,ls=1)
        s.text(96,y+68,d,size=11,fill=C["text.muted"],ls=.3)
        if badge:
            s.rect(96,y+78,42,18,fill="#2A1F14",rx=9)
            s.text(117,y+91,badge,size=9,fill=C["gold.1"],anchor="middle",ls=.6)
        y+=120
    hairline(s,40,H-96,W-40,H-96,.4)
    gold_btn(s,40,H-72,120,40,"取消",False,8,12)
    gold_btn(s,174,H-72,150,40,"应用",True,8,12)
    s.text(W-40,H-46,"自动  ·  当前文件：MP4 / 空间音频",size=10,fill=C["text.muted"],anchor="end",mono=True)
    return s.save()

# ---------- A05 设备与房间 ----------
def a05():
    W,H=980,700
    s=SVG(W,H,"A05_DeviceRoom")
    backdrop(s,W,H)
    s.text(48,84,"声音从哪里出来",size=26,fill=C["text.primary"],serif=True,ls=2)
    s.text(48,112,"选择与你房间相符的布局，稍后可在设置里细调",size=11,fill=C["text.muted"],ls=.8)
    hairline(s,48,132,W-48,132,.5)
    lays=[("立体声","2.0","2 只",False),("环绕","5.1","6 只",False),("环绕","7.1","8 只",False),
          ("全景声","5.1.4","10 只",True),("全景声","7.1.4","12 只",False),("自定义","—","按你的摆位",False)]
    for i,(k,name,cnt,sel) in enumerate(lays):
        x=48+(i%3)*300; y=156+(i//3)*176
        card(s,x,y,276,156,name=f"layout-{i+1}")
        if sel:
            s.rect(x+.5,y+.5,275,155,fill="none",rx=14,stroke=s.lgrad([("0%","#F5D9A6",.95),("100%","#8A5F30",.6)]),sw=1.4)
        s.circle(x+138,y+58,26,stroke=C["gold.2"] if sel else C["gold.4"],sw=1,stroke_op=.85 if sel else .45)
        s.circle(x+138,y+58,11,stroke=C["gold.2"] if sel else C["gold.4"],sw=1,stroke_op=.85 if sel else .45)
        s.circle(x+138,y+58,3.4,fill=C["gold.1"] if sel else C["gold.4"])
        s.text(x+138,y+108,k if k!="自定义" else "自定义",size=17,fill=C["text.primary"],serif=True,anchor="middle",ls=1.5)
        s.text(x+138,y+130,(name if k!="自定义" else "按你的摆位")+"  ·  "+cnt if k!="自定义" else "按你的摆位",size=10,fill=C["gold.3"] if sel else C["text.muted"],anchor="middle",ls=.8)
    # 底部两块
    card(s,48,520,560,140,name="test-tone")
    s.text(72,556,"逐只试音",size=14,fill=C["text.primary"],serif=True,ls=1)
    s.text(72,578,"按顺序每只响一次，确认位置正确",size=10,fill=C["text.muted"])
    for i in range(12):
        x=72+i*42
        s.rect(x,594,32,28,fill="#100D0B",rx=5,stroke=C["hairline"],sw=1)
        s.text(x+16,613,str(i+1),size=9,fill=C["text.muted"],anchor="middle",mono=True)
    gold_btn(s,72,620,104,30,"开始试音",True,7,10)
    s.text(188,639,"预计 15 秒",size=9,fill=C["text.muted"],ls=.6)
    card(s,628,520,W-48-628,140,name="calibration")
    s.text(652,556,"延迟校准",size=14,fill=C["text.primary"],serif=True,ls=1)
    s.text(652,580,"已自动完成，误差 < 10 ms",size=10,fill=C["success"])
    s.text(652,608,"USB 12ch  ·  48 kHz  ·  512 帧",size=10,fill=C["text.secondary"],mono=True)
    gold_btn(s,652,624,116,34,"重新校准",False,7,11)
    statusbar(s,W,H,"Engine A  ·  目标布局 5.1.4  ·  10 只音箱","")
    return s.save()

# ---------- A07 工程模式 ----------
def a07():
    W,H=1440,900
    s=SVG(W,H,"A07_Engineering")
    backdrop(s,W,H)
    s.rect(0,0,W,64,fill="#0D0B09")
    s.line(0,64,W,64,C["hairline"],1)
    s.text(32,40,"工程模式",size=14,fill=C["text.gold"],serif=True,ls=2)
    s.text(120,40,"a-cinema-scene.mp4  ·  7.1.4  ·  Engine A",size=10,fill=C["text.muted"],mono=True,ls=.6)
    s.text(W-32,40,"Cmd+Shift+E   返回",size=10,fill=C["text.muted"],anchor="end",ls=.6)
    # meters
    card(s,24,88,300,788,name="meters")
    s.text(48,122,"通道电平",size=13,fill=C["text.primary"],serif=True,ls=1)
    for i,(nm,col) in enumerate(CH):
        y=150+i*56
        s.text(48,y+13,nm,size=10,fill=C["text.secondary"],mono=True)
        s.rect(84,y+4,150,10,fill="#100D0B",rx=5)
        r=.32+.40*abs(math.sin(i*1.7))
        s.rect(84,y+4,150*r,10,fill=C[col],rx=5,op=.92)
        s.line(84+150*.9,y+1,84+150*.9,y+17,C["text.primary"],1,op=.35)
        s.text(316,y+13,f"{-17-i%7}.{i%10}",size=9,fill=C["text.muted"],mono=True,anchor="end")
    # 矩阵
    card(s,348,88,604,470,name="matrix")
    s.text(372,122,"通道相关矩阵",size=13,fill=C["text.primary"],serif=True,ls=1)
    gx,gy,cell=410,150,24
    for i in range(12):
        s.text(gx+i*cell+cell/2,gy-8,CH[i][0],size=7,fill=C["text.muted"],anchor="middle",mono=True)
        s.text(gx-10,gy+i*cell+15,CH[i][0],size=7,fill=C["text.muted"],anchor="end",mono=True)
    for i in range(12):
        for j in range(12):
            v=1.0 if i==j else .55+.4*math.cos((i-j)*.9)
            if i==j: f=s.lgrad([("0%","#F5D9A6",.95),("100%","#A9743A",.9)])
            elif v>=.75: f="#9A7442"
            elif v>=.4: f="#574327"
            else: f="#2A2218"
            s.rect(gx+j*cell,gy+i*cell,cell-3,cell-3,fill=f,rx=3)
    s.text(372,600,"r < -0.5 反相告警   ·   对角线恒为 1   ·   暖色为同相",size=9,fill=C["text.muted"],ls=.6)
    # 指标
    card(s,348,574,604,302,name="metrics")
    s.text(372,608,"响度与声场",size=13,fill=C["text.primary"],serif=True,ls=1)
    for i,(k,v) in enumerate([("Momentary","-18.4 LUFS"),("Short-term","-17.9 LUFS"),("Integrated","-16.2 LUFS"),("True Peak","-2.1 dBTP"),("LRA","6.8 LU")]):
        y=646+i*40
        s.text(372,y+13,k,size=10,fill=C["text.muted"],ls=.6)
        s.text(560,y+13,v,size=12,fill=C["text.primary"],mono=True,anchor="end")
        if i<4: s.line(372,y+22,560,y+22,C["hairline.2"],1,op=.7)
    s.text(700,652,"扩散度",size=10,fill=C["text.muted"],ls=.6)
    s.text(700,700,"0.42",size=38,fill=C["gold.1"],mono=True)
    s.text(700,730,"方位 -12° / 仰角 +8°",size=10,fill=C["text.secondary"],mono=True)
    s.text(700,760,"立体感良好，前后层次清晰",size=10,fill=C["success"])
    gold_btn(s,700,790,140,38,"导出报告",True,8,11)
    gold_btn(s,852,790,76,38,"CSV",False,8,11)
    # 右栏
    card(s,976,88,440,788,name="side")
    s.text(1000,122,"检查结果",size=13,fill=C["text.primary"],serif=True,ls=1)
    rows=[("warn","Ls 与 Lb 相关系数偏低  -0.71","00:42:10"),
          ("ok","12 通道全部有信号","全程"),
          ("warn","真峰余量 2.1 dB 偏小","00:58:30")]
    for i,(tone,t,ts) in enumerate(rows):
        y=150+i*88
        s.rect(1000,y,392,72,fill="#141110",rx=10,stroke=C["hairline"],sw=1)
        c=C["warn"] if tone=="warn" else C["success"]
        s.circle(1024,y+36,4,fill=c)
        s.text(1042,y+32,t,size=11,fill=C["text.primary"],ls=.3)
        s.text(1042,y+52,ts,size=9,fill=C["text.muted"],mono=True)
    s.text(1000,440,"内容信息",size=11,fill=C["text.muted"],ls=1.4)
    for i,(k,v) in enumerate([("容器","MP4"),("视频","HEVC 3840×2160"),("音频","E-AC-3 + JOC"),("时长","05:12.400"),("码率","768 kb/s")]):
        s.text(1000,470+i*34,k,size=10,fill=C["text.muted"])
        s.text(1092,470+i*34,v,size=10,fill=C["text.secondary"],mono=True)
    hairline(s,1000,650,1392,650,.4)
    s.text(1000,682,"处理状态",size=11,fill=C["text.muted"],ls=1.4)
    s.text(1000,712,"实时分析 100 fps  ·  零丢帧",size=10,fill=C["success"],mono=True)
    s.text(1000,736,"缓存 62%  ·  GPU 14%",size=10,fill=C["text.muted"],mono=True)
    statusbar(s,W,H,"Engine A  ·  7.1.4  ·  USB 12ch  ·  IO 10.7 ms","指标 100 fps")
    return s.save()

# ---------- A08 通道映射 ----------
def a08():
    W,H=980,680
    s=SVG(W,H,"A08_ChannelMap")
    backdrop(s,W,H)
    s.text(48,84,"通道映射",size=26,fill=C["text.primary"],serif=True,ls=2)
    s.text(48,112,"渲染布局 → 分析布局 → 设备输出，三层需一一对应",size=11,fill=C["text.muted"],ls=.6)
    hairline(s,48,132,W-48,132,.5)
    cols=[48,360,672]
    for i,h in enumerate(["渲染输出 7.1.4","内部分析","设备通道"]):
        s.text(cols[i],162,h,size=9,fill=C["text.muted"],ls=1.4)
    for i,(nm,col) in enumerate(CH):
        y=178+i*36
        if i%2==0: s.rect(40,y-4,W-80,34,fill="#100D0B",rx=6,op=.7)
        s.text(48,y+16,nm,size=10,fill=C["text.secondary"],mono=True)
        s.rect(96,y+6,190,14,fill="#0A0806",rx=4,stroke=C["hairline.2"],sw=1)
        s.rect(96,y+6,190,14,fill=C[col],rx=4,op=.22)
        s.text(360,y+16,"→",size=12,fill=C["gold.3"])
        s.text(388,y+16,f"ch{i:02d}",size=10,fill=C["text.secondary"],mono=True)
        s.text(672,y+16,"→",size=12,fill=C["gold.3"])
        s.rect(700,y+4,120,20,fill="#141110",rx=5,stroke=C["hairline"],sw=1)
        s.text(760,y+18,f"OUT {i+1}",size=9,fill=C["text.primary"],anchor="middle",mono=True)
        ok = i!=7
        s.text(840,y+18,"匹配" if ok else "偏移",size=9,fill=C["success"] if ok else C["warn"],ls=.6)
    hairline(s,48,626,W-48,626,.4)
    s.text(48,654,"第 8 路（Rb）与设备 8 号口未对齐，建议重新试音",size=10,fill=C["warn"],ls=.3)
    gold_btn(s,690,638,110,36,"重新试音",True,7,11)
    gold_btn(s,812,638,120,36,"恢复默认",False,7,11)
    return s.save()

# ---------- A10 组件总览 ----------
def a10():
    W,H=1440,1400
    s=SVG(W,H,"A10_Components")
    backdrop(s,W,H)
    s.text(56,76,"组件总览",size=30,fill=C["text.primary"],serif=True,ls=4)
    s.text(56,104,"v1.2 · 黑金语言  ·  颜色与字号均引用 token  ·  全部 Auto Layout",size=11,fill=C["text.muted"],ls=1)
    hairline(s,56,126,W-56,126,.5)

    s.text(56,178,"BUTTONS",size=9,fill=C["gold.3"],ls=2)
    gold_btn(s,56,196,128,38,"主要操作",True,8,12)
    gold_btn(s,196,196,128,38,"次要操作",False,8,12)
    s.text(340,222,"幽灵按钮",size=12,fill=C["text.secondary"],ls=.6)
    s.rect(430,196,116,38,fill="#5A2A20",rx=8); s.text(488,221,"危险",size=12,fill="#F0D6CE",anchor="middle")
    s.rect(558,196,116,38,fill="#151110",rx=8,stroke=C["hairline"],sw=1); s.text(616,221,"禁用",size=12,fill=C["text.muted"],anchor="middle")

    s.text(56,286,"PLAYBACK",size=9,fill=C["gold.3"],ls=2)
    for i,kind in enumerate(("play","pause","loading")):
        x=76+i*80
        s.circle(x,330,26,fill=s.rgrad([("0%","#F5D9A6",1),("100%","#A9743A",1)]))
        s.circle(x,330,26,stroke="#FFE9C0",sw=1,op=.45)
        if kind=="play": s.path(f"M{x-6} 321 L{x-6} 339 L{x+9} 330 Z",fill="#1A1208")
        elif kind=="pause":
            s.rect(x-7,321,5,18,fill="#1A1208",rx=1); s.rect(x+2,321,5,18,fill="#1A1208",rx=1)
        else: s.path(f"M{x} 318 a12 12 0 1 1 -8.5 3.5",stroke="#1A1208",sw=2.4)
    # 进度
    s.text(340,286,"PROGRESS / TIMECODE",size=9,fill=C["gold.3"],ls=2)
    s.rect(340,318,420,3,fill="#2A241D",rx=2)
    s.rect(340,318,180,3,fill=s.lgrad([("0%","#A9743A",1),("100%","#F5D9A6",1)]),rx=2)
    s.circle(520,319.5,5,fill="#FFF6E2"); s.circle(520,319.5,10,stroke=C["gold.2"],sw=.8,op=.3)
    s.text(340,344,"01:24",size=11,fill=C["text.primary"],mono=True)
    s.text(760,344,"/ 05:12",size=11,fill=C["text.muted"],mono=True,anchor="end")

    s.text(56,406,"ROOM CARDS",size=9,fill=C["gold.3"],ls=2)
    for i,(t,cnt,sel) in enumerate([("5.1.4","10 只",True),("7.1.4","12 只",False),("自定义","按摆位",False)]):
        x=56+i*236; y=424
        card(s,x,y,212,140,name=f"room-{i+1}")
        if sel: s.rect(x+.5,y+.5,211,139,fill="none",rx=14,stroke=s.lgrad([("0%","#F5D9A6",.95),("100%","#8A5F30",.6)]),sw=1.4)
        s.circle(x+106,y+50,22,stroke=C["gold.2"] if sel else C["gold.4"],sw=1,stroke_op=.85 if sel else .45)
        s.circle(x+106,y+50,9,stroke=C["gold.2"] if sel else C["gold.4"],sw=1,stroke_op=.85 if sel else .45)
        s.circle(x+106,y+50,3,fill=C["gold.1"] if sel else C["gold.4"])
        s.text(x+106,y+98,t,size=16,fill=C["text.primary"],serif=True,anchor="middle",ls=1.5)
        s.text(x+106,y+120,cnt,size=9,fill=C["gold.3"] if sel else C["text.muted"],anchor="middle",ls=.8)

    s.text(800,406,"BADGES",size=9,fill=C["gold.3"],ls=2)
    xs=800
    for t,tone in [("空间音频","gold.1"),("已校准","success"),("降级","warn"),("不支持","danger"),("7.1.4","text.secondary")]:
        w=len(t)*13+22
        s.rect(xs,424,w,22,fill="none",rx=11,stroke=C[tone],sw=1,op=None)
        s.text(xs+w/2,439,t,size=9,fill=C[tone],anchor="middle",ls=.6)
        xs+=w+10

    s.text(56,626,"METERS（工程模式）",size=9,fill=C["gold.3"],ls=2)
    for i,(nm,col) in enumerate(CH[:6]):
        y=648+i*34
        s.text(56,y+10,nm,size=9,fill=C["text.secondary"],mono=True)
        s.rect(88,y+2,170,9,fill="#100D0B",rx=4.5)
        s.rect(88,y+2,170*(.32+.1*i),9,fill=C[col],rx=4.5,op=.92)
        s.text(268,y+10,f"{-17-i}",size=8,fill=C["text.muted"],mono=True)

    s.text(420,626,"DIALOG",size=9,fill=C["gold.3"],ls=2)
    s.rect(420,644,460,196,fill=s.lgrad([("0%","#171310",1),("100%","#0D0B09",1)]),rx=14)
    s.rect(420.5,644.5,459,195,fill="none",rx=14,stroke=s.lgrad([("0%","#8A6A3E",.8),("100%","#33291F",.5)]),sw=1)
    s.text(448,688,"这个文件暂时放不出来",size=16,fill=C["text.primary"],serif=True,ls=1)
    s.text(448,716,"文件使用 MKV 封装，系统播放器不支持。",size=11,fill=C["text.secondary"])
    s.text(448,738,"已自动改用沉浸渲染，可直接继续。",size=11,fill=C["text.secondary"])
    gold_btn(s,448,784,150,38,"改用沉浸渲染",True,8,11)
    gold_btn(s,610,784,96,38,"取消",False,8,11)

    s.text(920,626,"TOAST / SWITCH",size=9,fill=C["gold.3"],ls=2)
    s.rect(920,644,464,58,fill="#151110",rx=12,stroke=C["hairline"],sw=1)
    s.circle(946,673,4,fill=C["gold.1"])
    s.text(962,678,"已切换到沉浸渲染",size=11,fill=C["text.primary"],ls=.4)
    for i,on in enumerate([True,False]):
        x=920+i*100
        s.rect(x,720,54,28,fill=s.lgrad([("0%","#F5D9A6",1),("100%","#A9743A",1)]) if on else "#241D16",rx=14)
        s.circle(x+(36 if on else 18),734,10,fill="#FFF6E2" if on else "#8A7D6E")

    s.text(56,900,"COLOR TOKENS",size=9,fill=C["gold.3"],ls=2)
    xs=56
    for k in ["bg.base","bg.panel","bg.elevated","bg.inset","gold.1","gold.2","gold.3","gold.4","copper","cool","sage","plum","rose","danger"]:
        s.rect(xs,920,64,64,fill=C[k],rx=8,stroke=C["hairline"],sw=1)
        s.text(xs+32,1000,k,size=8,fill=C["text.muted"],anchor="middle",mono=True)
        xs+=74

    s.text(56,1064,"TYPOGRAPHY",size=9,fill=C["gold.3"],ls=2)
    for i,(lab,txt,size,serif) in enumerate([("SERIF 30/500","把声音放进房间",30,True),
                                            ("SERIF 20/500","星河漫游 · 现场版",20,True),
                                            ("SANS 13/400","逐只音箱精确还原，画面最准",13,False),
                                            ("SANS 11/400","选择与你房间相符的布局",11,False)]):
        y=1096+i*52
        s.text(56,y,lab,size=9,fill=C["text.muted"],mono=True,ls=.4)
        s.text(280,y+4,txt,size=size,fill=C["text.primary"],serif=serif,ls=1 if serif else .2)
    s.text(56,1330,"MONO 11 / 数值与时间码",size=9,fill=C["text.muted"],mono=True,ls=.4)
    s.text(280,1336,"01:24.320    -18.4 LUFS    7.1.4",size=13,fill=C["text.gold"],mono=True,ls=.6)
    return s.save()

# ---------------- ICONS ----------------
def icons():
    base={
     "play":'<path d="M8 5 L18 12 L8 19 Z" fill="currentColor"/>',
     "pause":'<rect x="7" y="5" width="4" height="14" rx="1" fill="currentColor"/><rect x="13" y="5" width="4" height="14" rx="1" fill="currentColor"/>',
     "stop":'<rect x="6" y="6" width="12" height="12" rx="2" fill="currentColor"/>',
     "prev":'<path d="M6 5 L6 19 M18 5 L8 12 L18 19 Z" stroke="currentColor" stroke-width="1.6" fill="none"/>',
     "next":'<path d="M18 5 L18 19 M6 5 L16 12 L6 19 Z" stroke="currentColor" stroke-width="1.6" fill="none"/>',
     "loop":'<path d="M6 9a4 4 0 0 1 4-4h8m0 0-2.5-2.5M18 9v3M18 15a4 4 0 0 1-4 4H6m0 0 2.5 2.5M6 15v-3" stroke="currentColor" stroke-width="1.5" fill="none"/>',
     "marker":'<path d="M6 4v16M6 5h11l-3 4 3 4H6" stroke="currentColor" stroke-width="1.5" fill="none"/>',
     "folder":'<path d="M3 7a2 2 0 0 1 2-2h5l2 2h5a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z" stroke="currentColor" stroke-width="1.5" fill="none"/>',
     "gear":'<circle cx="12" cy="12" r="3" stroke="currentColor" stroke-width="1.5" fill="none"/><path d="M12 3v2M12 19v2M3 12h2M19 12h2M5.6 5.6l1.4 1.4M17 17l1.4 1.4M18.4 5.6 17 7M7 17l-1.4 1.4" stroke="currentColor" stroke-width="1.5"/>',
     "speaker":'<path d="M4 10v4h3l4 3V7L7 10z" stroke="currentColor" stroke-width="1.5" fill="none"/><path d="M14 9a4 4 0 0 1 0 6M16.5 6.5a8 8 0 0 1 0 11" stroke="currentColor" stroke-width="1.5" fill="none"/>',
     "wave":'<path d="M3 12h2l2-5 3 10 3-13 3 8 2-4h3" stroke="currentColor" stroke-width="1.5" fill="none"/>',
     "sphere":'<circle cx="12" cy="12" r="8" stroke="currentColor" stroke-width="1.5" fill="none"/><ellipse cx="12" cy="12" rx="3.5" ry="8" stroke="currentColor" stroke-width="1.2" fill="none"/><path d="M4 12h16" stroke="currentColor" stroke-width="1.2"/>',
     "chevron":'<path d="M6 9l6 6 6-6" stroke="currentColor" stroke-width="1.7" fill="none"/>',
     "check":'<path d="M5 13l4 4 10-10" stroke="currentColor" stroke-width="1.7" fill="none"/>',
     "warning":'<path d="M12 4l9 16H3z" stroke="currentColor" stroke-width="1.5" fill="none"/><path d="M12 9v4.5" stroke="currentColor" stroke-width="1.7"/><circle cx="12" cy="16.5" r="1" fill="currentColor"/>',
     "close":'<path d="M6 6l12 12M18 6L6 18" stroke="currentColor" stroke-width="1.7"/>',
     "fullscreen":'<path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5" stroke="currentColor" stroke-width="1.7" fill="none"/>',
     "engine":'<rect x="4" y="7" width="16" height="10" rx="2" stroke="currentColor" stroke-width="1.5" fill="none"/><path d="M8 11v2M12 10v4M16 11v2" stroke="currentColor" stroke-width="1.7"/>',
    }
    out=[]
    for name,body in base.items():
        svg=(f'<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" '
             f'data-name="icon-{name}" color="#E8C88F">{body}</svg>\n')
        p=os.path.join(ROOT,"icons",f"icon_{name}.svg")
        open(p,"w",encoding="utf-8").write(svg); out.append(p)
    return out

if __name__=="__main__":
    files=[a01(),a02(),a03(),a04(),a05(),a07(),a08(),a10()]+icons()
    print("\n".join(files))
