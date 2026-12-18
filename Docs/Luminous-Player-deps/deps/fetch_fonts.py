#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Luminous Player · 字体自动获取（无 API 依赖版）

用法:
  python3 fetch_fonts.py --list
  python3 fetch_fonts.py --all
  python3 fetch_fonts.py --id source-han-serif-sc
  python3 fetch_fonts.py --all --keep-zip     # 保留 zip

策略:
  优先走 GitHub API；若被限流/403（企业网常见），自动回退到
  releases/latest 页面 + expanded_assets 片段解析下载链接，无需 token。
"""
import argparse, json, os, re, sys, urllib.request, zipfile, ssl, shutil

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(HERE, "cache", "fonts")
UA = {"User-Agent": "Mozilla/5.0 lumenplayer-deps/1.1"}
CTX = ssl.create_default_context()


def get(url, timeout=60):
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=timeout, context=CTX) as r:
        return r.read(), r.geturl()


def load_fonts():
    with open(os.path.join(HERE, "fonts.json"), encoding="utf-8") as f:
        return json.load(f)["fonts"]


def assets_via_api(repo):
    data, _ = get(f"https://api.github.com/repos/{repo}/releases/latest", 30)
    d = json.loads(data.decode())
    return d.get("tag_name", ""), [(a["name"], a["browser_download_url"], a["size"]) for a in d.get("assets", [])]


def assets_via_html(repo):
    html, final = get(f"https://github.com/{repo}/releases/latest", 40)
    html = html.decode("utf-8", "ignore")
    m = re.search(r"/releases/tag/([^\"'?]+)", final) or re.search(r"/releases/tag/([^\"'?]+)", html)
    tag = m.group(1) if m else ""
    frag = ""
    if tag:
        frag, _ = get(f"https://github.com/{repo}/releases/expanded_assets/{tag}", 40)
        frag = frag.decode("utf-8", "ignore")
    src = frag or html
    links = re.findall(r'href="(/[^"]+/releases/download/[^"]+)"', src)
    out, seen = [], set()
    for l in links:
        name = l.rsplit("/", 1)[-1]
        if name in seen:
            continue
        seen.add(name)
        out.append((name, "https://github.com" + l, 0))
    return tag, out


def resolve_asset(repo, pattern):
    rx = re.compile(pattern)
    for fn in (assets_via_api, assets_via_html):
        try:
            tag, assets = fn(repo)
        except Exception as e:
            print(f"    ({fn.__name__} 失败: {type(e).__name__})")
            continue
        hits = [a for a in assets if rx.search(a[0]) and a[0].lower().endswith(".zip")]
        if hits:
            hits.sort(key=lambda x: -x[2] if x[2] else 0)
            return tag, hits[0]
    return None, None


def download(url, dest, expect=0):
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=300, context=CTX) as r, open(dest, "wb") as f:
        total = expect or int(r.headers.get("Content-Length") or 0)
        got = 0
        while True:
            chunk = r.read(1 << 20)
            if not chunk:
                break
            f.write(chunk)
            got += len(chunk)
            if total:
                pct = got * 100 // total
                sys.stdout.write(f"\r    {pct:3d}%  {got/1048576:7.1f} / {total/1048576:.1f} MB")
                sys.stdout.flush()
    sys.stdout.write("\n")


def extract(zpath, outdir):
    if os.path.isdir(outdir):
        shutil.rmtree(outdir)
    os.makedirs(outdir, exist_ok=True)
    with zipfile.ZipFile(zpath) as z:
        z.extractall(outdir)
        return len([n for n in z.namelist() if n.lower().endswith((".otf", ".ttf", ".ttc"))])


def run(only_id=None, keep_zip=False):
    fonts = load_fonts()
    if only_id:
        fonts = [f for f in fonts if f["id"] == only_id]
        if not fonts:
            print(f"未知字体 id: {only_id}（用 --list 查看）")
            return 1
    os.makedirs(CACHE, exist_ok=True)
    ok, fail = [], []
    for f in fonts:
        print(f"\n== {f['id']} · {f['family']} ==")
        try:
            tag, asset = resolve_asset(f["repo"], f["asset_regex"])
            if not asset:
                print(f"  ! 没有匹配 {f['asset_regex']} 的 release 资产")
                print(f"    请手动下载: {f['fallback_url']}")
                fail.append(f["id"]); continue
            name, url, size = asset
            print(f"  release {tag or '(latest)'} → {name}")
            zpath = os.path.join(CACHE, name)
            if os.path.exists(zpath) and os.path.getsize(zpath) > 1024 * 1024:
                print("  已存在，跳过下载")
            else:
                download(url, zpath, size)
            n = extract(zpath, os.path.join(CACHE, f["id"]))
            print(f"  解压完成，字体文件 {n} 个")
            if not keep_zip:
                os.remove(zpath)
            ok.append(f["id"])
        except Exception as e:
            print(f"  ! 失败: {type(e).__name__}: {e}")
            print(f"    请手动下载: {f['fallback_url']}")
            fail.append(f["id"])
    print("\n---- 结果 ----")
    print("成功:", ", ".join(ok) or "无")
    print("失败:", ", ".join(fail) or "无")
    print(f"目录: {CACHE}")
    print("安装: macOS `bash install_macos.sh --fonts` / Windows `install_windows.ps1 -Fonts`")
    return 0 if not fail else 2


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--id")
    ap.add_argument("--keep-zip", action="store_true")
    a = ap.parse_args()
    if a.list:
        for f in load_fonts():
            print(f"{f['id']:22s} {f['family']:24s} {f['role']:22s} {f['repo']}")
        sys.exit(0)
    sys.exit(run(only_id=a.id, keep_zip=a.keep_zip))
