# verify_m2.ps1 — M2 端到端验证：解码 → 通道映射 → Mock 多通道输出 → WAV → 逐声道主频校验
# 覆盖：PCM 7.1 WAV（名字重排）、AC3 5.1(side)、E-AC3 5.1(side)、7.1→5.1 裁剪（未映射通道静音）
param(
  [string]$Root = "",
  [string]$Cli = ""
)
$ErrorActionPreference = "Stop"
if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }
if (-not $Cli) { $Cli = Join-Path $Root "build\windows\apps\lp-cli\Debug\lp-cli.exe" }
$script:mediaDir = Join-Path $Root "build\testmedia"; $media = $script:mediaDir
if (-not (Test-Path $Cli)) { throw "lp-cli not found: $Cli" }
& (Join-Path $PSScriptRoot "gen_m2_tones.ps1") -OutDir $media | Out-Null

function Read-WavFloat([string]$Path) {
  $b = [IO.File]::ReadAllBytes($Path)
  if ([Text.Encoding]::ASCII.GetString($b, 0, 4) -ne "RIFF" -or [Text.Encoding]::ASCII.GetString($b, 8, 4) -ne "WAVE") { throw "not RIFF/WAVE: $Path" }
  $ch = 0; $bits = 0; $mask = 0; $sr = 0; $fmt = 0; $dataOff = -1; $dataLen = 0
  $pos = 12
  while ($pos + 8 -le $b.Length) {
    $id = [Text.Encoding]::ASCII.GetString($b, $pos, 4)
    $sz = [BitConverter]::ToUInt32($b, $pos + 4)
    if ($id -eq "fmt ") {
      $fmt = [BitConverter]::ToUInt16($b, $pos + 8)
      $ch = [BitConverter]::ToUInt16($b, $pos + 10)
      $sr = [BitConverter]::ToUInt32($b, $pos + 12)
      $bits = [BitConverter]::ToUInt16($b, $pos + 22)
      if ($sz -ge 40) { $mask = [BitConverter]::ToUInt32($b, $pos + 28) }
    } elseif ($id -eq "data") {
      $dataOff = $pos + 8; $dataLen = [int]$sz; break
    }
    $pos += 8 + $sz + ($sz % 2)
  }
  if ($dataOff -lt 0) { throw "no data chunk: $Path" }
  if ($bits -ne 32 -or ($fmt -ne 3 -and $fmt -ne 0xFFFE)) { throw "expect 32-bit float WAV, got fmt=$fmt bits=$bits" }
  $frames = [int]($dataLen / (4 * $ch))
  return [pscustomobject]@{ Channels = $ch; SampleRate = $sr; Mask = $mask; Frames = $frames; Bytes = $b; DataOff = $dataOff }
}

function Measure-ChannelFreq($Wav, [int]$Ch, [double]$StartSec = 0.3, [double]$DurSec = 1.2) {
  $b = $Wav.Bytes; $off = $Wav.DataOff; $n = $Wav.Channels; $sr = [double]$Wav.SampleRate
  $i0 = [int]($StartSec * $sr); $i1 = [Math]::Min($Wav.Frames, $i0 + [int]($DurSec * $sr))
  $prev = 0.0; $havePrev = $false; $peak = 0.0
  $firstT = $null; $lastT = 0.0; $cycles = 0
  for ($i = $i0; $i -lt $i1; $i++) {
    $v = [BitConverter]::ToSingle($b, $off + ($i * $n + $Ch) * 4)
    $a = [Math]::Abs($v); if ($a -gt $peak) { $peak = $a }
    if ($havePrev -and $prev -le 0.0 -and $v -gt 0.0) {
      $t = ($i - 1) + (-$prev) / ($v - $prev)   # 单位：采样
      if ($null -eq $firstT) { $firstT = $t } else { $cycles++; $lastT = $t }
    }
    $prev = $v; $havePrev = $true
  }
  if ($peak -lt 1e-4) { return 0.0 }
  if ($cycles -le 0 -or ($lastT - $firstT) -le 0) { return -1.0 }
  return $cycles * $sr / ($lastT - $firstT)
}

