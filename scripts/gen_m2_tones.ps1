# gen_m2_tones.ps1 — 生成 M2 通道映射验证用「每声道不同频率」样片（合成，无版权内容）
# 输出（默认 build/testmedia）：
#   tones_7_1.wav      8ch / 7.1 / 24-bit PCM：L=300 R=400 C=500 LFE=600 Lb=700 Rb=800 Ls=900 Rs=1000 Hz
#   tones_5_1_ac3.mkv  6ch / AC3 5.1(side)：    L=300 R=400 C=500 LFE=600 Ls=700 Rs=800 Hz
#   tones_5_1_eac3.mp4 6ch / E-AC3 5.1(side)：  同上
param(
  [string]$Ffmpeg = "ffmpeg",
  [string]$OutDir = ""
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root "build\testmedia" }
New-Item -ItemType Directory -Force $OutDir | Out-Null

function Make-Expr([int[]]$freqs) {
  ($freqs | ForEach-Object { "0.2*sin(2*PI*$($_)*t)" }) -join '|'
}

$f8 = @(300, 400, 500, 600, 700, 800, 900, 1000)
$e8 = Make-Expr $f8
& $Ffmpeg -hide_banner -loglevel error -y -f lavfi -i "aevalsrc=${e8}:s=48000:d=2:c=7.1" -c:a pcm_s24le (Join-Path $OutDir "tones_7_1.wav")
if ($LASTEXITCODE -ne 0) { throw "generate tones_7_1.wav failed" }

$f6 = @(300, 400, 500, 600, 700, 800)
$e6 = Make-Expr $f6
& $Ffmpeg -hide_banner -loglevel error -y -f lavfi -i "aevalsrc=${e6}:s=48000:d=2:c=5.1(side)" -c:a ac3 -b:a 384k (Join-Path $OutDir "tones_5_1_ac3.mkv")
if ($LASTEXITCODE -ne 0) { throw "generate tones_5_1_ac3.mkv failed" }
& $Ffmpeg -hide_banner -loglevel error -y -f lavfi -i "aevalsrc=${e6}:s=48000:d=2:c=5.1(side)" -c:a eac3 -b:a 384k (Join-Path $OutDir "tones_5_1_eac3.mp4")
if ($LASTEXITCODE -ne 0) { throw "generate tones_5_1_eac3.mp4 failed" }

Get-ChildItem $OutDir -Filter "tones_*" | Format-Table Name, Length