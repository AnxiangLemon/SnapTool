param(
    [string]$OutFile = "",
    [switch]$RunSelfTest,
    [switch]$RunDesktopSelfTest
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $OutFile) {
    $OutFile = Join-Path $root "SnapTool.exe"
}

if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) {
    throw "未找到 g++，请先安装 MinGW-w64 并将其 bin 目录加入 PATH。"
}
if (-not (Get-Command windres -ErrorAction SilentlyContinue)) {
    throw "未找到 windres，请确认 MinGW-w64 工具链完整并已加入 PATH。"
}

# 检测输出文件是否被当前正在运行的进程占用
if (Test-Path $OutFile) {
    try {
        $fs = [System.IO.File]::Open($OutFile, 'Open', 'ReadWrite', 'None')
        $fs.Close()
    } catch {
        throw "目标文件 $OutFile 正被占用，请先在右下角托盘退出正在运行的 SnapTool 后重试。"
    }
}

Write-Host "[1/3] 编译应用图标与版本资源..." -ForegroundColor Cyan

$resObj = Join-Path $env:TEMP ("SnapTool_res_" + $PID + ".o")
try {
    & windres -c 65001 `
        -I (Join-Path $root "src") `
        (Join-Path $root "src\resource.rc") `
        -O coff -o $resObj

    if ($LASTEXITCODE -ne 0) {
        throw "资源编译失败！"
    }

    Write-Host "[2/3] 编译纯原生单文件 $OutFile ..." -ForegroundColor Cyan

    $optimizerHelp = & g++ --help=optimizers
    $sizeOpt = if ($optimizerHelp -cmatch '^\s*-Oz\s') { "-Oz" } else { "-Os" }
    & g++ $sizeOpt -s -std=c++17 -Wall -Wextra -mwindows -municode `
        -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti `
        -static -static-libgcc -static-libstdc++ `
        "-Wl,--gc-sections" `
        (Join-Path $root "src\main.cpp") `
        $resObj `
        -o $OutFile `
        -luser32 -lgdi32 -lgdiplus -lshell32 -lcomdlg32 -ldwmapi -ladvapi32

    if ($LASTEXITCODE -ne 0) {
        throw "编译失败！"
    }
} finally {
    if (Test-Path $resObj) {
        Remove-Item $resObj -Force -ErrorAction SilentlyContinue
    }
}

$size = (Get-Item -LiteralPath $OutFile).Length
$sizeKB = [Math]::Round($size / 1KB, 1)
Write-Host "[3/3] 编译成功：$OutFile ($sizeKB KiB)" -ForegroundColor Green

if ($RunSelfTest -or $RunDesktopSelfTest) {
    $mode = if ($RunDesktopSelfTest) { "--selftest-desktop" } else { "--selftest" }
    Write-Host "[自测] $mode" -ForegroundColor Cyan
    $p = Start-Process -FilePath $OutFile -ArgumentList $mode -WindowStyle Hidden -Wait -PassThru
    if ($p.ExitCode -ne 0) {
        throw "端到端自测失败，ExitCode=$($p.ExitCode)"
    }
    Write-Host "[自测] 通过 (ExitCode=0)" -ForegroundColor Green
}