$script:fail = 0
function Assert-Case([string]$Name, [string]$MediaPath, [string[]]$ExtraArgs, [int[]]$ExpectFreqs, [int]$ExpectChannels, [int]$ExpectFrames = 96000) {
  $out = Join-Path $script:mediaDir ("out_" + $Name + ".wav")
  # 先删除旧输出；若被杀毒/索引器瞬时占用则短暂重试
  for ($try = 0; $try -lt 20; $try++) {
    if (-not (Test-Path -LiteralPath $out)) { break }
    try { Remove-Item -LiteralPath $out -Force -ErrorAction Stop; break } catch { Start-Sleep -Milliseconds 250 }
  }
  $jsonText = & $Cli decode $MediaPath --out $out @ExtraArgs --json
  $code = $LASTEXITCODE
  $j = $jsonText | ConvertFrom-Json
  $wav = Read-WavFloat $out
  $got = @(); for ($c = 0; $c -lt $wav.Channels; $c++) { $got += Measure-ChannelFreq $wav $c }
  # 编解码帧对齐允许少量尾部补帧（AC3/EAC3 帧长 1536 采样）；
  # 输出端在 Ended 后最多再泵 1 个 512 帧缓冲的静音尾（轮询 5ms 内），故 WAV 帧数 ≥ 渲染帧数
  $ok = ($code -eq 0) -and $j.exitOk -and $j.ended -and ($j.framesRendered -ge $ExpectFrames) -and ($j.framesRendered -le ($ExpectFrames + 2048)) -and ($j.framesUnderrun -eq 0) -and ($wav.Channels -eq $ExpectChannels) -and ($wav.Frames -ge $j.framesRendered) -and ($wav.Frames -le ($j.framesRendered + 2048))
  if ($wav.Channels -ne $ExpectFreqs.Count) { $ok = $false }
  for ($c = 0; $c -lt $ExpectFreqs.Count -and $c -lt $got.Count; $c++) {
    if ($ExpectFreqs[$c] -eq 0) { if ($got[$c] -ne 0.0) { $ok = $false } }
    else { if ([Math]::Abs($got[$c] - $ExpectFreqs[$c]) -gt 8.0) { $ok = $false } }
  }
  $status = if ($ok) { "PASS" } else { "FAIL"; }
  if (-not $ok) { $script:fail++ }
  Write-Host ("[{0}] {1}: layout {2} -> {3} ({4}ch), frames={5}, underrun={6}, LUFS-I={7}" -f $status, $Name, $j.renderLayout, $j.deviceLayout, $wav.Channels, $j.framesRendered, $j.framesUnderrun, $j.lufsI)
  Write-Host ("       期望 Hz: {0}" -f ($ExpectFreqs -join ", "))
  Write-Host ("       实测 Hz: {0}" -f (($got | ForEach-Object { [Math]::Round($_, 1) }) -join ", "))
}

# 1) PCM 7.1 WAV → 7.1.4 设备（按通道名重排：设备顺序 L R C LFE Ls Rs Lb Rb + 顶置静音）
Assert-Case "7_1_to_7_1_4" (Join-Path $media "tones_7_1.wav") @("--target", "7.1.4") @(300, 400, 500, 600, 900, 1000, 700, 800, 0, 0, 0, 0) 12
# 2) PCM 7.1 WAV → 5.1 设备（丢弃 Lb/Rb，不隐式混音）
Assert-Case "7_1_to_5_1" (Join-Path $media "tones_7_1.wav") @("--target", "5.1", "--device-ch", "6") @(300, 400, 500, 600, 900, 1000) 6
# 3) AC3 5.1(side) → 7.1.4 设备（侧环绕落 Ls/Rs）
Assert-Case "ac3_5_1_to_7_1_4" (Join-Path $media "tones_5_1_ac3.mkv") @("--target", "7.1.4") @(300, 400, 500, 600, 700, 800, 0, 0, 0, 0, 0, 0) 12
# 4) E-AC3 5.1(side) → 7.1.4 设备
Assert-Case "eac3_5_1_to_7_1_4" (Join-Path $media "tones_5_1_eac3.mp4") @("--target", "7.1.4") @(300, 400, 500, 600, 700, 800, 0, 0, 0, 0, 0, 0) 12

if ($script:fail -gt 0) { Write-Host "M2 verify: $($script:fail) case(s) failed"; exit 1 }
Write-Host "M2 verify: ALL PASS"
exit 0