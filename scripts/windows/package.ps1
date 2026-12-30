param(
  [string]$ReleaseDir = "",
  [string]$ToolsDir = "",
  [string]$OutDir = "",
  [string]$IsccPath = "",
  [string]$MesaDir = "",
  [string]$Version = "0.2.3"
)

$ErrorActionPreference = "Stop"
# 允许从 tag 传入（如 v0.2.3），安装程序与说明里统一使用不带前缀的版本号
$Version = $Version.TrimStart('v')
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $ReleaseDir) { $ReleaseDir = Join-Path $RepoRoot "build\windows\apps\LuminousPlayer\LuminousPlayer_artefacts\Release" }
if (-not $OutDir) { $OutDir = Join-Path $RepoRoot "dist\windows" }
# 相对路径按当前工作目录解析为绝对路径：Inno Setup 以 .iss 所在目录解析相对 /D 路径，CI 传 dist/windows 会找不到 staging
if (-not [IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path (Get-Location).Path $OutDir }
$OutDir = [IO.Path]::GetFullPath($OutDir)

$exe = Join-Path $ReleaseDir "Luminous Player.exe"
if (-not (Test-Path -LiteralPath $exe)) { throw "Release exe not found: $exe" }
if (-not $ToolsDir -or -not (Test-Path -LiteralPath (Join-Path $ToolsDir "ffmpeg.exe"))) {
  throw "ToolsDir must contain ffmpeg.exe, ffprobe.exe and FFmpeg runtime DLLs"
}
if (-not (Test-Path -LiteralPath (Join-Path $ToolsDir "ffprobe.exe"))) { throw "ffprobe.exe missing in ToolsDir: $ToolsDir" }
if (-not $MesaDir) {
  $mesaCandidates = @($env:LP_MESA_DIR, (Join-Path $env:TEMP "lp-mesa\sw"), "D:\LPWork\scratch\mesa\sw")
  $MesaDir = $mesaCandidates | Where-Object {
    $_ -and (Test-Path -LiteralPath (Join-Path $_ "opengl32.dll")) -and (Test-Path -LiteralPath (Join-Path $_ "libgallium_wgl.dll"))
  } | Select-Object -First 1
}
if (-not $MesaDir -or -not (Test-Path -LiteralPath (Join-Path $MesaDir "opengl32.dll")) -or
    -not (Test-Path -LiteralPath (Join-Path $MesaDir "libgallium_wgl.dll"))) {
  throw "MesaDir must contain Mesa x64 opengl32.dll and libgallium_wgl.dll (pass -MesaDir or set LP_MESA_DIR)"
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stage = Join-Path $OutDir "staging"
if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stage "licenses") | Out-Null

Copy-Item -LiteralPath $exe -Destination (Join-Path $stage "Luminous Player.exe") -Force
# OpenGL 兜底：系统只有 OpenGL 1.1（缺核显驱动等）时，主程序探测到后会改用 swgl 子目录里的
# 主程序副本 + Mesa opengl32.dll / libgallium_wgl.dll（优先 zink/Vulkan 走独显，无 Vulkan 时 llvmpipe）。
$swgl = Join-Path $stage "swgl"
New-Item -ItemType Directory -Force -Path $swgl | Out-Null
Copy-Item -LiteralPath $exe -Destination (Join-Path $swgl "Luminous Player.exe") -Force
Copy-Item -LiteralPath (Join-Path $MesaDir "opengl32.dll") -Destination (Join-Path $swgl "opengl32.dll") -Force
Copy-Item -LiteralPath (Join-Path $MesaDir "libgallium_wgl.dll") -Destination (Join-Path $swgl "libgallium_wgl.dll") -Force
$fontsSrc = Join-Path $ReleaseDir "fonts"
if (Test-Path -LiteralPath $fontsSrc) {
  Copy-Item -LiteralPath $fontsSrc -Destination (Join-Path $stage "fonts") -Recurse -Force
} elseif (Test-Path -LiteralPath (Join-Path $RepoRoot "apps\LuminousPlayer\Resources\fonts")) {
  Copy-Item -LiteralPath (Join-Path $RepoRoot "apps\LuminousPlayer\Resources\fonts") -Destination (Join-Path $stage "fonts") -Recurse -Force
}
# 运行所需：ffmpeg / ffprobe 及全部共享 DLL 直接放在 exe 同目录；程序优先从 exe 同目录查找。
Copy-Item -LiteralPath (Join-Path $ToolsDir "ffmpeg.exe") -Destination (Join-Path $stage "ffmpeg.exe") -Force
Copy-Item -LiteralPath (Join-Path $ToolsDir "ffprobe.exe") -Destination (Join-Path $stage "ffprobe.exe") -Force
Get-ChildItem -LiteralPath $ToolsDir -Filter "*.dll" -File | ForEach-Object {
  Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $stage $_.Name) -Force
}
$repoLicenses = Join-Path $RepoRoot "licenses"
if (Test-Path -LiteralPath $repoLicenses) {
  Get-ChildItem -LiteralPath $repoLicenses -File | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $stage "licenses") -Force
  }
}
$ffmpegLicense = Join-Path (Split-Path $ToolsDir -Parent) "LICENSE.txt"
if (Test-Path -LiteralPath $ffmpegLicense) {
  Copy-Item -LiteralPath $ffmpegLicense -Destination (Join-Path $stage "licenses\FFmpeg-LICENSE.txt") -Force
}
foreach ($doc in @("THIRD_PARTY_NOTICES.md")) {
  $docPath = Join-Path $RepoRoot $doc
  if (Test-Path -LiteralPath $docPath) {
    Copy-Item -LiteralPath $docPath -Destination (Join-Path $stage "licenses\$doc") -Force
  }
}

