#!/bin/bash
# 将 LuminousPlayer.app 整理为可独立运行的 macOS 应用并做 ad-hoc 签名。
# 用法: scripts/macos/finalize_bundle.sh <LuminousPlayer.app> [bundled_tools_dir] [openjoc_cli_root]
set -euo pipefail

APP="${1:?usage: finalize_bundle.sh <LuminousPlayer.app> [tools_dir] [openjoc_cli_root]}"
TOOLS_DIR="${2:-}"
OPENJOC_CLI_ROOT="${3:-}"

MACOS_DIR="$APP/Contents/MacOS"
FW_DIR="$APP/Contents/Frameworks"
EXE="$MACOS_DIR/Luminous Player"

test -f "$EXE" || { echo "executable not found: $EXE" >&2; exit 1; }
mkdir -p "$FW_DIR"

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

# 2) 可选：OpenJOC CLI 兜底（bin/openjoc + lib/*.dylib 结构放进 Contents/MacOS/）
if [ -n "$OPENJOC_CLI_ROOT" ] && [ -d "$OPENJOC_CLI_ROOT" ]; then
  if [ -x "$OPENJOC_CLI_ROOT/bin/openjoc" ]; then
    mkdir -p "$MACOS_DIR/bin"
    cp -f "$OPENJOC_CLI_ROOT/bin/openjoc" "$MACOS_DIR/bin/openjoc"
    chmod +x "$MACOS_DIR/bin/openjoc"
    if [ -d "$OPENJOC_CLI_ROOT/lib" ]; then
      mkdir -p "$MACOS_DIR/lib"
      # 只拷运行时 dylib；静态库 *.a 不是运行所需，且会破坏整包 codesign 校验
      find "$OPENJOC_CLI_ROOT/lib" -maxdepth 1 -type f -name '*.dylib' -exec cp -f {} "$MACOS_DIR/lib/" \;
      find "$OPENJOC_CLI_ROOT/lib" -maxdepth 1 -type l -name '*.dylib' -exec cp -a {} "$MACOS_DIR/lib/" \;
    fi
  fi
fi
# 清理历史遗留静态库，确保 app 内没有未签名的 .a
find "$APP/Contents" -type f -name '*.a' -delete 2>/dev/null || true

# 3) 规范化 OpenJOC C ABI dylib 的 install_name 与引用，确保 app 内 @rpath 可解析
normalize_dylib() {
  local dylib="$1"
  [ -f "$dylib" ] || return 0
  local base id dep depbase
  base="$(basename "$dylib")"
  id="$(otool -D "$dylib" | tail -n 1 || true)"
  if [ -n "$id" ] && [[ "$id" != @* ]]; then
    install_name_tool -id "@rpath/$base" "$dylib" 2>/dev/null || true
  fi
  otool -L "$dylib" | awk 'NR>1 {print $1}' | while read -r dep; do
    [ -n "$dep" ] || continue
    depbase="$(basename "$dep")"
    if [ -f "$FW_DIR/$depbase" ] && [[ "$dep" != @* ]]; then
      install_name_tool -change "$dep" "@rpath/$depbase" "$dylib" 2>/dev/null || true
    fi
  done
}

for f in "$FW_DIR"/*.dylib "$MACOS_DIR"/lib/*.dylib; do
  [ -f "$f" ] || continue
  normalize_dylib "$f"
done
if [ -f "$MACOS_DIR/openjoc" ]; then
  chmod +x "$MACOS_DIR/openjoc"
fi
if [ -f "$MACOS_DIR/bin/openjoc" ]; then
  # 若 CLI 依赖 lib/ 下 dylib，补齐相对 rpath
  if ! otool -l "$MACOS_DIR/bin/openjoc" | grep -q "@executable_path/../lib"; then
    install_name_tool -add_rpath "@executable_path/../lib" "$MACOS_DIR/bin/openjoc" 2>/dev/null || true
  fi
fi

# 把主程序对 OpenJOC 的绝对路径引用改为 @rpath，并确认 rpath 存在
otool -L "$EXE" | awk 'NR>1 {print $1}' | while read -r lib; do
  [ -n "$lib" ] || continue
  base="$(basename "$lib")"
  if [ -f "$FW_DIR/$base" ] && [[ "$lib" != @* ]]; then
    install_name_tool -change "$lib" "@rpath/$base" "$EXE" 2>/dev/null || true
  fi
done
if ! otool -l "$EXE" | grep -q "@executable_path/../Frameworks"; then
  install_name_tool -add_rpath "@executable_path/../Frameworks" "$EXE" 2>/dev/null || true
fi

# 4) 对嵌套二进制、dylib 与最终 app 签名（ad-hoc；无 Apple Developer ID 时用户需在 Gatekeeper 放行）
for f in "$FW_DIR"/*.dylib "$MACOS_DIR"/lib/*.dylib; do
  [ -f "$f" ] || continue
  codesign --force --sign - "$f" >/dev/null
done
for f in "$MACOS_DIR/ffmpeg" "$MACOS_DIR/ffprobe" "$MACOS_DIR/bin/openjoc"; do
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