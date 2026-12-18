# gen_test_media.ps1 — 生成 M1 探针冒烟用样片（合成，不含版权内容）
# 输出：build/testmedia/test_7_1.wav / test_5_1.mkv / test_eac3.mp4
param(
  [string]$Ffmpeg = "ffmpeg",
  [string]$OutDir = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root "build\testmedia" }
New-Item -ItemType Directory -Force $OutDir | Out-Null

& $Ffmpeg -hide_banner -loglevel error -y -f lavfi -i "anoisesrc=d=2:r=48000:a=0.1" `
  -af "pan=7.1|FL=c0|FR=c0|FC=c0|LFE=c0|BL=c0|BR=c0|SL=c0|SR=c0" -c:a pcm_s24le (Join-Path $OutDir "test_7_1.wav")
& $Ffmpeg -hide_banner -loglevel error -y -f lavfi -i "sine=f=440:d=2:r=48000" `
  -af "pan=5.1(side)|FL=c0|FR=c0|FC=c0|LFE=c0|SL=c0|SR=c0" -c:a ac3 -b:a 384k (Join-Path $OutDir "test_5_1.mkv")
& $Ffmpeg -hide_banner -loglevel error -y -f lavfi -i "sine=f=440:d=2:r=48000" `
  -ac 6 -c:a eac3 -b:a 384k (Join-Path $OutDir "test_eac3.mp4")

Get-ChildItem $OutDir | Format-Table Name, Length