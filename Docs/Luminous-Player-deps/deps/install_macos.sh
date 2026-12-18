#!/usr/bin/env bash
# Luminous Player · macOS 依赖安装
# 用法: bash install_macos.sh [--fonts] [--tools] [--all]
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
DO_FONTS=0; DO_TOOLS=0
[ $# -eq 0 ] && { DO_FONTS=1; DO_TOOLS=1; }
for a in "$@"; do
  case "$a" in
    --fonts) DO_FONTS=1 ;;
    --tools) DO_TOOLS=1 ;;
    --all)   DO_FONTS=1; DO_TOOLS=1 ;;
    *) echo "未知参数: $a"; exit 2 ;;
  esac
done

if [ "$DO_TOOLS" = 1 ]; then
  echo "== 1/3 检查 Homebrew =="
  if ! command -v brew >/dev/null 2>&1; then
    echo "未检测到 Homebrew，请先安装: https://brew.sh"; exit 1
  fi

  echo "== 2/3 安装命令行工具 =="
  for p in cmake ninja git python@3.12 ffmpeg create-dmg; do
    brew list --versions "$p" >/dev/null 2>&1 || brew install "$p"
  done

  echo "== 3/3 Rust（OpenJOC / truehdd 需要）=="
  if ! command -v cargo >/dev/null 2>&1; then
    curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y
    # shellcheck disable=SC1091
    source "$HOME/.cargo/env"
  fi

  echo
  echo "请手动确认以下两项（脚本不代劳）："
  echo "  · Xcode（App Store 安装后执行 xcode-select --install）"
  echo "  · MasterGo 桌面客户端（https://mastergo.com）"
fi

if [ "$DO_FONTS" = 1 ]; then
  echo "== 字体 =="
  mkdir -p "$HOME/Library/Fonts"
  FOUND=$(find "$HERE/cache/fonts" -type f \( -iname '*.otf' -o -iname '*.ttf' -o -iname '*.ttc' \) 2>/dev/null | wc -l | tr -d ' ')
  if [ "$FOUND" = "0" ]; then
    echo "本地没有字体缓存，先下载：python3 fetch_fonts.py --all"
  else
    find "$HERE/cache/fonts" -type f \( -iname '*.otf' -o -iname '*.ttf' -o -iname '*.ttc' \) -print0 |
      while IFS= read -r -d '' f; do
        cp -f "$f" "$HOME/Library/Fonts/" && echo "  安装 $(basename "$f")"
      done
    echo "完成。若 MasterGo 已打开，请重启客户端。"
  fi
fi

echo
echo "== 自检 =="
python3 "$HERE/check_deps.py"
