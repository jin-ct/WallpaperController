[CmdletBinding()]
param(
    [switch]$SkipTests,
    [switch]$SkipInstall
)

$ErrorActionPreference = "Stop"
$projectRoot = Split-Path -Parent $PSScriptRoot

function Resolve-Tool {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Name,
        [Parameter(Mandatory = $true)]
        [string]$Fallback
    )

    $command = Get-Command $Name -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }
    if (Test-Path -LiteralPath $Fallback) {
        return $Fallback
    }
    throw "找不到 $Name。请安装 CMake 并将其加入 PATH。"
}

function Invoke-Checked {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Executable,
        [Parameter(Mandatory = $true)]
        [string[]]$Arguments,
        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Description 失败，退出代码：$LASTEXITCODE"
    }
}

$cmakeFallback = Join-Path $env:ProgramFiles "CMake\bin\cmake.exe"
$cmake = Resolve-Tool -Name "cmake.exe" -Fallback $cmakeFallback
$ctest = Resolve-Tool -Name "ctest.exe" `
    -Fallback (Join-Path (Split-Path -Parent $cmake) "ctest.exe")

Push-Location $projectRoot
try {
    Write-Host "`n[1/4] 配置 Visual Studio 2022 x64 工程..." -ForegroundColor Cyan
    Invoke-Checked $cmake @("--preset", "vs2022-x64") "CMake 配置"

    Write-Host "`n[2/4] 编译 Release..." -ForegroundColor Cyan
    Invoke-Checked $cmake @("--build", "--preset", "release") "Release 编译"
    & (Join-Path $PSScriptRoot "check_win7_imports.ps1")
    if ($LASTEXITCODE -ne 0) {
        throw "Windows 7 兼容性检查失败，退出代码：$LASTEXITCODE"
    }

    if (-not $SkipTests) {
        Write-Host "`n[3/4] 运行核心测试..." -ForegroundColor Cyan
        Invoke-Checked $ctest `
            @("--test-dir", "build", "-C", "Release", "--output-on-failure") `
            "核心测试"
    } else {
        Write-Host "`n[3/4] 已跳过测试。" -ForegroundColor Yellow
    }

    $distributionExe = Join-Path $projectRoot "dist\WallpaperController.exe"
    $distributionInUse = $false
    try {
        $distributionInUse = @(
            Get-Process -Name "WallpaperController" -ErrorAction SilentlyContinue |
                Where-Object {
                    $_.Path -and
                    [string]::Equals(
                        $_.Path,
                        $distributionExe,
                        [StringComparison]::OrdinalIgnoreCase)
                }
        ).Count -gt 0
    } catch {
        # 无权读取其他进程路径时仍尝试正常安装。
    }

    if (-not $SkipInstall -and -not $distributionInUse) {
        Write-Host "`n[4/4] 安装到 dist..." -ForegroundColor Cyan
        Invoke-Checked $cmake `
            @("--install", "build", "--config", "Release", "--prefix", "dist") `
            "安装到 dist"
        Write-Host "`n构建完成：$distributionExe" `
            -ForegroundColor Green
    } elseif ($distributionInUse) {
        Write-Host "`n[4/4] dist 中的旧版本正在运行，已跳过安装。" -ForegroundColor Yellow
        Write-Host "退出托盘中的旧版本后重新运行脚本即可更新 dist。" -ForegroundColor Yellow
        Write-Host "本次构建：$(Join-Path $projectRoot 'build\bin\Release\WallpaperController.exe')" `
            -ForegroundColor Green
    } else {
        Write-Host "`n[4/4] 已跳过安装。" -ForegroundColor Yellow
        Write-Host "构建完成：$(Join-Path $projectRoot 'build\bin\Release\WallpaperController.exe')" `
            -ForegroundColor Green
    }
} catch {
    Write-Host "`n构建失败：$($_.Exception.Message)" -ForegroundColor Red
    if ($_.Exception.Message -like "*安装到 dist*") {
        Write-Host "如果旧版本仍在运行，请先从托盘菜单退出后重试。" -ForegroundColor Yellow
    }
    exit 1
} finally {
    Pop-Location
}
