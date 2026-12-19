# 下载 OpenJOC 0.22.1 Windows x64 CLI 到 libs/third_party/_deps/openjoc（不入库）。
# 说明：OpenJOC 为可选过渡依赖（M3 JOC 对象渲染）；未设置 LP_OPENJOC/未找到 openjoc.exe 时
#       GUI 对 JOC 文件会自动降级为 FFmpeg bed 声道床并明确告警。
param(
    [string]$Version = "0.22.1",
    [string]$AssetId = "882750147"
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$dest = Join-Path $root "libs\third_party\_deps\openjoc"
$zip = Join-Path $dest "openjoc-$Version-x86_64-pc-windows-msvc.zip"
New-Item -ItemType Directory -Force -Path $dest | Out-Null

$need = -not (Test-Path $zip) -or ((Get-Item $zip).Length -lt 90000000)
if ($need) {
    $url = "https://api.github.com/repos/chyinan/OpenJOC/releases/assets/$AssetId"
    Write-Host "Downloading OpenJOC $Version asset $AssetId (~98 MB, GitHub 可能较慢，支持断点续传)..."
    & curl.exe -L --fail --retry 5 --retry-delay 3 -C - `
        -H "Accept: application/octet-stream" `
        -H "User-Agent: LuminousPlayer-fetch-openjoc" `
        -o $zip $url
    if ($LASTEXITCODE -ne 0) {
        throw "curl 下载失败（exit $LASTEXITCODE）。可重试本脚本继续断点续传，或手动从 OpenJOC release 下载 zip 到 $zip 后重跑。"
    }
}

$unzip = Join-Path $dest "bin"
New-Item -ItemType Directory -Force -Path $unzip | Out-Null
Expand-Archive -Path $zip -DestinationPath $unzip -Force
$exe = Get-ChildItem -Path $unzip -Recurse -Filter "openjoc.exe" | Select-Object -First 1
if (-not $exe) { throw "解压后未找到 openjoc.exe，请检查 zip：$zip" }
Write-Host "OpenJOC 已就绪：$($exe.FullName)"
Write-Host "运行时请设置：`$env:LP_OPENJOC = `"$($exe.FullName)`""