@"
Luminous Player — Windows x64 便携/安装版说明

1. 直接运行 Luminous Player.exe 即可；ffmpeg.exe / ffprobe.exe 与所需 DLL 已随包放在同目录，
   字体（思源黑体、思源宋体、JetBrains Mono）已内嵌进 exe，无需安装字体或配置 PATH。
2. 首次打开媒体文件时，软件会先用内置 FFmpeg 准备视频缓存，准备好后按金色播放键开始播放。
3. 更推荐运行安装程序 LuminousPlayer-Setup-x64.exe：会安装到当前用户目录并创建开始菜单与桌面快捷方式，
   无需管理员权限或额外依赖。
4. 第三方许可与说明见 licenses 目录。
5. 体积多球视图需要 OpenGL 3.3+。若设备管理器只显示“Microsoft 基本显示适配器”
   （缺核显驱动 / 系统只有 OpenGL 1.1），0.2.3 起主程序会自动改用随包 swgl 目录里的
   开源 Mesa 兜底：优先 zink（Vulkan）使用独立显卡，无 Vulkan 时用 llvmpipe 软件渲染，
   不会闪退；安装 Intel 核显或 NVIDIA 官方显卡驱动并重启后会自动恢复系统原生 OpenGL。
6. 播放需要 Windows 有可用的音频输出设备；若设备管理器“声音、视频和游戏控制器”缺失或带黄色叹号，
   请先安装 Realtek / Conexant / Intel SST 等声卡驱动并重启，再在“设置 → 系统 → 声音”确认能发声。
   若起播仍失败，左下角会显示具体原因（未找到输出设备 / 设备被独占等）。

版本: $Version
"@ | Set-Content -LiteralPath (Join-Path $stage "README.txt") -Encoding UTF8

# 安装程序图标：仓库已跟踪 packaging/windows/lp_setup.ico，直接使用；缺失时才尝试用 Pillow 生成
$icoPath = Join-Path $OutDir "lp_setup.ico"
$repoIco = Join-Path $RepoRoot "packaging\windows\lp_setup.ico"
$iconPng = Join-Path $RepoRoot "apps\LuminousPlayer\Resources\icons\lp_icon_win_1024.png"
if (Test-Path -LiteralPath $repoIco) {
  Copy-Item -LiteralPath $repoIco -Destination $icoPath -Force
} elseif (Test-Path -LiteralPath $iconPng) {
  $py = @"
from PIL import Image
src = r'''$iconPng'''
out = r'''$icoPath'''
im = Image.open(src).convert('RGBA')
im.save(out, format='ICO', sizes=[(16,16),(24,24),(32,32),(48,48),(64,64),(128,128),(256,256)])
"@
  $pyFile = Join-Path $env:TEMP "lp_make_ico.py"
  Set-Content -LiteralPath $pyFile -Value $py -Encoding UTF8
  & python $pyFile
  if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $icoPath)) { throw "Failed to generate Windows setup icon" }
} else {
  throw "Windows setup icon missing: $repoIco"
}

# 便携压缩包（整目录解压即用，包含全部 FFmpeg 依赖）
$portableZip = Join-Path $OutDir "LuminousPlayer-Windows-x64-portable.zip"
if (Test-Path -LiteralPath $portableZip) { Remove-Item -LiteralPath $portableZip -Force }
Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $portableZip -CompressionLevel Optimal

# 安装程序
if (-not $IsccPath) {
  $candidates = @(
    "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 7\ISCC.exe",
    (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe"),
    "D:\LPWork\tools\innosetup\app\ISCC.exe"
  )
  $IsccPath = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
$iss = Join-Path $RepoRoot "packaging\windows\LuminousPlayer.iss"
if ($IsccPath -and (Test-Path -LiteralPath $IsccPath)) {
  & $IsccPath "/DMyAppVersion=$Version" "/DMyStagingDir=$stage" "/DMyOutputDir=$OutDir" $iss | Out-Host
  if ($LASTEXITCODE -ne 0) { throw "Inno Setup compile failed" }
  $setup = Join-Path $OutDir "LuminousPlayer-Setup-x64.exe"
  if (-not (Test-Path -LiteralPath $setup)) { throw "Installer not produced: $setup" }
} else {
  Write-Warning "ISCC.exe not found; skipped installer, portable zip produced at $portableZip"
}

Get-ChildItem -LiteralPath $OutDir -File | Where-Object { $_.Name -match 'LuminousPlayer-(Setup|Windows)' } |
  ForEach-Object { "{0}  {1:N1} MB" -f $_.FullName, ($_.Length / 1MB) }
Get-FileHash (Join-Path $OutDir "LuminousPlayer-Windows-x64-portable.zip"),(Join-Path $OutDir "LuminousPlayer-Setup-x64.exe") -Algorithm SHA256 -ErrorAction SilentlyContinue |
  ForEach-Object { "$($_.Hash)  $(Split-Path $_.Path -Leaf)" }