# Luminous Player · Windows 依赖安装
# 用法: powershell -ExecutionPolicy Bypass -File install_windows.ps1 [-Fonts] [-Tools]
param(
  [switch]$Fonts,
  [switch]$Tools
)
$ErrorActionPreference = "Continue"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $Fonts -and -not $Tools) { $Fonts = $true; $Tools = $true }

function Try-Winget($id, $extra = "") {
  Write-Host "  -> $id"
  if ($extra) {
    winget install --id $id -e --accept-package-agreements --accept-source-agreements --override $extra
  } else {
    winget install --id $id -e --accept-package-agreements --accept-source-agreements
  }
}

if ($Tools) {
  Write-Host "== 命令行工具 =="
  Try-Winget "Kitware.CMake"
  Try-Winget "Git.Git"
  Try-Winget "Python.Python.3.12"
  Try-Winget "Gyan.FFmpeg"
  Try-Winget "Rustlang.Rustup"
  Try-Winget "Ninja-build.Ninja"
  Write-Host "`n请手动安装："
  Write-Host "  · Visual Studio 2022（C++ 桌面开发工作负载）"
  Write-Host "  · MasterGo 桌面客户端（https://mastergo.com）"
}

if ($Fonts) {
  Write-Host "`n== 字体 =="
  $cache = Join-Path $here "cache\fonts"
  $files = @()
  if (Test-Path $cache) {
    $files = Get-ChildItem -Path $cache -Recurse -Include *.otf,*.ttf,*.ttc -File
  }
  if ($files.Count -eq 0) {
    Write-Host "  本地无字体缓存，请先运行: python fetch_fonts.py --all"
  } else {
    $dest = Join-Path $env:LOCALAPPDATA "Microsoft\Windows\Fonts"
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    $regPath = "HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Fonts"
    foreach ($f in $files) {
      Copy-Item $f.FullName -Destination $dest -Force
      $name = "$($f.BaseName) (TrueType)"
      New-ItemProperty -Path $regPath -Name $name -Value $f.Name -PropertyType String -Force | Out-Null
      Write-Host "  安装 $($f.Name)"
    }
    Write-Host "  完成。重启 MasterGo 后生效。"
  }
}

Write-Host "`n== 自检 =="
python (Join-Path $here "check_deps.py")
