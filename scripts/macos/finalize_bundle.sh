#!/bin/bash
# 将 LuminousPlayer.app 整理为可独立运行的 macOS 应用并做 ad-hoc 签名。
# 用法: scripts/macos/finalize_bundle.sh <LuminousPlayer.app> [bundled_tools_dir]
set -euo pipefail

APP="${1:?usage: finalize_bundle.sh <LuminousPlayer.app> [tools_dir]}"
TOOLS_DIR="${2:-}"

MACOS_DIR="$APP/Contents/MacOS"
EXE="$MACOS_DIR/Luminous Player"

test -f "$EXE" || { echo "executable not found: $EXE" >&2; exit 1; }

# 1) 内置 ffmpeg / ffprobe（Finder 启动时 PATH 中没有 Homebrew 等路径）
for t in ffmpeg ffprobe; do
  if [ -n "$TOOLS_DIR" ] && [ -f "$TOOLS_DIR/$t" ]; then
    cp -f "$TOOLS_DIR/$t" "$MACOS_DIR/$t"
  fi
  if [ -f "$MACOS_DIR/$t" ]; then
    chmod +x "$MACOS_DIR/$t"
  else
    echo "WARNING: bundled $t missing (probe/video may fail)" >&2
  fi
done

# 1b) 校验随应用打包的字体与图标（保证在未安装字体的新电脑上排版一致）
FONTS_DIR="$APP/Contents/Resources/fonts"
for f in SourceHanSansSC-Regular.otf SourceHanSerifSC-Medium.otf JetBrainsMono-Regular.ttf; do
  if [ ! -f "$FONTS_DIR/$f" ]; then
    echo "ERROR: bundled font missing: $FONTS_DIR/$f" >&2
    exit 1
  fi
done
if [ ! -f "$APP/Contents/Resources/Icon.icns" ]; then
  echo "ERROR: app icon missing: $APP/Contents/Resources/Icon.icns" >&2
  exit 1
fi
echo "Bundled fonts: $(ls "$FONTS_DIR" | tr '\n' ' ')"
echo "App icon: $(ls -lh "$APP/Contents/Resources/Icon.icns")"

# 清理构建产物中可能混入的静态库（不参与运行，且会破坏整包 codesign 校验）
find "$APP/Contents" -type f -name '*.a' -delete 2>/dev/null || true

# 2) 对嵌套可执行文件与最终 app 签名（ad-hoc；无 Apple Developer ID 时用户需在 Gatekeeper 放行）
for f in "$MACOS_DIR/ffmpeg" "$MACOS_DIR/ffprobe"; do
  [ -f "$f" ] || continue
  codesign --force --sign - "$f" >/dev/null
done
codesign --force --sign - "$APP" >/dev/null
codesign --verify --strict --verbose=2 "$APP"

echo "Finalized bundle: $APP"
ls -la "$MACOS_DIR" | sed -n '1,40p'
echo "--- otool -L main ---"
otool -L "$EXE" | sed -n '1,40p'
echo "--- rpaths ---"
otool -l "$EXE" | grep -A2 LC_RPATH || true