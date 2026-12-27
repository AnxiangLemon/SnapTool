# MinGW-w64 x64。测试程序单独编译，既不进入发布文件，也不改写剪贴板。
$ErrorActionPreference = "Stop"
$flags = @("-std=c++17", "-Os", "-Wall", "-Wextra", "-Werror", "-static", "-fno-exceptions", "-fno-rtti")
$libs = @("-luser32", "-lgdi32", "-lgdiplus", "-lshell32", "-lcomdlg32", "-ldwmapi", "-ladvapi32")
foreach ($test in Get-ChildItem -LiteralPath $PSScriptRoot -Filter "*_test.cpp" -File) {
    $exe = Join-Path $env:TEMP ("SnapTool_" + $test.BaseName + "_" + [guid]::NewGuid().ToString("N") + ".exe")
    $options = @()
    if ($test.BaseName -in @("renderer_test", "scroll_test")) {
        $options += "-Wl,--wrap=GdipBitmapLockBits"
    }
    try {
        & g++ @flags $test.FullName -o $exe @options @libs
        if ($LASTEXITCODE -ne 0) { throw "$($test.Name) build failed" }
        & $exe
        if ($LASTEXITCODE -ne 0) { throw "$($test.Name) failed (exit $LASTEXITCODE)" }
        Write-Host "PASS $($test.BaseName)"
    } finally {
        if (Test-Path -LiteralPath $exe) { Remove-Item -LiteralPath $exe }
    }
}
