#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Luminous Player · 环境自检
用法: python3 check_deps.py [--strict]
退出码: 0 全通过(或缺的都不是 required)；1 有 required 缺失
"""
import json, os, platform, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
IS_WIN = platform.system() == "Windows"
IS_MAC = platform.system() == "Darwin"

def sh(cmd):
    try:
        return subprocess.run(cmd, shell=True, capture_output=True, text=True, timeout=20).stdout.strip().splitlines()[0]
    except Exception:
        return ""

def has(cmd):
    return shutil.which(cmd) is not None

def load_yaml():
    try:
        import yaml
        with open(os.path.join(HERE, "dependencies.yaml"), encoding="utf-8") as f:
            return yaml.safe_load(f)
    except Exception:
        return None

def font_dirs():
    d = []
    home = os.path.expanduser("~")
    if IS_WIN:
        d += [os.path.join(os.environ.get("LOCALAPPDATA", ""), "Microsoft", "Windows", "Fonts"),
              os.path.join(os.environ.get("WINDIR", "C:\\Windows"), "Fonts")]
    elif IS_MAC:
        d += [os.path.join(home, "Library", "Fonts"), "/Library/Fonts", "/System/Library/Fonts"]
    else:
        d += [os.path.join(home, ".fonts"), "/usr/share/fonts"]
    d.append(os.path.join(HERE, "cache", "fonts"))
    return [x for x in d if os.path.isdir(x)]

def installed_font_families():
    names = set()
    for d in font_dirs():
        for root, _, files in os.walk(d):
            for fn in files:
                if fn.lower().endswith((".otf", ".ttf", ".ttc")):
                    names.add(fn.lower().replace(" ", ""))
    return names

def main(strict=False):
    rows, missing_required = [], []

    deps = load_yaml()
    if deps:
        for d in deps.get("deps", []):
            pf = set(d.get("platform") or ["both"])
            if "both" not in pf:
                if "macos" in pf and not IS_MAC: continue
                if "windows" in pf and not IS_WIN: continue
                if not ({"macos", "windows"} & pf): continue
            if d.get("kind") in ("service",):    # 运行时能力，人工确认
                rows.append((d["id"], "info", "需人工/运行时确认", d.get("required", False))); continue
            v = sh(d.get("verify", "")) if d.get("verify") else ""
            ok = bool(v) and "not found" not in v.lower() and "错误" not in v
            rows.append((d["id"], "ok" if ok else "MISS", v[:48], d.get("required", False)))
            if not ok and d.get("required"):
                missing_required.append(d["id"])
        meta = deps.get("meta", {})
    else:
        # 无 PyYAML 时的降级检查
        for c in ["cmake", "git", "python3", "ffmpeg", "cargo"]:
            ok = has(c)
            rows.append((c, "ok" if ok else "MISS", sh(f"{c} --version")[:48], True))
            if not ok: missing_required.append(c)
        meta = {}

    # 字体
    fams = installed_font_families()
    with open(os.path.join(HERE, "fonts.json"), encoding="utf-8") as f:
        fonts = json.load(f)["fonts"]
    for f in fonts:
        keys = [f["family"].lower().replace(" ", "")] + [a.lower().replace(" ", "") for a in f.get("aliases", [])]
        found = any(any(k in fn for fn in fams) for k in keys)
        cache_hit = os.path.isdir(os.path.join(HERE, "cache", "fonts", f["id"]))
        state = "ok" if found else ("cached" if cache_hit else "MISS")
        rows.append((f["family"], state, "已安装" if found else ("已下载未安装" if cache_hit else "未安装"), True))
        if not found:
            missing_required.append(f["family"])

    w = max(len(r[0]) for r in rows) + 2
    print(f"\n平台: {platform.system()} {platform.release()}   运行时下限: macOS {meta.get('runtime_min',{}).get('macos','-')}\n")
    print(f"{'项目'.ljust(w)}状态    版本/详情")
    print("-" * (w + 40))
    for name, st, ver, req in rows:
        mark = {"ok": "✔", "cached": "↓", "MISS": "✘", "info": "·"}[st]
        flag = "" if st in ("ok", "cached", "info") else ("  [必须]" if req else "  [可选]")
        print(f"{name.ljust(w)}{mark} {st:6s} {ver}{flag}")
    print()
    if missing_required:
        print("缺失（必须补齐）:")
        for m in missing_required: print("  -", m)
        print("\n修复: macOS 跑 `bash install_macos.sh`；Windows 跑 `powershell -File install_windows.ps1`")
        return 1
    print("全部必需依赖就绪。")
    return 0

if __name__ == "__main__":
    sys.exit(main("--strict" in sys.argv))
