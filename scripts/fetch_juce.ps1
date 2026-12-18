# fetch_juce.ps1 — 拉取 JUCE 8.0.4 到 libs/third_party/JUCE（浅克隆）
# 用法： pwsh scripts/fetch_juce.ps1 [-Mirror gitee|github]
param(
  [ValidateSet("gitee", "github")]
  [string]$Mirror = "gitee",
  [string]$Tag = "8.0.4"
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$dest = Join-Path $root "libs\third_party\JUCE"
if (Test-Path (Join-Path $dest "CMakeLists.txt")) {
  Write-Host "JUCE 已存在：$dest（跳过）"
  exit 0
}
$url = if ($Mirror -eq "gitee") { "https://gitee.com/mirrors/JUCE.git" } else { "https://github.com/juce-framework/JUCE.git" }
New-Item -ItemType Directory -Force (Split-Path -Parent $dest) | Out-Null
$env:GIT_TERMINAL_PROMPT = "0"
Write-Host "克隆 JUCE $Tag ($Mirror) -> $dest"
git clone --depth 1 --branch $Tag --single-branch $url $dest
if (-not (Test-Path (Join-Path $dest "CMakeLists.txt"))) { throw "JUCE 克隆失败" }
Write-Host "完成。"