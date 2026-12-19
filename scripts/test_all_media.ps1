# 全样片回归：对 test-media/ 下所有真实 MP4/MKV/MKA/WAV 逐个执行
#   lp-cli probe --json  +  lp-cli decode --seconds 2 --json
# 输出汇总表与退出码；任一有音轨样片解码失败/欠载即返回 1。无音轨样片仅验证探针并标记 SKIP。
param(
  [string]$Cli = "",
  [string]$MediaDir = "",
  [string]$OutReport = ""
)
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Cli) { $Cli = Join-Path $root "build\windows\apps\lp-cli\Debug\lp-cli.exe" }
if (-not $MediaDir) { $MediaDir = Join-Path $root "test-media" }
if (-not $OutReport) { $OutReport = Join-Path $root "build\testmedia\full_media_report.tsv" }
if (-not (Test-Path -LiteralPath $Cli)) { Write-Error "找不到 lp-cli：$Cli"; exit 2 }
$env:PATH = "C:\Windows\System32;C:\Windows;C:\Program Files\CMake\bin;C:\Program Files\Git\cmd;E:\Software\ffmpeg20251224\bin;$env:PATH"
$files = Get-ChildItem -LiteralPath $MediaDir -Recurse -File | Where-Object { $_.Extension -match '^\.(mp4|mkv|mka|mov|wav)$' } | Sort-Object FullName
$rows = @()
$failed = 0
foreach ($f in $files) {
  $rel = $f.FullName.Substring($MediaDir.Length).TrimStart('\')
  $probeOut = & $Cli probe $f.FullName --json 2>$null | Out-String
  $probeCode = $LASTEXITCODE
  $probe = $null
  try { $probe = $probeOut | ConvertFrom-Json } catch {}
  $container = if ($probe) { $probe.container } else { "?" }
  $audio = @()
  if ($probe) { $audio = @($probe.tracks | Where-Object { $_.type -eq "audio" }) }
  $codec = if ($audio.Count -gt 0) { [string]$audio[0].codec } else { "-" }
  $layout = if ($audio.Count -gt 0) { [string]$audio[0].layout } else { "-" }
  $joc = if ($audio.Count -gt 0) { [string]$audio[0].hasJOC } else { "-" }
  # lp-cli probe 对「无音轨容器」按设计返回退出码 3（但仍输出完整 JSON）；仅当存在音轨却失败才算 FAIL
  if (-not $probe -or ($probeCode -ne 0 -and $audio.Count -gt 0)) {
    $rows += [pscustomobject]@{ File=$rel; Container=$container; Codec=$codec; Layout=$layout; JOC=$joc; Result="FAIL(probe)"; Detail="exit=$probeCode" }
    $failed++
    continue
  }
  if ($audio.Count -eq 0) {
    $rows += [pscustomobject]@{ File=$rel; Container=$container; Codec=$codec; Layout=$layout; JOC=$joc; Result="SKIP(no audio)"; Detail="probe ok (exit=$probeCode)" }
    continue
  }
  $decOut = & $Cli decode $f.FullName --seconds 2 --json 2>$null | Out-String
  $decCode = $LASTEXITCODE
  $dec = $null
  try { $dec = $decOut | ConvertFrom-Json } catch {}
  if ($decCode -eq 0 -and $dec -and $dec.exitOk -and $dec.framesRendered -gt 0 -and $dec.framesUnderrun -eq 0) {
    $detail = "frames=$($dec.framesRendered) renderedSec=$([math]::Round($dec.renderedSec,2)) underrun=$($dec.framesUnderrun) state=$($dec.state)"
    $rows += [pscustomobject]@{ File=$rel; Container=$container; Codec=$codec; Layout=$layout; JOC=$joc; Result="PASS"; Detail=$detail }
  } else {
    $err = if ($dec) { "state=$($dec.state) failed=$($dec.failed) err=$($dec.error)" } else { "no json exit=$decCode" }
    $rows += [pscustomobject]@{ File=$rel; Container=$container; Codec=$codec; Layout=$layout; JOC=$joc; Result="FAIL(decode)"; Detail=$err }
    $failed++
  }
}
$rows | Format-Table -AutoSize | Out-String -Width 240 | Write-Host
$rows | ConvertTo-Csv -NoTypeInformation -Delimiter "`t" | Set-Content -LiteralPath $OutReport -Encoding UTF8
Write-Host "报告：$OutReport"
Write-Host "总计 $($rows.Count) 个文件，失败 $failed 个"
if ($failed -gt 0) { exit 1 } else { exit 0 }